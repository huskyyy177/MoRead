#include "PdfSignature.h"
#include "PdfStudio.h"

#if defined(Q_OS_WIN) && defined(MOREAD_HAS_MUPDF)
#include "MuHelpers.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>
#include <QWindow>
#include <qt_windows.h>
#include <wincrypt.h>
#include <cryptuiapi.h>
#include <array>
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
        if (!ctx) throw QStringLiteral("无法初始化 PDF");
        const auto bytes = path.toUtf8(), key = password.toUtf8();
        doc = MU(pdf_open_document(ctx, bytes.constData()));
        if (MU(pdf_needs_password(ctx, doc)) && !MU(pdf_authenticate_password(ctx, doc, key.constData())))
            throw QStringLiteral("PDF 需要重新解锁");
        if (index < 0 || index >= MU(pdf_count_pages(ctx, doc))) throw QStringLiteral("签名页不存在");
        page = MU(pdf_load_page(ctx, doc, index));
    }
    pdf_annot *widget(int number) const {
        for (auto *w = MU(pdf_first_widget(ctx, page)); w; w = MU(pdf_next_widget(ctx, w))) {
            if (MU(pdf_widget_type(ctx, w)) == PDF_WIDGET_TYPE_SIGNATURE
                && ref(ctx, MU(pdf_annot_obj(ctx, w))) == number) return w;
        }
        throw QStringLiteral("未找到有效的签名字段");
    }
    ~Document() {
        if (page) fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
        if (doc) pdf_drop_document(ctx, doc);
        if (ctx) fz_drop_context(ctx);
    }
};

bool hasSignature(fz_context *ctx, pdf_obj *fields, QSet<int> &visited, int depth = 0)
{
    if (!fields) return false;
    if (depth > 48) throw QStringLiteral("签名字段嵌套过深");
    const int n = MU(pdf_array_len(ctx, fields));
    for (int i = 0; i < n; ++i) {
        auto *field = MU(pdf_array_get(ctx, fields, i));
        const int id = ref(ctx, field);
        if (id && visited.contains(id)) continue;
        if (id) visited.insert(id);
        auto *type = MU(pdf_dict_gets_inheritable(ctx, field, "FT"));
        if (type && stringOf(MU(pdf_to_name(ctx, type))) == u"Sig" && get(ctx, field, "V")) return true;
        if (hasSignature(ctx, get(ctx, field, "Kids"), visited, depth + 1)) return true;
    }
    return false;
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
    if (!store) throw QStringLiteral("无法打开 Windows 当前用户的个人证书库");
    const auto close = qScopeGuard([&] { CertCloseStore(store, 0); });
    auto choices = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    if (!choices) throw QStringLiteral("无法打开证书选择器");
    const auto clear = qScopeGuard([&] { CertCloseStore(choices, 0); });
    PCCERT_CONTEXT current = nullptr;
    int count = 0;
    while ((current = CertEnumCertificatesInStore(store, current))) {
        DWORD bytes = 0;
        if (!CertGetCertificateContextProperty(current, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &bytes)
            || CertVerifyTimeValidity(nullptr, current->pCertInfo) != 0 || !allowsSigning(current)) continue;
        if (CertAddCertificateLinkToStore(choices, current, CERT_STORE_ADD_ALWAYS, nullptr)) ++count;
    }
    if (!count) throw QStringLiteral("Windows 个人证书库中没有可用的文档签名证书。请先安装含私钥且在有效期内的证书。");
    auto *window = QGuiApplication::focusWindow();
    const auto owner = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    const auto cert = CryptUIDlgSelectCertificateFromStore(choices, owner, L"墨阅 · 选择数字证书",
                L"请选择用于本次 PDF 签署的证书。私钥由 Windows 证书提供程序管理。", 0, 0, nullptr);
    if (!cert) throw QStringLiteral("已取消签署");
    return cert;
}

