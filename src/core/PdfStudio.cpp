#include "core/UiText.h"
#include "PdfStudio.h"
#include "PdfReview.h"
#include "PdfSandbox.h"
#include "ReadChannel.h"
#include "PdfProtocol.h"
#include <QBuffer>
#include <QImage>
#include <QCoreApplication>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPdfDocument>
#include <QSaveFile>
#include <QScopeGuard>
#include <QThread>
#include <QUrl>
#include <QUuid>

namespace mread {
namespace {
QString workerPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/moread_pdf_worker.exe");
}

QString localPath(const QString &name)
{
    const QUrl url(name);
    return url.isLocalFile() ? url.toLocalFile() : name;
}
}

QString pdfCopyName(const QString &source, const QString &url)
{
    QString name = localPath(url);
    if (!QDir::isAbsolutePath(name) || name.endsWith(QLatin1Char('/'))) return {};
    if (!name.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) name += QStringLiteral(".pdf");
    const QFileInfo info(name), original(source);
    if (info.isSymLink() || info == original || (info.exists() && (!info.isFile()
        || info.canonicalFilePath() == original.canonicalFilePath()))) return {};
    return info.absoluteFilePath();
}

QString verifyPdfCopy(const QString &source, const QString &password, int pages,
                      const QString &staged, bool restore)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(source) Q_UNUSED(password) Q_UNUSED(pages) Q_UNUSED(staged) Q_UNUSED(restore)
    throw uiTr("缺少原生 PDF 组件");
#else
    auto *ctx = fz_new_context(nullptr, nullptr, 48u << 20);
    if (!ctx) throw uiTr("无法分配文档检查所需的内存");
    const auto drop = qScopeGuard([&] { fz_drop_context(ctx); });
    const auto path = restore ? nativepdf::restorePdfiumReviews(ctx,source,staged,password) : staged;
    QPdfDocument check;
    if (!password.isEmpty()) check.setPassword(password);
    if (check.load(path) != QPdfDocument::Error::None || check.pageCount() != pages)
        throw uiTr("新文档页数或结构异常，未保存副本");
    check.close();
    QSet<int> all;
    for (int i = 0; i < pages; ++i) all.insert(i);
    nativepdf::preserveReviews(ctx, source, path, password, all, {}, {});
    return path;
#endif
}

QString publishPdfCopy(const QString &source, const QString &password, int pages,
                       const QString &staged, const QString &destination, bool restore)
{
    using namespace Qt::StringLiterals;
    try {
        if (pdfCopyName(source, destination).isEmpty()) return uiTr("请为副本选择与原件不同的本地文件名");
        const QFileInfo original(source),edited(staged);
        const auto originalSize=original.size(), editedSize=edited.size();
        const auto originalTime=original.lastModified(), editedTime=edited.lastModified();
#ifdef MOREAD_READER_SANDBOX
        QString path=staged;
        {
            ReadChannel channel;
            bool granted=false;
            const QVariantMap request{{u"cmd"_s,u"verifyCopy"_s},{u"pages"_s,pages},
                                      {u"password"_s,password},{u"restore"_s,restore}};
            const auto result=channel.start(source,request,[&](const QString &kind,const QString &name)->QString {
                if (granted || kind!=u"edited" || name!=u"1") return {};
                granted=true;
                return staged;
            });
            const auto error=result.value(u"error"_s).toString();
            if (!error.isEmpty()) return error.left(1024);
            const int parts=result.value(u"parts"_s,-1).toInt();
            if (!granted || !result.value(u"verified"_s).toBool() || parts<0 || parts>(restore?1:0))
                return uiTr("新文档页数或结构异常，未保存副本");
            if (parts) {
                path=staged+u".review.pdf"_s;
                qint64 remaining=editedSize+(512LL<<20);
                channel.receivePdf(1,path,remaining);
            }
        }
#else
        const auto path=verifyPdfCopy(source,password,pages,staged,restore);
#endif
        QFile file(path);
        QSaveFile dest(destination);
        dest.setDirectWriteFallback(false);
        if (!file.open(QFile::ReadOnly) || !dest.open(QFile::WriteOnly)) return uiTr("无法写入目标目录");
        while (!file.atEnd()) {
            const auto block = file.read(1024 * 512);
            if (block.isEmpty() || dest.write(block) != block.size()) return uiTr("保存失败，请检查可用空间");
        }
        const QFileInfo current(source), now(staged);
        if (current.size()!=originalSize || current.lastModified()!=originalTime ||
            now.size()!=editedSize || now.lastModified()!=editedTime) return uiTr("源文件发生变化，未保存");
        if (!dest.commit()) return uiTr("未能保存副本 · ") + dest.errorString();
        return {};
    } catch (const QString &error) {
        return error;
    }
}

