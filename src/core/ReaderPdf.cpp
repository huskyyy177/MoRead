#include "core/UiText.h"
#include "ReaderEngine.h"
#include "PdfWorkspace.h"
#include "PdfStudio.h"
#include "PdfOrganizer.h"
#include "PdfTrust.h"
#include "PdfSignature.h"
#include "OcrService.h"
#include "OcrEngine.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QPointer>
#include <QMutexLocker>
#include <QPdfBookmarkModel>
#include <QPdfDocument>
#include <QPdfLinkModel>
#include <QPdfSelection>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUrl>
#include <algorithm>

namespace mread {
struct ReaderEngine::PdfRenderState {
    struct Request {
        int page;
        QSize size;
        QRect clip;
        int rotation;
        bool dark;
        bool prefetch;
        QImage image;
    };
    // These queues belong to the GUI thread. Each worker receives a separate
    // copy of a small batch, never a pointer to a live page or Qt PDF object.
    QList<Request> pending, inFlight;
    bool failed = false;
    QString path, book;
    QSet<QString> managed;
    QVariantList layers;
    qint64 modified = 0, bytes = 0;
    std::atomic_bool stopped{false};
    QMutex gate;
    std::unique_ptr<PdfWorkspace> document;
    PdfReadSession::Renderer isolated;

