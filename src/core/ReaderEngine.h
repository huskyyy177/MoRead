#pragma once

#include "BookData.h"
#include "LibraryModel.h"
#include "Locator.h"
#include "PageLayers.h"

#include <QPointF>
#include <QPolygonF>
#include "PdfReadSession.h"
#include <QRectF>
#include <QTransform>
#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QCache>
#include <QList>
#include <QObject>
#include <QSizeF>
#include <QTimer>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>
#include <memory>
#include <vector>
#include <thread>

class QPainter;
class QBuffer;
class QTextDocument;

namespace mread {

class BookTextDocument;
class PdfWorkspace;
class PdfStudio;
class PdfOrganizer;
class PdfTrust;
class DocumentInspector;
class PublicationView;
class TranslationClient;
struct ThemeSpec;

class ReaderEngine : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString bookId READ bookId NOTIFY bookChanged)
    Q_PROPERTY(bool hasBook READ hasBook NOTIFY bookChanged)
    Q_PROPERTY(bool isPdf READ isPdf NOTIFY bookChanged)
    Q_PROPERTY(bool hasFixedText READ hasFixedText NOTIFY ocrChanged)
    Q_PROPERTY(bool ocrSupported READ ocrSupported NOTIFY ocrChanged)
    Q_PROPERTY(bool ocrHere READ ocrHere NOTIFY ocrChanged)
    Q_PROPERTY(bool exportingOcr READ exportingOcr NOTIFY ocrChanged)
    Q_PROPERTY(int ocrCount READ ocrCount NOTIFY ocrChanged)
    Q_PROPERTY(bool comic READ comic NOTIFY bookChanged)
    Q_PROPERTY(bool stripMode READ stripMode WRITE setStripMode NOTIFY viewChanged)
    Q_PROPERTY(bool rightToLeftPages READ rightToLeftPages WRITE setRightToLeftPages NOTIFY viewChanged)
    Q_PROPERTY(QVariantList pdfAssociations READ pdfAssociations NOTIFY pdfToolsChanged)
    Q_PROPERTY(QObject *publication READ publication CONSTANT)
    Q_PROPERTY(QObject *pdfOrganizer READ pdfOrganizer CONSTANT)
    Q_PROPERTY(QObject *pdfTrust READ pdfTrust CONSTANT)
    Q_PROPERTY(QObject *inspector READ inspector CONSTANT)
    Q_PROPERTY(QObject *pdfStudio READ pdfStudio CONSTANT)
    Q_PROPERTY(QVariantMap pdfInfo READ pdfInfo NOTIFY pdfToolsChanged)
    Q_PROPERTY(QVariantList embeddedNotes READ embeddedNotes NOTIFY pdfToolsChanged)
    Q_PROPERTY(QVariantList pdfFields READ pdfFields NOTIFY pdfToolsChanged)
    Q_PROPERTY(QVariantList pdfLayers READ pdfLayers NOTIFY pdfToolsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorChanged)
    Q_PROPERTY(QString title READ title NOTIFY bookChanged)
    Q_PROPERTY(QString accessiblePageText READ pageSpeechText NOTIFY currentPageChanged)
    Q_PROPERTY(QString author READ author NOTIFY bookChanged)
    Q_PROPERTY(QString formatLabel READ formatLabel NOTIFY bookChanged)
    Q_PROPERTY(bool fixedLayout READ fixedLayout NOTIFY bookChanged)
    Q_PROPERTY(bool paginating READ paginating NOTIFY paginationChanged)
    Q_PROPERTY(int totalPages READ totalPages NOTIFY totalPagesChanged)
    Q_PROPERTY(int currentPage READ currentPage NOTIFY currentPageChanged)
    Q_PROPERTY(int spreadStep READ spreadStep NOTIFY viewChanged)
    Q_PROPERTY(bool activeDual READ activeDual NOTIFY viewChanged)
    Q_PROPERTY(int currentChapter READ currentChapter NOTIFY currentPageChanged)
    Q_PROPERTY(QString currentChapterTitle READ currentChapterTitle NOTIFY currentPageChanged)
    Q_PROPERTY(int chapterPage READ chapterPage NOTIFY currentPageChanged)
    Q_PROPERTY(int chapterPageCount READ chapterPageCount NOTIFY currentPageChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY currentPageChanged)
    Q_PROPERTY(int progressPercent READ progressPercent NOTIFY currentPageChanged)
    Q_PROPERTY(QString locationText READ locationText NOTIFY currentPageChanged)
    Q_PROPERTY(QString timeLeftText READ timeLeftText NOTIFY currentPageChanged)

    Q_PROPERTY(QString writingMode READ writingMode WRITE setWritingMode NOTIFY settingsChanged)
    Q_PROPERTY(QString customCss READ customCss WRITE setCustomCss NOTIFY settingsChanged)
    Q_PROPERTY(QString extensionStyle READ extensionStyle NOTIFY settingsChanged)
    Q_PROPERTY(int fontSize READ fontSize WRITE setFontSize NOTIFY settingsChanged)
    Q_PROPERTY(qreal lineHeight READ lineHeight WRITE setLineHeight NOTIFY settingsChanged)
    Q_PROPERTY(int marginLevel READ marginLevel WRITE setMarginLevel NOTIFY settingsChanged)
    Q_PROPERTY(QString fontChoice READ fontChoice WRITE setFontChoice NOTIFY settingsChanged)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(bool dualPage READ dualPage WRITE setDualPage NOTIFY settingsChanged)
    Q_PROPERTY(bool pageAnimation READ pageAnimation WRITE setPageAnimation NOTIFY settingsChanged)
    Q_PROPERTY(int zoomPercent READ zoomPercent NOTIFY zoomChanged)
    Q_PROPERTY(QVariantMap themeColors READ themeColors NOTIFY themeChanged)
    Q_PROPERTY(QVariantList themeList READ themeList NOTIFY themeChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedText READ selectedText NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedIsImage READ selectedIsImage NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedIsPageArea READ selectedIsPageArea NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList annotations READ annotationsVariant NOTIFY annotationsChanged)
    Q_PROPERTY(int annotationCount READ annotationCount NOTIFY annotationsChanged)
    Q_PROPERTY(bool penMode READ penMode WRITE setPenMode NOTIFY penModeChanged)
    Q_PROPERTY(int penWidth READ penWidth WRITE setPenWidth NOTIFY penSettingsChanged)
    Q_PROPERTY(QString penColor READ penColor WRITE setPenColor NOTIFY penSettingsChanged)
    Q_PROPERTY(int inkCountOnPage READ inkCountOnPage NOTIFY inkStateChanged)
    Q_PROPERTY(bool canUndoInk READ canUndoInk NOTIFY inkStateChanged)
    Q_PROPERTY(bool canPan READ canPan NOTIFY zoomChanged)
    Q_PROPERTY(qreal panX READ panX NOTIFY zoomChanged)
    Q_PROPERTY(qreal panY READ panY NOTIFY zoomChanged)
    Q_PROPERTY(qreal panMaxX READ panMaxX NOTIFY zoomChanged)
    Q_PROPERTY(qreal panMaxY READ panMaxY NOTIFY zoomChanged)
    Q_PROPERTY(bool allowNetwork READ allowNetwork WRITE setAllowNetwork NOTIFY networkChanged)
    Q_PROPERTY(bool penEraser READ penEraser WRITE setPenEraser NOTIFY penSettingsChanged)
    Q_PROPERTY(bool fitWidth READ fitWidth WRITE setFitWidth NOTIFY viewChanged)
    Q_PROPERTY(int rotation READ rotation NOTIFY viewChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    Q_PROPERTY(bool continuous READ continuous WRITE setContinuous NOTIFY viewChanged)
    Q_PROPERTY(bool fitHeight READ fitHeight WRITE setFitHeight NOTIFY viewChanged)
    Q_PROPERTY(bool cropMargins READ cropMargins WRITE setCropMargins NOTIFY viewChanged)
    Q_PROPERTY(bool pdfDark READ pdfDark WRITE setPdfDark NOTIFY viewChanged)
    Q_PROPERTY(bool pdfPasswordRequired READ pdfPasswordRequired NOTIFY passwordChanged)
    Q_PROPERTY(bool recipientPdf READ recipientPdf NOTIFY bookChanged)
    Q_PROPERTY(bool recipientBusy READ recipientBusy NOTIFY recipientBusyChanged)
    Q_PROPERTY(QString footnoteText READ footnoteText NOTIFY footnoteChanged)
    Q_PROPERTY(bool footnoteVisible READ footnoteVisible NOTIFY footnoteChanged)
    Q_PROPERTY(bool speaking READ speaking NOTIFY speechChanged)
    Q_PROPERTY(bool focusMode READ focusMode WRITE setFocusMode NOTIFY viewChanged)
    Q_PROPERTY(QVariantList customFonts READ customFonts NOTIFY fontsChanged)
    Q_PROPERTY(bool bookFontsOffered READ bookFontsOffered NOTIFY fontsChanged)
    Q_PROPERTY(QVariantList shortcutList READ shortcutList NOTIFY shortcutsChanged)
    Q_PROPERTY(bool lookupSuccess READ lookupSuccess NOTIFY lookupChanged)
    Q_PROPERTY(QString lookupStatus READ lookupStatus NOTIFY lookupChanged)
    Q_PROPERTY(QString lookupQuery READ lookupQuery NOTIFY lookupChanged)
    Q_PROPERTY(QString lookupResult READ lookupResult NOTIFY lookupChanged)
    Q_PROPERTY(bool lookupLoading READ lookupLoading NOTIFY lookupChanged)
    Q_PROPERTY(bool lookupVisible READ lookupVisible NOTIFY lookupChanged)

    Q_PROPERTY(bool bookmarked READ isCurrentPageBookmarked NOTIFY bookmarksChanged)
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY bookmarksChanged)
    Q_PROPERTY(QVariantList toc READ toc NOTIFY tocChanged)
    Q_PROPERTY(int searchCount READ searchCount NOTIFY searchChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY searchChanged)
    Q_PROPERTY(int searchPercent READ searchPercent NOTIFY searchChanged)
    Q_PROPERTY(bool moreSearchResults READ moreSearchResults NOTIFY searchChanged)
    Q_PROPERTY(QVariantList searchResults READ searchResults NOTIFY searchChanged)
    Q_PROPERTY(int currentSearchIndex READ currentSearchIndex NOTIFY searchChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery NOTIFY searchChanged)