PdfStudio::PdfStudio(QObject *parent) : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        fail(uiTr("文档处理超时，已停止独立进程。原件未改动。"), true);
    });
}
PdfStudio::~PdfStudio() { stop(); }

bool PdfStudio::available() const
{
#ifdef MOREAD_HAS_PDF_STUDIO
    return QFileInfo::exists(workerPath())
        && QFileInfo::exists(QCoreApplication::applicationDirPath() + QStringLiteral("/pdfium.dll"));
#else
    return false;
#endif
}

bool PdfStudio::current() const
{
    const QFileInfo file(m_source);
    return file.isFile() && file.size() == m_size && file.lastModified().toMSecsSinceEpoch() == m_time;
}

void PdfStudio::stop()
{
    m_timer.stop();
    if (m_worker) {
        auto process = m_worker.release();
        process->disconnect(this);
        // A hung script must not delay closing the tab or the application.
        if (process->state() != QProcess::NotRunning) {
            m_sandbox->terminate();
            process->kill();
            process->waitForFinished(500);
        }
        process->deleteLater();
    }
    m_sandbox.reset();
    m_output.close();
    m_pending.clear();
    m_request = 0;
    m_stage.reset();
    m_input.clear();
    m_view.clear();
    m_image.clear();
    m_password.clear();
    m_source.clear();
    m_target.clear();
    m_message.clear();
    m_assetSize = 0;
    m_busy = false;
    emit snapshotChanged();
    emit statusChanged();
}

void PdfStudio::fail(const QString &message, bool fatal)
{
    if (fatal) stop();
    else {
        m_timer.stop();
        m_output.close();
        m_stage.reset();
        m_pending.clear();
        m_busy = false;
    }
    m_message = message;
    emit statusChanged();
}

void PdfStudio::start(const QString &source, const QString &password, int pages, int page, bool trusted)
{
    stop();
    if (!available()) return fail(uiTr("此版本未安装 PDF 编辑组件"));
    m_source = source;
    m_password = password;
    m_pages = pages;
    const QFileInfo file(source);
    m_size = file.size();
    m_time = file.lastModified().toMSecsSinceEpoch();
    m_worker = std::make_unique<QProcess>(this);
    auto process = m_worker.get();
    m_sandbox = std::make_unique<PdfSandbox>();
    QString failure;
    if (!m_sandbox->start(*process, &failure)) return fail(failure, true);
    const auto handle = m_sandbox->grantRead(source, m_size);
    if (!handle) return fail(uiTr("无法以只读方式交给沙箱，文件不可用或超过 4 GiB"), true);
    m_interactive = trusted;
    connect(process, &QProcess::readyReadStandardOutput, this, &PdfStudio::receive);
    connect(process, &QProcess::readyReadStandardError, this, [process] { process->readAllStandardError(); });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::Crashed)
            fail(uiTr("PDF 沙箱通信失败 (%1)").arg(process->errorString()), true);
    });
    QTimer::singleShot((PdfSandbox::sessionMinutes - 10) * 60000, process, [this, process] {
        if (process != m_worker.get()) return;
        m_message = uiTr("沙箱会话将在 10 分钟后结束，请及时另存副本。");
        emit statusChanged();
    });
    connect(process, &QProcess::finished, this, [this](int code) {
        if (code == PdfSandbox::deadlineExit) return fail(uiTr("沙箱会话已到时，请重新打开文档。"), true);
        fail(uiTr("PDF 沙箱已结束，原文件未改动 (0x%1)").arg(quint32(code), 8, 16, QLatin1Char('0')), true);
    });
    request({{QStringLiteral("cmd"), QStringLiteral("open")}, {QStringLiteral("input"), handle},
             {QStringLiteral("password"), password}, {QStringLiteral("page"), page}, {QStringLiteral("trusted"), trusted}});
}