// MuPDF supplies the exact PDF byte ranges. The Windows provider performs
// the detached CMS operation with the user-selected certificate and key.
struct SystemSigner : pdf_pkcs7_signer {
    int refs = 1;
    PCCERT_CONTEXT cert = nullptr;
    QByteArray commonName;
    DWORD lastError = 0;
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
        max_digest_size = [](fz_context *, pdf_pkcs7_signer *) -> size_t { return 65536; };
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
            const bool ok = len <= MAXDWORD && CryptSignMessage(&params, TRUE, 1, &content, &n, data, &out);
            if (!ok) self->lastError = GetLastError();
            fz_drop_buffer(ctx, buffer);
            if (!ok || !out || out > max) fz_throw(ctx, FZ_ERROR_GENERIC, "Windows CMS signing failed");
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
        throw QStringLiteral("不支持此签名类型，仅支持分离式 CMS 或 CAdES");
    auto *range = get(ctx, signature, "ByteRange");
    if (MU(pdf_array_len(ctx, range)) != 4) throw QStringLiteral("签名覆盖区间不完整");
    for (int i = 0; i < 4; ++i) {
        auto *v = MU(pdf_array_get(ctx, range, i));
        if (!MU(pdf_is_int(ctx, v))) throw QStringLiteral("签名区间不是整数");
        span[i] = MU(pdf_to_int64(ctx, v));
    }
    const auto [first, n, second, m] = span;
    if (first || n < 8 || second <= n || second > file.size() || m <= 0 || m > file.size() - second
        || n > MAXDWORD || m > MAXDWORD || second - n > (16 << 20))
        throw QStringLiteral("签名覆盖区间存在空缺、重叠或越界");
    if (!file.seek(n)) throw QStringLiteral("无法读取签名位置");
    const auto hex = file.read(second - n).trimmed();
    if (!hex.startsWith('<') || !hex.endsWith('>')) throw QStringLiteral("无法识别签名预留区");
    auto *contents = get(ctx, signature, "Contents");
    size_t size = 0;
    const auto *data = MU(pdf_to_string(ctx, contents, &size));
    if (!data || size < 8 || size > (8u << 20)) throw QStringLiteral("签名数据为空或过大");
    QByteArray cms(data, qsizetype(size));
    const auto inner = hex.sliced(1, hex.size() - 2);
    for (const char c : inner) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
            || c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '\f') continue;
        throw QStringLiteral("签名预留区含非签名数据");
    }
    if (QByteArray::fromHex(inner) != cms || uchar(cms[0]) != 0x30)
        throw QStringLiteral("签名对象与被排除的文件区域不一致");
    size_t body = uchar(cms[1]), offset = 2;
    if (body >= 128) {
        const size_t octets = body & 127;
        if (octets < 1 || octets > 4) throw QStringLiteral("不支持此 CMS 长度编码");
        body = 0;
        for (size_t i = 0; i < octets; ++i) body = (body << 8) + uchar(cms[offset++]);
    }
    if (!body || offset + body > size) throw QStringLiteral("签名数据被截断");
    for (size_t i = offset + body; i < size; ++i)
        if (cms[i] != 0) throw QStringLiteral("签名预留区存在额外数据");
    cms.truncate(qsizetype(offset + body));
    const qint64 end = second + m;
    if (!file.seek(qMax<qint64>(0, end - 1024)) || !file.read(qMin<qint64>(1024, end)).trimmed().endsWith("%%EOF"))
        throw QStringLiteral("签名未覆盖一个完整的 PDF 修订版本");
    return cms;
}

QString certificateStatus(PCCERT_CONTEXT cert, HCERTSTORE others)
{
    CERT_CHAIN_PARA config{};
    config.cbSize = sizeof(config);
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    const DWORD flags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE
        | CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;
    if (!CertGetCertificateChain(nullptr, cert, nullptr, others, &config, flags, nullptr, &chain))
        return QStringLiteral("Windows 无法构建证书链");
    const auto dropChain = qScopeGuard([&] { CertFreeCertificateChain(chain); });
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize = sizeof(policy);
    CERT_CHAIN_POLICY_STATUS result{};
    result.cbSize = sizeof(result);
    const auto bits = chain->TrustStatus.dwErrorStatus;
    QStringList messages;
    if (!allowsSigning(cert)) messages << QStringLiteral("证书用途未授权文档签署");
    if (bits & CERT_TRUST_IS_NOT_TIME_VALID) messages << QStringLiteral("证书过期或尚未生效");
    if (bits & CERT_TRUST_IS_REVOKED) messages << QStringLiteral("证书已吊销");
    if (bits & CERT_TRUST_IS_UNTRUSTED_ROOT) messages << QStringLiteral("根证书不受系统信任");
    if (bits & CERT_TRUST_IS_PARTIAL_CHAIN) messages << QStringLiteral("证书链不完整");
    if (bits & CERT_TRUST_IS_NOT_SIGNATURE_VALID) messages << QStringLiteral("证书签名无效");
    if (bits & CERT_TRUST_IS_EXPLICIT_DISTRUST) messages << QStringLiteral("证书已被系统明确拒绝");
    if (bits & (CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION))
        messages << QStringLiteral("本机缓存不足，吊销状态未知");
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_BASE, chain, &policy, &result))
        messages << QStringLiteral("无法评估 Windows 信任策略");
    else if (messages.isEmpty() && (result.dwError || bits))
        messages << QStringLiteral("Windows 信任策略未通过 · 0x%1").arg(result.dwError ? result.dwError : bits, 8, 16, QLatin1Char('0'));
    if (messages.isEmpty()) messages << QStringLiteral("当前 Windows 信任策略通过（使用本机缓存）");
    return messages.join(QStringLiteral("，"));
}