    bool prepare()
    {
        if (isolated) return true;
        if (document) return document->sourceUnchanged();
        const QFileInfo file(path);
        if (file.size() != bytes || file.lastModified().toMSecsSinceEpoch() != modified) return false;
        document = std::make_unique<PdfWorkspace>();
        QString error;
        if (!document->open(path, {}, book, &error, managed)) return false;
        const auto initial = document->layers();
        for (int i = 0; i < layers.size(); ++i) {
            const auto key = QStringLiteral("enabled");
            const bool enabled = layers.at(i).toMap().value(key).toBool();
            if (initial.value(i).toMap().value(key).toBool() != enabled && !document->setLayer(i, enabled)) return false;
        }
        return true;
    }
};

void ReaderEngine::beginPdfFrame() const
{
    if (m_renderState) m_renderState->pending.clear();
}

bool ReaderEngine::queuePdfRender(int page, QSize size, QRect tile, bool prefetch) const
{
    if (!m_library || m_cachePaused || !m_pdf || (!m_nativePdf && !m_pdf->recipientOnly()) || !m_pdf->password().isEmpty()) return false;
    if (!m_renderState) {
        // Edited widgets must be rendered by the live document. Passwords and
        // form data are never copied into worker job payloads.
        if (!m_pdf->edits().isEmpty() || !m_pdf->sourceUnchanged()) return false;
        auto state = std::make_shared<PdfRenderState>();
        state->isolated = m_pdf->isolatedRenderer();
#ifdef MOREAD_READER_SANDBOX
        if (!state->isolated) return false;
#endif
        state->path = m_pdfPath;
        state->book = m_bookId;
        state->managed = LibraryStore::managedPdfIds(m_bookId);
        state->layers = m_pdf->layers();
        const QFileInfo file(m_pdfPath);
        state->bytes = file.size();
        state->modified = file.lastModified().toMSecsSinceEpoch();
        m_renderState = std::move(state);
    }
    if (m_renderState->failed) return false;
    auto &pending = m_renderState->pending;
    const auto &active = m_renderState->inFlight;
    const auto same = [&](const PdfRenderState::Request &r) {
        return r.page == page && r.size == size && r.clip == tile && r.rotation == m_rotation && r.dark == m_pdfDark;
    };
    if (std::any_of(active.cbegin(), active.cend(), same) || std::any_of(pending.cbegin(), pending.cend(), same)) return true;
    pending.append({page, size, tile, m_rotation, m_pdfDark, prefetch, {}});
    return true;
}

void ReaderEngine::dispatchPdfRender() const
{
    const auto state = m_renderState;
    if (!state || state->pending.isEmpty() || state->failed || !state->inFlight.isEmpty()) return;
    const bool prefetch = state->pending.first().prefetch;
    const auto priority = prefetch ? ReadingTasks::Prefetch : ReadingTasks::VisiblePage;
    while (!state->pending.isEmpty() && state->pending.first().prefetch == prefetch && state->inFlight.size() < 4)
        state->inFlight.append(state->pending.takeFirst());
    QPointer<ReaderEngine> owner(const_cast<ReaderEngine *>(this));
    auto *library = m_library;
    library->tasks().submit(priority, [state, batch = state->inFlight, owner, library, prefetch]() mutable {
        bool success = true;
        {
            QMutexLocker lock(&state->gate);
            if (state->stopped) return;
            success = state->prepare();
            for (auto &request : batch) {
                if (!success || state->stopped) break;
                const auto clip = request.clip.isEmpty() ? QRect(QPoint(), request.size) : request.clip;
                request.image = state->isolated ? state->isolated(request.page, request.size, request.rotation, clip)
                                                : state->document->render(request.page, request.size, request.rotation, clip);
                success = !request.image.isNull();
                if (success && request.dark) request.image.invertPixels();
            }
        }
        if (state->stopped) return;
        QMetaObject::invokeMethod(library, [state, owner, success, batch = std::move(batch), prefetch] {
            if (!owner || owner->m_renderState != state || state->stopped) return;
            state->inFlight.clear();
            state->failed = !success;
            for (const auto &request : batch) {
                if (request.image.isNull() || request.rotation != owner->m_rotation || request.dark != owner->m_pdfDark) continue;
                const int appearance = request.rotation + (request.dark ? 1000 : 0);
                if (owner->cachedPdfImage(request.page, request.size, request.clip, appearance).isNull())
                    owner->cachePdfImage(request.page, request.size, request.clip, appearance, request.image);
            }
            if (!prefetch || !state->pending.isEmpty()) emit owner->presentationChanged();
        }, Qt::QueuedConnection);
    });
}

void ReaderEngine::stopPdfRender(bool beforeSave)
{
    auto state = std::move(m_renderState);
    if (!state) return;
    state->stopped = true;
    // On Windows a reader can keep a file locked. Close the background
    // document before an atomic replacement, even if a callback is pending.
    if (beforeSave || state->gate.tryLock()) {
        if (beforeSave) state->gate.lock();
        state->document.reset();
        state->isolated = {};
        state->gate.unlock();
    }
}

QObject *ReaderEngine::pdfOrganizer() const { return m_organizer; }
QObject *ReaderEngine::pdfTrust() const { return m_trust; }

QVariantMap ReaderEngine::redactionSelection() const
{
    if (!m_nativePdf || !m_pdf || !selectedIsPageArea() || m_selFixedPage < 0) return {};
    // Masks use coordinates on the uncropped original, independent of the reader's view.
    const auto size = m_pdf->pagePointSize(m_selFixedPage).scaled(180, 240, Qt::KeepAspectRatio).toSize();
    if (size.isEmpty()) return {};
    const auto thumbnail = m_pdf->render(m_selFixedPage, size);
    QByteArray bytes;
    QBuffer out(&bytes);
    if (!out.open(QIODevice::WriteOnly) || !thumbnail.save(&out, "PNG")) return {};
    return {{QStringLiteral("page"),m_selFixedPage}, {QStringLiteral("rect"),m_selFixedRect},
            {QStringLiteral("thumbnail"),QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.toBase64())}};
}

