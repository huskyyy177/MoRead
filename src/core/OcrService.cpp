#include "core/UiText.h"
#include "OcrService.h"
#include "OcrEngine.h"
#include "OcrStructure.h"
#include "InferenceQueue.h"
#include "LibraryModel.h"
#include "LibraryStore.h"
#include "BookLoader.h"
#include "FixedPage.h"
#include "PdfReadSession.h"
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
    QString request, mode, expected;
    bool gpu = false, quantized = false, layout = false, orient = false, handwriting = false, extract = false;
    QImage preview;
    QSet<int> cached;
    int page = 0, pages = -1, detail = 1, candidates = 8;
    bool whole = false, force = false, automatic = false, english = false, prepared = false;
    std::stop_source stop;
    std::stop_source prefetch{std::nostopstate};
};

struct OcrService::Result {
    WordLayer layer;
    QString error, backend;
    int count = 0;
    bool skip = false, fatal = false;
};

// All parser and inference objects below live on the single OCR worker.
// A book job yields after each page so visible page requests can take priority.
struct OcrService::Worker {
    std::unique_ptr<OcrEngine> engine;
    bool english = false, gpu = false, quantized = false, layout = false, orient = false, handwriting = false;
    QString source;
    BookData book;
    std::unique_ptr<QBuffer> buffer;
    std::unique_ptr<PdfReadSession> pdf;
    int pages = 0;
    QImage prefetched;
    int preparedIndex = -1, preparedDetail = -1;

    void discardPrefetch() {
        prefetched = {};
        preparedIndex = preparedDetail = -1;
        if (engine) engine->discardPreparedPage();
    }