QString signatureReport(const QByteArray &cms, QFile &file, const std::array<qint64, 4> &span)
{
    const auto *encoded = reinterpret_cast<const BYTE *>(cms.constData());
    const auto size = DWORD(cms.size());
    if (CryptGetMessageSignerCount(encoding, encoded, size) != 1)
        throw QStringLiteral("仅支持单签署人 CMS 容器，或签名内容已损坏");
    auto *view = file.map(0, span[2] + span[3]);
    if (!view) throw QStringLiteral("无法打开签名覆盖的文件区间");
    const auto unmap = qScopeGuard([&] { file.unmap(view); });
    const BYTE *parts[] = {view, view + span[2]};
    DWORD sizes[] = {DWORD(span[1]), DWORD(span[3])};
    CRYPT_VERIFY_MESSAGE_PARA verify{};
    verify.cbSize = sizeof(verify);
    verify.dwMsgAndCertEncodingType = encoding;
    PCCERT_CONTEXT cert = nullptr;
    if (!CryptVerifyDetachedMessageSignature(&verify, 0, encoded, size, 2, parts, sizes, &cert) || !cert)
        throw QStringLiteral("Windows 未通过分离式签名验证 · 0x%1").arg(GetLastError(), 8, 16, QLatin1Char('0'));
    const auto drop = qScopeGuard([&] { CertFreeCertificateContext(cert); });
    CRYPT_DATA_BLOB bytes{size, const_cast<BYTE *>(encoded)};
    HCERTSTORE embedded = nullptr;
    CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &bytes, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED, CERT_QUERY_FORMAT_FLAG_BINARY,
                     0, nullptr, nullptr, nullptr, &embedded, nullptr, nullptr);
    const auto close = qScopeGuard([&] { if (embedded) CertCloseStore(embedded, 0); });
    return QStringLiteral("证书主体  %1\n颁发机构  %2\n证书链  %3")
        .arg(label(cert), label(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG),
             certificateStatus(cert, embedded ? embedded : cert->hCertStore));
}
} // namespace

bool PdfSignature::available() { return true; }

QVariantMap PdfSignature::inspect(const QString &path, const QString &password, int page, int number)
{
    try {
        Document input;
        input.open(path, password, qMax(0, page));
        auto *ctx = input.ctx;
        pdf_obj *obj = nullptr;
        if (page < 0) {
            if (number <= 0 || number >= MU(pdf_count_objects(ctx, input.doc))) throw QStringLiteral("无效签名字段编号");
            obj = MU(pdf_load_object(ctx, input.doc, number));
        } else {
            auto *field = input.widget(number);
            obj = MU(pdf_annot_obj(ctx, field));
        }
        const auto dropObj = qScopeGuard([&] { if (page < 0) pdf_drop_obj(ctx, obj); });
        if (page < 0 && name(ctx, obj, "FT") != u"Sig") throw QStringLiteral("对象不是签名字段");
        auto *sig = MU(pdf_dict_gets_inheritable(ctx, obj, "V"));
        if (!sig) throw QStringLiteral("此签名字段尚未签署");
        QFile file(path);
        if (!file.open(QFile::ReadOnly)) throw QStringLiteral("无法读取 PDF 原件");
        std::array<qint64, 4> range{};
        const auto cms = detachedContainer(ctx, sig, file, range);
        const auto cert = signatureReport(cms, file, range);
        const bool later = range[2] + range[3] != file.size();
        return {{QStringLiteral("verified"), true}, {QStringLiteral("later"), later},
                {QStringLiteral("title"), later ? QStringLiteral("已签修订的签名通过，之后有追加内容")
                                                : QStringLiteral("当前修订的签名通过")},
                {QStringLiteral("detail"), cert + QStringLiteral("\n\n仅评估文档签名与当前系统证书链。未评估可信时间戳、长期验证数据或后续修改是否符合签名限制。")}};
    } catch (const QString &why) {
        return {{QStringLiteral("verified"), false}, {QStringLiteral("title"), QStringLiteral("未能确认签名")},
                {QStringLiteral("detail"), why}};
    }
}