bool ReaderEngine::processPdf(const QString &operation, const QString &target, const QVariantMap &options)
{
    if (!m_pdf || !m_nativePdf || m_organizer->busy() || m_trust->busy() || !m_nativePdf->sourceUnchanged() ||
        m_nativePdf->hasEdits() || m_pdfPasswordRequired) {
        emit notice(uiTr("请先保存表单，确认文件未发生变化且没有其他任务运行"));
        return false;
    }
    PdfOrganizer::Request job;
    job.operation = operation;
    job.target = target;
    job.source = m_pdfPath;
    job.files = options.value(QStringLiteral("files")).toStringList();
    job.pages = options.value(QStringLiteral("pages")).toString();
    job.group = options.value(QStringLiteral("group"),1).toInt();
    job.turn = options.value(QStringLiteral("turn")).toInt();
    job.dpi = options.value(QStringLiteral("dpi"),180).toInt();
    job.redactions = options.value(QStringLiteral("redactions")).toList();
    job.imagePixels = options.value(QStringLiteral("imagePixels")).toBool();
    job.embedBaseFonts = options.value(QStringLiteral("embedBaseFonts")).toBool();
    job.profile = options.value(QStringLiteral("profile"),QStringLiteral("1b")).toString();
    m_organizer->start(job);
    return true;
}

QObject *ReaderEngine::pdfStudio() const { return m_studio; }

bool ReaderEngine::openPdfStudio(bool trusted)
{
    if (!m_nativePdf || !m_pdf || m_trust->busy() || !m_studio->available()) return false;
    const auto info = m_nativePdf->properties();
    if (m_nativePdf->hasEdits()) {
        emit notice(uiTr("请先保存待写入的表单内容，再打开编辑器。"));
        return false;
    }
    if (!info.value(trusted ? QStringLiteral("canFill") : QStringLiteral("canEdit")).toBool()
        || !m_nativePdf->sourceUnchanged() || !info.value(QStringLiteral("incremental")).toBool()) {
        emit notice(uiTr("此文件限制操作、需要修复或已在外部变更。"));
        return false;
    }
    m_studio->start(m_pdfPath, m_pdf->password(), m_pdf->pageCount(), currentPage(), trusted);
    return true;
}

QVariantMap ReaderEngine::verifyPdfSignature(int page, int number) const
{
    if (!m_pdf || !m_nativePdf || !m_nativePdf->sourceUnchanged())
        return {{QStringLiteral("detail"), uiTr("原件发生变化，请重新打开后再验证")}};
    return PdfSignature::inspect(m_pdfPath, m_pdf->password(), page, number);
}

QString ReaderEngine::signPdf(const QString &destination, int page, int number, const QString &reason,
                              const QString &location, const QString &position,
                              const QString &tsa, bool fetchRevocation)
{
    if (!m_pdf || !m_nativePdf || m_trust->busy() || !m_nativePdf->sourceUnchanged() || m_nativePdf->hasEdits())
        return uiTr("请先保存表单，确认原件未被更改");
    const auto info = m_nativePdf->properties();
    if (info.value(QStringLiteral("unreadable")).toInt() ||
        info.value(QStringLiteral("scanned")).toInt() != m_pdf->pageCount() ||
        (info.value(QStringLiteral("signed")).toBool() && !info.value(QStringLiteral("canAppendSignature")).toBool()))
        return uiTr("此文档无法追加签署");
    const auto path = pdfCopyName(m_pdfPath, destination);
    if (path.isEmpty()) return uiTr("请选择独立的签署副本路径");
    const auto message = PdfSignature::sign(m_pdfPath, m_pdf->password(), m_pdf->pageCount(), path, page,
                                            number, reason, location, position, tsa, fetchRevocation);
    if (message.isEmpty() && m_library) emit m_library->fileCreated(uiTr("已签署 PDF 副本"), path);
    return message;
}

