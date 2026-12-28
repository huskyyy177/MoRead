#include "DocumentBroker.h"
#include "PdfSandbox.h"
#include "PdfOrganizer.h"
#include "PdfSignature.h"
#include "PdfTimestampProtocol.h"
#include "UiText.h"

#include <QCoreApplication>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QTimer>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <wincrypt.h>
#endif

namespace mread {
namespace {
void check(bool ok, const QString &reason)
{
    if (!ok) throw reason;
}
void checkCancel(std::stop_token stop)
{
    if (stop.stop_requested()) throw uiTr("已取消，未保存副本");
}

void includeRoots(QJsonObject &job)
{
    QJsonArray sign, time, denied;
#ifdef Q_OS_WIN
    // Pass public trust anchors only. No private keys or personal store.
    const auto flags = CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_OPEN_EXISTING_FLAG | CERT_STORE_READONLY_FLAG;
    auto store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,flags,L"ROOT");
    check(store!=nullptr,uiTr("无法打开 Windows 信任根证书库"));
    auto deny = CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,flags,L"Disallowed");
    const auto close = qScopeGuard([&] { CertCloseStore(store,0); if (deny) CertCloseStore(deny,0); });
    QList<QByteArray> blocked;
    PCCERT_CONTEXT item = nullptr;
    if (deny) while ((item=CertEnumCertificatesInStore(deny,item))) {
        QByteArray encoded(reinterpret_cast<const char*>(item->pbCertEncoded),item->cbCertEncoded);
        blocked.append(encoded);
        denied.append(QString::fromLatin1(encoded.toBase64()));
    }
    while ((item=CertEnumCertificatesInStore(store,item))) {
        if (item->cbCertEncoded > (128<<10)) continue;
        const QByteArray encoded(reinterpret_cast<const char*>(item->pbCertEncoded),item->cbCertEncoded);
        if (blocked.contains(encoded)) continue;
        DWORD len = 0;
        if (!CertGetEnhancedKeyUsage(item,0,nullptr,&len) || len < sizeof(CERT_ENHKEY_USAGE) || len>65536) continue;
        QByteArray data(len,Qt::Uninitialized);
        auto *usages = reinterpret_cast<PCERT_ENHKEY_USAGE>(data.data());
        SetLastError(ERROR_SUCCESS);
        if (!CertGetEnhancedKeyUsage(item,0,usages,&len)) continue;
        bool signing = !usages->cUsageIdentifier && GetLastError()==CRYPT_E_NOT_FOUND;
        bool timestamp = signing;
        for (DWORD i=0;i<usages->cUsageIdentifier;++i) {
            const QByteArray usage(usages->rgpszUsageIdentifier[i]);
            if (usage=="2.5.29.37.0") signing=timestamp=true;
            if (usage=="1.3.6.1.5.5.7.3.36" || usage=="1.3.6.1.4.1.311.10.3.12" ||
                usage=="1.2.840.113583.1.1.5") signing=true;
            if (usage==szOID_PKIX_KP_TIMESTAMP_SIGNING) timestamp=true;
        }
        const QString payload = QString::fromLatin1(encoded.toBase64());
        if (signing) sign.append(payload);
        if (timestamp) time.append(payload);
    }
#endif
    job.insert(QStringLiteral("signRoots"),sign);
    job.insert(QStringLiteral("timeRoots"),time);
    job.insert(QStringLiteral("denied"),denied);
}

QByteArray sendQuery(const QUrl &url, const QByteArray &fields, std::stop_token stop)
{
    const auto request = pades::request(fields);
    check(DocumentBroker::acceptsAuthority(url) && !request.isEmpty(),uiTr("时间戳请求无效"));
    QNetworkAccessManager manager;
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/timestamp-query"));
    req.setRawHeader("Accept","application/timestamp-reply");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
    req.setTransferTimeout(15000);
    auto *reply = manager.post(req,request);
    QEventLoop loop;
    QTimer poll;
    QElapsedTimer clock;
    clock.start();
    reply->setReadBufferSize((128<<10)+1);
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    QObject::connect(&poll,&QTimer::timeout,&loop,[&] {
        if (stop.stop_requested() || clock.elapsed()>20000 || reply->bytesAvailable()>(128<<10)) reply->abort();
    });
    poll.start(80);
    if (!reply->isFinished()) loop.exec(QEventLoop::ExcludeUserInputEvents);
    checkCancel(stop);
    check(reply->error()==QNetworkReply::NoError &&
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200 &&
          reply->header(QNetworkRequest::ContentTypeHeader).toString().section(QLatin1Char(';'),0,0)
              .trimmed().compare(QStringLiteral("application/timestamp-reply"),Qt::CaseInsensitive)==0 &&
          reply->bytesAvailable()>0 && reply->bytesAvailable()<=(128<<10),
          uiTr("时间戳服务未返回有效的 RFC 3161 响应 · %1").arg(reply->errorString()));
    return reply->readAll();
}
}

