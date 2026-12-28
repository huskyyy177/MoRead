#if defined(_WIN32) && !defined(CERT_CHAIN_PARA_HAS_EXTRA_FIELDS)
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS
#endif
#include "core/UiText.h"
#include "PdfSignature.h"
#include "PdfTimestampProtocol.h"
#include "PdfStudio.h"
#ifdef MOREAD_READER_SANDBOX
#include "ReadChannel.h"
#endif
#include <QDateTime>
#include <QUrl>

bool mread::PdfSignature::validTsa(const QString &address)
{
    if (address.isEmpty()) return true;
    if (address.size() > 2048 || address.contains(QChar::Null) || address != address.trimmed()) return false;
    const QUrl url(address, QUrl::StrictMode);
    return url.isValid() && url.scheme() == u"https" && !url.host().isEmpty() &&
           !url.authority().contains(u'@') && !url.hasFragment() && url.port(443) > 0;
}

#if defined(Q_OS_WIN) && defined(MOREAD_HAS_MUPDF)
#include "MuHelpers.h"
#include "PdfApproval.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>
#include <QWindow>
#include <qt_windows.h>
#include <wincrypt.h>
#include <cryptuiapi.h>
#include <array>
#include <algorithm>
#include <cstring>
#include <memory>

namespace mread {
using namespace nativepdf;
namespace {
constexpr DWORD encoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;

struct Document {
    fz_context *ctx = nullptr;
    pdf_document *doc = nullptr;
    pdf_page *page = nullptr;
    void open(const QString &path, const QString &password, int index)
    {
        ctx = fz_new_context(nullptr, nullptr, 32u << 20);
        if (!ctx) throw uiTr("无法初始化 PDF");
        const auto bytes = path.toUtf8(), key = password.toUtf8();
        doc = MU(pdf_open_document(ctx, bytes.constData()));
        if (MU(pdf_needs_password(ctx, doc)) && !MU(pdf_authenticate_password(ctx, doc, key.constData())))
            throw uiTr("PDF 需要重新解锁");
        if (index < 0 || index >= MU(pdf_count_pages(ctx, doc))) throw uiTr("签名页不存在");
        page = MU(pdf_load_page(ctx, doc, index));
    }
    pdf_annot *widget(int number) const {
        for (auto *w = MU(pdf_first_widget(ctx, page)); w; w = MU(pdf_next_widget(ctx, w))) {
            if (MU(pdf_widget_type(ctx, w)) == PDF_WIDGET_TYPE_SIGNATURE
                && ref(ctx, MU(pdf_annot_obj(ctx, w))) == number) return w;
        }
        throw uiTr("未找到有效的签名字段");
    }
    ~Document() {
        if (page) fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
        if (doc) pdf_drop_document(ctx, doc);
        if (ctx) fz_drop_context(ctx);
    }
};

using Approvals = QMap<int, QPair<int, qint64>>;

void listApprovals(fz_context *ctx, pdf_obj *fields, qint64 bytes, Approvals &history,
                   QSet<int> &visited, int depth = 0)
{
    if (!fields) return;
    if (depth > 48) throw uiTr("签名字段嵌套过深");
    const int n = MU(pdf_array_len(ctx, fields));
    for (int i = 0; i < n; ++i) {
        auto *field = MU(pdf_array_get(ctx, fields, i));
        const int id = ref(ctx, field);
        if (id && visited.contains(id)) continue;
        if (id) visited.insert(id);
        auto *type = MU(pdf_dict_gets_inheritable(ctx, field, "FT"));
        auto *signature = get(ctx, field, "V");
        if (type && stringOf(MU(pdf_to_name(ctx, type))) == u"Sig" && signature) {
            const auto end = approvalEnd(ctx, field, signature, bytes);
            if (!end || history.size() >= 64) throw uiTr("已有签名含锁定条件、特殊格式或不完整的修订，不可追加签署");
            history.insert(id,{ref(ctx,signature),end});
        }
        listApprovals(ctx, get(ctx, field, "Kids"), bytes, history, visited, depth + 1);
    }
}

Approvals approvals(fz_context *ctx, pdf_obj *catalog, qint64 bytes)
{
    Approvals history;
    QSet<int> visited;
    listApprovals(ctx, get(ctx, get(ctx, catalog, "AcroForm"), "Fields"), bytes, history, visited);
    qint64 last = 0;
    for (const auto &entry : std::as_const(history)) last = qMax(last, entry.second);
    if (last && last != bytes) throw uiTr("最近一次签署后还有未签修订，不可追加签署");
    return history;
}

void preserveApprovals(const QString &source, const QString &output, const Approvals &prior)
{
    // An incremental save must retain the original revision byte for byte,
    // and all prior fields must still resolve to the same signature objects.
    QFile original(source), copy(output);
    const auto rejected = uiTr("未能完整保留先前的签署版本，未保存副本");
    if (!original.open(QFile::ReadOnly) || !copy.open(QFile::ReadOnly) || copy.size() <= original.size())
        throw rejected;
    while (!original.atEnd()) {
        const auto data = original.read(512 << 10);
        if (data.isEmpty() || data != copy.read(data.size())) throw rejected;
    }
    Document result;
    result.open(output, {}, 0);
    auto *ctx = result.ctx;
    auto *root = get(ctx, MU(pdf_trailer(ctx,result.doc)), "Root");
    const auto after = approvals(ctx,root,copy.size());
    if (after.size() != prior.size()+1) throw rejected;
    for (auto it = prior.cbegin(); it != prior.cend(); ++it)
        if (after.value(it.key()) != it.value()) throw rejected;
}

QString label(PCCERT_CONTEXT cert, DWORD mode = CERT_NAME_SIMPLE_DISPLAY_TYPE, DWORD flags = 0)
{
    const auto n = CertGetNameStringW(cert, mode, flags, nullptr, nullptr, 0);
    if (n <= 1 || n > 8192) return {};
    QString text(n, Qt::Uninitialized);
    CertGetNameStringW(cert, mode, flags, nullptr, reinterpret_cast<wchar_t *>(text.data()), n);
    text.chop(1);
    return text;
}

bool allowsSigning(PCCERT_CONTEXT cert)
{
    BYTE usage[2]{};
    if (CertGetIntendedKeyUsage(X509_ASN_ENCODING, cert->pCertInfo, usage, sizeof(usage))
        && !(usage[0] & (CERT_DIGITAL_SIGNATURE_KEY_USAGE | CERT_NON_REPUDIATION_KEY_USAGE))) return false;
    DWORD bytes = 0;
    if (!CertGetEnhancedKeyUsage(cert, 0, nullptr, &bytes) || bytes > (1u << 20)) return false;
    QByteArray data(bytes, Qt::Uninitialized);
    auto *usages = reinterpret_cast<PCERT_ENHKEY_USAGE>(data.data());
    if (!CertGetEnhancedKeyUsage(cert, 0, usages, &bytes)) return false;
    if (!usages->cUsageIdentifier) return GetLastError() == CRYPT_E_NOT_FOUND;
    for (DWORD i = 0; i < usages->cUsageIdentifier; ++i) {
        const QByteArray oid(usages->rgpszUsageIdentifier[i]);
        if (oid == szOID_ANY_ENHANCED_KEY_USAGE || oid == szOID_KP_DOCUMENT_SIGNING
            || oid == "1.3.6.1.5.5.7.3.36" || oid == "1.2.840.113583.1.1.5") return true;
    }
    return false;
}

PCCERT_CONTEXT chooseCertificate()
{
    auto store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                              CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_OPEN_EXISTING_FLAG | CERT_STORE_READONLY_FLAG,
                              L"MY");
    if (!store) throw uiTr("无法打开 Windows 当前用户的个人证书库");
    const auto close = qScopeGuard([&] { CertCloseStore(store, 0); });
    auto choices = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    if (!choices) throw uiTr("无法打开证书选择器");
    const auto clear = qScopeGuard([&] { CertCloseStore(choices, 0); });
    PCCERT_CONTEXT current = nullptr;
    int count = 0;
    while ((current = CertEnumCertificatesInStore(store, current))) {
        DWORD bytes = 0;
        if (!CertGetCertificateContextProperty(current, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &bytes)
            || CertVerifyTimeValidity(nullptr, current->pCertInfo) != 0 || !allowsSigning(current)) continue;
        if (CertAddCertificateLinkToStore(choices, current, CERT_STORE_ADD_ALWAYS, nullptr)) ++count;
    }
    if (!count) throw uiTr("Windows 个人证书库中没有可用的文档签名证书。请先安装含私钥且在有效期内的证书。");
    auto *window = QGuiApplication::focusWindow();
    const auto owner = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    const auto title = uiTr("墨阅 · 选择数字证书").toStdWString();
    const auto message = uiTr("请选择用于本次 PDF 签署的证书。私钥由 Windows 证书提供程序管理。").toStdWString();
    const auto cert = CryptUIDlgSelectCertificateFromStore(choices, owner, title.c_str(), message.c_str(), 0, 0, nullptr);
    if (!cert) throw uiTr("已取消签署");
    return cert;
}

#include "PdfTimeStamp_p.h"

// MuPDF supplies the exact PDF byte ranges. The Windows provider performs
// the detached CMS operation with the user-selected certificate and key.
struct SystemSigner : pdf_pkcs7_signer {
    int refs = 1;
    PCCERT_CONTEXT cert = nullptr;
    QByteArray commonName;
    DWORD lastError = 0;
    std::wstring endpoint;
    QByteArray signingCertificate;
    bool fetchRevocation = false;
    bool stampFailed = false;
    explicit SystemSigner(PCCERT_CONTEXT selected)
        : pdf_pkcs7_signer{}, cert(selected), commonName(label(selected).toUtf8())
    {
        keep = [](fz_context *, pdf_pkcs7_signer *base) -> pdf_pkcs7_signer * {
            ++static_cast<SystemSigner *>(base)->refs;
            return base;
        };
        drop = [](fz_context *, pdf_pkcs7_signer *base) {
            auto *s = static_cast<SystemSigner *>(base);
            if (!--s->refs) delete s;
        };
        get_signing_name = [](fz_context *ctx, pdf_pkcs7_signer *base) {
            auto *self = static_cast<SystemSigner *>(base);
            auto *dn = fz_malloc_struct(ctx, pdf_pkcs7_distinguished_name);
            dn->cn = fz_strdup(ctx, self->commonName.constData());
            return dn;
        };
        max_digest_size = [](fz_context *, pdf_pkcs7_signer *base) -> size_t {
            return static_cast<SystemSigner *>(base)->endpoint.empty() ? 65536 : 2u << 20;
        };
        create_digest = [](fz_context *ctx, pdf_pkcs7_signer *base, fz_stream *in, unsigned char *data, size_t max) -> int {
            auto *self = static_cast<SystemSigner *>(base);
            auto *buffer = fz_read_all(ctx, in, 1 << 20);
            unsigned char *bytes = nullptr;
            const auto len = fz_buffer_storage(ctx, buffer, &bytes);
            const BYTE *content = bytes;
            DWORD n = DWORD(len), out = DWORD(max);
            CRYPT_SIGN_MESSAGE_PARA params{};
            params.cbSize = sizeof(params);
            params.dwMsgEncodingType = encoding;
            params.pSigningCert = self->cert;
            params.HashAlgorithm.pszObjId = const_cast<char *>(szOID_NIST_sha384);
            params.cMsgCert = 1;
            params.rgpMsgCert = &self->cert;
            // CryptSignMessage adds the content-type and message-digest
            // signed attributes when an authenticated attribute is present.
            CRYPT_ATTR_BLOB identity{DWORD(self->signingCertificate.size()),
                                     reinterpret_cast<BYTE *>(self->signingCertificate.data())};
            CRYPT_ATTRIBUTE attribute{const_cast<char *>("1.2.840.113549.1.9.16.2.47"), 1, &identity};
            params.cAuthAttr = 1;
            params.rgAuthAttr = &attribute;
            const bool ok = len <= MAXDWORD && CryptSignMessage(&params, TRUE, 1, &content, &n, data, &out);
            if (!ok) self->lastError = GetLastError();
            fz_drop_buffer(ctx, buffer);
            if (!ok || !out || out > max) fz_throw(ctx, FZ_ERROR_GENERIC, "Windows CMS signing failed");
            if (!self->endpoint.empty()) {
                bool stamped = false;
                try { stamped = attachTimeStamp(data, out, DWORD(max), self->endpoint, self->cert, self->fetchRevocation); }
                catch (...) { stamped = false; }
                if (!stamped) {
                    self->stampFailed = true;
                    fz_throw(ctx, FZ_ERROR_GENERIC, "Timestamp unavailable");
                }
            }
            return int(out);
        };
    }
    ~SystemSigner() { CertFreeCertificateContext(cert); }
};

// Accept only a single detached CMS container and padding. The gap must be
// exactly the hex literal of this signature. Never infer validity from /Name.
QByteArray detachedContainer(fz_context *ctx, pdf_obj *signature, QFile &file, std::array<qint64, 4> &span)
{
    const auto format = name(ctx, signature, "SubFilter");
    if (format != u"adbe.pkcs7.detached" && format != u"ETSI.CAdES.detached")
        throw uiTr("不支持此签名类型，仅支持分离式 CMS 或 CAdES");
    auto *range = get(ctx, signature, "ByteRange");
    if (MU(pdf_array_len(ctx, range)) != 4) throw uiTr("签名覆盖区间不完整");
    for (int i = 0; i < 4; ++i) {
        auto *v = MU(pdf_array_get(ctx, range, i));
        if (!MU(pdf_is_int(ctx, v))) throw uiTr("签名区间不是整数");
        span[i] = MU(pdf_to_int64(ctx, v));
    }
    const auto [first, n, second, m] = span;
    if (first || n < 8 || second <= n || second > file.size() || m <= 0 || m > file.size() - second
        || n > MAXDWORD || m > MAXDWORD || second - n > (16 << 20))
        throw uiTr("签名覆盖区间存在空缺、重叠或越界");
    if (!file.seek(n)) throw uiTr("无法读取签名位置");
    const auto hex = file.read(second - n).trimmed();
    if (!hex.startsWith('<') || !hex.endsWith('>')) throw uiTr("无法识别签名预留区");
    auto *contents = get(ctx, signature, "Contents");
    size_t size = 0;
    const auto *data = MU(pdf_to_string(ctx, contents, &size));
    if (!data || size < 8 || size > (8u << 20)) throw uiTr("签名数据为空或过大");
    QByteArray cms(data, qsizetype(size));
    const auto inner = hex.sliced(1, hex.size() - 2);
    for (const char c : inner) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
            || c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '\f') continue;
        throw uiTr("签名预留区含非签名数据");
    }
    if (QByteArray::fromHex(inner) != cms || uchar(cms[0]) != 0x30)
        throw uiTr("签名对象与被排除的文件区域不一致");
    size_t body = uchar(cms[1]), offset = 2;
    if (body >= 128) {
        const size_t octets = body & 127;
        if (octets < 1 || octets > 4) throw uiTr("不支持此 CMS 长度编码");
        body = 0;
        for (size_t i = 0; i < octets; ++i) body = (body << 8) + uchar(cms[offset++]);
    }
    if (!body || offset + body > size) throw uiTr("签名数据被截断");
    for (size_t i = offset + body; i < size; ++i)
        if (cms[i] != 0) throw uiTr("签名预留区存在额外数据");
    cms.truncate(qsizetype(offset + body));
    const qint64 end = second + m;
    if (!file.seek(qMax<qint64>(0, end - 1024)) || !file.read(qMin<qint64>(1024, end)).trimmed().endsWith("%%EOF"))
        throw uiTr("签名未覆盖一个完整的 PDF 修订版本");
    return cms;
}

