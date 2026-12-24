#include "PdfStudio.h"
#include "PdfReview.h"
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

QString publishPdfCopy(const QString &source, const QString &password, int pages,
                       const QString &staged, const QString &destination)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(source) Q_UNUSED(password) Q_UNUSED(pages) Q_UNUSED(staged) Q_UNUSED(destination)
    return QStringLiteral("缺少原生 PDF 组件");
#else
    try {
        if (pdfCopyName(source, destination).isEmpty()) return QStringLiteral("请为副本选择与原件不同的本地文件名");
        QPdfDocument check;
        if (!password.isEmpty()) check.setPassword(password);
        if (check.load(staged) != QPdfDocument::Error::None || check.pageCount() != pages)
            return QStringLiteral("新文档页数或结构异常，未保存副本");
        check.close();
        auto *ctx = fz_new_context(nullptr, nullptr, 48u << 20);
        if (!ctx) return QStringLiteral("无法分配文档检查所需的内存");
        const auto drop = qScopeGuard([&] { fz_drop_context(ctx); });
        QSet<int> all;
        for (int i = 0; i < pages; ++i) all.insert(i);
        nativepdf::preserveReviews(ctx, source, staged, password, all, {}, {});
        QFile file(staged);
        QSaveFile dest(destination);
        dest.setDirectWriteFallback(false);
        if (!file.open(QFile::ReadOnly) || !dest.open(QFile::WriteOnly)) return QStringLiteral("无法写入目标目录");
        while (!file.atEnd()) {
            const auto block = file.read(1024 * 512);
            if (block.isEmpty() || dest.write(block) != block.size()) return QStringLiteral("保存失败，请检查可用空间");
        }
        if (!dest.commit()) return QStringLiteral("未能保存副本 · ") + dest.errorString();
        return {};
    } catch (const QString &error) {
        return error;
    }
#endif
}

PdfStudio::PdfStudio(QObject *parent) : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("文档处理超时，已停止独立进程。原件未改动。"), true);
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
            process->kill();
            process->waitForFinished(500);
        }
        process->deleteLater();
    }
    m_assets.reset();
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
        m_stage.reset();
        m_busy = false;
    }
    m_message = message;
    emit statusChanged();
}

void PdfStudio::start(const QString &source, const QString &password, int pages, int page, bool trusted)
{
    stop();
    if (!available()) return fail(QStringLiteral("此版本未安装 PDF 编辑组件"));
    m_source = source;
    m_password = password;
    m_pages = pages;
    const QFileInfo file(source);
    m_size = file.size();
    m_time = file.lastModified().toMSecsSinceEpoch();
    m_worker = std::make_unique<QProcess>(this);
    auto process = m_worker.get();
    connect(process, &QProcess::readyReadStandardOutput, this, &PdfStudio::receive);
    connect(process, &QProcess::readyReadStandardError, this, [process] { process->readAllStandardError(); });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        fail(QStringLiteral("PDF 编辑进程无法运行，请检查完整安装目录或文档兼容性"), true);
    });
    connect(process, &QProcess::finished, this, [this] {
        fail(QStringLiteral("PDF 编辑进程已结束，原文件未改动"), true);
    });
    process->start(workerPath(), {});
    request({{QStringLiteral("cmd"), QStringLiteral("open")}, {QStringLiteral("source"), source},
             {QStringLiteral("password"), password}, {QStringLiteral("page"), page}, {QStringLiteral("trusted"), trusted}});
}

QString PdfStudio::snapshotAsset(const QString &url)
{
    const auto name = localPath(url);
    const QFileInfo file(name);
    if (!file.isFile() || !file.isAbsolute() || file.size() <= 0 || file.size() > (64 << 20)
        || file.size() + m_assetSize > (256 << 20)) return {};
    if (!m_assets) m_assets = std::make_unique<QTemporaryDir>();
    if (!m_assets->isValid()) return {};
    const auto dest = m_assets->filePath(QUuid::createUuid().toString(QUuid::Id128)
                                        + QLatin1Char('.') + file.suffix().left(12));
    if (!QFile::copy(name, dest)) return {};
    m_assetSize += file.size();
    return dest;
}

void PdfStudio::send(const QVariantMap &args)
{
    if (m_busy || !m_worker || m_view.isEmpty()) return;
    if (!current()) return fail(QStringLiteral("原件已更改，请重新打开文档"));
    const auto op = args.value(QStringLiteral("cmd")).toString();
    if (op != u"page" && op != u"edit" && op != u"undo" && op != u"redo" && op != u"fill" && op != u"click") return;
    auto data = args;
    for (const auto &key : {QStringLiteral("file"), QStringLiteral("fontFile")}) {
        if (data.value(key).toString().isEmpty()) continue;
        auto copy = snapshotAsset(data.value(key).toString());
        if (copy.isEmpty()) return fail(QStringLiteral("文件无法读取，或超过单个素材 64 MB、合计 256 MB 的限制"));
        data.insert(key, copy);
    }
    request(data);
}