QVariantMap ReaderEngine::pdfInfo() const
{
    QVariantMap info = m_nativePdf ? m_nativePdf->properties() : QVariantMap();
    info.insert(QStringLiteral("available"), bool(m_nativePdf));
    info.insert(QStringLiteral("linked"), m_pdfLinked);
    info.insert(QStringLiteral("error"), m_pdfOpenError);
    if (recipientPdf()) {
        info.insert(QStringLiteral("encrypted"), true);
        info.insert(QStringLiteral("recipient"), true);
        info.insert(QStringLiteral("canCopy"), false);
        info.insert(QStringLiteral("canEdit"), false);
        info.insert(QStringLiteral("isolated"), m_pdf && m_pdf->isolated());
    }
    if (m_nativePdf) {
        const auto &name = QFileInfo(m_pdfPath).completeBaseName();
        info.insert(QStringLiteral("certificates"), PdfSignature::available());
        info.insert(QStringLiteral("suggestedArchiveStamp"), QUrl::fromLocalFile(
            QDir(LibraryStore::exportDir()).filePath(name + uiTr("-归档时间戳.pdf"))));
        info.insert(QStringLiteral("suggestedTrustReport"), QUrl::fromLocalFile(
            QDir(LibraryStore::exportDir()).filePath(name + uiTr("-签名验证.json"))));
        info.insert(QStringLiteral("suggestedSigned"), QUrl::fromLocalFile(
            QDir(LibraryStore::exportDir()).filePath(name + uiTr("-已签署.pdf"))));
        info.insert(QStringLiteral("suggestedEdit"), QUrl::fromLocalFile(
            QDir(LibraryStore::exportDir()).filePath(name + uiTr("-编辑.pdf"))));
        info.insert(QStringLiteral("suggestedOcr"), QUrl::fromLocalFile(
              QDir(LibraryStore::exportDir()).filePath(name + uiTr("-可搜索.pdf"))));
        info.insert(QStringLiteral("suggestedCopy"), QUrl::fromLocalFile(
            QDir(LibraryStore::exportDir()).filePath(name + uiTr("-批注.pdf"))));
    }
    return info;
}

QVariantList ReaderEngine::pdfAssociations() const { return m_nativePdf ? m_nativePdf->associatedObjects() : QVariantList(); }
QVariantList ReaderEngine::embeddedNotes() const { return m_nativePdf ? m_nativePdf->annotations() : QVariantList(); }
QVariantList ReaderEngine::pdfFields() const { return m_nativePdf ? m_nativePdf->fields() : QVariantList(); }
QVariantList ReaderEngine::pdfLayers() const { return m_nativePdf ? m_nativePdf->layers() : QVariantList(); }
QVariantList ReaderEngine::pdfObjects(int page) const { return m_nativePdf ? m_nativePdf->objects(page) : QVariantList(); }

QString ReaderEngine::pdfMarkupText(const QVariantMap &item) const
{
    const int page = item.value(QStringLiteral("page"), -1).toInt();
    if (!m_pdf || !m_nativePdf || page < 0 || page >= m_pdf->pageCount() ||
        !m_nativePdf->properties().value(QStringLiteral("canCopy")).toBool()) return {};
    const auto size = m_pdf->pagePointSize(page);
    const auto regions = item.value(QStringLiteral("regions")).toList();
    QStringList lines;
    for (const auto &v : regions) {
        const auto r = v.toRectF().intersected(QRectF(0, 0, 1, 1));
        if (r.isEmpty()) continue;
        const auto y = r.center().y() * size.height();
        const auto selection = m_pdf->getSelection(page, QPointF(r.left() * size.width(), y),
                                                   QPointF(r.right() * size.width(), y));
        const auto text = selection.text().trimmed();
        if (!text.isEmpty()) lines.append(text);
    }
    return lines.join(QLatin1Char('\n'));
}

bool ReaderEngine::setPdfLayer(int index, bool enabled)
{
    if (!m_nativePdf || !m_nativePdf->setLayer(index, enabled)) {
        emit notice(uiTr("图层状态无法更改"));
        return false;
    }
    stopPdfRender(true);
    m_pdfCropCache.clear();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_thumbCache.clear();
    emit pdfToolsChanged();
    emit viewChanged();
    emit presentationChanged();
    return true;
}