void PdfStudio::send(const QVariantMap &args)
{
    if (m_busy || !m_worker || m_view.isEmpty()) return;
    if (!current()) return fail(uiTr("原件已更改，请重新打开文档"));
    const auto op = args.value(QStringLiteral("cmd")).toString();
    if (op != u"page" && op != u"edit" && op != u"undo" && op != u"redo" && op != u"fill" && op != u"click") return;
    if ((m_interactive && (op == u"edit" || op == u"undo" || op == u"redo")) ||
        (!m_interactive && (op == u"fill" || op == u"click")) || args.contains(QStringLiteral("asset"))) return;
    auto data = args;
    const auto image = data.take(QStringLiteral("file")).toString();
    const auto font = data.take(QStringLiteral("fontFile")).toString();
    if (!image.isEmpty() || !font.isEmpty()) {
        const auto action = data.value(QStringLiteral("action")).toString();
        if (op != u"edit" || (!image.isEmpty() && action != u"image" && action != u"addImage") ||
            (!font.isEmpty() && action != u"addText" && action != u"paragraph")) return;
        const QFileInfo file(localPath(image.isEmpty() ? font : image));
        const auto bytes = file.size();
        if (!font.isEmpty() && (file.suffix().compare(u"ttf", Qt::CaseInsensitive)!=0 || bytes > (32 << 20)))
            return fail(uiTr("请选择不超过 32 MB 的单个 TTF 字体"));
        if (!file.isFile() || !file.isAbsolute() || bytes <= 0 || bytes > (64 << 20) ||
            bytes + m_assetSize > (256 << 20))
            return fail(uiTr("文件无法读取，或超过单个素材 64 MB、合计 256 MB 的限制"));
        const auto handle = m_sandbox->grantRead(file.absoluteFilePath(), bytes);
        if (!handle) return fail(uiTr("无法授予沙箱只读素材访问权限"));
        data.insert(QStringLiteral("asset"), handle);
        m_assetSize += bytes;
    }
    request(data);
}

void PdfStudio::request(const QVariantMap &args)
{
    if (!m_worker || m_busy) return;
    auto object = QJsonObject::fromVariantMap(args);
    object.insert(QStringLiteral("id"), ++m_request);
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    m_pending = object.value(QStringLiteral("cmd")).toString();
    if (data.size() >= pdfipc::maxRequest || !pdfipc::request(object))
        return fail(uiTr("本次输入内容过长或操作参数无效"), m_pending == u"open");
    m_busy = true;
    m_message.clear();
    m_timer.start(30000);
    if (m_worker->write(data) != data.size()) return fail(uiTr("发送编辑操作失败"), true);
    emit statusChanged();
}

