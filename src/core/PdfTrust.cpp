#include "PdfTrust.h"
#include "DocumentBroker.h"
#include "PdfOrganizer.h"
#include "PdfSignature.h"
#include "PdfStudio.h"
#include "PdfWorkspace.h"
#include "ReaderEngine.h"
#include "UiText.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QThread>
#include <QUrl>

namespace mread {
namespace {
QString localFile(const QString &text)
{
    const QUrl url(text, QUrl::StrictMode);
    if (url.isLocalFile() && (!url.isValid() || url.hasQuery() || url.hasFragment())) return {};
    const auto path = QDir::fromNativeSeparators(url.isLocalFile() ? url.toLocalFile() : text);
    if (path.isEmpty() || !QDir::isAbsolutePath(path) || path.startsWith(QStringLiteral("//")) ||
        path.startsWith(QLatin1Char(':')) || path.contains(QChar::Null) ||
        path.mid(2).contains(QLatin1Char(':'))) return {};
    return QDir::cleanPath(path);
}
}

PdfTrust::PdfTrust(ReaderEngine *reader) : QObject(reader), m_reader(reader) {}
PdfTrust::~PdfTrust()
{
    if (m_thread) {
        m_stop.request_stop();
        m_thread->wait();
        delete m_thread;
    }
}

bool PdfTrust::available() const { return DocumentBroker::available(); }

void PdfTrust::cancel()
{
    if (busy() && m_stop.request_stop()) {
        m_message = uiTr("正在取消…");
        emit changed();
    }
}

void PdfTrust::reset()
{
    ++m_serial;
    if (busy()) m_stop.request_stop();
    m_progress = 0;
    m_message.clear();
    m_report.clear();
    m_inputs.clear();
    emit changed();
}

bool PdfTrust::fail(const QString &reason)
{
    m_message = reason;
    emit changed();
    return false;
}

bool PdfTrust::verify(const QString &roots, const QVariantMap &evidence)
{
    return start(false, {}, {}, roots, evidence);
}

bool PdfTrust::renew(const QString &target, const QString &authority, const QString &roots,
                     const QVariantMap &evidence)
{
    return start(true, target, authority, roots, evidence);
}

bool PdfTrust::start(bool stamp, const QString &target, const QString &authority, const QString &roots,
                     const QVariantMap &evidence)
{
    if (busy()) return false;
    reset();
    if (!available()) return fail(uiTr("缺少文档处理组件"));
    auto *pdf = m_reader->m_nativePdf;
    if (!pdf || !m_reader->m_pdf || !pdf->sourceUnchanged() || pdf->hasEdits() ||
        m_reader->m_organizer->busy() || m_reader->m_studio->active())
        return fail(uiTr("请先保存表单，确认文件未发生变化且没有其他任务运行"));
    const auto info = pdf->properties();
    if (info.value(QStringLiteral("encrypted")).toBool() || m_reader->m_pdfPasswordRequired)
        return fail(uiTr("长期验证与归档时间戳仅支持未加密的 PDF"));
    if (stamp && (!info.value(QStringLiteral("incremental")).toBool() ||
                  !info.value(QStringLiteral("canFill")).toBool() || info.value(QStringLiteral("xfa")).toBool()))
        return fail(uiTr("此 PDF 受限或无法增量追加时间戳"));
    const QFileInfo original(m_reader->m_pdfPath);
    if (original.size() <= 0 || original.size() > (512LL << 20))
        return fail(uiTr("长期验证与归档时间戳支持不超过 512 MiB 的 PDF"));
    DocumentBroker::Request job;
    job.operation = stamp ? QStringLiteral("stamp") : QStringLiteral("lta");
    job.files.insert(QStringLiteral("source"), original.absoluteFilePath());
    job.expectedSize = original.size();
    job.expectedModified = original.lastModified().toMSecsSinceEpoch();
    if (stamp) {
        if (authority.isEmpty() || !PdfSignature::validTsa(authority))
            return fail(uiTr("请输入不含账号和片段的 HTTPS 时间戳服务地址"));
        job.timestampAuthority = QUrl(authority, QUrl::StrictMode);
        job.target = pdfCopyName(original.absoluteFilePath(), localFile(target));
        if (job.target.isEmpty()) return fail(uiTr("请选择独立的签署副本路径"));
    }
    qint64 total = 0;
    auto add = [&](const QString &key, const QString &input) {
        const QFileInfo file(localFile(input));
        if (!file.isAbsolute() || !file.isFile() || file == original || file.isSymLink() ||
            file.size() <= 0 || file.size() > (32LL << 20) || job.files.size() >= 66 ||
            (total += file.size()) > (64LL << 20) || (!job.target.isEmpty() && file == QFileInfo(job.target)))
            return false;
        job.files.insert(key, file.absoluteFilePath());
        return true;
    };
    if (!roots.isEmpty() && !add(QStringLiteral("ca"), roots))
        return fail(uiTr("请选择仅含受信任 CA 证书的本地 PEM 或 DER 文件"));
    int materials = 0;
    for (const auto &kind : {QStringLiteral("cert"), QStringLiteral("crl"), QStringLiteral("ocsp")}) {
        int n = 0;
        for (const auto &entry : evidence.value(kind).toList()) {
            if (++materials > 64 || !add(kind + QString::number(++n), entry.toString()))
                return fail(uiTr("验证材料无效或过大。最多 64 份，每份 32 MiB，共 64 MiB。"));
        }
    }

    m_inputs = job.files.values();
    if (stamp) m_inputs.append(job.target);
    m_message = stamp ? uiTr("正在准备归档材料…") : uiTr("正在离线检查签名与归档证据…");
    m_stop = std::stop_source{};
    const auto serial = m_serial;
    struct Result { QString error; QVariantMap report; };
    const auto result = std::make_shared<Result>();
    m_thread = QThread::create([this, job, serial, result, token = m_stop.get_token()] {
        try {
            DocumentBroker broker;
            result->report = broker.run(job, token, [this, serial](int n, int count) {
                QMetaObject::invokeMethod(this, [this, serial, n, count] {
                    if (serial != m_serial || m_stop.stop_requested()) return;
                    if (count > 0) {
                        m_progress = qBound(1, n * 95 / count, 95);
                        m_message = uiTr("正在检查签名与归档证据 · %1 / %2").arg(n).arg(count);
                    } else {
                        m_message = uiTr("正在请求 RFC 3161 时间戳…");
                    }
                    emit changed();
                }, Qt::QueuedConnection);
            });
        } catch (const QString &why) { result->error = why; }
        catch (...) { result->error = uiTr("文档处理失败，未保存副本"); }
    });
    // Do not capture the endpoint or input paths in the completion callback.
    connect(m_thread, &QThread::finished, this, [this, serial, result, output = job.target,
                                                 file = original.fileName(), custom = !roots.isEmpty()] {
        m_thread->deleteLater();
        m_thread = nullptr;
        if (serial != m_serial) { emit changed(); return; }
        if (!result->error.isEmpty()) {
            m_progress = 0;
            fail(result->error);
            return;
        }
        m_report = result->report;
        m_report.insert(QStringLiteral("version"), QStringLiteral(MOREAD_VERSION));
        m_report.insert(QStringLiteral("file"), output.isEmpty() ? file : QFileInfo(output).fileName());
        m_report.insert(QStringLiteral("roots"), custom ? QStringLiteral("custom") : QStringLiteral("windows"));
        m_report.insert(QStringLiteral("renewed"), !output.isEmpty());
        m_progress = 100;
        m_message.clear();
        if (!output.isEmpty()) {
            m_message = uiTr("已保存归档时间戳副本 · %1").arg(QDir::toNativeSeparators(output));
            emit created(output);
        }
        emit changed();
    }, Qt::QueuedConnection);
    m_thread->start(QThread::LowPriority);
    emit changed();
    return true;
}

bool PdfTrust::saveReport(const QString &target)
{
    if (busy() || m_report.isEmpty()) return false;
    QString file = localFile(target);
    const auto error = uiTr("无法保存报告，请另选本地 JSON 文件");
    if (file.isEmpty()) return fail(error);
    if (!file.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) file += QStringLiteral(".json");
    const QFileInfo info(file);
    if (info.isSymLink() || (info.exists() && !info.isFile())) return fail(error);
    for (const auto &src : std::as_const(m_inputs))
        if (info == QFileInfo(src)) return fail(error);
    QSaveFile out(file);
    out.setDirectWriteFallback(false);
    const auto json = QJsonDocument::fromVariant(m_report).toJson();
    if (!out.open(QIODevice::WriteOnly) || out.write(json) != json.size() || !out.commit()) return fail(error);
    m_message = uiTr("报告已保存 · %1").arg(QDir::toNativeSeparators(file));
    emit changed();
    return true;
}
} // namespace mread