void PdfStudio::request(const QVariantMap &args)
{
    if (!m_worker || m_busy) return;
    const auto data = QJsonDocument::fromVariant(args).toJson(QJsonDocument::Compact) + '\n';
    if (data.size() >= (2 << 20)) return fail(QStringLiteral("本次输入内容过长"));
    m_busy = true;
    m_message.clear();
    m_timer.start(30000);
    if (m_worker->write(data) != data.size()) return fail(QStringLiteral("发送编辑操作失败"), true);
    emit statusChanged();
}

void PdfStudio::save(const QString &name)
{
    if (m_busy || !m_worker || m_view.isEmpty()) return;
    if (!current()) return fail(QStringLiteral("原件发生变化，请重新打开文档"));
    m_target = pdfCopyName(m_source, name);
    if (m_target.isEmpty()) return fail(QStringLiteral("副本不能覆盖原件，请另选本地 PDF 文件"));
    m_stage = std::make_shared<QTemporaryDir>(QFileInfo(m_target).dir().filePath(QStringLiteral(".moread-XXXXXX")));
    if (!m_stage->isValid()) return fail(QStringLiteral("无法在目标目录创建暂存文件"));
    request({{QStringLiteral("cmd"), QStringLiteral("save")},
             {QStringLiteral("path"), m_stage->filePath(QStringLiteral("edited.pdf"))}});
}

void PdfStudio::receive()
{
    if (!m_worker) return;
    m_input += m_worker->readAllStandardOutput();
    if (m_input.size() > (32 << 20)) return fail(QStringLiteral("此页过于复杂，预览超过内存限制"), true);
    if (!m_input.endsWith('\n')) return;
    m_timer.stop();
    auto reply = QJsonDocument::fromJson(std::exchange(m_input, {})).object();
    if (reply.isEmpty()) return fail(QStringLiteral("未收到有效的页面结果"), true);
    const auto error = reply.value(QStringLiteral("error")).toString();
    if (!error.isEmpty()) return fail(error, m_view.isEmpty());
    if (reply.value(QStringLiteral("written")).toBool()) {
        if (!m_stage || !current()) return fail(QStringLiteral("原文件发生变化，未保存"));
        // All I/O, including checking the original annotations, runs away
        // from the UI thread. Keep the private folder alive until it returns.
        const auto stage = m_stage;
        const auto result = std::make_shared<QString>();
        auto task = QThread::create([stage, result, path = m_source, pass = m_password, n = m_pages, out = m_target] {
            const auto edited = stage->filePath(QStringLiteral("edited.pdf"));
#ifdef MOREAD_HAS_MUPDF
            try {
                auto *ctx = fz_new_context(nullptr, nullptr, 48u << 20);
                if (!ctx) throw QStringLiteral("创建文档环境失败");
                const auto drop = qScopeGuard([&] { fz_drop_context(ctx); });
                const auto finalPath = nativepdf::restorePdfiumReviews(ctx, path, edited, pass);
                *result = publishPdfCopy(path, pass, n, finalPath, out);
            } catch (const QString &msg) {
                *result = msg;
            }
#else
            *result = QStringLiteral("缺少原生 PDF 组件");
#endif
        });
        connect(task, &QThread::finished, task, &QObject::deleteLater);
        connect(task, &QThread::finished, this, [this, stage, result] {
            if (stage != m_stage) return;
            m_stage.reset();
            if (!result->isEmpty()) return fail(*result);
            m_busy = false;
            request({{QStringLiteral("cmd"), QStringLiteral("committed")}});
        });
        m_message = QStringLiteral("正在检查批注和关联资源…");
        emit statusChanged();
        task->start();
        return;
    }
    m_busy = false;
    if (reply.value(QStringLiteral("committed")).toBool()) {
        m_view.insert(QStringLiteral("changed"), false);
        m_message = QStringLiteral("已保存副本 · ") + QDir::toNativeSeparators(m_target);
        emit saved(m_target);
    } else {
        const auto png = reply.take(QStringLiteral("image")).toString();
        if (png.isEmpty()) return fail(QStringLiteral("预览生成失败"), true);
        m_image = QStringLiteral("data:image/png;base64,") + png;
        m_view = reply.toVariantMap();
        m_message = m_view.value(QStringLiteral("alert")).toString();
        if (!m_message.isEmpty()) m_message.prepend(QStringLiteral("文档提示 · "));
    }
    emit snapshotChanged();
    emit statusChanged();
}
} // namespace mread