public:
    explicit ReaderEngine(LibraryModel *library, QObject *parent = nullptr);
    QObject *inspector() const;
    ~ReaderEngine() override;
    bool hasFixedText() const { return (isPdf() && !recipientPdf()) || (m_book && (m_book->wordPage || !m_book->fixedPages.isEmpty()
                                                    || (m_book->fixedLayout && !m_ocrPages.isEmpty()))); }
    bool ocrSupported() const;
    bool ocrHere() const;
    bool exportingOcr() const { return m_exportingOcr; }
    Q_INVOKABLE void cancelStructuredOcr() { m_ocrExport.request_stop(); }
    int ocrCount() const { return m_ocrPages.size(); }
    Q_INVOKABLE bool recognizePage(bool replace = false);
    Q_INVOKABLE bool recognizeBook(bool force = false);
    Q_INVOKABLE QVariantMap ocrVersion(int page, qint64 version) const;
    Q_INVOKABLE bool restoreOcrVersion(int page, qint64 version, const QString &before);
    Q_INVOKABLE QString ocrProofImage(int page);
    Q_INVOKABLE bool recognizeSelection(const QString &mode = {});
    Q_INVOKABLE bool recognizeOcrBlock(int page, int index, const QString &mode);
    Q_INVOKABLE QVariantMap ocrAnalysis() const;
    Q_INVOKABLE bool correctOcr(int page, const QString &before, const QString &replacement);
    Q_INVOKABLE QString recognizedText() const;
    Q_INVOKABLE bool exportStructuredOcr(const QString &target);
    bool isPdf() const { return m_book && m_book->isPdf; }
    Q_INVOKABLE ReaderEngine *createSession(QObject *owner);
    Q_INVOKABLE void releasePageCache();
    Q_INVOKABLE void resumePageCache();

    QString bookId() const { return m_bookId; }
    bool hasBook() const { return m_book != nullptr; }
    bool loading() const { return m_loading; }
    QString errorMessage() const { return m_errorMessage; }
    QString title() const { return m_title; }
    QString author() const { return m_author; }
    QString formatLabel() const { return m_formatLabel; }
    bool fixedLayout() const { return m_book && m_book->fixedLayout; }
    bool comic() const { return m_book && !m_book->comicPages.isEmpty(); }
    bool stripMode() const { return comic() && m_stripMode; }
    bool rightToLeftPages() const { return m_book && m_rtlPages; }
    bool paginating() const { return m_incremental && m_paginationCursor < int(m_docs.size()); }
    int residentChapters() const { return int(m_resident.size()); }
    int totalPages() const { return m_totalPages; }
    int currentPage() const { return m_currentPage; }
    int spreadStep() const { return m_activeDual ? 2 : 1; }
    bool activeDual() const { return m_activeDual; }
    int currentChapter() const { return m_currentChapter; }
    QString currentChapterTitle() const;
    int chapterPage() const;
    int chapterPageCount() const;
    qreal progress() const;
    int progressPercent() const { return readingPercent(progress()); }
    Q_INVOKABLE int pagePercent(int page) const;
    QString locationText() const;
    QString timeLeftText() const;

    QString writingMode() const { return m_writingMode; }
    QString customCss() const { return m_customCss; }
    Q_INVOKABLE void setWritingMode(const QString &value);
    Q_INVOKABLE void setCustomCss(const QString &css);
    QString extensionStyle() const { return m_styleCommand; }
    void toggleExtensionStyle(const QString &command, const QString &css);
    int selectionPage() const;
    QString selectionChapterTitle() const;
    int fontSize() const { return m_fontSize; }
    qreal lineHeight() const { return m_lineHeight; }
    int marginLevel() const { return m_marginLevel; }
    QString fontChoice() const { return m_fontChoice; }
    QString theme() const { return m_theme; }
    bool dualPage() const { return m_dualPage; }
    bool pageAnimation() const { return m_pageAnimation; }
    int zoomPercent() const;
    bool hasSelection() const;
    QString selectedText() const { return m_selText; }
    bool selectedIsImage() const { return m_selIsImage; }
    bool selectedIsPageArea() const;
    QVariantList annotationsVariant() const { return m_annotationVariants; }
    int annotationCount() const { return static_cast<int>(m_annotations.size()); }
    QVariantMap themeColors() const;
    QVariantList themeList() const;

    bool penMode() const { return m_penMode; }
    Q_INVOKABLE void setPenMode(bool value);
    int penWidth() const { return m_penWidth; }
    Q_INVOKABLE void setPenWidth(int value);
    QString penColor() const { return m_penColor; }
    Q_INVOKABLE void setPenColor(const QString &value);
    int inkCountOnPage() const;
    bool canUndoInk() const;
    bool canPan() const;
    qreal panX() const { return m_panX; }
    qreal panY() const { return m_panY; }
    qreal panMaxX() const;
    qreal panMaxY() const;
    bool allowNetwork() const { return m_allowNetwork; }
    bool penEraser() const { return m_penEraser; }
    bool inkActive() const { return m_inkActive; }
    bool fitWidth() const { return m_fitWidth; }
    Q_INVOKABLE void setFitWidth(bool value);
    int rotation() const { return m_rotation; }
    bool canGoBack() const { return m_historyIndex >= 0; }
    bool canGoForward() const { return m_historyIndex + 1 < m_history.size(); }
    bool continuous() const { return m_continuous || stripMode(); }
    bool scrolling() const { return m_scrolling; }
    Q_INVOKABLE void setReadingActive(bool active);
    bool fitHeight() const { return m_fitHeight; }
    bool cropMargins() const { return m_cropMargins; }
    bool pdfDark() const { return m_pdfDark; }
    bool pdfPasswordRequired() const { return m_pdfPasswordRequired; }
    bool recipientPdf() const { return m_book && m_book->recipientPdf; }
    bool recipientBusy() const { return m_recipientBusy; }
    QString footnoteText() const { return m_footnoteText; }
    bool footnoteVisible() const { return m_footnoteVisible; }
    bool speaking() const { return m_speaking; }
    bool focusMode() const { return m_focusMode; }
    QVariantList customFonts() const;
    QVariantList shortcutList() const;
    bool lookupSuccess() const { return m_lookupSuccess; }
    QString lookupStatus() const { return m_lookupStatus; }
    QString lookupQuery() const { return m_lookupQuery; }
    QString lookupResult() const { return m_lookupResult; }
    bool lookupLoading() const { return m_lookupLoading; }
    bool lookupVisible() const { return m_lookupVisible; }
    QString searchQuery() const { return m_searchQuery; }

    bool isCurrentPageBookmarked() const;
    QVariantList bookmarks() const;
    QVariantList toc() const { return m_tocVariant; }
    int searchCount() const { return static_cast<int>(m_hits.size()); }
    bool searching() const { return m_searching; }
    int searchPercent() const;
    bool moreSearchResults() const { return m_moreHits; }
    QVariantList searchResults() const { return m_searchVariants; }
    int currentSearchIndex() const { return m_currentSearchIndex; }

    Q_INVOKABLE void setFontSize(int value);
    Q_INVOKABLE void setLineHeight(qreal value);
    Q_INVOKABLE void setMarginLevel(int value);
    Q_INVOKABLE void setFontChoice(const QString &value);
    Q_INVOKABLE void setTheme(const QString &value);
    Q_INVOKABLE void setDualPage(bool value);
    Q_INVOKABLE void setPageAnimation(bool value);

    Q_INVOKABLE bool openBook(const QString &bookId);
    Q_INVOKABLE void closeBook();
    Q_INVOKABLE void nextPage();
    Q_INVOKABLE void prevPage();
    Q_INVOKABLE void goToPage(int page);
    Q_INVOKABLE qreal parallelPosition(bool byContent) const;
    Q_INVOKABLE void followParallel(qreal position, bool byContent);
    Q_INVOKABLE void jumpToPage(int page);
    Q_INVOKABLE void goToChapter(int chapter, int localPage = 0);
    Q_INVOKABLE void goToToc(int tocIndex);
    Q_INVOKABLE void goToBookmark(int bookmarkIndex);
    Q_INVOKABLE void goToSearchResult(int resultIndex);
    Q_INVOKABLE void nextSearchResult();
    Q_INVOKABLE void prevSearchResult();
    Q_INVOKABLE void setSearchQuery(const QString &query);
    Q_INVOKABLE void searchFromChapter(const QString &query, int chapter);
    Q_INVOKABLE void loadMoreSearchResults();
    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE bool toggleBookmark();
    Q_INVOKABLE void removeBookmark(int index);
    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomAt(qreal x, qreal y, bool enlarge);
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void resetZoom();
    Q_INVOKABLE void fitPage();
    Q_INVOKABLE void panBy(qreal dx, qreal dy);
    Q_INVOKABLE void setPan(qreal x, qreal y);
    Q_INVOKABLE void setAllowNetwork(bool value);
    Q_INVOKABLE void setPenEraser(bool value);
    Q_INVOKABLE void eraseInkAt(qreal x, qreal y, qreal lastX, qreal lastY);
    void paintActiveInk(QPainter *p, const QRectF &stageRect) const;
    Q_INVOKABLE void rotateClockwise();
    Q_INVOKABLE bool beginSelection(qreal x, qreal y, bool forceBox = false);
    Q_INVOKABLE void updateSelection(qreal x, qreal y);
    Q_INVOKABLE void finishSelection();
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool copySelection();
    Q_INVOKABLE QString textForReading(int side) const;
    Q_INVOKABLE bool selectPageRange(int side, int start, int end);
    Q_INVOKABLE bool beginInk(qreal x, qreal y);
    Q_INVOKABLE void updateInk(qreal x, qreal y);
    Q_INVOKABLE void finishInk();
    Q_INVOKABLE void cancelInk();
    Q_INVOKABLE bool undoInk();
    Q_INVOKABLE int clearInkOnCurrentPage();
    Q_INVOKABLE bool hasLinkAt(qreal x, qreal y);
    Q_INVOKABLE bool activateLinkAt(qreal x, qreal y);
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void goForward();
    Q_INVOKABLE QString addAnnotationFromSelection(const QString &type, const QString &color, const QString &note);
    Q_INVOKABLE void removeAnnotation(const QString &annotationId);
    Q_INVOKABLE bool updateAnnotationNote(const QString &annotationId, const QString &note);
    Q_INVOKABLE bool saveNoteCopy(const QVariantMap &original, const QString &note);
    Q_INVOKABLE void goToAnnotation(const QString &annotationId);
    Q_INVOKABLE void setViewSize(qreal width, qreal height, qreal dpr = 1.0);
    Q_INVOKABLE void resetTypography();
    Q_INVOKABLE void setContinuous(bool value);
    Q_INVOKABLE void setStripMode(bool value);
    Q_INVOKABLE void setRightToLeftPages(bool value);
    Q_INVOKABLE void setFitHeight(bool value);
    Q_INVOKABLE void setCropMargins(bool value);
    Q_INVOKABLE void setPdfDark(bool value);
    Q_INVOKABLE void setFocusMode(bool value);
    Q_INVOKABLE void scrollBy(qreal dy);
    QVariantMap pdfInfo() const;
    QObject *pdfOrganizer() const;
    QObject *pdfTrust() const;
    QObject *publication() const;
    Q_INVOKABLE QVariantMap redactionSelection() const;
    Q_INVOKABLE bool processPdf(const QString &operation, const QString &target, const QVariantMap &options);
    QObject *pdfStudio() const;
    Q_INVOKABLE bool openPdfStudio(bool trusted);
    Q_INVOKABLE QVariantMap verifyPdfSignature(int page, int number) const;
    Q_INVOKABLE QString signPdf(const QString &destination, int page, int number, const QString &reason,
                                const QString &location, const QString &position,
                                const QString &tsa = {}, bool fetchRevocation = false);
    QVariantList pdfAssociations() const;
    QVariantList embeddedNotes() const;
    QVariantList pdfFields() const;
    QVariantList pdfLayers() const;
    Q_INVOKABLE QVariantList pdfObjects(int page) const;
    Q_INVOKABLE bool setPdfLayer(int index, bool enabled);
    Q_INVOKABLE bool setPdfField(int page, int number, const QString &value);
    Q_INVOKABLE void locatePdfItem(int page, const QRectF &rect);
    Q_INVOKABLE QString pdfMarkupText(const QVariantMap &item) const;
    Q_INVOKABLE QString savePdf(const QString &path, bool replaceCurrent);
    Q_INVOKABLE QString saveSearchablePdf(const QString &path);
    Q_INVOKABLE bool unlockPdf(const QString &password);
    Q_INVOKABLE void unlockRecipient(const QUrl &identity, const QString &password);
    Q_INVOKABLE void cancelRecipient();
    Q_INVOKABLE QString pdfThumbnail(int page, int width = 110);
    Q_INVOKABLE void closeFootnote();
    Q_INVOKABLE void importFontFile(const QString &path);
    bool bookFontsOffered() const { return m_book && bool(m_book->trustedFonts); }
    Q_INVOKABLE bool allowCurrentBookFonts();
    Q_INVOKABLE void reloadCustomFonts();
    Q_INVOKABLE QString shortcut(const QString &action, const QString &defaultSequence) const;
    Q_INVOKABLE bool setShortcut(const QString &action, const QString &sequence);
    Q_INVOKABLE void speakSelection();
    Q_INVOKABLE void speakCurrentPage();
    Q_INVOKABLE void stopSpeaking();
    Q_INVOKABLE void lookupText(const QString &text);
    Q_INVOKABLE void lookupOffline(const QString &text);
    Q_INVOKABLE bool localTranslationAvailable() const;
    Q_INVOKABLE void translateLocal(const QString &text);
    Q_INVOKABLE void translateText(const QString &text, bool once = false);
    Q_INVOKABLE qint64 pageCacheBytes() const;
    Q_INVOKABLE int pageCacheLimitMiB() const;
    Q_INVOKABLE void closeLookup();
    Q_INVOKABLE QVariantMap currentLocatorVariant() const;
    Q_INVOKABLE bool goToLocator(const QVariantMap &locator);
    Q_INVOKABLE QString exportAnnotations(const QString &format);

    // Painting entry points used by PageItem.
    void paintStageBackground(QPainter *painter, const QRectF &rect) const;
    void paintSpread(QPainter *painter, const QRectF &stageRect, int firstPage, qreal opacity = 1.0,
                     PageLayers *layers = nullptr) const;