QString certificateStatus(PCCERT_CONTEXT cert, HCERTSTORE others, FILETIME *at = nullptr)
{
    CERT_CHAIN_PARA config{};
    config.cbSize = sizeof(config);
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (!CertGetCertificateChain(nullptr, cert, at, others, &config, offlineFlags, nullptr, &chain))
        return uiTr("Windows 无法构建证书链");
    const auto dropChain = qScopeGuard([&] { CertFreeCertificateChain(chain); });
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize = sizeof(policy);
    CERT_CHAIN_POLICY_STATUS result{};
    result.cbSize = sizeof(result);
    const auto bits = chain->TrustStatus.dwErrorStatus;
    QStringList messages;
    if (!allowsSigning(cert)) messages << uiTr("证书用途未授权文档签署");
    if (bits & CERT_TRUST_IS_NOT_TIME_VALID) messages << uiTr("证书过期或尚未生效");
    if (bits & CERT_TRUST_IS_REVOKED) messages << uiTr("证书已吊销");
    if (bits & CERT_TRUST_IS_UNTRUSTED_ROOT) messages << uiTr("根证书不受系统信任");
    if (bits & CERT_TRUST_IS_PARTIAL_CHAIN) messages << uiTr("证书链不完整");
    if (bits & CERT_TRUST_IS_NOT_SIGNATURE_VALID) messages << uiTr("证书签名无效");
    if (bits & CERT_TRUST_IS_EXPLICIT_DISTRUST) messages << uiTr("证书已被系统明确拒绝");
    if (bits & (CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION))
        messages << uiTr("本机缓存不足，吊销状态未知");
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, chain, &policy, &result))
        messages << uiTr("无法评估 Windows 信任策略");
    else if (messages.isEmpty() && (result.dwError || bits))
        messages << uiTr("Windows 信任策略未通过 · 0x%1").arg(result.dwError ? result.dwError : bits, 8, 16, QLatin1Char('0'));
    if (messages.isEmpty()) messages << (at ? uiTr("指定时间的证书链检查通过") : uiTr("当前 Windows 信任策略通过（使用本机缓存）"));
    return messages.join(QStringLiteral("，"));
}

