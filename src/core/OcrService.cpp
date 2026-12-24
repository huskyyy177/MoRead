#include "OcrService.h"
#include "OcrEngine.h"
#include "LibraryModel.h"
#include "LibraryStore.h"
#include "BookLoader.h"
#include "FixedPage.h"
#include "PdfWorkspace.h"
#include "ZipArchive.h"
#include <QBuffer>
#include <QImageReader>
#include <QPdfDocument>
#include <QRegularExpression>
#include <QSet>

namespace mread {
namespace {
QImage loadImage(const QByteArray &data, int edge)
{
    QBuffer file;
    file.setData(data);
    file.open(QIODevice::ReadOnly);
    QImageReader reader(&file);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 160000000) return {};
    if (qMax(size.width(), size.height()) > edge) reader.setScaledSize(size.scaled(edge, edge, Qt::KeepAspectRatio));
    return reader.read();
}
}

struct OcrService::Job {
    QString id, title, path, stamp;
    QString request;
    QImage preview;
    QSet<int> cached;
    int page = 0, pages = -1, detail = 1;
    bool whole = false, force = false, automatic = false, english = false, prepared = false;
    std::stop_source stop;
};

struct OcrService::Result {
    WordLayer layer;
    QString error;
    int count = 0;
    bool skip = false, fatal = false;
};

// All parser and inference objects below live on the single OCR worker.
// A book job yields after each page so visible page requests can take priority.
struct OcrService::Worker {
    std::unique_ptr<OcrEngine> engine;
    bool english = false;
    QString source;
    BookData book;
    std::unique_ptr<QBuffer> buffer;
    std::unique_ptr<QPdfDocument> pdf;
    int pages = 0;

    void releaseDocument() {
        pdf.reset();
        buffer.reset();
        book = {};
        source.clear();
        pages = 0;
    }
    void reset() { releaseDocument(); engine.reset(); }

    void open(const Job &job) {
        if (job.stamp == source && !source.isEmpty()) return;
        releaseDocument();
        if (BookLoader::detectFormat(job.path) == BookFormat::Pdf) {
            PdfWorkspace check;
            QString reason;
            if (!check.open(job.path, {}, job.id, &reason))
                throw BookLoadError(QStringLiteral("无法进行本地识别 · ") + reason);
            const auto meta = check.properties();
            if (meta.value(QStringLiteral("encrypted")).toBool() || !meta.value(QStringLiteral("canCopy")).toBool())
                throw BookLoadError(QStringLiteral("受保护或禁止复制的 PDF 不进行 OCR 和索引"));
            pdf = std::make_unique<QPdfDocument>();
            if (pdf->load(job.path) != QPdfDocument::Error::None)
                throw BookLoadError(QStringLiteral("无法打开 PDF 页面"));
        } else {
            book = BookLoader::load(job.path);
            if (book.protectedComic) throw BookLoadError(QStringLiteral("加密漫画不进行 OCR 和全文索引"));
            if (!book.fixedPages.isEmpty()) {
                buffer = std::make_unique<QBuffer>();
                buffer->setData(printFixedPages(book));
                buffer->open(QIODevice::ReadOnly);
                pdf = std::make_unique<QPdfDocument>();
                pdf->load(buffer.get());
                if (pdf->status() != QPdfDocument::Status::Ready)
                    throw BookLoadError(QStringLiteral("无法绘制固定版式图书"));
            }
        }
        pages = pdf ? pdf->pageCount() : book.fixedLayout ? int(book.comicPages.size()) : int(book.chapters.size());
        if (pages <= 0) throw BookLoadError(QStringLiteral("此文档没有可识别的页面"));
        source = job.stamp;
    }
    WordLayer run(const QImage &image, const Job &job) {
        if (image.isNull()) throw BookLoadError(QStringLiteral("此页图像无法解码"));
        if (!engine || english != job.english) {
            english = job.english;
            engine = std::make_unique<OcrEngine>(english);
        }
        return engine->read(image, job.detail, job.stop.get_token());
    }