    void releaseDocument() {
        discardPrefetch();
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
            pdf = std::make_unique<PdfReadSession>();
            if (pdf->load(job.path,job.id) != QPdfDocument::Error::None || !pdf->indexable())
                throw BookLoadError(uiTr("受保护或禁止复制的 PDF 不进行 OCR 和索引"));
        } else {
            book = BookLoader::load(job.path);
            if (book.protectedComic) throw BookLoadError(uiTr("加密漫画不进行 OCR 和全文索引"));
            if (!book.fixedPages.isEmpty()) {
                buffer = std::make_unique<QBuffer>();
                buffer->setData(printFixedPages(book));
                buffer->open(QIODevice::ReadOnly);
                pdf = std::make_unique<PdfReadSession>();
                pdf->load(buffer.get());
                if (pdf->status() != QPdfDocument::Status::Ready)
                    throw BookLoadError(uiTr("无法绘制固定版式图书"));
            }
        }
        pages = pdf ? pdf->pageCount() : book.fixedLayout ? int(book.comicPages.size()) : int(book.chapters.size());
        if (pages <= 0) throw BookLoadError(uiTr("此文档没有可识别的页面"));
        source = job.stamp;
    }
    WordLayer run(const QImage &image, const Job &job, const QImage &upcoming = {}) {
        if (image.isNull()) throw BookLoadError(uiTr("此页图像无法解码"));
        if (!engine || english != job.english || gpu != job.gpu || layout != job.layout || orient != job.orient ||
            handwriting != job.handwriting || quantized != job.quantized) {
            engine.reset();
            english = job.english;
            gpu = job.gpu;
            quantized = job.quantized;
            layout = job.layout;
            orient = job.orient;
            handwriting = job.handwriting;
            engine = std::make_unique<OcrEngine>(english, gpu, layout, orient, handwriting, quantized);
        }
        if (!job.request.isEmpty()) {
            WordLayer preview;
            preview.text = engine->analyzeSelection(image, job.mode, job.detail, job.stop.get_token());
            return preview;
        }
        return engine->read(image, job.detail, job.stop.get_token(), upcoming, job.prefetch.get_token(),
                            job.extract && (pdf || book.fixedLayout), job.candidates);
    }

    Result part(const Job &job) {
        Result result;
        try {
            if (!job.request.isEmpty()) {
                discardPrefetch();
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
            if (p < 0 || p >= pages) throw BookLoadError(uiTr("页码超出文档范围"));
            const int edge = job.detail == 0 ? 1400 : job.detail == 2 ? 2700 : 2000;
            if (pdf) {
                const bool prepared = job.whole && preparedIndex == p && preparedDetail == job.detail &&
                    !prefetched.isNull();
                if (!prepared) discardPrefetch();
                if (!prepared && !job.force && !OcrEngine::needsRecognition(*pdf,p)) {
                    result.skip = true;
                    return result;
                }
                // All PDF calls stay on this worker. Only immutable pixels are
                // passed to the detector running alongside line recognition.
                const auto render = [&](int index) {
                    const auto size = pdf->pagePointSize(index).scaled(edge, edge, Qt::KeepAspectRatio).toSize();
                    return size.isEmpty() ? QImage() : pdf->render(index, size);
                };
                const QImage current = prepared ? std::move(prefetched) : render(p);
                preparedIndex = preparedDetail = -1;
                if (current.isNull()) throw BookLoadError(uiTr("此页图像无法解码"));
                const auto canPrefetch = [&] {
                    return job.whole && !job.gpu && job.prefetch.stop_possible() &&
                           !job.stop.stop_requested() && !job.prefetch.stop_requested();
                };
                QImage upcoming;
                if (p + 1 < pages && canPrefetch() && (job.force || !job.cached.contains(p + 1)) &&
                    OcrEngine::pipelineAvailable() && (job.force || OcrEngine::needsRecognition(*pdf,p+1)) &&
                    canPrefetch()) upcoming = render(p+1);
                if (job.stop.stop_requested()) return result;
                result.layer = run(current, job, upcoming);
                if (canPrefetch() && engine->hasPreparedPage()) {
                    prefetched = std::move(upcoming);
                    preparedIndex = p+1;
                    preparedDetail = job.detail;
                } else discardPrefetch();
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
            result.fatal = !result.count || result.error.contains(QStringLiteral("模型")) ||
                result.error.contains(QStringLiteral("model"), Qt::CaseInsensitive);
        } catch (const std::exception &e) {
            result.error = QString::fromUtf8(e.what()).left(180);
            result.fatal = true;
        } catch (...) {
            result.error = uiTr("此文档无法识别");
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
    InferenceQueue::shared().release(this);
}

bool OcrService::gpuAvailable() const { return OcrEngine::directMLAvailable(); }
bool OcrService::supports(const QString &name) const
{
    if (name == u"int8") return OcrEngine::int8Available();
    return (name == u"table" || name == u"formula" || name == u"layout" || name == u"orientation" ||
            name == u"unwarp" || name == u"handwriting")
            && OcrStructure::available(name);
}
void OcrService::checkpoint(const Job &job)
{
    if (!job.whole) return;
    if (!LibraryStore::setPendingOcr(job.id, {{QStringLiteral("page"), job.page},
        {QStringLiteral("stamp"), job.stamp}, {QStringLiteral("detail"), job.detail},
        {QStringLiteral("english"), job.english}, {QStringLiteral("gpu"), job.gpu},
        {QStringLiteral("handwriting"), job.handwriting}, {QStringLiteral("layout"), job.layout},
        {QStringLiteral("int8"), job.quantized}, {QStringLiteral("force"),job.force}, {QStringLiteral("candidates"),job.candidates},
        {QStringLiteral("extract"), job.extract}, {QStringLiteral("orient"), job.orient}}))
        m_lastError = uiTr("无法保存 OCR 队列进度");
}

void OcrService::unqueue(const QString &id)
{
    m_wholeBooks.remove(id);
    LibraryStore::setPendingOcr(id, {});
    if (m_wholeBooks.isEmpty()) m_paused = false;
}

void OcrService::restoreQueue()
{
    if (!available()) return;
    for (const auto &value : LibraryStore::pendingOcr()) {
        const auto entry = value.toMap();
        auto job = std::make_shared<Job>();
        job->id = entry.value(QStringLiteral("id")).toString();
        const auto book = m_library->getBook(job->id);
        job->path = book.value(QStringLiteral("filePath")).toString();
        job->title = book.value(QStringLiteral("title")).toString();
        job->stamp = entry.value(QStringLiteral("stamp")).toString();
        if (job->path.isEmpty() || (!job->stamp.isEmpty() && job->stamp != LibraryStore::ocrRevision(job->path))) {
            LibraryStore::setPendingOcr(job->id, {});
            continue;
        }
        job->whole = true;
        job->page = qBound(0, entry.value(QStringLiteral("page")).toInt(), 10000000);
        job->detail = qBound(0, entry.value(QStringLiteral("detail")).toInt(), 2);
        job->english = entry.value(QStringLiteral("english")).toBool();
        job->handwriting = entry.value(QStringLiteral("handwriting")).toBool() && supports(QStringLiteral("handwriting"));
        job->gpu = entry.value(QStringLiteral("gpu")).toBool();
        job->quantized = entry.value(QStringLiteral("int8")).toBool();
        // A resumed whole-book pass must never replace user corrections.
        job->force = entry.value(QStringLiteral("force")).toBool();
        job->candidates = qBound(0,entry.value(QStringLiteral("candidates"),8).toInt(),256);
        job->layout = entry.value(QStringLiteral("layout")).toBool();
        job->orient = entry.value(QStringLiteral("orient")).toBool();
        job->extract = entry.value(QStringLiteral("extract")).toBool();
        m_wholeBooks.insert(job->id);
        m_queue.append(job);
    }
    if (!m_queue.isEmpty()) setPaused(true);
}

void OcrService::setPaused(bool pause)
{
    if (m_wholeBooks.isEmpty() || pause == m_paused) return;
    m_paused = pause;
    if (pause && m_running) {
        if (m_active) m_active->prefetch.request_stop();
        m_status = uiTr("本页完成后暂停后台识别");
        emit progressChanged();
    } else next();
}

bool OcrService::available() const { return OcrEngine::available(); }
QVariantMap OcrService::stats() const { return LibraryStore::ocrStats(); }

bool OcrService::scan(const QString &id, int page, bool replace, bool automatic)
{
    if (!available()) { m_status = uiTr("此版本缺少 OCR 模型或运行库"); emit progressChanged(); return false; }
    const auto info = m_library->getBook(id);
    const auto path = info.value(QStringLiteral("filePath")).toString();
    const auto stamp = LibraryStore::ocrRevision(path);
    if (id.isEmpty() || stamp.isEmpty()) return false;
    if (page < 0 && m_wholeBooks.contains(id)) {
        if (m_paused && !automatic) { setPaused(false); return true; }
        m_status = uiTr("本书已在识别队列中");
        emit progressChanged();
        return false;
    }
    auto same = [&](const std::shared_ptr<Job> &item) {
        return item && item->id == id && item->request.isEmpty() && !item->stop.stop_requested()
            && ((page == -1 && item->whole) || (page >= 0 && (!item->whole || !m_paused) && item->page == page && (!replace || item->force)));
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
    if (!job->whole && job->force && LibraryStore::hasOcrPage(id, stamp, page, false)) {
        job->expected = LibraryStore::ocrLayer(id, stamp, page).text;
        if (job->expected.isNull()) job->expected = QStringLiteral("");
    }
    job->automatic = automatic;
    if (!job->whole && !replace && LibraryStore::hasOcrPage(id, stamp, page, automatic ? false : true)) {
        if (!automatic) {
            m_status = uiTr("此页已有识别结果，可直接划词或搜索");
            emit progressChanged();
        }
        return false;
    }
    queue(job);
    if (job->whole && !automatic && m_paused) setPaused(false);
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

bool OcrService::image(const QString &id, const QString &request, const QImage &image, const QString &mode)
{
    if (!available() || image.isNull() || request.isEmpty()) return false;
    auto job = std::make_shared<Job>();
    job->request = request;
    job->mode = mode;
    job->preview = image;
    job->title = uiTr("选中图像");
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
    job->handwriting = (job->mode == u"handwriting" || (job->mode.isEmpty() &&
        prefs.value(QStringLiteral("ocrHandwriting")).toBool())) && supports(QStringLiteral("handwriting"));
    if (job->handwriting) job->english = false;
    job->gpu = prefs.value(QStringLiteral("ocrGpu")).toBool();
    job->quantized = !job->gpu && !job->handwriting && prefs.value(QStringLiteral("ocrInt8")).toBool();
    job->layout = prefs.value(QStringLiteral("ocrLayout")).toBool();
    job->candidates = prefs.value(QStringLiteral("ocrCandidates"),8).toInt();
    job->extract = job->layout && prefs.value(QStringLiteral("ocrExtract")).toBool();
    job->orient = prefs.value(QStringLiteral("ocrOrient")).toBool();
    if (!busy()) {
        m_done = m_skipped = m_errors = 0;
        m_lastError.clear();
    }
    if (job->whole) {
        checkpoint(*job);
        m_wholeBooks.insert(job->id);
        m_queue.append(job);
    }
    else {
        if (m_active) m_active->prefetch.request_stop();
        if (job->automatic) {
            // Rapidly turning pages must not build an unbounded backlog.
            m_queue.removeIf([&](const auto &item) {
                return !item->whole && item->automatic && item->id == job->id && qAbs(item->page - job->page) > 1;
            });
        }
        int priority = 0;
        if (job->automatic) {
            while (priority < m_queue.size() && !m_queue.at(priority)->automatic && !m_queue.at(priority)->whole)
                ++priority;
        }
        m_queue.insert(priority, job);
    }
    if (!m_running && !m_paused) m_status = uiTr("已加入本机识别队列");
    next();
    emit progressChanged();
}

void OcrService::cancel()
{
    m_queue.clear();
    for (const auto &id : std::as_const(m_wholeBooks)) LibraryStore::setPendingOcr(id, {});
    m_wholeBooks.clear();
    m_paused = false;
    if (!m_running) InferenceQueue::shared().release(this);
    if (m_active) m_active->stop.request_stop();
    m_status = uiTr("已停止 OCR，已完成的页面仍可使用");
    emit progressChanged();
}

void OcrService::releaseBooks(const QStringList &ids)
{
    const QSet<QString> removed(ids.cbegin(), ids.cend());
    for (const auto &id : removed) if (m_wholeBooks.contains(id)) unqueue(id);
    m_queue.removeIf([&](const auto &item) { return removed.contains(item->id); });
    if (m_active && removed.contains(m_active->id)) {
        m_active->stop.request_stop();
        // The reader is about to replace or unlink its source on Windows.
        QMetaObject::invokeMethod(m_executor, [this] { m_worker->releaseDocument(); }, Qt::BlockingQueuedConnection);
    }
    if (!m_running && m_queue.isEmpty()) InferenceQueue::shared().release(this);
    emit progressChanged();
}

bool OcrService::clear(const QString &id)
{
    if (id.isEmpty()) cancel();
    else releaseBooks({id});
    if (!LibraryStore::clearOcr(id)) return false;
    m_status = id.isEmpty() ? uiTr("OCR 缓存与识别索引已清理") : uiTr("本书识别结果已清理");
    emit cleared(id);
    emit progressChanged();
    emit m_library->indexChanged();
    return true;
}

void OcrService::next(bool granted)
{
    if (m_running) return;
    while (!m_queue.isEmpty()) {
        const auto first = m_queue.first();
        if (m_paused && first->whole) {
            InferenceQueue::shared().release(this);
            m_book = first->id;
            m_current = first->page + 1;
            m_count = qMax(0, first->pages);
            m_status = uiTr("已暂停 · %1 本待处理 · 继续时从第 %2 页开始").arg(m_wholeBooks.size()).arg(m_current);
            if (m_thread.isRunning()) QMetaObject::invokeMethod(m_executor, [this] { m_worker->releaseDocument(); });
            m_release.start();
            emit progressChanged();
            return;
        }
        if (!granted) {
            const auto priority = first->whole ? InferenceQueue::Background
                : first->automatic ? InferenceQueue::Visible : InferenceQueue::Interactive;
            InferenceQueue::shared().schedule(this, priority, [this] { next(true); });
            return;
        }
        m_release.stop();
        auto job = m_queue.takeFirst();
        // Prepare a whole-library request one book at a time, so starting
        // a scan does not query and retain all cached pages on the UI thread.
        if (job->request.isEmpty() && !job->prepared) {
            if (job->stamp.isEmpty()) job->stamp = LibraryStore::ocrRevision(job->path);
            if (job->stamp.isEmpty() || !LibraryStore::clearOcr(job->id, job->stamp)) {
                if (job->whole) unqueue(job->id);
                m_lastError = uiTr("无法读取文档或更新识别索引 · ") + job->title;
                ++m_errors;
                continue;
            }
            if (job->whole && !job->force) job->cached = LibraryStore::ocrPages(job->id, job->stamp, true);
            job->prepared = true;
        }
        while (job->whole && job->pages > 0 && !job->force && job->cached.contains(job->page)) { ++job->page; ++m_skipped; }
        if (job->whole && job->pages > 0 && job->page >= job->pages) {
            unqueue(job->id);
            continue;
        }
        if (job->whole && job->force) {
            job->expected = QString();
            if (LibraryStore::hasOcrPage(job->id, job->stamp, job->page, false)) {
                job->expected = LibraryStore::ocrLayer(job->id,job->stamp,job->page).text;
                if (job->expected.isNull()) job->expected = QStringLiteral("");
            }
        }
        m_active = job;
        m_running = true;
        if (job->whole && !job->gpu) job->prefetch = InferenceQueue::shared().beginPrefetch(this);
        m_book = job->id;
        m_current = job->page + 1;
        m_count = qMax(0, job->pages);
        m_status = uiTr("识别中 · %1  %2%3").arg(job->title.left(36)).arg(m_current)
            .arg(m_count ? QStringLiteral(" / %1").arg(m_count) : QString());
        emit progressChanged();
        if (!m_thread.isRunning()) m_thread.start(QThread::LowPriority);
        QMetaObject::invokeMethod(m_executor, [this, job] {
            auto result = m_worker->part(*job);
            if (m_worker->engine) result.backend = m_worker->engine->usingDirectML() ? QStringLiteral("DirectML")
                : m_worker->engine->usingInt8() ? QStringLiteral("CPU · INT8")
                : job->gpu ? uiTr("CPU · DirectML 不可用") : QStringLiteral("CPU");
            if (!job->whole || job->stop.stop_requested() || result.fatal || job->page + 1 >= result.count)
                m_worker->releaseDocument();
            QMetaObject::invokeMethod(this, [this, job, result] { complete(job, result); }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
        return;
    }
    InferenceQueue::shared().release(this);
    m_book.clear();
    if (m_thread.isRunning()) QMetaObject::invokeMethod(m_executor, [this] { m_worker->releaseDocument(); });
    m_current = m_count = 0;
    if (!m_lastError.isEmpty())
        m_status = uiTr("识别 %1 页 · 跳过 %2 页 · %3 项未完成 · %4").arg(m_done).arg(m_skipped).arg(m_errors).arg(m_lastError);
    else if (!m_status.startsWith(uiTr("已停止")) && !m_status.contains(uiTr("已清理")))
        m_status = uiTr("已识别 %1 页或图片 · 已有文字、缓存或无文字 %2 页").arg(m_done).arg(m_skipped);
    m_release.start();
    emit progressChanged();
    emit m_library->indexChanged();
    emit finished();
}

void OcrService::complete(const std::shared_ptr<Job> &job, const Result &result)
{
    InferenceQueue::shared().release(this);
    m_active.reset();
    m_running = false;
    if (!result.backend.isEmpty()) m_backend = result.backend;
    if (job->stop.stop_requested()) { next(); return; }
    const bool preview = !job->request.isEmpty();
    bool fatal = result.fatal;
    auto error = result.error;
    if (!preview && job->stamp != LibraryStore::ocrRevision(job->path)) {
        error = uiTr("源文件已变更，未写入旧的识别结果");
        fatal = true;
    }
    if (preview) emit previewReady(job->request, result.layer.text, error);
    else if (error.isEmpty() && !result.skip) {
        if (job->force && result.layer.text.trimmed().isEmpty()
            && LibraryStore::hasOcrPage(job->id, job->stamp, job->page)) {
            error = uiTr("本次未识别到文字，已保留上次结果");
        } else if (!LibraryStore::storeOcr(job->id, job->stamp, job->page, result.layer, job->expected,
                                          job->expected.isNull(),true)) {
            error = job->force ? uiTr("页面已更改或无法保存，未替换识别结果")
                               : uiTr("无法保存 OCR 文字层，图书可能已移除");
            fatal = !job->whole;
        } else {
            for (auto &queued : m_queue) if (queued->id == job->id && queued->whole && !result.layer.text.trimmed().isEmpty()) queued->cached.insert(job->page);
            const bool found = !result.layer.text.trimmed().isEmpty() ||
                LibraryStore::hasOcrPage(job->id, job->stamp, job->page, true);
            emit recognized(job->id, job->page, found, job->automatic || job->whole);
        }
    }
    if (!error.isEmpty()) { ++m_errors; m_lastError = error; }
    else if (result.skip || result.layer.text.trimmed().isEmpty()) ++m_skipped;
    else ++m_done;
    job->pages = result.count;
    if (job->whole && !fatal && ++job->page < result.count) {
        int at = 0;
        while (at < m_queue.size() && !m_queue.at(at)->whole) ++at;
        checkpoint(*job);
        m_queue.insert(at, job);
    } else if (job->whole) unqueue(job->id);
    next();
}
} // namespace mread