QString signatureReport(fz_context *ctx, pdf_document *doc, const QByteArray &cms, QFile &file, const std::array<qint64, 4> &span)
{
    const auto *encoded = reinterpret_cast<const BYTE *>(cms.constData());
    const auto size = DWORD(cms.size());
    if (CryptGetMessageSignerCount(encoding, encoded, size) != 1)
        throw uiTr("仅支持单签署人 CMS 容器，或签名内容已损坏");
    auto *view = file.map(0, span[2] + span[3]);
    if (!view) throw uiTr("无法打开签名覆盖的文件区间");
    const auto unmap = qScopeGuard([&] { file.unmap(view); });
    const BYTE *parts[] = {view, view + span[2]};
    DWORD sizes[] = {DWORD(span[1]), DWORD(span[3])};
    CRYPT_VERIFY_MESSAGE_PARA verify{};
    verify.cbSize = sizeof(verify);
    verify.dwMsgAndCertEncodingType = encoding;
    PCCERT_CONTEXT cert = nullptr;
    if (!CryptVerifyDetachedMessageSignature(&verify, 0, encoded, size, 2, parts, sizes, &cert) || !cert)
        throw uiTr("Windows 未通过分离式签名验证 · 0x%1").arg(GetLastError(), 8, 16, QLatin1Char('0'));
    const auto drop = qScopeGuard([&] { CertFreeCertificateContext(cert); });
    CRYPT_DATA_BLOB bytes{size, const_cast<BYTE *>(encoded)};
    HCERTSTORE embedded = nullptr;
    HCRYPTMSG msg = nullptr;
    CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &bytes, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED, CERT_QUERY_FORMAT_FLAG_BINARY,
                     0, nullptr, nullptr, nullptr, &embedded, &msg, nullptr);
    const auto closeMsg = qScopeGuard([&] { if (msg) CryptMsgClose(msg); });
    const auto close = qScopeGuard([&] { if (embedded) CertCloseStore(embedded, 0); });
    QString report = uiTr("证书主体  %1\n颁发机构  %2\n证书链  %3")
        .arg(label(cert), label(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG),
             certificateStatus(cert, embedded ? embedded : cert->hCertStore));
    if (!msg || !embedded) return report + uiTr("\n无法读取时间戳及验证材料");
    auto memory = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    auto all = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, nullptr);
    PCCERT_CONTEXT local = nullptr;
    const auto release = qScopeGuard([&] {
        if (local) CertFreeCertificateContext(local);
        if (all) CertCloseStore(all, 0);
        if (memory) CertCloseStore(memory, 0);
    });
    if (!memory || !all || !CertAddStoreToCollection(all, embedded, 0, 0) ||
        !CertAddStoreToCollection(all, memory, 0, 0) ||
        !CertAddEncodedCertificateToStore(memory, encoding, cert->pbCertEncoded, cert->cbCertEncoded,
                                          CERT_STORE_ADD_NEW, &local))
        return report + uiTr("\n无法读取时间戳及验证材料");
    try {
        const auto evidence = addDss(ctx, doc, memory, local);
        DWORD crls = 0, bytesRequired = sizeof(crls);
        CryptMsgGetParam(msg, CMSG_CRL_COUNT_PARAM, 0, &crls, &bytesRequired);
        report += uiTr("\nCMS 吊销列表 %1 份，DSS 证书 %2 份、吊销列表 %3 份")
                      .arg(crls).arg(evidence.certs).arg(evidence.lists);
        if (evidence.ocsp) report += uiTr("\n已向 Windows 提供签署人 OCSP 响应，结果以证书链检查为准");
    } catch (const QString &) { report += uiTr("\n无法完整读取 DSS 验证材料"); }
    auto stamp = inspectTimeStamp(msg, all);
    report += u'\n' + stamp.message;
    if (stamp.trusted)
        report += uiTr("\n时间戳时刻的签署人证书链  %1").arg(certificateStatus(local, all, &stamp.time));
    else if (get(ctx, get(ctx, MU(pdf_trailer(ctx, doc)), "Root"), "DSS"))
        report += uiTr("\n加入 DSS 后的当前证书链  %1").arg(certificateStatus(local, all));
    return report;
}
} // namespace