QString PdfSignature::sign(const QString &path, const QString &password, int pages, const QString &destination,
                           int page, int number, const QString &reason, const QString &location, const QString &position)
{
    try {
        const auto target = pdfCopyName(path, destination);
        if (target.isEmpty()) throw QStringLiteral("签署副本不能覆盖当前原件");
        const QFileInfo file(path);
        const auto time = file.lastModified();
        if (file.size() > (512LL << 20)) throw QStringLiteral("目前只能签署不超过 512 MB 的 PDF");
        QTemporaryDir dir(QFileInfo(target).dir().filePath(QStringLiteral(".moread-XXXXXX")));
        if (!dir.isValid()) throw QStringLiteral("无法创建签署暂存目录");
        const auto output = dir.filePath(QStringLiteral("signed.pdf"));
        Document input;
        input.open(path, password, page);
        auto *ctx = input.ctx;
        auto *catalog = get(ctx, MU(pdf_trailer(ctx, input.doc)), "Root");
        if (!MU(pdf_has_permission(ctx, input.doc, FZ_PERMISSION_FORM)) || !MU(pdf_can_be_saved_incrementally(ctx, input.doc))
            || get(ctx, get(ctx, catalog, "AcroForm"), "XFA") || get(ctx, get(ctx, catalog, "Perms"), "DocMDP"))
            throw QStringLiteral("此 PDF 包含认证限制、XFA 或无法增量签署");
        QSet<int> visited;
        if (hasSignature(ctx, get(ctx, get(ctx, catalog, "AcroForm"), "Fields"), visited))
            throw QStringLiteral("未支持会签或重复签署，请保留已有签名");
        pdf_annot *widget = nullptr;
        const auto dropWidget = qScopeGuard([&] { if (widget) pdf_drop_widget(ctx, widget); });
        if (number > 0) {
            auto *existing = input.widget(number);
            auto *obj = MU(pdf_annot_obj(ctx, existing));
            if (MU(pdf_widget_is_readonly(ctx, existing)) || MU(pdf_widget_is_signed(ctx, existing))
                || MU(pdf_dict_gets_inheritable(ctx, obj, "SV")) || get(ctx, obj, "Lock")
                || get(ctx, get(ctx, obj, "Parent"), "Lock"))
                throw QStringLiteral("签名字段已签署、被锁定或有专用签署限制");
            widget = MU(pdf_keep_widget(ctx, existing));
        } else {
            if (!MU(pdf_has_permission(ctx, input.doc, FZ_PERMISSION_EDIT)))
                throw QStringLiteral("该 PDF 不允许新建签名字段");
            auto tag = QByteArray("MoRead_") + QUuid::createUuid().toString(QUuid::Id128).toLatin1();
            widget = MU(pdf_create_signature_widget(ctx, input.page, tag.data()));
            if (!widget) throw QStringLiteral("无法创建签名字段");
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
            MU(pdf_set_annot_rect(ctx, widget, box));
        }
        auto *signer = new SystemSigner(chooseCertificate());
        const auto dropSigner = qScopeGuard([&] { pdf_drop_signer(ctx, signer); });
        const auto why = reason.trimmed().left(512).toUtf8(), where = location.trimmed().left(256).toUtf8();
        const auto flags = PDF_SIGNATURE_SHOW_LABELS | PDF_SIGNATURE_SHOW_TEXT_NAME | PDF_SIGNATURE_SHOW_DATE;
        MU(pdf_sign_signature(ctx, widget, signer, flags, nullptr, why.constData(), where.constData()));
        auto *field = MU(pdf_annot_obj(ctx, widget));
        auto *signature = MU(pdf_dict_gets_inheritable(ctx, field, "V"));
        if (!signature) throw QStringLiteral("未能创建签名字典");
        MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Name), signer->commonName.constData()));
        if (!why.isEmpty()) MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Reason), why.constData()));
        if (!where.isEmpty()) MU(pdf_dict_put_text_string(ctx, signature, PDF_NAME(Location), where.constData()));
        pdf_write_options options = pdf_default_write_options;
        options.do_incremental = 1;
        options.do_encrypt = PDF_ENCRYPT_KEEP;
        const auto out = output.toUtf8();
        try { MU(pdf_save_document(ctx, input.doc, out.constData(), &options)); }
        catch (const QString &) {
            if (signer->lastError) throw QStringLiteral("签署已取消，或证书提供程序不支持此操作 · 0x%1")
                                         .arg(signer->lastError, 8, 16, QLatin1Char('0'));
            throw;
        }
        if (time != QFileInfo(path).lastModified() || file.size() != QFileInfo(path).size())
            throw QStringLiteral("原件已变更，未保存签名副本");
        return publishPdfCopy(path, password, pages, output, target);
    } catch (const QString &error) { return error; }
}
} // namespace mread
#else
namespace mread {
bool PdfSignature::available() { return false; }
QVariantMap PdfSignature::inspect(const QString &, const QString &, int, int)
{ return {{QStringLiteral("detail"), QStringLiteral("当前平台未提供证书服务")}}; }
QString PdfSignature::sign(const QString &, const QString &, int, const QString &, int, int, const QString &, const QString &, const QString &)
{ return QStringLiteral("当前平台未提供数字签署"); }
} // namespace mread
#endif