DocumentBroker::DocumentBroker() = default;
DocumentBroker::~DocumentBroker() { close(); }

bool DocumentBroker::available()
{
#ifdef MOREAD_DOCUMENT_RUNTIME
    const auto path = QCoreApplication::applicationDirPath()+QStringLiteral("/document/runtime/");
    for (const auto *part : {"python.exe","python314.dll","python314.zip","python314._pth",
                             "modules.zip","trust.py","archive_policy.py","worker.py","lib/cryptography/__init__.py"})
        if (!QFileInfo(path+QString::fromLatin1(part)).isFile()) return false;
    return true;
#else
    return false;
#endif
}

bool DocumentBroker::acceptsAuthority(const QUrl &url)
{
    return url.isValid() && !url.isEmpty() && PdfSignature::validTsa(url.toString(QUrl::FullyEncoded));
}

void DocumentBroker::close()
{
    if (m_box) m_box->terminate();
    if (m_child && m_child->state()!=QProcess::NotRunning) m_child->waitForFinished(1500);
    m_child.reset();
    m_box.reset();
    m_source.clear();
}

QVariantMap DocumentBroker::run(const Request &job, std::stop_token stop, Progress notify)
{
    const auto op=job.operation;
    const bool verifier=op==u"lta" || op==u"stamp";
    const bool nativePdf=op==u"nativeRedact" || op==u"nativeArchive";
    const bool formatted=op==u"inspectFormat";
    const bool evidence=op==u"inspectEvidence";
    const bool continuing=op==u"inspectPage" || op==u"inspectText" || op==u"inspectUnits" ||
                          op==u"inspectVision" || op==u"inspectInks" || op==u"inspectDetail" || formatted;
    const bool inspecting=op==u"inspect" || continuing || evidence;
    const bool proof=op==u"inspectPage" && job.files.size()==1 && job.files.contains(QStringLiteral("proof"));
    const auto source=continuing ? m_source : job.files.value(QStringLiteral("source"));
    const bool hasOutput=!job.target.isEmpty();
    check(available(),uiTr("缺少文档处理组件"));
    checkCancel(stop);
    check(inspecting || verifier || nativePdf,uiTr("文档组件协议错误"));
    if (nativePdf) {
        close();
        check(hasOutput && job.timestampAuthority.isEmpty() && job.files.contains(QStringLiteral("source")) &&
              (job.files.size()==1 || (op==u"nativeArchive" && job.files.size()==2 && job.files.contains(QStringLiteral("icc"))))
              && job.target.endsWith(QStringLiteral(".pdf"),Qt::CaseInsensitive),
              uiTr("文档组件协议错误"));
    }
    if (evidence) {
        // This short session is allowed to see only the selected passages.
        // Do not grant source handles, output paths or a timestamp endpoint.
        const auto lines=job.options.value(QStringLiteral("lines")).toStringList();
        check(job.timestampAuthority.isEmpty() && !hasOutput && job.files.isEmpty() &&
              job.options.size()==1 && !lines.isEmpty() && lines.size()<=4,uiTr("文档组件协议错误"));
        for (const auto &line:lines)
            check(!line.isEmpty() && line.size()<=512 && !line.contains(QChar::Null),uiTr("文档组件协议错误"));
        close();
    } else if (inspecting) {
        check(job.timestampAuthority.isEmpty() && (hasOutput == (op==u"inspectText" || formatted)) &&
              (continuing ? ((job.files.isEmpty() || proof) && m_child && !m_verifier &&
                             m_child->state()==QProcess::Running && !source.isEmpty()) :
               (job.files.size()==1 || (job.files.size()==2 && job.files.contains(QStringLiteral("certificate"))))),
              uiTr("检查会话已结束，请重新打开文档"));
        if (!continuing) close();
    }
    const auto unchanged = [&] {
        if (evidence || (!verifier && !inspecting && !nativePdf)) return;
        const QFileInfo original(source);
        check(original.isFile() && original.size()>0 && original.size()<=(512LL<<20) &&
              (job.expectedSize<0 || original.size()==job.expectedSize) &&
              (job.expectedModified<0 || original.lastModified().toMSecsSinceEpoch()==job.expectedModified),
              nativePdf ? uiTr("源文件发生变化，未保存") :
              inspecting ? uiTr("原件发生变化，请重新打开后再检查") : uiTr("原件发生变化，请重新打开后再验证"));
    };
    if (verifier) {
        check(op==u"stamp" ? hasOutput && acceptsAuthority(job.timestampAuthority)
                           : !hasOutput && job.timestampAuthority.isEmpty(),uiTr("时间戳请求无效"));
        unchanged();
    }
    if (m_child && (m_source!=source || m_child->state()!=QProcess::Running || verifier || m_verifier)) close();
    bool ok=false;
    const auto onError=qScopeGuard([&] { if (!ok || verifier || nativePdf || evidence) close(); });
    if (!m_child) {
        QString reason;
        m_box = std::make_unique<PdfSandbox>();
        m_child = std::make_unique<QProcess>();
        if (!m_box->start(*m_child,&reason,PdfSandbox::Document,evidence ? 25 : verifier ? 185 : inspecting ? 1800 : 610)) throw reason;
        m_source=source;
        m_verifier=verifier;
    }
    QJsonObject message=verifier ? QJsonObject{} : QJsonObject::fromVariantMap(job.options);
    QJsonObject files;
    for (auto it=job.files.cbegin();it!=job.files.cend();++it) {
        const QFileInfo file(it.value());
        check(file.isFile() && file.isAbsolute() && (!hasOutput || file!=QFileInfo(job.target)) &&
              (!inspecting || it.key()==u"source" || ((it.key()==u"certificate" || proof) && file.size()<=(16<<20))) &&
              (!verifier || it.key()==u"source" || file.size()<=(32<<20)),uiTr("输入文件无效、过大或与输出相同"));
        const auto handle=m_box->grantRead(file.absoluteFilePath(),file.size());
        check(handle>0,uiTr("无法向沙箱提供只读文档"));
        files.insert(it.key(),handle);
    }
    message.insert(QStringLiteral("op"),op);
    message.insert(QStringLiteral("files"),files);
    if (verifier && !files.contains(QStringLiteral("ca"))) includeRoots(message);
    if (verifier && files.contains(QStringLiteral("ca"))) {
        message.insert(QStringLiteral("signRoots"),QJsonArray{});
        message.insert(QStringLiteral("timeRoots"),QJsonArray{});
    }
    QTemporaryFile staged;
    if (hasOutput) {
        const QFileInfo target(job.target);
        check(target.isAbsolute() && !target.isSymLink() && staged.open(),uiTr("无法创建临时输出文件"));
    }
    auto &child=*m_child;
    const auto write=[&](const QJsonObject &value) {
        const auto line=QJsonDocument(value).toJson(QJsonDocument::Compact)+'\n';
        check(line.size()<=(16<<20) && child.write(line)==line.size(),uiTr("文档处理请求过大或连接已中断"));
        while (child.bytesToWrite()>0) {
            checkCancel(stop);
            if (!child.waitForBytesWritten(3000)) throw uiTr("文档处理请求超时");
        }
    };
    checkCancel(stop);
    unchanged();
    write(message);
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray data, log;
    bool sent=false;
    QVariantMap result;
    bool done=false;
    while (!done) {
        checkCancel(stop);
        check(elapsed.elapsed() < (evidence ? 20000 : verifier ? 180000 : continuing ? 30000 : 600000),uiTr("文档处理超时"));
        if (!child.bytesAvailable()) child.waitForReadyRead(80);
        data+=child.readAllStandardOutput();
        log+=child.readAllStandardError();
        check(data.size()<(18<<20) && log.size()<(512<<10),uiTr("文档组件输出超过限制"));
        if (nativePdf && child.state()==QProcess::NotRunning)
            throw uiTr("原生 PDF 处理进程已退出，未保存副本");
        if (inspecting && child.state()==QProcess::NotRunning)
            throw uiTr("检查会话已结束，请重新打开文档");
        if (child.state()==QProcess::NotRunning)
            throw uiTr("文档组件已退出 · %1").arg(QString::fromUtf8(log.right(750)));
        qsizetype start=0, end=0;
        while (!done && (end=data.indexOf('\n',start))>=0) {
            const auto entry=QJsonDocument::fromJson(data.mid(start,end-start)).object();
            check(!entry.isEmpty(),uiTr("文档组件协议错误"));
            start=end+1;
            if (continuing && entry.value(QStringLiteral("error")).toString()==u"BODY_UNAVAILABLE" &&
                    (op==u"inspectText" || formatted || op==u"inspectUnits") &&
                    (!hasOutput || !staged.pos()) && data.size()==start) {
                ok=true;
                throw uiTr("复核后没有可用正文。请检查可疑片段或调整筛选条件。");
            }
            if (formatted && entry.value(QStringLiteral("error")).toString()==u"EDIT_REJECTED" &&
                    !staged.pos() && data.size()==start) {
                ok=true;
                throw uiTr("副本中存在疑似指令、敏感内容、空章或超长段落。请修改后再保存。");
            }
            if (op==u"inspectPage" && entry.value(QStringLiteral("error")).toString()==u"PLATE_REJECTED" &&
                    data.size()==start) {
                ok=true;
                throw uiTr("此页无法独立分色，已保留原预览。请核对专色资源。");
            }
            if (op==u"inspectPage" && entry.value(QStringLiteral("error")).toString()==u"PROOF_REJECTED" &&
                    data.size()==start) {
                ok=true;
                throw uiTr("无法打样。请使用有效的 CMYK 输出设备 ICC v2 或 v4 配置。原预览设置已保留。");
            }
            if (inspecting && entry.contains(QStringLiteral("error")))
                throw uiTr("无法完成检查。文件可能已损坏、格式不受支持或超出处理限制。");
            if (nativePdf && entry.contains(QStringLiteral("error"))) {
                const auto code=entry.value(QStringLiteral("error")).toString();
                if (code==u"MASK") throw uiTr("涂黑区域过小或无效，请扩大框选");
                if (code==u"LOCKED") throw uiTr("不处理加密、已签署、受限或动态 XFA 文档");
                if (code==u"ICC") throw uiTr("需要 ICC v2 的 sRGB 配置");
                if (code==u"FONT") throw uiTr("无法确定兼容字形或编码，未保存归档副本。");
                if (code==u"IMAGE") throw uiTr("选区含图像或渐变。独立图像可勾选清除原图像素，复杂图像可改用整页图像方式。");
                if (code==u"XMP") throw uiTr("原有 XMP 元数据无法安全保留，未保存归档副本");
                if (code==u"TAGS") throw uiTr("需要已有的结构标签和文档语言。PDF/UA 还需文档标题。请先在源文件中补全。");
                if (code==u"COMPLEX") throw uiTr("遇到表单、批注、图层或复杂对象，请使用整页图像方式涂黑");
                if (code==u"REVIEW") throw uiTr("无法确认底层对象已清除，未保存副本");
                throw uiTr("无法保留原生对象，文件不受支持或超出处理限制");
            }
            if (entry.contains(QStringLiteral("error")))
                throw uiTr("文档处理未完成 · %1").arg(entry.value(QStringLiteral("error")).toString().left(1500));
            if (entry.contains(QStringLiteral("current"))) {
                const int count=entry.value(QStringLiteral("count")).toInt();
                const int current=entry.value(QStringLiteral("current")).toInt();
                if (notify && current>=0 && current<=count && count<=1000000) notify(current,count);
            } else if (entry.contains(QStringLiteral("query"))) {
                check(op==u"stamp" && !sent && !staged.pos() && entry.size()==1,uiTr("未授权的外部请求"));
                sent=true;
                checkCancel(stop);
                unchanged();
                if (notify) notify(0,0);
                const auto req=QByteArray::fromBase64(entry.value(QStringLiteral("query")).toString().toLatin1(),
                                                      QByteArray::AbortOnBase64DecodingErrors);
                const auto answer=sendQuery(job.timestampAuthority,req,stop);
                write({{QStringLiteral("reply"),QString::fromLatin1(answer.toBase64())}});
            } else if (entry.contains(QStringLiteral("chunk"))) {
                const auto chunk=QByteArray::fromBase64(entry.value(QStringLiteral("chunk")).toString().toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
                check(hasOutput && (!verifier || sent) && chunk.size()>0 && chunk.size()<=196608 &&
                      staged.pos()+chunk.size()<=((formatted ? 32LL : inspecting ? 8LL : 768LL)<<20)
                      && staged.write(chunk)==chunk.size(),uiTr("无法写入文档副本或文件过大"));
            } else {
                const auto length=entry.value(QStringLiteral("length")).toInteger(-1);
                check(entry.value(QStringLiteral("result")).isObject() && (op!=u"stamp" || sent)
                      && (hasOutput ? (length==staged.pos() && length>0) : length==0),uiTr("文档组件响应不完整"));
                result=entry.value(QStringLiteral("result")).toObject().toVariantMap();
                done=true;
            }
        }
        data.remove(0,start);
    }
    check(data.isEmpty(),uiTr("文档组件协议错误"));
    checkCancel(stop);
    unchanged();
    if (hasOutput) {
        if (inspecting) {
            const auto kind=formatted ? job.options.value(QStringLiteral("kind")).toString() : QStringLiteral("txt");
            check((kind==u"txt" || kind==u"md" || kind==u"docx" || kind==u"epub") &&
                  (!formatted || result.value(QStringLiteral("kind")).toString()==kind) &&
                  result.value(QStringLiteral("filtered")).toBool() && job.target.endsWith(QLatin1Char('.')+kind, Qt::CaseInsensitive)
                  && QFileInfo(job.target)!=QFileInfo(source),
                  uiTr("请选择其他文本文件"));
        }
        check(staged.flush() && staged.seek(0),uiTr("无法读取生成的文档"));
        QFile original(source);
        if (op==u"stamp") {
            check(result.value(QStringLiteral("chain")).toBool() && result.value(QStringLiteral("sealed")).toBool() &&
                  !result.value(QStringLiteral("stamps")).toList().isEmpty() &&
                  original.open(QFile::ReadOnly) && staged.size()>original.size(),
                  uiTr("未能确认归档时间戳，未保存副本"));
        }
        if (nativePdf) {
            const auto pages=result.value(QStringLiteral("pages")).toInt();
            check(result.value(QStringLiteral("native")).toBool() && pages>0 && pages<=5000 &&
                  staged.peek(5)=="%PDF-",uiTr("文档组件响应不完整"));
            if (op==u"nativeRedact")
                check(result.value(QStringLiteral("checked")).toBool() &&
                      result.value(QStringLiteral("regions")).toInt()==job.options.value(QStringLiteral("regions")).toList().size(),
                      uiTr("无法确认底层对象已清除，未保存副本"));
        }
        if (op==u"nativeArchive") {
            PdfOrganizer::Request verify;
            verify.operation=QStringLiteral("validate");
            verify.source=staged.fileName();
            verify.profile=job.options.value(QStringLiteral("profile")).toString();
            check(result.value(QStringLiteral("profile")).toString()==verify.profile,uiTr("文档组件协议错误"));
            result.insert(QStringLiteral("validation"),PdfOrganizer::produce(verify,stop));
        }
        QSaveFile output(job.target);
        output.setDirectWriteFallback(false);
        check(output.open(QIODevice::WriteOnly),uiTr("无法写入文档副本或文件过大"));
        while (!staged.atEnd()) {
            checkCancel(stop);
            const auto buf=staged.read(1<<20);
            if (original.isOpen() && !original.atEnd()) {
                const auto n=qMin<qint64>(original.size()-original.pos(),buf.size());
                check(n>0 && original.read(n)==QByteArrayView(buf).first(n),
                      uiTr("未能完整保留先前的签署版本，未保存副本"));
            }
            check(!buf.isEmpty() && output.write(buf)==buf.size(),uiTr("无法写入文档副本或文件过大"));
        }
        checkCancel(stop);
        unchanged();
        check(!original.isOpen() || original.pos()==original.size(),uiTr("未能完整保留先前的签署版本，未保存副本"));
        check(output.commit(),uiTr("无法写入文档副本或文件过大"));
    }
    ok=true;
    return result;
}
} // namespace mread