bool PdfSignature::available() { return true; }

QVariantMap PdfSignature::inspect(const QString &path, const QString &password, int page, int number)
{
#ifdef MOREAD_READER_SANDBOX
    using namespace Qt::StringLiterals;
    const auto failed = [](const QString &why) -> QVariantMap {
        return {{u"verified"_s, false}, {u"title"_s, uiTr("未能确认签名")}, {u"detail"_s, why.left(1024)}};
    };
    const QFileInfo source(path);
    const auto length = source.size();
    const auto modified = source.lastModified();
    if (!source.isFile() || source.isSymLink() || length <= 0 || length > (512LL << 20))
        return failed(uiTr("请使用不超过 512 MiB 的本地 PDF 检查签名。"));
    if (page < -1 || number <= 0 || password.size() > 1024)
        return failed(uiTr("无效签名字段编号"));
    ReadChannel channel;
    const auto reply = channel.start(source.absoluteFilePath(), {
        {u"cmd"_s, u"inspectSignature"_s}, {u"password"_s, password}, {u"page"_s, page}, {u"number"_s, number}});
    const QFileInfo current(path);
    if (current.size() != length || current.lastModified() != modified || current.isSymLink())
        return failed(uiTr("原件已更改，请重新打开文档"));
    if (reply.contains(u"error"_s)) return failed(reply.value(u"error"_s).toString());
    const auto title = reply.value(u"title"_s), detail = reply.value(u"detail"_s);
    const auto verified = reply.value(u"verified"_s), later = reply.value(u"later"_s);
    if (title.typeId() != QMetaType::QString || title.toString().isEmpty() || title.toString().size() > 512 ||
        detail.typeId() != QMetaType::QString || detail.toString().size() > 32768 ||
        verified.typeId() != QMetaType::Bool || (verified.toBool() && later.typeId() != QMetaType::Bool))
        return failed(uiTr("隔离进程返回的签名报告无效。"));
    return {{u"verified"_s, verified}, {u"later"_s, verified.toBool() && later.toBool()},
            {u"title"_s, title}, {u"detail"_s, detail}};
#else
    return inspectStaged(path, password, page, number);
#endif
}