signals:
    void pdfToolsChanged();
    void pdfItemActivated(const QVariantMap &item);
    void paginationChanged();
    void bookChanged();
    void ocrChanged();
    void ocrPreview(const QString &text, const QString &title);
    void loadingChanged();
    void errorChanged();
    void totalPagesChanged();
    void currentPageChanged();
    void pageNavigated();
    void readingScrolled();
    void settingsChanged();
    void themeChanged();
    void viewChanged();
    void bookmarksChanged();
    void tocChanged();
    void searchChanged();
    void presentationChanged();
    void zoomChanged();
    void selectionChanged();
    void annotationsChanged();
    void penModeChanged();
    void penSettingsChanged();
    void inkChanged();
    void inkStateChanged();
    void historyChanged();
    void notice(const QString &text);
    void passwordChanged();
    void recipientBusyChanged();
    void footnoteChanged();
    void speechChanged();
    void fontsChanged();
    void shortcutsChanged();
    void lookupChanged();
    void networkChanged();
    void lookupsUpdated();

private:
    friend class FormatTests;
    friend class PublicationView;
    friend class PdfTrust;
    friend class DocumentInspector;
    qreal progressAt(int page) const;
    struct Highlight {
        bool valid = false;
        int chapter = -1;
        int pos = 0;
        int length = 0;
    };
    struct SearchHit {
        bool imageText = false;
        int chapter = 0;
        int localPage = 0;
        int globalPage = 0;
        int pos = 0;
        int length = 0;
        QString snippet;
        QString chapterTitle;
    };
    struct FlatToc {
        QString title;
        int level = 0;
        int chapter = 0;
        QString anchor;
        int block = 0;
        int fixedPage = 0;
        int globalPage = 0;
    };
    struct PdfCacheItem {
        quint64 serial = 0;
        int page = -1;
        QSize size;
        int rotation = 0;
        QRect clip;
        QImage image;
        qint64 bytes = 0;
    };
    struct DocHit {
        QPointF point;
        int chapter = -1;
        int pos = -1;
        int local = -1;
    };
    struct FixedHit {
        int page = -1;
        QPointF norm; // normalized page coordinates in the unrotated page space
        QRectF target;
    };
    struct NavEntry {
        Locator anchor;
        int chapter = 0;
        qreal ratio = 0.0;
        int page = 0;
    };

    const ThemeSpec &currentTheme() const;
    QString fontCssFamily() const;
    QFont baseFont() const;
    qreal marginScale() const;
    void computeLayoutMetrics(); // updates marginX/top/bottom, contentW/H from stage size
    void scheduleRepaginate(int delayMs);
    void repaginateNow();
    void buildChapterPages(const Locator &anchor);
    bool layoutChapter(int index);
    int measureDocument(int index, BookTextDocument *doc, QVector<int> &starts, QVector<int> &blocks,
                        QVector<QPair<int, int>> &runs, bool allowVertical) const;
    bool splitChapter(int chapter, BookTextDocument *doc);
    bool ensureFragments(int chapter, int localPage);
    bool measureFragment(int chapter, int fragment, bool keep);
    void indexFragments(int chapter);
    BookTextDocument *pageDocument(int chapter, int &localPage, int &offset) const;
    bool ensureWindow(int chapter, int localPage = 0);
    void trimChapters(int center);
    void updatePaginationIndex(bool publish);
    void continuePagination();
    bool loadFixedPdf(const QString &path, const QString &password = {});
    void finishUnlock();
    void buildToc();
    void buildTocVariant();
    int pageForPosition(int chapter, int pos) const;
    using SourceRanges = QList<QPair<int, int>>;
    SourceRanges sourceRangesForPages(int chapter, int first, int last) const;
    int pageForLocator(const Locator &locator) const;
    int bookmarkPage(const QVariantMap &bookmark) const;
    int currentBookmarkIndex() const;
    QString currentPageText(int limit = -1) const;
    QString readingText(int side, QVector<int> *positions) const;
    bool allowsTextCopy() const;
    Locator currentLocation() const;
    int chapterStart(int chapter) const;
    int chapterForGlobalPage(int page) const;
    int localPageForGlobal(int globalPage) const;
    int pageForRatioInChapter(int chapter, qreal ratio) const;
    int pageForBlock(int chapter, int blockOrdinal) const;
    void normalizeCurrentPage();
    void updateCurrentFromGlobal(int page, bool saveState, bool forceEmit = false, const Locator &anchor = {});
    void saveReadingState();
    qreal chapterRatio(int chapter, int localPage) const;
    void setError(const QString &message);
    void clearLoaded();
    void applyThemeToDocuments();
    void runSearch();
    void continueSearch();
    void jumpToHit(int index);
    QString excerptForCurrentPage() const;
    QImage renderPdfCached(int page, const QSize &pixelSize, const QRect &tile = {}) const;
    QImage cachedPdfImage(int page, const QSize &size, const QRect &tile, int appearance) const;
    void cachePdfImage(int page, const QSize &size, const QRect &tile, int appearance, const QImage &image) const;
    struct PdfRenderState;
    void beginPdfFrame() const;
    bool queuePdfRender(int page, QSize size, QRect tile, bool prefetch = false) const;
    void dispatchPdfRender() const;
    void stopPdfRender(bool beforeSave = false);
    bool paintPdfTiles(QPainter *p, int page, const QRectF &target, const QRectF &crop, const QSize &pixelSize,
                       PageLayers *layers = nullptr, const QRectF &slotClip = {}) const;
    QImage renderPdfPage(int page, const QSize &pixelSize) const;
    QImage comicImage(int page) const;
    void paintReflowPaper(QPainter *p, const QRectF &rect) const;
    void paintReflowContent(QPainter *p, const QRectF &slotRect, int globalPage) const;
    void paintFixedContent(QPainter *p, const QRectF &stageRect, int firstPage, PageLayers *layers) const;
    QVariantList buildSearchVariant() const;
    QRectF fixedSlotAvail(const QRectF &stageRect, int slot, int pageSlots) const;
    bool fixedPageRawSize(int page, qreal *pw, qreal *ph) const;
    bool fixedPageSize(int page, qreal *pw, qreal *ph) const;
    QRectF fixedPageTarget(int page, const QRectF &avail) const;
    QRectF fixedPageTargetAt(int page) const;
    int readingSlot(int slot) const { return m_activeDual && rightToLeftPages() ? 1 - slot : slot; }
    qreal stripPageHeight(int page) const;
    QRectF stripPageRect(int page) const;
    QList<QPair<int, QRectF>> stripTiles() const;
    void scrollStrip(qreal pixels);
    qreal restoredScroll(qreal offset) const;
    qreal fixedBaseScale(int page, const QRectF &avail) const;
    QTransform pageNormToTarget(int page, const QRectF &target) const;
    QString textLinkAt(const DocHit &hit) const;
    void goToBlock(int chapter, int block);
    DocHit hitTestDocPoint(const QPointF &pt) const;
    FixedHit hitTestFixedPoint(const QPointF &pt) const;
    QColor annotationColor(const QString &key) const;
    QColor annotationFill(const QString &key) const;
    void clearSelectionInternal();
    void reloadAnnotations();
    void buildAnnotationsVariant();
    void drawFixedAnnotations(QPainter *p, int page, const QRectF &target) const;
    void drawInkStroke(QPainter *p, const QRectF &rect, const QList<QPointF> &pts, qreal stroke, const QColor &color,
                       int fixedPage = -1) const;
    void drawFixedTextRects(QPainter *p, const QTransform &t, const AnnotationRecord &a) const;
    void updateSelectedTextForRange(int endPage = -1);
    void setFixedZoom(qreal zoom);
    void centerOnNormalized(int page, const QPointF &norm);
    bool pdfTextSelectionAt(int page, const QPointF &pagePt, ReadSelection *sel, QPointF *anchor) const;
    bool snapPdfTextPoint(int page, const QPointF &pagePt, ReadSelection *sel, QPointF *anchor) const;
    QList<QPolygonF> pdfSelectionPolygons(const ReadSelection &sel, int page) const;
    QList<QRectF> normalizedRectList(const QList<QPolygonF> &polys) const;
    int inkAnchorLocalPage(const AnnotationRecord &a, int chapter) const;
    bool inkOnVisiblePage(const AnnotationRecord &a) const;
    void clearInkState();
    NavEntry currentHistoryEntry() const;
    void recordHistory();
    void applyHistoryEntry(const NavEntry &e);

    // --- unified locator / settings / typography helpers ---
    Locator buildLocator(int chapter, int pos, const QString &exact, double progression, int page,
                         const QRectF &rect = QRectF()) const;
    QVariantMap currentSettingsMap() const;
    void applySettingsMap(const QVariantMap &m);
    void persistBookSettings();
    void loadBookSettingsForCurrent();
    void preprocessText(BookTextDocument *doc) const;
    QRectF pdfCropRect(int page) const;
    void computePdfCrop(int page, const QImage &rotatedImage) const;
    QTransform pdfRotationTransform() const;
    QRectF rotatedCropRect(int page) const;
    QString pageSpeechText() const;
    void readAloud(const QString &text);
    void prefetchPdfNeighbors();
    void panRange(qreal *maxX, qreal *maxY) const;
    qreal scrollShiftY() const;
    void settleScrollForZoom();
    void resetPan();
    std::optional<QPointF> panFraction() const;
    void restorePan(const std::optional<QPointF> &fraction);
    void removeInkNear(int page, int chapter, int localPage, const QPointF &p0, const QPointF &p1, qreal radius);

    LibraryModel *m_library = nullptr;
    QString m_bookId;
    std::unique_ptr<BookData> m_book;
    QString m_title, m_author, m_formatLabel;
    bool m_loading = false;
    QString m_errorMessage;

    std::unique_ptr<QBuffer> m_fixedBuffer;
    std::unique_ptr<PdfReadSession> m_pdf;
    PdfReadSession *m_nativePdf = nullptr; // Non-owning, available only with native workspace.
    PdfStudio *m_studio = nullptr;
    PdfOrganizer *m_organizer = nullptr;
    PdfTrust *m_trust = nullptr;
    DocumentInspector *m_inspector = nullptr;
    PublicationView *m_publication = nullptr;
    QTimer m_pdfScan;
    QString m_pdfOpenError;
    bool m_pdfLinked = false;
    bool m_cachePaused = false;
    std::vector<std::unique_ptr<BookTextDocument>> m_docs;
    struct FlowFragment {
        int begin = 0;
        int end = 0;
        int page = 0;
        bool measured = false;
        QVector<int> starts;
    };
    QVector<QVector<FlowFragment>> m_fragments;
    int m_fragmentCursor = 0;
    QSet<int> m_resident;
    QVector<bool> m_measured;
    QTimer m_paginationTimer;
    int m_paginationCursor = 0;
    bool m_incremental = false;
    QVector<int> m_chapterPages;
    QVector<int> m_chapterStart;
    QVector<QVector<int>> m_blockPages;
    QVector<QVector<int>> m_pageStarts;
    // Consecutive runs (document position, visual page) for non-monotone layouts.
    QVector<QVector<QPair<int, int>>> m_pageRuns;

    // View / layout metrics
    QSizeF m_stageSize;
    qreal m_dpr = 1.0;
    qreal m_marginX = 48.0;
    qreal m_marginTop = 40.0;
    qreal m_marginBottom = 40.0;
    qreal m_contentW = 500.0;
    qreal m_contentH = 600.0;
    bool m_geometryValid = false;
    bool m_dualPage = false;
    bool m_activeDual = false;

    // Typography settings
    QString m_writingMode = QStringLiteral("auto");
    QString m_customCss;
    QString m_styleCommand;
    QString m_extensionCss;
    int m_fontSize = 19;
    qreal m_lineHeight = 1.72;
    int m_marginLevel = 1;
    QString m_fontChoice = QStringLiteral("serif");
    QString m_theme = QStringLiteral("paper");
    bool m_pageAnimation = true;
    qreal m_fixedZoom = 1.0;
    qreal m_panX = 0.0;
    qreal m_panY = 0.0;
    bool m_fitWidth = false;
    int m_rotation = 0; // 0 / 90 / 180 / 270 (clockwise)
    bool m_fitHeight = false;
    bool m_cropMargins = false;
    bool m_pdfDark = false;
    bool m_continuous = false;
    bool m_stripMode = false;
    bool m_rtlPages = false;
    bool m_focusMode = false;
    bool m_allowNetwork = false;
    bool m_penEraser = false;
    qreal m_scrollOffset = 0.0;
    bool m_scrolling = false;
    QString m_pdfPath;
    bool m_pdfPasswordRequired = false;
    bool m_recipientBusy = false;
    std::jthread m_recipientWork;
    mutable QHash<int, QRectF> m_pdfCropCache;
    QHash<QString, QString> m_thumbCache;
    QString m_footnoteText;
    bool m_footnoteVisible = false;
    bool m_speaking = false;
    QObject *m_ttsProcess = nullptr;
    qint64 pdfCacheLimit() const;
    void clearPageCache();
    void lookup(const QString &text, bool localOnly, bool forceTranslation, bool once);
    TranslationClient *m_translator = nullptr;
    bool m_lookupSuccess = false;
    QString m_lookupStatus;
    QString m_lookupQuery;
    QString m_lookupResult;
    bool m_lookupLoading = false;
    bool m_lookupVisible = false;
    QList<int> m_customFontIds;
    QList<int> m_publicationFontIds;
    QStringList m_customFontFamilies;
    QHash<QString, QString> m_customFontFiles;

    // Pen (freehand ink)
    bool m_penMode = false;
    int m_penWidth = 1; // 0 thin, 1 medium, 2 thick
    QString m_penColor = QStringLiteral("blue");
    bool m_inkActive = false;
    int m_inkFixedPage = -1;
    int m_inkChapter = -1;
    int m_inkLocal = -1;
    int m_inkAnchorPos = -1;
    int m_inkSlot = 0;
    QList<QPointF> m_inkPoints;

    // Text / area selection
    bool m_selActive = false;
    int m_selChapter = -1;
    int m_selAnchor = 0;
    int m_selPos = 0;
    int m_selStartPage = -1;
    SourceRanges m_selSourceRanges;
    bool m_selIsImage = false;
    int m_selFixedPage = -1;
    QPointF m_selFixedAnchor;
    QRectF m_selFixedRect;
    int m_pdfSelPage = -1;
    void setupOcr();
    QString writePdf(const QString &path, bool replaceCurrent, bool withText);
    void loadOcr();
    void autoRecognize();
    WordLayer pageWords(int page) const;
    QString fixedText(int page) const;
    int ocrPage() const;
    QImage ocrArea(int page, const QRectF &box);
    bool analyzeImage(const QImage &image, const QString &mode);
    QString m_ocrStamp, m_ocrRequest, m_ocrMode;
    QSet<int> m_ocrPages;
    mutable QCache<int, WordLayer> m_ocrCache{8};
    QTimer m_ocrTimer;
    bool m_exportingOcr = false;
    std::jthread m_ocrExport;
    bool m_ocrSearchPending = false;
    int m_checkedTextPage = -1;
    int m_emptyPageNotice = -1;
    bool m_pageHasText = false;
    QPointF m_pdfSelAnchorPt;
    QList<QPolygonF> m_pdfSelPolys; // normalized to the unrotated page
    QString m_selText;

    // Fixed-layout search highlight
    int m_fixedHighlightPage = -1;
    QList<QRectF> m_fixedHighlightRects;

    // Navigation history
    QList<NavEntry> m_history;
    int m_historyIndex = -1;

    // Annotations
    QList<AnnotationRecord> m_annotations;
    QVariantList m_annotationVariants;

    // Reading state
    int m_totalPages = 0;
    int m_currentPage = 0;
    int m_currentChapter = 0;
    bool m_pendingLocationRestore = false;
    int m_savedChapter = 0;
    qreal m_savedRatio = 0.0;
    Locator m_anchor;
    QVariantMap m_defaultSettings;
    QTimer m_scrollSaveTimer;
    QElapsedTimer m_readTimer;
    qint64 m_readMilliseconds = 0;

    // TOC
    QList<FlatToc> m_toc;
    QVariantList m_tocVariant;

    // Search
    QString m_searchQuery;
    QString m_searchNeedle;
    QTimer m_searchTimer;
    int m_searchCursor = 0;
    bool m_searchHeading = true;
    qsizetype m_searchOffset = 0;
    QList<SearchHit> m_hits;
    QVariantList m_searchVariants;
    int m_currentSearchIndex = -1;
    bool m_searching = false;
    bool m_moreHits = false;
    int m_preferredChapter = -1;
    int m_searchLimit = 200;
    Highlight m_highlight;

    // Timers / cache
    QTimer m_resizeTimer;
    bool m_resizePending = false;
    mutable QList<PdfCacheItem> m_pdfCache;
    mutable std::shared_ptr<PdfRenderState> m_renderState;
    mutable qint64 m_pdfCacheBytes = 0;
    mutable QCache<int, QImage> m_comicCache{96 * 1024}; // KiB, least recently used first
    mutable QHash<int, QSize> m_comicSizes;
    mutable QMap<int, quint64> m_comicSerials;

    // Current-document state that must survive repagination
    QSizeF m_paginatedContentSize;
    bool m_paginatedDual = false;
};

} // namespace mread