void PdfStudio::save(const QString &name)
{
    if (m_busy || !m_worker || m_view.isEmpty()) return;
    if (!current()) return fail(uiTr("原件发生变化，请重新打开文档"));
    m_target = pdfCopyName(m_source, name);
    if (m_target.isEmpty()) return fail(uiTr("副本不能覆盖原件，请另选本地 PDF 文件"));
    m_stage = std::make_shared<QTemporaryDir>(QFileInfo(m_target).dir().filePath(QStringLiteral(".moread-XXXXXX")));
    if (!m_stage->isValid()) return fail(uiTr("无法在目标目录创建暂存文件"));
    m_output.setFileName(m_stage->filePath(QStringLiteral("edited.pdf")));
    if (!m_output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail(uiTr("无法创建 PDF 暂存文件"));
    request({{QStringLiteral("cmd"), QStringLiteral("save")}});
}

void PdfStudio::receive()
{
    if (!m_worker) return;
    m_input += m_worker->readAllStandardOutput();
    qsizetype pos = 0;
    for (;;) {
        const bool saving = m_pending == u"save";
        const auto limit = saving ? pdfipc::blockSize * 2 : pdfipc::maxReply;
        const auto end = m_input.indexOf('\n', pos);
        if ((end < 0 ? m_input.size() : end) - pos >= limit || !m_busy || m_pending.isEmpty())
            return fail(uiTr("沙箱回复超限或顺序异常，已停止会话"), true);
        if (end < 0) {
            m_input.remove(0, pos);
            return;
        }
        auto reply = QJsonDocument::fromJson(m_input.mid(pos, end - pos)).object();
        if (reply.value(QStringLiteral("id")).toInt(-1) != m_request)
            return fail(uiTr("未收到有效的页面结果"), true);
        pos = end + 1;
        if (saving && reply.size() == 2 && reply.contains(QStringLiteral("block"))) {
            const auto block = QByteArray::fromBase64Encoding(reply.value(QStringLiteral("block")).toString().toLatin1(),
                                                               QByteArray::AbortOnBase64DecodingErrors);
            if (!block || block.decoded.isEmpty() || block.decoded.size() > pdfipc::blockSize ||
                m_output.pos() + block.decoded.size() > m_size + (512LL << 20) ||
                m_output.write(block.decoded) != block.decoded.size())
                return fail(uiTr("副本超限、数据无效或磁盘空间不足，未保存"), true);
            if (pos == m_input.size()) { m_input.clear(); return; }
            continue;
        }
        if (pos != m_input.size()) return fail(uiTr("沙箱返回了额外数据"), true);
        m_input.clear();
        m_timer.stop();
        return acceptReply(reply);
    }
}

void PdfStudio::acceptReply(const QJsonObject &reply)
{
    const auto pending = std::exchange(m_pending, {});
    const auto error = reply.value(QStringLiteral("error")).toString();
    if (!error.isEmpty() && error.size() <= 2048 && reply.size() == 2) return fail(translatedLabel(error), m_view.isEmpty());
    if (pending == u"save") {
        if (!reply.value(QStringLiteral("written")).toBool() || reply.size() != 2 ||
            !m_output.isOpen() || m_output.size() <= 0 || !m_output.flush())
            return fail(uiTr("未收到完整的 PDF 副本"), true);
        m_output.close();
        if (!m_stage || !current()) return fail(uiTr("原文件发生变化，未保存"));
        // All I/O, including checking the original annotations, runs away
        // from the UI thread. Keep the private folder alive until it returns.
        const auto stage = m_stage;
        const auto result = std::make_shared<QString>();
        auto task = QThread::create([stage, result, path = m_source, pass = m_password, n = m_pages, out = m_target] {
            const auto edited = stage->filePath(QStringLiteral("edited.pdf"));
            *result = publishPdfCopy(path, pass, n, edited, out, true);
        });
        connect(task, &QThread::finished, task, &QObject::deleteLater);
        connect(task, &QThread::finished, this, [this, stage, result] {
            if (stage != m_stage) return;
            m_stage.reset();
            if (!result->isEmpty()) return fail(*result);
            m_busy = false;
            request({{QStringLiteral("cmd"), QStringLiteral("committed")}});
        });
        m_message = uiTr("正在检查批注和关联资源…");
        emit statusChanged();
        task->start();
        return;
    }
    m_busy = false;
    if (pending == u"committed" && reply.value(QStringLiteral("committed")).toBool() && reply.size() == 2) {
        m_view.insert(QStringLiteral("changed"), false);
        m_message = uiTr("已保存副本 · ") + QDir::toNativeSeparators(m_target);
        emit saved(m_target);
    } else {
        if (pending == u"committed" || !pdfipc::snapshot(reply, m_interactive))
            return fail(uiTr("沙箱页面数据无效，已停止会话"), true);
        auto data = reply;
        data.remove(QStringLiteral("id"));
        const auto plane = data.take(QStringLiteral("image")).toObject();
        const int w=plane.value(QStringLiteral("w")).toInt(),h=plane.value(QStringLiteral("h")).toInt();
        const auto bytes=QByteArray::fromBase64Encoding(plane.value(QStringLiteral("data")).toString().toLatin1(),
                                                       QByteArray::AbortOnBase64DecodingErrors);
        if (!bytes || bytes.decoded.size()!=w*h*4) return fail(uiTr("预览生成失败"), true);
        QImage frame(reinterpret_cast<const uchar*>(bytes.decoded.constData()),w,h,w*4,QImage::Format_RGB32);
        QBuffer png;
        if (frame.isNull() || !png.open(QIODevice::WriteOnly) || !frame.save(&png,"PNG",70))
            return fail(uiTr("预览生成失败"), true);
        m_image = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.data().toBase64());
        m_view = data.toVariantMap();
        m_message = m_view.value(QStringLiteral("alert")).toString();
        if (!m_message.isEmpty()) m_message.prepend(uiTr("文档提示 · "));
    }
    emit snapshotChanged();
    emit statusChanged();
}
} // namespace mread