QVariantMap PdfSignature::inspectStaged(const QString &path, const QString &password, int page, int number)
{
    try {
        Document input;
        input.open(path, password, qMax(0, page));
        auto *ctx = input.ctx;
        pdf_obj *obj = nullptr;
        if (page < 0) {
            if (number <= 0 || number >= MU(pdf_count_objects(ctx, input.doc))) throw uiTr("无效签名字段编号");
            obj = MU(pdf_load_object(ctx, input.doc, number));
        } else {
            auto *field = input.widget(number);
            obj = MU(pdf_annot_obj(ctx, field));
        }
        const auto dropObj = qScopeGuard([&] { if (page < 0) pdf_drop_obj(ctx, obj); });
        if (page < 0 && name(ctx, obj, "FT") != u"Sig") throw uiTr("对象不是签名字段");
        auto *sig = MU(pdf_dict_gets_inheritable(ctx, obj, "V"));
        if (!sig) throw uiTr("此签名字段尚未签署");
        QFile file(path);
        if (!file.open(QFile::ReadOnly)) throw uiTr("无法读取 PDF 原件");
        std::array<qint64, 4> range{};
        const auto cms = detachedContainer(ctx, sig, file, range);
        const auto cert = signatureReport(ctx, input.doc, cms, file, range);
        const bool later = range[2] + range[3] != file.size();
        return {{QStringLiteral("verified"), true}, {QStringLiteral("later"), later},
                {QStringLiteral("title"), later ? uiTr("较早修订签名匹配，后续内容未被此签名覆盖")
                                                : uiTr("当前修订签名匹配，请查看证书信任状态")},
                {QStringLiteral("detail"), cert + uiTr("\n\n证书链依赖 Windows 信任库和本地吊销数据。未评估归档时间戳续期或后续修改权限。")}};
    } catch (const QString &why) {
        return {{QStringLiteral("verified"), false}, {QStringLiteral("title"), uiTr("未能确认签名")},
                {QStringLiteral("detail"), why}};
    }
}

