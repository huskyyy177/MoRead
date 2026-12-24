#include "ReaderEngine.h"
#include "OcrService.h"
#include "OcrEngine.h"
#include "PdfWorkspace.h"
#include "ReaderDocument_p.h"
#include <QPdfDocument>
#include <QTextBlock>
#include <QUuid>

namespace mread {

int ReaderEngine::ocrPage() const { return fixedLayout() ? m_currentPage : m_currentChapter; }
bool ReaderEngine::ocrHere() const { return m_ocrPages.contains(ocrPage()); }

bool ReaderEngine::ocrSupported() const
{
    if (!m_library || !m_book || m_book->protectedComic || m_bookId.isEmpty() || m_pdfPasswordRequired || !m_library->ocrService()->available()) return false;
    if (m_book->isPdf) {
        if (!m_nativePdf) return false;
        const auto meta = m_nativePdf->properties();
        return meta.value(QStringLiteral("canCopy")).toBool() && !meta.value(QStringLiteral("encrypted")).toBool();
    }
    return m_book->fixedLayout || !m_book->resources.isEmpty();
}

void ReaderEngine::setupOcr()
{
    connect(this, &ReaderEngine::bookChanged, this, &ReaderEngine::loadOcr);
    m_ocrTimer.setSingleShot(true);
    m_ocrTimer.setInterval(650);
    connect(&m_ocrTimer, &QTimer::timeout, this, &ReaderEngine::autoRecognize);
    connect(this, &ReaderEngine::currentPageChanged, this, [this] {
        emit ocrChanged();
        if (m_book && (!ocrHere() || (fixedLayout() && spreadStep() > 1))) m_ocrTimer.start();
    });
    if (!m_library) return;
    auto *service = m_library->ocrService();
    connect(service, &OcrService::recognized, this, [this](const QString &id, int page, bool found, bool automatic) {
        if (!m_book || id != m_bookId || m_ocrStamp != LibraryStore::ocrRevision(m_book->sourcePath)) return;
        if (found) m_ocrPages.insert(page);
        else m_ocrPages.remove(page);
        m_ocrCache.remove(page);
        if (found && !m_searchQuery.trimmed().isEmpty()) m_ocrSearchPending = true;
        if (m_checkedTextPage == page) m_checkedTextPage = m_emptyPageNotice = -1;
        if (m_pdfSelPage == page && !hasSelection()) clearSelectionInternal();
        emit ocrChanged();
        if (page == ocrPage() && !automatic && !m_library->ocrService()->count()) {
            if (!found) emit notice(QStringLiteral("本页未识别出文字，可尝试更高精度或框选文字区域"));
            else if (!fixedLayout()) emit ocrPreview(pageWords(page).text, QStringLiteral("本节图片文字"));
            else emit notice(QStringLiteral("文字层已就绪，可以划词、复制、搜索或标注"));
        }
        emit presentationChanged();
    });
    connect(service, &OcrService::previewReady, this, [this](const QString &key, const QString &text, const QString &error) {
        if (m_ocrRequest != key) return;
        m_ocrRequest.clear();
        if (!error.isEmpty()) emit notice(error);
        else if (text.trimmed().isEmpty()) emit notice(QStringLiteral("未找到文字，请框选更清晰的区域"));
        else emit ocrPreview(text, QStringLiteral("图片文字"));
    });
    connect(service, &OcrService::cleared, this, [this](const QString &id) {
        if (!id.isEmpty() && id != m_bookId) return;
        if (m_pdfSelPage >= 0 && m_ocrPages.contains(m_pdfSelPage)) clearSelection();
        m_ocrCache.clear();
        m_ocrPages.clear();
        m_ocrTimer.stop();
        m_checkedTextPage = m_emptyPageNotice = -1;
        emit ocrChanged();
        if (!m_searchQuery.trimmed().isEmpty()) runSearch();
    });
    connect(service, &OcrService::finished, this, [this] {
        if (m_ocrSearchPending && m_book && !m_searchQuery.trimmed().isEmpty()) runSearch();
        m_ocrSearchPending = false;
    });
    connect(m_library, &LibraryModel::preferenceChanged, this, [this](const QString &name) {
        if (name == u"ocrAuto" && m_book) m_ocrTimer.start();
    });
}

void ReaderEngine::loadOcr()
{
    m_ocrTimer.stop();
    m_ocrRequest.clear();
    m_ocrSearchPending = false;
    m_ocrCache.clear();
    m_ocrPages.clear();
    m_ocrStamp.clear();
    if (ocrSupported()) {
        m_ocrStamp = LibraryStore::ocrRevision(m_book->sourcePath);
        m_ocrPages = LibraryStore::ocrPages(m_bookId, m_ocrStamp);
        if (!ocrHere() || (fixedLayout() && spreadStep() > 1)) m_ocrTimer.start();
    }
    emit ocrChanged();
}

WordLayer ReaderEngine::pageWords(int page) const
{
    if (!m_book || page < 0) return {};
    if (!m_ocrPages.contains(page)) return m_book->wordPage ? m_book->wordPage(page) : WordLayer{};
    if (const auto *cached = m_ocrCache.object(page)) return *cached;
    const auto layer = LibraryStore::ocrLayer(m_bookId, m_ocrStamp, page);
    m_ocrCache.insert(page, new WordLayer(layer));
    return layer;
}

QString ReaderEngine::fixedText(int page) const
{
    if (!m_book || page < 0) return {};
    if (m_ocrPages.contains(page) || m_book->wordPage) return pageWords(page).text;
    if (m_pdf && page < m_pdf->pageCount()) return m_pdf->getAllText(page).text();
    return {};
}

void ReaderEngine::autoRecognize()
{
    if (!ocrSupported() || !m_library->preferences().value(QStringLiteral("ocrAuto")).toBool()
        || m_cachePaused || m_loading) return;
    if (!fixedLayout()) {
        if (m_currentChapter >= 0 && m_currentChapter < m_book->chapters.size() && !ocrHere()
            && m_book->chapters.at(m_currentChapter).html.contains(QStringLiteral("mread://img/")))
            m_library->ocrService()->scan(m_bookId, m_currentChapter, false, true);
        return;
    }
    for (int i = m_currentPage; i < qMin(m_totalPages, m_currentPage + spreadStep()); ++i) {
        if (m_ocrPages.contains(i)) continue;
        if (m_pdf && !OcrEngine::needsRecognition(m_pdf->getAllText(i).text())) continue;
        // DjVu and XPS are probed for native text by the background decoder.
        m_library->ocrService()->scan(m_bookId, i, false, true);
    }
}

bool ReaderEngine::recognizePage(bool replace)
{
    if (!ocrSupported()) return false;
    return m_library->ocrService()->scan(m_bookId, ocrPage(), replace);
}
bool ReaderEngine::recognizeBook()
{
    return ocrSupported() && m_library->ocrService()->scan(m_bookId);
}

QString ReaderEngine::recognizedText() const
{
    return ocrHere() ? pageWords(ocrPage()).text : QString();
}

bool ReaderEngine::recognizeSelection()
{
    if (!ocrSupported() || !hasSelection()) return false;
    QImage image;
    if (selectedIsPageArea()) {
        const int page = m_selFixedPage;
        if (m_pdf) {
            const auto dims = m_pdf->pagePointSize(page);
            const auto paper = dims.scaled(3200, 3200, Qt::KeepAspectRatio).toSize();
            if (m_nativePdf) {
                const auto area = QTransform::fromScale(paper.width(), paper.height()).mapRect(m_selFixedRect)
                    .toAlignedRect().intersected(QRect(QPoint(), paper));
                if (!area.isEmpty()) image = m_nativePdf->render(page, paper, 0, area);
            } else image = m_pdf->render(page, paper);
        } else image = comicImage(page);
        if (!m_nativePdf && !image.isNull()) {
            const auto area = QTransform::fromScale(image.width(), image.height()).mapRect(m_selFixedRect)
                .toAlignedRect().intersected(image.rect());
            if (area.isEmpty()) return false;
            image = image.copy(area);
        }
    } else if (m_selIsImage && !fixedLayout() && m_selChapter >= 0 && m_selChapter < int(m_docs.size()) && m_docs[m_selChapter]) {
        auto *doc = m_docs[m_selChapter].get();
        const int a = qMin(m_selAnchor, m_selPos), b = qMax(m_selAnchor, m_selPos);
        for (auto block = doc->findBlock(a); block.isValid() && block.position() < b && image.isNull(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto part = it.fragment();
                if (!part.isValid() || part.position() >= b || part.position() + part.length() <= a || !part.charFormat().isImageFormat()) continue;
                const auto name = part.charFormat().toImageFormat().name();
                image = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
                if (image.isNull()) image.loadFromData(m_book->resources.value(QUrl(name).fileName()));
                if (!image.isNull()) break;
            }
        }
    }
    if (image.isNull()) { emit notice(QStringLiteral("无法取得图像，请重新选择")); return false; }
    m_ocrRequest = QUuid::createUuid().toString(QUuid::Id128);
    return m_library->ocrService()->image(m_bookId, m_ocrRequest, image);
}
} // namespace mread