bool ReaderEngine::setPdfField(int page, int number, const QString &value)
{
    QString message;
    if (!m_nativePdf || !m_nativePdf->setField(page, number, value, &message)) {
        emit notice(message.isEmpty() ? uiTr("无法编辑此表单字段") : message);
        return false;
    }
    stopPdfRender(true);
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_thumbCache.clear();
    emit pdfToolsChanged();
    emit presentationChanged();
    return true;
}

void ReaderEngine::locatePdfItem(int page, const QRectF &rect)
{
    if (!m_nativePdf || page < 0 || page >= m_totalPages) return;
    recordHistory();
    goToPage(page);
    if (!rect.isEmpty()) {
        centerOnNormalized(page, rect.center());
        m_fixedHighlightPage = page;
        m_fixedHighlightRects = {rect};
        emit presentationChanged();
    }
}

QString ReaderEngine::savePdf(const QString &path, bool replaceCurrent)
{
    return writePdf(path, replaceCurrent, false);
}

QString ReaderEngine::saveSearchablePdf(const QString &path)
{
    return writePdf(path, false, true);
}

QString ReaderEngine::writePdf(const QString &path, bool replaceCurrent, bool withText)
{
    const auto fail = [this](const QString &message) {
        emit notice(message);
        return QString();
    };
    if (!m_nativePdf || !m_pdf || !m_library || m_pdfPasswordRequired || m_trust->busy())
        return fail(uiTr("当前文档无法写入 PDF"));
    if (!replaceCurrent && path.isEmpty()) return {};
    const auto info = m_nativePdf->properties();
    if (info.value(QStringLiteral("scanned")).toInt() < m_totalPages)
        return fail(uiTr("正在读取内嵌批注，请稍后保存"));
    if (replaceCurrent && info.value(QStringLiteral("signed")).toBool())
        return fail(uiTr("此 PDF 已签名，请另存副本，以保留已签名原件"));
    const auto source = m_pdfPath;
    const auto url = QUrl(path);
    QString dest = replaceCurrent ? source : (url.isLocalFile() ? url.toLocalFile() : path);
    if (!QDir::isAbsolutePath(dest)) return fail(uiTr("请选择本机 PDF 路径"));
    if (!dest.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) dest += QStringLiteral(".pdf");
    const QFileInfo target(dest);
    if (!replaceCurrent && (target == QFileInfo(source) ||
        (target.exists() && target.canonicalFilePath() == QFileInfo(source).canonicalFilePath())))
        return fail(uiTr("副本不能覆盖当前文档，请使用“写回当前 PDF”"));
    if (target.isSymLink() || (target.exists() && !target.isFile()))
        return fail(uiTr("请选择普通 PDF 文件"));
    m_library->refreshIfChanged();
    const auto book = m_library->getBook(m_bookId);
    if (book.isEmpty() || QFileInfo(book.value(QStringLiteral("filePath")).toString()) != QFileInfo(source))
        return fail(uiTr("书库记录已变更，请重新打开图书"));
    QTemporaryDir stage(target.dir().filePath(QStringLiteral(".moread-XXXXXX")));
    if (!stage.isValid()) return fail(uiTr("无法创建临时目录 · ") + stage.errorString());
    const QString stagingPath = stage.filePath(QStringLiteral("review.pdf"));
    QString error;
    QList<AnnotationRecord> localNotes;
    if (!LibraryStore::loadAnnotations(m_bookId, localNotes))
        return fail(uiTr("无法读取书库中的本地标注，已停止保存"));
    QSet<int> embed;
    if (withText) {
        if (replaceCurrent || !ocrSupported() || info.value(QStringLiteral("signed")).toBool()
            || !info.value(QStringLiteral("canEdit")).toBool())
            return fail(uiTr("当前 PDF 不允许添加文字层"));
        for (int page : std::as_const(m_ocrPages)) {
            if (page >= 0 && page < m_totalPages && OcrEngine::needsRecognition(*m_pdf,page))
                embed.insert(page);
        }
        if (embed.isEmpty()) return fail(uiTr("没有已识别的扫描页，已跳过带原生正文的页面"));
    }
    if (!m_nativePdf->writeCopy(stagingPath, localNotes, &error, embed, m_ocrStamp))
        return fail(uiTr("未保存 · ") + error);
    const auto password = m_pdf->password();
    // Reject incomplete output before touching the destination.
    {
        PdfReadSession check;
        if (!password.isEmpty()) check.setPassword(password);
        if (check.load(stagingPath) != QPdfDocument::Error::None || check.pageCount() != m_totalPages)
            return fail(uiTr("新 PDF 无法完整打开，原文件已保留"));
        for (int page : std::as_const(embed)) {
            if (check.getAllText(page).text().trimmed().isEmpty())
                return fail(uiTr("第 %1 页的文字层无法读取，已保留原件").arg(page+1));
        }
    }
    QFile input(stagingPath);
    QSaveFile output(dest);
    output.setDirectWriteFallback(false);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
        return fail(uiTr("无法打开目标文件，请检查目录权限或改存副本"));
    QByteArray buffer(1024 * 256, Qt::Uninitialized);
    while (!input.atEnd()) {
        auto n = input.read(buffer.data(), buffer.size());
        if (n <= 0 || output.write(buffer.constData(), n) != n)
            return fail(uiTr("未能完整保存 PDF，请检查存储空间"));
    }
    input.close();
    if (!m_nativePdf->sourceUnchanged())
        return fail(uiTr("原文件已变更，请重新打开后再保存"));
    const auto edits = m_nativePdf->edits();
    const auto layers = m_nativePdf->layers();
    const bool pending = m_nativePdf->hasEdits();
    if (replaceCurrent) {
        m_library->ocrService()->releaseBooks({m_bookId});
        stopPdfRender(true);
        m_pdfScan.stop();
        m_nativePdf = nullptr;
        m_pdf.reset();
    }
    const bool saved = output.commit();
    if (replaceCurrent) {
        // A review-only incremental update keeps page geometry unchanged.
        // Keep its OCR coordinates and search rows usable across reopen.
        if (saved && !m_ocrStamp.isEmpty()) {
            const auto revision = LibraryStore::ocrRevision(source);
            if (!LibraryStore::retagOcrAfterReview(m_bookId, m_ocrStamp, revision))
                emit notice(uiTr("已保存 PDF，识别缓存未能更新"));
        }
        if (saved && !m_library->updatePdfFile(m_bookId, source))
            emit notice(uiTr("PDF 已写入，书库文件信息未刷新"));
        if (!loadFixedPdf(source, password)) {
            emit presentationChanged();
            return fail(saved ? uiTr("已保存，请重新打开 PDF") : uiTr("未保存，请重新打开文档"));
        }
        // OCR eligibility depends on the permissions of the reopened PDF.
        loadOcr();
        if (m_nativePdf) {
            for (int i = 0; i < layers.size(); ++i)
                m_nativePdf->setLayer(i, layers.at(i).toMap().value(QStringLiteral("enabled")).toBool());
            if (!saved) {
                for (const auto &item : edits) {
                    const auto e = item.toMap();
                    m_nativePdf->setField(e.value(QStringLiteral("page")).toInt(),
                                          e.value(QStringLiteral("number")).toInt(), e.value(QStringLiteral("value")).toString(), &error);
                }
                if (!pending) m_nativePdf->markExported();
            }
        }
        reloadAnnotations();
        emit presentationChanged();
    } else if (saved) {
        m_nativePdf->markExported();
    }
    emit pdfToolsChanged();
    if (!saved) return fail(uiTr("未能替换 PDF，原文件未变更 · ") + output.errorString());
    emit m_library->fileCreated(withText ? uiTr("已保存可搜索 PDF · %1 页文字层").arg(embed.size())
                                   : replaceCurrent ? uiTr("已写回 PDF") : uiTr("已保存 PDF 副本"), dest);
    return dest;
}
} // namespace mread