QString PdfSignature::sign(const QString &path, const QString &password, int pages, const QString &destination,
                           int page, int number, const QString &reason, const QString &location, const QString &position,
                           const QString &tsa, bool fetchRevocation)
{
    try {
        if (!validTsa(tsa)) throw uiTr("请输入不含账号和片段的 HTTPS 时间戳服务地址");
        const auto target = pdfCopyName(path, destination);
        if (target.isEmpty()) throw uiTr("签署副本不能覆盖当前原件");
        const QFileInfo file(path);
        const auto time = file.lastModified();
        if (file.size() > (512LL << 20)) throw uiTr("目前只能签署不超过 512 MB 的 PDF");
        QTemporaryDir dir(QFileInfo(target).dir().filePath(QStringLiteral(".moread-XXXXXX")));
        if (!dir.isValid()) throw uiTr("无法创建签署暂存目录");
        const auto output = dir.filePath(QStringLiteral("signed.pdf"));
        Document input;
        input.open(path, password, page);
        auto *ctx = input.ctx;
        auto *catalog = get(ctx, MU(pdf_trailer(ctx, input.doc)), "Root");
        if (!MU(pdf_has_permission(ctx, input.doc, FZ_PERMISSION_FORM)) || !MU(pdf_can_be_saved_incrementally(ctx, input.doc))
            || get(ctx, get(ctx, catalog, "AcroForm"), "XFA") || get(ctx, get(ctx, catalog, "Perms"), "DocMDP"))
            throw uiTr("此 PDF 包含认证限制、XFA 或无法增量签署");
        const auto prior = approvals(ctx,catalog,file.size());
        if (!prior.isEmpty() && (get(ctx,MU(pdf_trailer(ctx,input.doc)),"Encrypt") || prior.size() >= 64))
            throw uiTr("此文档无法追加签署");
        if (!prior.isEmpty()) {
            QFile source(path);
            if (!source.open(QIODevice::ReadOnly)) throw uiTr("无法读取 PDF 原件");
            for (const auto number : prior.keys()) {
                auto *item = MU(pdf_load_object(ctx,input.doc,number));
                const auto drop = qScopeGuard([&] { pdf_drop_obj(ctx,item); });
                std::array<qint64,4> range{};
                // Inspect only layout, boundaries and the detached container.
                // Certificate verification remains a separate user action.
                detachedContainer(ctx,get(ctx,item,"V"),source,range);
            }
        }
        pdf_annot *widget = nullptr;
        const auto dropWidget = qScopeGuard([&] { if (widget) pdf_drop_widget(ctx, widget); });
        if (number > 0) {
            auto *existing = input.widget(number);
            auto *obj = MU(pdf_annot_obj(ctx, existing));
            if (MU(pdf_widget_is_readonly(ctx, existing)) || MU(pdf_widget_is_signed(ctx, existing))
                || MU(pdf_dict_gets_inheritable(ctx, obj, "SV")) || get(ctx, obj, "Lock")
                || get(ctx, get(ctx, obj, "Parent"), "Lock"))
                throw uiTr("签名字段已签署、被锁定或有专用签署限制");
            widget = MU(pdf_keep_widget(ctx, existing));
        } else {
            if (!MU(pdf_has_permission(ctx, input.doc, FZ_PERMISSION_EDIT)))
                throw uiTr("该 PDF 不允许新建签名字段");
            auto tag = QByteArray("MoRead_") + QUuid::createUuid().toString(QUuid::Id128).toLatin1();
            widget = MU(pdf_create_signature_widget(ctx, input.page, tag.data()));
            if (!widget) throw uiTr("无法创建签名字段");
            // MuPDF defaults new widgets to locking all unrelated fields.
            // Do not impose that restriction on the rest of the form.
            auto *created = MU(pdf_annot_obj(ctx, widget));
            MU(pdf_dict_dels(ctx, created, "Lock"));
            const auto bounds = MU(fz_bound_page(ctx, reinterpret_cast<fz_page *>(input.page)));
            const float w = bounds.x1 - bounds.x0, h = bounds.y1 - bounds.y0;
            const auto width = qMin(224.f, w * .41f), height = qMin(65.f, h * .16f);
            const auto x = position.endsWith(QStringLiteral("Left")) ? bounds.x0 + w * .045f : bounds.x1 - w * .045f - width;
            const auto y = position.startsWith(QStringLiteral("top")) ? bounds.y0 + h * .045f : bounds.y1 - h * .045f - height;
            const fz_rect box{x, y, x + width, y + height};
            for (auto *other = MU(pdf_first_widget(ctx,input.page)); other; other = MU(pdf_next_widget(ctx,other))) {
                if (other == widget || ref(ctx,MU(pdf_annot_obj(ctx,other))) == ref(ctx,created)) continue;
                const auto rect = MU(pdf_bound_widget(ctx,other));
                if (rect.x0 < box.x1 && rect.x1 > box.x0 && rect.y0 < box.y1 && rect.y1 > box.y0)
                    throw uiTr("签名将覆盖已有字段，请选择其他位置或使用空白签名栏");
            }
            MU(pdf_set_annot_rect(ctx, widget, box));
        }
        auto *signer = new SystemSigner(chooseCertificate());
        const auto dropSigner = qScopeGuard([&] { pdf_drop_signer(ctx, signer); });
        signer->endpoint = QUrl(tsa).toString(QUrl::FullyEncoded).toStdWString();
        signer->fetchRevocation = !tsa.isEmpty() && fetchRevocation;
        signer->signingCertificate = signingCertificateV2(signer->cert);
        if (signer->signingCertificate.isEmpty()) throw uiTr("无法生成 CAdES 签署证书引用，未保存副本");
        const auto why = reason.trimmed().left(512).toUtf8(), where = location.trimmed().left(256).toUtf8();
        const auto flags = PDF_SIGNATURE_SHOW_LABELS | PDF_SIGNATURE_SHOW_TEXT_NAME | PDF_SIGNATURE_SHOW_DATE;
        MU(pdf_sign_signature(ctx, widget, signer, flags, nullptr, why.constData(), where.constData()));
        auto *field = MU(pdf_annot_obj(ctx, widget));
        auto *signature = MU(pdf_dict_gets_inheritable(ctx, field, "V"));
        if (!signature) throw uiTr("未能创建签名字典");
        MU(pdf_dict_put_name(ctx, signature, PDF_NAME(SubFilter), "ETSI.CAdES.detached"));
        MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Name), signer->commonName.constData()));
        if (!why.isEmpty()) MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Reason), why.constData()));
        if (!where.isEmpty()) MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Location), where.constData()));
        pdf_write_options options = pdf_default_write_options;
        options.do_incremental = 1;
        options.do_encrypt = PDF_ENCRYPT_KEEP;
        const auto out = output.toUtf8();
        try { MU(pdf_save_document(ctx, input.doc, out.constData(), &options)); }
        catch (const QString &) {
            if (signer->stampFailed) throw uiTr("无法取得可信时间戳，未保存副本。请检查服务地址和本机证书吊销缓存。");
            if (signer->lastError) throw uiTr("签署已取消，或证书提供程序不支持此操作 · 0x%1")
                                         .arg(signer->lastError, 8, 16, QLatin1Char('0'));
            throw;
        }
        if (!prior.isEmpty()) preserveApprovals(path,output,prior);
        if (time != QFileInfo(path).lastModified() || file.size() != QFileInfo(path).size())
            throw uiTr("原件已变更，未保存签名副本");
        return publishPdfCopy(path, password, pages, output, target);
    } catch (const QString &error) { return error; }
}
} // namespace mread
#else
namespace mread {
bool PdfSignature::available() { return false; }
QVariantMap PdfSignature::inspectStaged(const QString &path, const QString &password, int page, int number)
{ return inspect(path, password, page, number); }
QVariantMap PdfSignature::inspect(const QString &, const QString &, int, int)
{ return {{QStringLiteral("detail"), uiTr("当前平台未提供证书服务")}}; }
QString PdfSignature::sign(const QString &, const QString &, int, const QString &, int, int, const QString &, const QString &, const QString &, const QString &, bool)
{ return uiTr("当前平台未提供数字签署"); }
} // namespace mread
#endif