    Result part(const Job &job) {
        Result result;
        try {
            if (!job.request.isEmpty()) {
                result.count = 1;
                result.layer = run(job.preview, job);
                return result;
            }
            open(job);
            result.count = pages;
            const int p = job.page;
            if (job.whole && !job.force && (p >= pages || job.cached.contains(p))) {
                result.skip = true;
                return result;
            }
            if (p < 0 || p >= pages) throw BookLoadError(QStringLiteral("页码超出文档范围"));
            const int edge = job.detail == 0 ? 1400 : job.detail == 2 ? 2700 : 2000;
            if (pdf) {
                if (!job.force && !OcrEngine::needsRecognition(pdf->getAllText(p).text())) {
                    result.skip = true;
                    return result;
                }
                const auto size = pdf->pagePointSize(p).scaled(edge, edge, Qt::KeepAspectRatio).toSize();
                if (size.isEmpty()) throw BookLoadError(QStringLiteral("页面尺寸无效"));
                result.layer = run(pdf->render(p, size), job);
            } else if (book.fixedLayout) {
                if (!job.force && book.wordPage && !OcrEngine::needsRecognition(book.wordPage(p).text)) {
                    result.skip = true;
                    return result;
                }
                QImage img;
                if (book.previewPage) img = book.previewPage(p, edge);
                else if (book.imagePage) img = book.imagePage(p);
                else {
                    const auto name = book.comicPages.at(p);
                    img = loadImage(book.comicArchive ? book.comicArchive->read(name) : book.resources.value(name), edge);
                }
                result.layer = run(img, job);
            } else {
                // Retain the chapter number, not a viewport-dependent page
                // number. A reflowed publication can be resized or rethemed.
                static const QRegularExpression refs(QStringLiteral(R"(mread://img/(\d+))"));
                const auto html = chapterHtml(book, p);
                auto matches = refs.globalMatch(html);
                QSet<QString> visited;
                bool found = false;
                while (matches.hasNext() && !job.stop.stop_requested()) {
                    auto key = matches.next().captured(1);
                    if (visited.contains(key) || !book.resources.contains(key)) continue;
                    visited.insert(key);
                    const auto img = loadImage(book.resources.value(key), edge);
                    if (img.isNull() || img.width() < 48 || img.height() < 18) continue;
                    found = true;
                    auto text = run(img, job).text.trimmed();
                    if (text.isEmpty()) continue;
                    if (!result.layer.text.isEmpty()) result.layer.text += QStringLiteral("\n\n");
                    result.layer.text += text;
                    if (result.layer.text.size() >= 4000000) break;
                }
                if (!found) result.skip = true;
            }
        } catch (const BookLoadError &error) {
            result.error = error.message();
            result.fatal = !result.count || result.error.contains(QStringLiteral("模型"));
        } catch (const std::exception &e) {
            result.error = QString::fromUtf8(e.what()).left(180);
            result.fatal = true;
        } catch (...) {
            result.error = QStringLiteral("此文档无法识别");
            result.fatal = true;
        }
        return result;
    }
};

OcrService::OcrService(LibraryModel *owner) : QObject(owner), m_library(owner), m_worker(std::make_unique<Worker>())
{
    m_executor = new QObject;
    m_executor->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("MoRead-OCR"));
    connect(&m_thread, &QThread::finished, m_executor, &QObject::deleteLater);
    m_release.setSingleShot(true);
    m_release.setInterval(45000);
    connect(&m_release, &QTimer::timeout, this, [this] {
        if (m_thread.isRunning()) QMetaObject::invokeMethod(m_executor, [this] { m_worker->reset(); });
    });
}
OcrService::~OcrService()
{
    m_release.stop();
    if (m_active) m_active->stop.request_stop();
    if (!m_thread.isRunning()) m_thread.start();
    QMetaObject::invokeMethod(m_executor, [this] { m_worker->reset(); }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

bool OcrService::available() const { return OcrEngine::available(); }
QVariantMap OcrService::stats() const { return LibraryStore::ocrStats(); }

bool OcrService::scan(const QString &id, int page, bool replace, bool automatic)
{
    if (!available()) { m_status = QStringLiteral("此版本缺少 OCR 模型或运行库"); emit progressChanged(); return false; }
    const auto info = m_library->getBook(id);
    const auto path = info.value(QStringLiteral("filePath")).toString();
    const auto stamp = LibraryStore::ocrRevision(path);
    if (id.isEmpty() || stamp.isEmpty()) return false;
    auto same = [&](const std::shared_ptr<Job> &item) {
        return item && item->id == id && item->request.isEmpty() && !item->stop.stop_requested()
            && ((page == -1 && item->whole) || (page >= 0 && item->page == page && (!replace || item->force)));
    };
    if (same(m_active) || std::any_of(m_queue.cbegin(), m_queue.cend(), same)) return false;
    auto job = std::make_shared<Job>();
    job->path = path;
    job->id = id;
    job->stamp = stamp;
    job->title = info.value(QStringLiteral("title")).toString();
    job->whole = page < 0;
    job->page = qMax(0, page);
    job->force = replace;
    job->automatic = automatic;
    if (!job->whole && !replace && LibraryStore::hasOcrPage(id, stamp, page, false)) {
        if (!automatic) {
            m_status = QStringLiteral("此页已有识别结果，可直接划词或搜索");
            emit progressChanged();
        }
        return false;
    }
    queue(job);
    return true;
}

bool OcrService::enqueueBook(const QString &id, const QString &path, const QString &title)
{
    if (id.isEmpty() || path.isEmpty() || m_wholeBooks.contains(id)) return false;
    auto job = std::make_shared<Job>();
    job->id = id;
    job->path = path;
    job->title = title;
    job->whole = job->automatic = true;
    queue(job);
    return true;
}

bool OcrService::image(const QString &id, const QString &request, const QImage &image)
{
    if (!available() || image.isNull() || request.isEmpty()) return false;
    auto job = std::make_shared<Job>();
    job->request = request;
    job->preview = image;
    job->title = QStringLiteral("选中图像");
    job->id = id;
    queue(job);
    return true;
}

void OcrService::queue(std::shared_ptr<Job> job)
{
    m_release.stop();
    const auto prefs = m_library->preferences();
    job->detail = prefs.value(QStringLiteral("ocrDetail"), 1).toInt();
    job->english = prefs.value(QStringLiteral("ocrEnglish")).toBool();
    if (!busy()) {
        m_done = m_skipped = m_errors = 0;
        m_lastError.clear();
    }
    if (job->whole) { m_wholeBooks.insert(job->id); m_queue.append(job); }
    else {
        if (job->automatic) {
            // Rapidly turning pages must not build an unbounded backlog.
            m_queue.removeIf([&](const auto &item) {
                return !item->whole && item->automatic && item->id == job->id && qAbs(item->page - job->page) > 1;
            });
        }
        m_queue.prepend(job);
    }
    next();
}

void OcrService::cancel()
{
    m_queue.clear();
    m_wholeBooks.clear();
    if (m_active) m_active->stop.request_stop();
    m_status = QStringLiteral("已停止 OCR，已完成的页面仍可使用");
    emit progressChanged();
}

void OcrService::releaseBooks(const QStringList &ids)
{
    const QSet<QString> removed(ids.cbegin(), ids.cend());
    m_wholeBooks.subtract(removed);
    m_queue.removeIf([&](const auto &item) { return removed.contains(item->id); });
    if (m_active && removed.contains(m_active->id)) {
        m_active->stop.request_stop();
        // The reader is about to replace or unlink its source on Windows.
        QMetaObject::invokeMethod(m_executor, [this] { m_worker->releaseDocument(); }, Qt::BlockingQueuedConnection);
    }
}

bool OcrService::clear(const QString &id)
{
    if (id.isEmpty()) cancel();
    else releaseBooks({id});
    if (!LibraryStore::clearOcr(id)) return false;
    m_status = id.isEmpty() ? QStringLiteral("OCR 缓存与识别索引已清理") : QStringLiteral("本书识别结果已清理");
    emit cleared(id);
    emit progressChanged();
    emit m_library->indexChanged();
    return true;
}

void OcrService::next()
{
    if (m_running) return;
    while (!m_queue.isEmpty()) {
        auto job = m_queue.takeFirst();
        // Prepare a whole-library request one book at a time, so starting
        // a scan does not query and retain all cached pages on the UI thread.
        if (job->request.isEmpty() && !job->prepared) {
            if (job->stamp.isEmpty()) job->stamp = LibraryStore::ocrRevision(job->path);
            if (job->stamp.isEmpty() || !LibraryStore::clearOcr(job->id, job->stamp)) {
                if (job->whole) m_wholeBooks.remove(job->id);
                m_lastError = QStringLiteral("无法读取文档或更新识别索引 · ") + job->title;
                ++m_errors;
                continue;
            }
            if (job->whole && !job->force) job->cached = LibraryStore::ocrPages(job->id, job->stamp, false);
            job->prepared = true;
        }
        while (job->whole && job->pages > 0 && !job->force && job->cached.contains(job->page)) { ++job->page; ++m_skipped; }
        if (job->whole && job->pages > 0 && job->page >= job->pages) {
            m_wholeBooks.remove(job->id);
            continue;
        }
        m_active = job;
        m_running = true;
        m_book = job->id;
        m_current = job->page + 1;
        m_count = qMax(0, job->pages);
        m_status = QStringLiteral("识别中 · %1  %2%3").arg(job->title.left(36)).arg(m_current)
            .arg(m_count ? QStringLiteral(" / %1").arg(m_count) : QString());
        emit progressChanged();
        if (!m_thread.isRunning()) m_thread.start(QThread::LowPriority);
        QMetaObject::invokeMethod(m_executor, [this, job] {
            const auto result = m_worker->part(*job);
            if (!job->whole || job->stop.stop_requested() || result.fatal || job->page + 1 >= result.count)
                m_worker->releaseDocument();
            QMetaObject::invokeMethod(this, [this, job, result] { complete(job, result); }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
        return;
    }
    m_book.clear();
    if (m_thread.isRunning()) QMetaObject::invokeMethod(m_executor, [this] { m_worker->releaseDocument(); });
    m_current = m_count = 0;
    if (!m_lastError.isEmpty())
        m_status = QStringLiteral("识别 %1 页 · 跳过 %2 页 · %3 项未完成 · %4").arg(m_done).arg(m_skipped).arg(m_errors).arg(m_lastError);
    else if (!m_status.startsWith(QStringLiteral("已停止")) && !m_status.contains(QStringLiteral("已清理")))
        m_status = QStringLiteral("已识别 %1 页或图片 · 已有文字、缓存或无文字 %2 页").arg(m_done).arg(m_skipped);
    m_release.start();
    emit progressChanged();
    emit m_library->indexChanged();
    emit finished();
}

void OcrService::complete(const std::shared_ptr<Job> &job, const Result &result)
{
    m_active.reset();
    m_running = false;
    if (job->stop.stop_requested()) { next(); return; }
    const bool preview = !job->request.isEmpty();
    bool fatal = result.fatal;
    auto error = result.error;
    if (!preview && job->stamp != LibraryStore::ocrRevision(job->path)) {
        error = QStringLiteral("源文件已变更，未写入旧的识别结果");
        fatal = true;
    }
    if (preview) emit previewReady(job->request, result.layer.text, error);
    else if (error.isEmpty() && !result.skip) {
        if (job->force && result.layer.text.trimmed().isEmpty()
            && LibraryStore::hasOcrPage(job->id, job->stamp, job->page)) {
            error = QStringLiteral("本次未识别到文字，已保留上次结果");
        } else if (!LibraryStore::storeOcr(job->id, job->stamp, job->page, result.layer)) {
            error = QStringLiteral("无法保存 OCR 文字层，图书可能已移除");
            fatal = true;
        } else {
            for (auto &queued : m_queue) if (queued->id == job->id && queued->whole) queued->cached.insert(job->page);
            emit recognized(job->id, job->page, !result.layer.text.trimmed().isEmpty(), job->automatic || job->whole);
        }
    }
    if (!error.isEmpty()) { ++m_errors; m_lastError = error; }
    else if (result.skip || result.layer.text.trimmed().isEmpty()) ++m_skipped;
    else ++m_done;
    job->pages = result.count;
    if (job->whole && !fatal && ++job->page < result.count) {
        int at = 0;
        while (at < m_queue.size() && !m_queue.at(at)->whole) ++at;
        m_queue.insert(at, job);
    } else if (job->whole) m_wholeBooks.remove(job->id);
    next();
}
} // namespace mread
