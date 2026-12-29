#include "core/UiText.h"
#include "ReaderEngine.h"
#include "AnnotationColors.h"
#include "AnnotationGeometry.h"
#include "BookLoader.h"
#include "PdfWorkspace.h"
#include "PdfStudio.h"
#include "PdfOrganizer.h"
#include "PdfTrust.h"
#include "DocumentInspector.h"
#include "PublicationView.h"
#ifdef Q_OS_WIN
#include <qt_windows.h>
#undef small
#elif defined(Q_OS_UNIX)
#include <unistd.h>
#endif
#include "LibraryStore.h"
#include "LocalExtensions.h"
#include "TextUtils.h"
#include "ReaderDocument_p.h"
#include "PublicationFlow.h"
#include "CssLite.h"
#include "FixedPage.h"
#include "ZipArchive.h"

#include <QAbstractTextDocumentLayout>
#include <QAccessible>
#include <QWindow>
#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLinearGradient>
#include <QMimeData>
#include "TranslationClient.h"
#include <QPainter>
#include <QPainterPath>
#include <QPdfBookmarkModel>
#include <QPdfDocument>
#include <QPdfLink>
#include <QPdfLinkModel>
#include <QProcess>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QSettings>
#include <QSaveFile>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextTable>
#include <QUrl>
#include <QUuid>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>

namespace mread {

struct ThemeSpec {
    QString id;
    QString name;
    QColor bg;
    QColor paper;
    QColor paperEdge;
    QColor text;
    QColor muted;
    QColor accent;
    QColor highlight;
    bool dark = false;
};

namespace {

constexpr qreal kPt = 0.75; // 1 logical px expressed in points (96 DPI convention)
constexpr qreal kDualMinWidth = 900.0;

const QList<ThemeSpec> &allThemes()
{
    static const QList<ThemeSpec> themes = {
        {QStringLiteral("paper"), QStringLiteral("羊皮纸"), QColor("#E8E0D1"), QColor("#FBF6EC"),
         QColor("#D9CEBB"), QColor("#2B2620"), QColor("#8E8170"), QColor("#8A5A2C"), QColor("#E9C57F"), false},
        {QStringLiteral("white"), QStringLiteral("纯白"), QColor("#E6E9EE"), QColor("#FFFFFF"),
         QColor("#D8DDE4"), QColor("#1F2328"), QColor("#7B8491"), QColor("#2E6B5E"), QColor("#F2D07A"), false},
        {QStringLiteral("sepia"), QStringLiteral("暖褐"), QColor("#D9C4A2"), QColor("#F4E4C4"),
         QColor("#CDB58B"), QColor("#4A3723"), QColor("#8B7354"), QColor("#8E5728"), QColor("#DFA958"), false},
        {QStringLiteral("green"), QStringLiteral("护眼绿"), QColor("#C5D7C3"), QColor("#E3EFE0"),
         QColor("#B8CFB4"), QColor("#22362A"), QColor("#6C8471"), QColor("#356B4A"), QColor("#EFCE70"), false},
        {QStringLiteral("night"), QStringLiteral("夜间"), QColor("#0D1014"), QColor("#181C22"),
         QColor("#282D35"), QColor("#C8CDD5"), QColor("#7D8693"), QColor("#D3AF74"), QColor("#7C6324"), true},
        {QStringLiteral("graphite"), QStringLiteral("石墨"), QColor("#1A1C20"), QColor("#25282D"),
         QColor("#363A42"), QColor("#D8D3C9"), QColor("#8C8982"), QColor("#C9A26B"), QColor("#6B5A2E"), true},
    };
    return themes;
}

const ThemeSpec &themeById(const QString &id)
{
    for (const ThemeSpec &t : allThemes()) {
        if (t.id == id)
            return t;
    }
    return allThemes().first();
}

QStringList familiesForChoice(const QString &choice)
{
    // Broad fallback chains: Latin serif/sans + CJK (Simplified/Traditional/Japanese/Korean) + symbols.
    const QStringList tail = {QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Source Han Serif SC"),
                              QStringLiteral("Songti SC"), QStringLiteral("SimSun"),
                              QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI"),
                              QStringLiteral("Segoe UI Symbol"), QStringLiteral("Noto Sans CJK JP"),
                              QStringLiteral("Microsoft JhengHei"), QStringLiteral("Arial Unicode MS")};
    if (choice == QStringLiteral("sans")) {
        QStringList fams = {QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei"),
                            QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")};
        fams += tail;
        fams += QStringLiteral("sans-serif");
        return fams;
    }
    if (choice == QStringLiteral("kai")) {
        QStringList fams = {QStringLiteral("KaiTi"), QStringLiteral("STKaiti"), QStringLiteral("Kaiti SC"),
                            QStringLiteral("FangSong"), QStringLiteral("Songti SC")};
        fams += tail;
        fams += QStringLiteral("serif");
        return fams;
    }
    if (choice == QStringLiteral("system")) {
        const QFont sys = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
        QStringList fams = sys.families();
        fams += tail;
        if (fams.isEmpty())
            fams = {QStringLiteral("Microsoft YaHei UI")};
        return fams;
    }
    if (!choice.isEmpty() && choice != QStringLiteral("serif")) {
        // User-imported font: use the family first, then the built-in CJK fallback chain.
        QStringList fams = {choice};
        fams += tail;
        fams += QStringLiteral("serif");
        return fams;
    }
    // serif (default)
    QStringList fams = {QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Songti SC"),
                        QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Source Han Serif SC"),
                        QStringLiteral("Georgia")};
    fams += tail;
    fams += QStringLiteral("serif");
    return fams;
}

// Characters inserted by the typography pre-pass (must be removed from copied text and search).
constexpr QChar kWordJoiner(0x2060);
constexpr QChar kNarrowNbsp(0x202F);

bool isCjkChar(QChar ch)
{
    const ushort u = ch.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) || (u >= 0x3040 && u <= 0x30FF)
           || (u >= 0xAC00 && u <= 0xD7AF) || (u >= 0xF900 && u <= 0xFAFF);
}

bool isLatinAlnum(QChar ch)
{
    const ushort u = ch.unicode();
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

QString cleanInsertedChars(QString text)
{
    text.remove(kWordJoiner);
    text.remove(kNarrowNbsp);
    return text;
}

// Text with inserted typography characters removed, plus a map from normalized index back to the raw index.
QString normalizedForSearch(const QString &raw, QVector<int> *rawIndexMap, bool skipSpaces = false)
{
    QString out;
    out.reserve(raw.size());
    if (rawIndexMap) {
        rawIndexMap->clear();
        rawIndexMap->reserve(raw.size());
    }
    for (int i = 0; i < raw.size(); ++i) {
        const QChar c = raw.at(i);
        if (c == kWordJoiner || c == kNarrowNbsp)
            continue;
        if (c.isSpace() && (skipSpaces || (!out.isEmpty() && out.back() == QLatin1Char(' '))))
            continue;
        out.append(c.isSpace() ? QLatin1Char(' ') : c);
        if (rawIndexMap)
            rawIndexMap->append(i);
    }
    return out;
}

constexpr int originalInkProperty = QTextFormat::UserProperty + 313;
constexpr int originalPaperProperty = QTextFormat::UserProperty + 314;
bool tintBackground(QTextFormat &format, const ThemeSpec &theme)
{
    if (!format.hasProperty(originalPaperProperty)) {
        if (format.background().style() != Qt::SolidPattern || format.background().color().alpha() == 0) return false;
        format.setProperty(originalPaperProperty, format.background().color());
    }
    // Keep headings, table shading, inline marks and code readable after
    // switching themes, always deriving the tint from the publisher's color.
    QColor bg = format.property(originalPaperProperty).value<QColor>();
    if (theme.dark && bg.lightness() > 70)
        bg.setHsl(bg.hslHue(), qMin(160, bg.hslSaturation()), 46 + (255 - bg.lightness()) / 8, bg.alpha());
    if (!theme.dark && bg.lightness() < 187)
        bg.setHsl(bg.hslHue(), qMin(185, bg.hslSaturation()), 207 + bg.lightness() / 8, bg.alpha());
    format.setBackground(bg);
    return true;
}

void tintTableCells(QTextTable *table, const ThemeSpec &theme)
{
    for (int r = 0; r < table->rows(); ++r) {
        for (int c = 0; c < table->columns(); ++c) {
            auto cell = table->cellAt(r, c);
            if (!cell.isValid() || cell.row() != r || cell.column() != c) continue;
            auto fmt = cell.format();
            if (tintBackground(fmt, theme)) cell.setFormat(fmt);
        }
    }
}

QColor readableInk(QColor original, const ThemeSpec &theme)
{
    if (!original.isValid()) return theme.text;
    if (theme.dark && original.lightness() < 170)
        original.setHsl(original.hslHue(), original.hslSaturation(), 185);
    if (!theme.dark && original.lightness() > 154)
        original.setHsl(original.hslHue(), original.hslSaturation(), 103);
    return original;
}

bool isCodeFragment(const QTextCharFormat &cf)
{
    if (cf.fontFixedPitch())
        return true;
    const QString fam = cf.fontFamilies().toStringList().join(QLatin1Char(' ')).toLower();
    return fam.contains(QStringLiteral("courier")) || fam.contains(QStringLiteral("mono"))
           || fam.contains(QStringLiteral("consolas")) || fam.contains(QStringLiteral("menlo"));
}

QColor withAlpha(QColor c, int alpha)
{
    c.setAlpha(alpha);
    return c;
}

qreal penStrokeForWidth(int level)
{
    if (level <= 0)
        return 0.0035;
    if (level == 1)
        return 0.0065;
    return 0.011;
}

} // namespace

QObject *ReaderEngine::publication() const { return m_publication; }
QObject *ReaderEngine::inspector() const { return m_inspector; }

ReaderEngine::ReaderEngine(LibraryModel *library, QObject *parent)
    : QObject(parent)
    , m_library(library)
{
    setupOcr();
    m_publication = new PublicationView(this);
    m_trust = new PdfTrust(this);
    m_inspector = new DocumentInspector(this);
    connect(m_trust, &PdfTrust::created, this, [this](const QString &path) {
        if (m_library) emit m_library->fileCreated(uiTr("已保存归档时间戳副本"), path);
    });
    m_organizer = new PdfOrganizer(this);
    connect(m_organizer, &PdfOrganizer::created, this, [this](const QString &path) {
        if (m_library) emit m_library->fileCreated(uiTr("PDF 处理完成"), path);
    });
    m_studio = new PdfStudio(this);
    connect(m_studio, &PdfStudio::saved, this, [this](const QString &path) {
        if (m_library) emit m_library->fileCreated(uiTr("已保存 PDF 编辑副本"), path);
    });
    QSettings s;
    m_fontSize = qBound(14, s.value(QStringLiteral("reader/fontSize"), 19).toInt(), 32);
    m_lineHeight = qBound(1.25, s.value(QStringLiteral("reader/lineHeight"), 1.72).toDouble(), 2.3);
    m_marginLevel = qBound(0, s.value(QStringLiteral("reader/marginLevel"), 1).toInt(), 2);
    m_fontChoice = s.value(QStringLiteral("reader/fontChoice"), QStringLiteral("serif")).toString();
    if (m_fontChoice != QStringLiteral("serif") && m_fontChoice != QStringLiteral("sans")
        && m_fontChoice != QStringLiteral("kai") && m_fontChoice != QStringLiteral("system"))
        m_fontChoice = QStringLiteral("serif");
    m_theme = s.value(QStringLiteral("reader/theme"), QStringLiteral("paper")).toString();
    m_dualPage = s.value(QStringLiteral("reader/dualPage"), false).toBool();
    m_pageAnimation = s.value(QStringLiteral("reader/pageAnimation"), true).toBool();
#ifndef MOREAD_LITE
    m_allowNetwork = s.value(QStringLiteral("network/allowLookup"), false).toBool();
#endif

    m_defaultSettings = currentSettingsMap();
    if (m_library) {
        m_allowNetwork = m_library->preferences().value(QStringLiteral("allowLookup")).toBool();
        m_penColor = m_library->preferences().value(QStringLiteral("penColor"), m_penColor).toString();
        connect(m_library, &LibraryModel::clearCachesRequested, this, &ReaderEngine::clearPageCache);
        connect(m_library, &LibraryModel::preferenceChanged, this, [this](const QString &key) {
            if (key == u"penColor") {
                m_penColor = m_library->preferences().value(key).toString();
                emit penSettingsChanged();
            }
            if (key == u"uiLanguage") {
                emit shortcutsChanged();
                emit themeChanged();
                emit currentPageChanged();
                emit pdfToolsChanged();
            }
            if (key == u"allowLookup") {
                m_allowNetwork = m_library->preferences().value(key).toBool();
                if (!m_allowNetwork && m_lookupLoading) closeLookup();
                emit networkChanged();
            }
            if (key.startsWith(QStringLiteral("translation")) && m_lookupLoading) closeLookup();
            if (key == u"pageCacheMiB" || key == u"prefetch") clearPageCache();
        });
        auto *extensions = qobject_cast<LocalExtensions *>(m_library->extensions());
        connect(extensions, &LocalExtensions::changed, this, [this, extensions] {
            if (m_styleCommand.isEmpty()) return;
            const auto commands = extensions->commands();
            for (const auto &v : commands) {
                const auto cmd = v.toMap();
                if (cmd.value(QStringLiteral("key")).toString() == m_styleCommand
                    && cmd.value(QStringLiteral("kind")).toString() == QStringLiteral("style")) return;
            }
            toggleExtensionStyle({}, {});
        });
    }
    m_paginationTimer.setSingleShot(true);
    m_paginationTimer.setInterval(22);
    connect(&m_paginationTimer, &QTimer::timeout, this, &ReaderEngine::continuePagination);
    m_pdfScan.setSingleShot(true);
    m_pdfScan.setInterval(12);
    connect(&m_pdfScan, &QTimer::timeout, this, [this]() {
        if (!m_nativePdf) return;
        if (!m_nativePdf->scan()) m_pdfScan.start();
        emit pdfToolsChanged();
    });
    m_searchTimer.setSingleShot(true);
    m_searchTimer.setInterval(1);
    connect(&m_searchTimer, &QTimer::timeout, this, &ReaderEngine::continueSearch);
    m_scrollSaveTimer.setSingleShot(true);
    m_scrollSaveTimer.setInterval(250);
    connect(&m_scrollSaveTimer, &QTimer::timeout, this, &ReaderEngine::saveReadingState);
    m_resizeTimer.setSingleShot(true);
    connect(&m_resizeTimer, &QTimer::timeout, this, [this]() {
        if (!m_resizePending)
            return;
        m_resizePending = false;
        if (m_book && !m_book->fixedLayout && m_geometryValid)
            repaginateNow();
    });
    if (m_library) {
        connect(m_library, &LibraryModel::libraryRestored, this, &ReaderEngine::reloadCustomFonts);
        connect(m_library, &LibraryModel::readerShortcutsChanged, this, &ReaderEngine::shortcutsChanged);
        connect(m_library, &LibraryModel::annotationsRefreshed, this, [this](const QString &id) {
            if (id == m_bookId) {
                reloadAnnotations();
                emit bookmarksChanged();
            }
        });
    }
    reloadCustomFonts();
}

ReaderEngine::~ReaderEngine()
{
    clearLoaded();
    for (int id : std::as_const(m_customFontIds))
        QFontDatabase::removeApplicationFont(id);
}

ReaderEngine *ReaderEngine::createSession(QObject *owner)
{
    return new ReaderEngine(m_library, owner ? owner : this);
}

void ReaderEngine::releasePageCache()
{
    if (m_cachePaused) return;
    m_cachePaused = true;
    stopPdfRender();
    m_paginationTimer.stop();
    m_pdfScan.stop();
    trimChapters(m_currentChapter);
    if (m_nativePdf) m_nativePdf->trim();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_thumbCache.clear();
    m_comicCache.clear();
}

void ReaderEngine::resumePageCache()
{
    if (!m_cachePaused) return;
    m_cachePaused = false;
    if (paginating()) m_paginationTimer.start();
    if (m_nativePdf && m_nativePdf->properties().value(QStringLiteral("scanned")).toInt() < m_totalPages)
        m_pdfScan.start();
    emit presentationChanged();
}

void ReaderEngine::setReadingActive(bool active)
{
    if (!active && m_scrollSaveTimer.isActive())
        saveReadingState();
    if (active) resumePageCache();
    if (active && m_book && !m_pdfPasswordRequired && m_totalPages > 0) {
        if (!m_readTimer.isValid())
            m_readTimer.start();
    } else if (m_readTimer.isValid()) {
        m_readMilliseconds += m_readTimer.elapsed();
        m_readTimer.invalidate();
    }
}

const ThemeSpec &ReaderEngine::currentTheme() const
{
    return themeById(m_theme);
}

QString ReaderEngine::fontCssFamily() const
{
    return familiesForChoice(m_fontChoice).join(QStringLiteral(", "));
}

QFont ReaderEngine::baseFont() const
{
    QFont f;
    f.setFamilies(familiesForChoice(m_fontChoice));
    f.setPointSizeF(m_fontSize * kPt);
    f.setStyleStrategy(QFont::PreferAntialias);
    return f;
}

qreal ReaderEngine::marginScale() const
{
    if (m_marginLevel == 0)
        return 0.72;
    if (m_marginLevel == 2)
        return 1.30;
    return 1.0;
}

void ReaderEngine::computeLayoutMetrics()
{
    const qreal w = m_stageSize.width();
    const qreal h = m_stageSize.height();
    if (w < 80.0 || h < 80.0)
        return;
    const qreal slotW = m_activeDual ? w * 0.5 : w;
    const qreal ms = marginScale();
    m_marginX = qBound(26.0, slotW * 0.085, 70.0) * ms;
    m_marginTop = qBound(24.0, h * 0.070, 54.0) * ms;
    m_marginBottom = qBound(28.0, h * 0.080, 60.0) * ms;
    m_contentW = qMax(140.0, slotW - 2.0 * m_marginX);
    m_contentH = qMax(140.0, h - m_marginTop - m_marginBottom);
}

void ReaderEngine::setError(const QString &message)
{
    if (m_errorMessage == message)
        return;
    m_errorMessage = message;
    emit errorChanged();
}

QVariantMap ReaderEngine::themeColors() const
{
    const ThemeSpec &t = currentTheme();
    QVariantMap m;
    m.insert(QStringLiteral("id"), t.id);
    m.insert(QStringLiteral("name"), translatedLabel(t.name));
    m.insert(QStringLiteral("bg"), t.bg);
    m.insert(QStringLiteral("paper"), t.paper);
    m.insert(QStringLiteral("paperEdge"), t.paperEdge);
    m.insert(QStringLiteral("text"), t.text);
    m.insert(QStringLiteral("muted"), t.muted);
    m.insert(QStringLiteral("accent"), t.accent);
    m.insert(QStringLiteral("highlight"), t.highlight);
    m.insert(QStringLiteral("dark"), t.dark);
    return m;
}

QVariantList ReaderEngine::themeList() const
{
    QVariantList list;
    for (const ThemeSpec &t : allThemes()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), t.id);
        m.insert(QStringLiteral("name"), translatedLabel(t.name));
        m.insert(QStringLiteral("bg"), t.bg);
        m.insert(QStringLiteral("paper"), t.paper);
        m.insert(QStringLiteral("text"), t.text);
        m.insert(QStringLiteral("accent"), t.accent);
        m.insert(QStringLiteral("dark"), t.dark);
        list.append(m);
    }
    return list;
}

int ReaderEngine::chapterStart(int chapter) const
{
    if (m_chapterStart.isEmpty())
        return 0;
    return m_chapterStart.value(qBound(0, chapter, static_cast<int>(m_chapterStart.size()) - 1), 0);
}

int ReaderEngine::chapterForGlobalPage(int page) const
{
    if (m_book && m_book->fixedLayout)
        return qBound(0, page, qMax(0, m_totalPages - 1));
    if (m_book && !m_book->chapters.isEmpty() && m_chapterStart.size() == m_book->chapters.size() + 1) {
        auto it = std::upper_bound(m_chapterStart.begin(), m_chapterStart.end(), page);
        int idx = static_cast<int>(it - m_chapterStart.begin()) - 1;
        return qBound(0, idx, static_cast<int>(m_book->chapters.size()) - 1);
    }
    return qBound(0, m_currentChapter, 0);
}

int ReaderEngine::localPageForGlobal(int globalPage) const
{
    if (!m_book || m_book->fixedLayout)
        return qBound(0, globalPage, qMax(0, m_totalPages - 1));
    const int ch = chapterForGlobalPage(globalPage);
    const int local = globalPage - chapterStart(ch);
    return qBound(0, local, qMax(0, m_chapterPages.value(ch, 1) - 1));
}

int ReaderEngine::pageForRatioInChapter(int chapter, qreal ratio) const
{
    const int count = m_chapterPages.value(qBound(0, chapter, qMax(0, static_cast<int>(m_chapterPages.size()) - 1)), 1);
    if (count <= 1)
        return 0;
    return qBound(0, qRound(qBound(0.0, ratio, 1.0) * (count - 1)), count - 1);
}

int ReaderEngine::pageForBlock(int chapter, int blockOrdinal) const
{
    if (chapter < 0 || chapter >= m_blockPages.size())
        return 0;
    const int count = m_chapterPages.value(chapter, 1);
    if (count <= 1)
        return 0;
    const auto &pages = m_blockPages.at(chapter);
    if (!m_fragments.at(chapter).isEmpty()) return pageForPosition(chapter, pages.value(blockOrdinal));
    return qBound(0, pages.value(blockOrdinal, 0), count - 1);
}

int ReaderEngine::pageForPosition(int chapter, int pos) const
{
    if (chapter < 0 || chapter >= m_pageStarts.size())
        return 0;
    if (chapter < m_pageRuns.size() && !m_pageRuns.at(chapter).isEmpty()) {
        const auto &runs = m_pageRuns.at(chapter);
        const auto it = std::upper_bound(runs.cbegin(), runs.cend(), pos,
                                        [](int p, const auto &run) { return p < run.first; });
        return it == runs.cbegin() ? 0 : std::prev(it)->second;
    }
    const auto &starts = m_pageStarts.at(chapter);
    return qMax(0, int(std::upper_bound(starts.cbegin(), starts.cend(), pos) - starts.cbegin()) - 1);
}

int ReaderEngine::pageForLocator(const Locator &loc) const
{
    if (!m_book || (!loc.bookId.isEmpty() && loc.bookId != m_bookId))
        return -1;
    if (m_book->fixedLayout)
        return loc.page >= 0 && loc.page < m_totalPages ? loc.page : -1;
    bool ok = false;
    int chapter = loc.resourceId.toInt(&ok);
    qint64 offset = loc.textOffset;
    if ((!ok || offset < 0) && !Locator::parseCfi(loc.cfi, &chapter, &offset))
        return -1;
    if (chapter < 0 || chapter >= int(m_docs.size()) || offset < 0 || offset > INT_MAX) return -1;
    const auto &doc = m_docs.at(chapter);
    if (!doc) return chapterStart(chapter) + pageForPosition(chapter, int(offset));
    if (loc.sourceLength >= 0) {
        if (offset > doc->projection.text().size()) return -1;
        offset = doc->projection.toView(int(offset));
    }
    if (offset >= doc->characterCount()) return -1;
    return chapterStart(chapter) + pageForPosition(chapter, int(offset));
}

ReaderEngine::SourceRanges ReaderEngine::sourceRangesForPages(int ch, int first, int last) const
{
    SourceRanges result;
    if (ch < 0 || ch >= int(m_docs.size()) || !m_docs[ch] || first < 0 || last < first) return result;
    const auto &doc = m_docs[ch];
    const auto &starts = m_pageStarts.at(ch);
    if (first >= starts.size()) return result;
    const int end = doc->characterCount() - 1;
    auto add = [&](int a, int b) {
        const int from = doc->projection.toSource(a), to = doc->projection.toSource(b);
        if (to <= from) return;
        if (!result.isEmpty() && result.last().second == from) result.last().second = to;
        else result.append({from, to});
    };
    const auto &runs = m_pageRuns.at(ch);
    if (runs.isEmpty()) {
        add(starts.at(first), starts.value(last + 1, end));
    } else {
        for (int i = 0; i < runs.size(); ++i) {
            const auto [pos, page] = runs.at(i);
            if (page >= first && page <= last)
                add(pos, i + 1 < runs.size() ? runs.at(i + 1).first : end);
        }
    }
    return result;
}

QString ReaderEngine::currentPageText(int limit) const
{
    return collapseWhitespace(readingText(0, nullptr)).left(limit);
}

QString ReaderEngine::textForReading(int side) const
{
    return readingText(side, nullptr);
}

int ReaderEngine::selectionPage() const
{
    if (!hasSelection()) return m_currentPage;
    if (fixedLayout()) return m_pdfSelPage >= 0 ? m_pdfSelPage : m_selFixedPage;
    return chapterStart(m_selChapter) + pageForPosition(m_selChapter, qMin(m_selAnchor, m_selPos));
}

QString ReaderEngine::selectionChapterTitle() const
{
    if (!m_book || !hasSelection() || m_currentPage == selectionPage()) return currentChapterTitle();
    if (fixedLayout()) {
        const auto page = selectionPage();
        if (!m_book->fixedPages.isEmpty() && page >= 0 && page < m_book->chapters.size()) return m_book->chapters.at(page).title;
        auto title = m_title;
        for (const auto &entry : m_toc) {
            if (entry.fixedPage > page) break;
            title = entry.title;
        }
        return title;
    }
    if (m_selChapter >= 0 && m_selChapter < m_book->chapters.size()) return m_book->chapters.at(m_selChapter).title;
    return currentChapterTitle();
}

bool ReaderEngine::allowsTextCopy() const
{
    return !isPdf() || (m_nativePdf && m_nativePdf->properties().value(QStringLiteral("canCopy")).toBool());
}

QString ReaderEngine::readingText(int side, QVector<int> *positions) const
{
    if (!m_book || side < 0 || side >= spreadStep() || m_pdfPasswordRequired) return {};
    if (!allowsTextCopy() && (!m_nativePdf || !m_nativePdf->properties().value(QStringLiteral("canAccess")).toBool()))
        return {};
    const int page = m_currentPage + side;
    if (page < 0 || page >= m_totalPages) return {};
    QString source;
    SourceRanges ranges;
    if (m_book->fixedLayout) {
        source = fixedText(page);
        ranges.append({0, int(source.size())});
    } else {
        const int ch = chapterForGlobalPage(page);
        if (ch < 0 || ch >= int(m_docs.size()) || !m_docs[ch]) return {};
        source = m_docs[ch]->projection.text();
        const int local = localPageForGlobal(page);
        ranges = sourceRangesForPages(ch, local, local);
    }

    // TextArea uses a single LF between paragraphs. The separator between
    // disjoint columns maps to the end of the preceding visible cell.
    QString result;
    int previous = 0;
    for (const auto &[start, last] : std::as_const(ranges)) {
        if (!result.isEmpty() && !result.endsWith(QLatin1Char('\n')) && !source.at(start).isSpace()) {
            if (positions) positions->append(previous);
            result += QLatin1Char('\n');
        }
        for (int i = start; i < last; ++i) {
            const auto c = source.at(i);
            if (c == QChar::ObjectReplacementCharacter) continue;
            if (positions) positions->append(i);
            if (c == QLatin1Char('\r')) {
                if (i + 1 < last && source.at(i + 1) == QLatin1Char('\n')) ++i;
                result += QLatin1Char('\n');
            } else if (c == QChar::ParagraphSeparator || c == QChar::LineSeparator) result += QLatin1Char('\n');
            else result += c;
        }
        previous = last;
    }
    if (positions) positions->append(previous);
    return result;
}

bool ReaderEngine::selectPageRange(int side, int start, int end)
{
    if (!allowsTextCopy()) return false;
    QVector<int> positions;
    const auto text = readingText(side, &positions);
    if (end < 0) end = int(text.size());
    if (start < 0 || end <= start || end > text.size() || QStringView(text).mid(start, end - start).trimmed().isEmpty())
        return false;
    const int page = m_currentPage + side;
    const int a = positions.at(start), b = positions.at(end);
    if (m_book->fixedLayout) {
        QList<QPolygonF> polygons;
        QString selected;
        if (m_ocrPages.contains(page) || m_book->wordPage) {
            const auto layer = pageWords(page);
            polygons = layer.regions(a, b);
            selected = layer.text.mid(a, b - a).trimmed();
        } else {
            const auto selection = m_pdf->getSelectionAtIndex(page, a, b - a);
            if (!selection.isValid()) return false;
            polygons = pdfSelectionPolygons(selection, page);
            selected = selection.text().trimmed();
        }
        if (polygons.isEmpty() || selected.isEmpty()) return false;
        clearSelectionInternal();
        m_pdfSelPage = page;
        m_pdfSelPolys = polygons;
        m_selText = selected;
        m_selActive = true;
        if (canPan()) centerOnNormalized(page, polygons.first().boundingRect().center());
    } else {
        const int ch = chapterForGlobalPage(page);
        const auto &projection = m_docs.at(ch)->projection;
        clearSelectionInternal();
        m_selChapter = ch;
        m_selAnchor = projection.toView(a);
        m_selPos = projection.toView(b, true);
        m_selStartPage = localPageForGlobal(page);
        m_selActive = true;
        updateSelectedTextForRange(m_selStartPage);
    }
    finishSelection();
    return hasSelection();
}

qreal ReaderEngine::chapterRatio(int chapter, int localPage) const
{
    const int count = m_chapterPages.value(qBound(0, chapter, qMax(0, static_cast<int>(m_chapterPages.size()) - 1)), 1);
    if (count <= 1)
        return 0.0;
    return qBound(0.0, static_cast<qreal>(localPage) / static_cast<qreal>(count - 1), 1.0);
}

int ReaderEngine::pagePercent(int page) const
{
    return readingPercent(progressAt(page));
}

qreal ReaderEngine::progress() const
{
    return progressAt(m_currentPage);
}

qreal ReaderEngine::progressAt(int page) const
{
    if (!m_book || m_totalPages <= 0)
        return 0.0;
    if (m_totalPages <= 1)
        return 1.0;
    const int endShown = qMin(m_totalPages - 1, qBound(0, page, m_totalPages - 1) + spreadStep() - 1);
    return qBound(0.0, static_cast<qreal>(endShown) / static_cast<qreal>(m_totalPages - 1), 1.0);
}

int ReaderEngine::chapterPage() const
{
    if (!m_book)
        return 0;
    if (m_book->fixedLayout)
        return qMin(m_totalPages, m_currentPage + 1);
    return localPageForGlobal(m_currentPage) + 1;
}

int ReaderEngine::chapterPageCount() const
{
    if (!m_book)
        return 0;
    if (m_book->fixedLayout)
        return m_totalPages;
    return m_chapterPages.value(qBound(0, m_currentChapter, qMax(0, static_cast<int>(m_chapterPages.size()) - 1)), 1);
}

QString ReaderEngine::currentChapterTitle() const
{
    if (!m_book)
        return QString();
    if (m_book->fixedLayout) {
        if (!m_book->fixedPages.isEmpty() && m_currentPage < m_book->chapters.size()) return m_book->chapters.at(m_currentPage).title;
        if (m_book->isPdf) {
            QString title;
            for (const FlatToc &t : m_toc) {
                if (t.fixedPage <= m_currentPage)
                    title = t.title;
                else
                    break;
            }
            if (!title.isEmpty())
                return title;
            return m_title;
        }
        return m_title;
    }
    if (m_currentChapter >= 0 && m_currentChapter < m_book->chapters.size())
        return m_book->chapters.at(m_currentChapter).title;
    return m_title;
}

QString ReaderEngine::locationText() const
{
    if (!m_book || m_totalPages <= 0)
        return QString();
    if (m_activeDual && m_currentPage + 1 < m_totalPages)
        return uiTr("第 %1–%2 / %3 页").arg(m_currentPage + 1).arg(m_currentPage + 2).arg(m_totalPages);
    return uiTr("第 %1 / %2 页").arg(m_currentPage + 1).arg(m_totalPages);
}

QString ReaderEngine::timeLeftText() const
{
    if (!m_book)
        return QString();
    if (progress() >= 1.0)
        return uiTr("已读完");
    if (m_book->wordCount <= 0)
        return QString();
    const double remaining = 1.0 - progress();
    const int minutes = qMax(1, qRound(m_book->wordCount * remaining / 360.0));
    if (minutes < 60)
        return uiTr("约 %1 分钟").arg(minutes);
    return uiTr("约 %1 小时 %2 分钟").arg(minutes / 60).arg(minutes % 60);
}

void ReaderEngine::buildChapterPages(const Locator &anchor)
{
    m_paginationTimer.stop();
    m_paginationCursor = m_fragmentCursor = 0;
    m_totalPages = 0;
    auto former = std::move(m_docs);
    auto previousFragments = std::move(m_fragments);
    m_resident.clear();
    m_chapterStart.clear();
    if (!m_book || m_book->fixedLayout) return;
    const int count = int(m_book->chapters.size());
    const auto previous = m_chapterPages;
    m_docs.resize(count);
    m_fragments.fill({}, count);
    m_measured.fill(false, count);
    m_chapterPages.fill(1, count);
    m_pageStarts.fill({}, count);
    m_pageRuns.fill({}, count);
    m_blockPages.fill({}, count);
    qint64 chars = 0;
    bool longChapter = false;
    const auto styleSheet = CssLite::safeStyleSheet(m_customCss) + m_extensionCss;
    const qreal perPage = qMax(32.0, std::floor(m_contentW / (m_fontSize * .85)) *
                                      std::floor(m_contentH / (m_fontSize * m_lineHeight)) * .86);
    for (int i = 0; i < count; ++i) {
        const auto &ch = m_book->chapters.at(i);
        const auto length = ch.fileOffset >= 0 ? ch.byteCount / 2 : int(ch.html.size());
        chars += length;
        longChapter |= length >= 48000;
        m_chapterPages[i] = previous.size() == count ? previous.at(i) : ch.plate ? 1 : qMax(1, qCeil(length / perPage));
    }
    m_incremental = count > 14 || longChapter || chars > 180000 || !m_book->streamEncoding.isEmpty();
    const int active = qBound(0, m_pendingLocationRestore || previous.isEmpty() ? m_savedChapter : m_currentChapter, qMax(0, count - 1));
    if (m_incremental) {
        // Reuse the preprocessed text, anchors and source map when just the
        // geometry changes. Inline shapes depend on the font and viewport.
        for (int i = qMax(0, active - 1); i < qMin(count, active + 4); ++i) {
            if (i >= int(former.size()) || !former[i] || former[i]->typesetter ||
                previousFragments.at(i).isEmpty() || former[i]->defaultStyleSheet() != styleSheet) continue;
            former[i]->fragments.clear();
            former[i]->setDefaultFont(baseFont());
            if (splitChapter(i, former[i].get())) {
                m_docs[i] = std::move(former[i]);
                m_resident.insert(i);
            }
        }
        layoutChapter(active);
        int target = pageForRatioInChapter(active, m_savedRatio);
        if (anchor.resourceId == QString::number(active) && anchor.textOffset >= 0 && anchor.textOffset <= INT_MAX) {
            const int pos = anchor.sourceLength < 0 ? int(anchor.textOffset) :
                            m_docs.at(active)->projection.toView(int(anchor.textOffset));
            target = pageForPosition(active, pos);
        }
        ensureWindow(active, target);
        if (m_selActive && m_selChapter >= 0 && m_selChapter < count) layoutChapter(m_selChapter);
        if (!m_cachePaused) m_paginationTimer.start();
    } else {
        for (int i = 0; i < count; ++i) layoutChapter(i);
    }
    updatePaginationIndex(false);
    emit paginationChanged();
}

bool ReaderEngine::layoutChapter(int index)
{
    if (!m_book || index < 0 || index >= int(m_docs.size()) || m_docs.at(index)) return false;
    const auto &chapter = m_book->chapters.at(index);
    const auto &theme = currentTheme();
    const auto base = baseFont();
    const auto html = chapterHtml(*m_book, index);
    if (chapter.fileOffset >= 0 && html.isEmpty())
        emit notice(uiTr("长文本源文件已变更，请重新打开图书"));
    auto doc = std::make_unique<BookTextDocument>(&m_book->resources);
    doc->setUndoRedoEnabled(false);
    doc->setLayoutEnabled(false);
    doc->setDocumentMargin(0);
    doc->setDefaultFont(base);
    if (!m_customCss.isEmpty() || !m_extensionCss.isEmpty())
        doc->setDefaultStyleSheet(CssLite::safeStyleSheet(m_customCss) + m_extensionCss);
    doc->setHtml(html);
    if (html.contains(QStringLiteral("-qt-user-state"))) flow::importRules(doc.get());
    m_book->applyFontAliases(doc.get());
    if (html.contains(QStringLiteral("mread-inline:/")))
        doc->typesetter = new InlineTypesetter(doc.get(), base, m_contentW - 8, m_contentH * .84, theme.text);
    // Kinsoku (Chinese punctuation never starts/ends a line wrongly) + CJK/Latin auto spacing.
    preprocessText(doc.get());
    m_resident.insert(index);
    const bool simpleFlow = !html.contains(QStringLiteral("<table"), Qt::CaseInsensitive);
    const bool changed = !m_measured.at(index);
    if (chapter.plate) {
        auto plate = std::make_unique<MixedPageLayout>();
        if (plate->prepare(*m_book, *chapter.plate, QSizeF(m_contentW,m_contentH), *doc)) {
            doc->plate = std::move(plate);
            m_pageStarts[index] = {0};
            m_pageRuns[index].clear();
            m_blockPages[index].fill(0,doc->blockCount());
            m_docs[index] = std::move(doc);
            m_measured[index] = true;
            const int before = m_chapterPages.at(index);
            m_chapterPages[index] = 1;
            return changed || before != 1;
        }
    }
    if (m_incremental && simpleFlow && splitChapter(index, doc.get())) {
        m_docs[index] = std::move(doc);
        return changed;
    }
    const auto pages = measureDocument(index, doc.get(), m_pageStarts[index], m_blockPages[index],
                                       m_pageRuns[index], simpleFlow);
    m_docs[index] = std::move(doc);
    m_measured[index] = true;
    const auto previous = m_chapterPages.at(index);
    m_chapterPages[index] = pages;
    return changed || previous != pages;
}

int ReaderEngine::measureDocument(int index, BookTextDocument *doc, QVector<int> &pageStarts, QVector<int> &blockPages,
                                  QVector<QPair<int, int>> &runs, bool allowVertical) const
{
    const auto &chapter = m_book->chapters.at(index);
    const auto &theme = currentTheme();
    const auto base = baseFont();
    const auto pageSize = QSizeF(m_contentW, m_contentH);
    runs.clear();
    bool balance = false;
    // Typography pass: block formats, font sizes, colors, images.
    const int basePx = m_fontSize;
    QTextBlock block = doc->begin();
    while (block.isValid()) {
        const QTextBlockFormat origBf = block.blockFormat();
        const int heading = origBf.headingLevel();
        const bool isList = block.textList() != nullptr;
        QTextCursor blockCursor(block);
        const bool inTable = blockCursor.currentTable() != nullptr;

        struct FragMod {
            int start;
            int len;
            QTextCharFormat fmt;
        };
        QVector<FragMod> fragMods;
        bool hasImage = false;
        QString plainBlock;
        QTextBlock::iterator fit = block.begin();
        for (; !fit.atEnd(); ++fit) {
            const QTextFragment frag = fit.fragment();
            if (!frag.isValid())
                continue;
            const QTextCharFormat cf = frag.charFormat();
            if (cf.objectType() == InlineTypesetter::Type) continue;
            if (cf.isImageFormat()) {
                hasImage = true;
                QTextImageFormat imgFmt = cf.toImageFormat();
                QSizeF target(imgFmt.width() > 0 ? imgFmt.width() : 0, imgFmt.height() > 0 ? imgFmt.height() : 0);
                QSize intrinsic;
                const QVariant res = doc->resource(QTextDocument::ImageResource, imgFmt.name());
                if (res.isValid() && res.canConvert<QImage>()) {
                    const QImage img = res.value<QImage>();
                    intrinsic = img.size();
                }
                qreal maxW = qMax(80.0, m_contentW - origBf.leftMargin() - origBf.rightMargin() - (inTable ? 24.0 : 0.0));
                qreal maxH = m_contentH * (inTable ? 0.45 : (heading > 0 ? 0.5 : 0.74));
                if (cf.objectIndex() >= 0) {
                    const auto frame = doc->objectForFormat(cf);
                    if (frame && frame->format().toFrameFormat().position() != QTextFrameFormat::InFlow)
                        maxW = qMin(maxW, m_contentW * .47);
                }
                qreal w = target.width() > 0 ? target.width() : intrinsic.width();
                qreal h = target.height() > 0 ? target.height() : intrinsic.height();
                if (intrinsic.width() > 0 && intrinsic.height() > 0) {
                    if (target.width() > 0 && target.height() <= 0) h = w * intrinsic.height() / intrinsic.width();
                    else if (target.height() > 0 && target.width() <= 0) w = h * intrinsic.width() / intrinsic.height();
                }
                if (w <= 0 || h <= 0)
                    continue;
                if (w > maxW || h > maxH) {
                    const qreal s = qMin(maxW / w, maxH / h);
                    w *= s;
                    h *= s;
                }
                if (!qFuzzyCompare(w, imgFmt.width()) || !qFuzzyCompare(h, imgFmt.height())) {
                    imgFmt.setWidth(w);
                    imgFmt.setHeight(h);
                    fragMods.append({frag.position(), frag.length(), imgFmt});
                }
                continue;
            }
            plainBlock += frag.text();
            QTextCharFormat cf2 = cf;
            const bool code = isCodeFragment(cf);
            qreal px = basePx;
            if (heading > 0) {
                const qreal scale = heading == 1 ? 1.78 : (heading == 2 ? 1.42 : (heading == 3 ? 1.20 : 1.06));
                px = basePx * scale;
            } else if (code) {
                px = basePx * 0.87;
            } else if (cf.verticalAlignment() == QTextCharFormat::AlignSuperScript
                       || cf.verticalAlignment() == QTextCharFormat::AlignSubScript) {
                px = basePx * 0.74;
            }
            if (!heading && !code && cf.hasProperty(QTextFormat::FontPointSize))
                px = qBound(basePx * .55, cf.fontPointSize() / kPt, basePx * 3.5);
            if (cf.hasProperty(QTextFormat::FontPixelSize)) {
                px = qBound(basePx * .55, qreal(cf.intProperty(QTextFormat::FontPixelSize)), basePx * 3.5);
                cf2.clearProperty(QTextFormat::FontPixelSize);
            }
            cf2.clearProperty(QTextFormat::FontPointSize);
            cf2.setFontPointSize(qRound(px * kPt * 10.0) / 10.0);
            if (code) {
                cf2.setFontFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                                     QStringLiteral("Courier New"), QStringLiteral("monospace")});
            }
            if (heading > 0) {
                cf2.setFontWeight(heading == 1 ? QFont::Bold : QFont::DemiBold);
                cf2.setFontItalic(false);
                cf2.setFontUnderline(false);
                cf2.setForeground(heading == 1 ? theme.accent : theme.text);
            } else {
                cf2.setForeground(theme.text);
            }
            tintBackground(cf2, theme);
            if (cf.hasProperty(QTextFormat::ForegroundBrush) && !cf.isAnchor()) {
                auto ink = cf.foreground().color();
                cf2.setProperty(originalInkProperty, ink);
                cf2.setForeground(readableInk(ink, theme));
            }
            if (!cf.anchorHref().isEmpty()) {
                cf2.setForeground(theme.accent);
                cf2.setFontUnderline(true);
            }
            fragMods.append({frag.position(), frag.length(), cf2});
        }

        QTextBlockFormat bf = origBf;
        tintBackground(bf, theme);
        const bool alignCenter = (origBf.alignment() & Qt::AlignHCenter) != 0;
        const bool alignRight = (origBf.alignment() & Qt::AlignRight) != 0;
        const bool hasLeftMargin = origBf.leftMargin() > 1.0;
        bool imageOnly = hasImage && plainBlock.trimmed().isEmpty();
        qreal lineFac = m_lineHeight;
        qreal indent = 0.0;
        qreal top = 0.0;
        qreal bottom = basePx * 0.22;
        Qt::Alignment align = Qt::AlignLeft;

        if (heading > 0) {
            align = (alignCenter || alignRight) ? origBf.alignment() : Qt::AlignLeft;
            lineFac = heading == 1 ? 1.28 : 1.32;
            if (heading == 1) {
                top = (block == doc->begin()) ? 0.0 : basePx * 1.6;
                bottom = basePx * 0.95;
            } else if (heading == 2) {
                top = basePx * 1.25;
                bottom = basePx * 0.55;
            } else {
                top = basePx * 0.95;
                bottom = basePx * 0.38;
            }
        } else if (imageOnly) {
            align = Qt::AlignHCenter;
            lineFac = 1.15;
            top = basePx * 0.45;
            bottom = basePx * 0.45;
        } else if (inTable) {
            align = (alignCenter || alignRight) ? origBf.alignment() : Qt::AlignLeft;
            lineFac = qMin<qreal>(m_lineHeight, 1.55);
            bottom = 2.0;
        } else if (isList || hasLeftMargin) {
            align = (alignCenter || alignRight) ? origBf.alignment() : Qt::AlignLeft;
            lineFac = qMin<qreal>(m_lineHeight, 1.8);
            bottom = basePx * 0.18;
        } else {
            align = (alignCenter || alignRight) ? origBf.alignment() : Qt::AlignJustify;
            if (!alignCenter && !alignRight)
                indent = basePx * 2.0;
            bottom = basePx * qMax<qreal>(0.20, (m_lineHeight - 1.0) * 0.42);
        }
        const int rules = flow::rule(origBf);
        balance |= bool(rules & (flow::Balance | flow::Pretty));
        const bool rtl = !(rules & flow::ExplicitLtr) && (origBf.layoutDirection() == Qt::RightToLeft ||
                         plainBlock.isRightToLeft() || (chapter.rightToLeft && origBf.layoutDirection() != Qt::LeftToRight));
        if (rtl) {
            bf.setLayoutDirection(Qt::RightToLeft);
            if (!alignCenter) align = Qt::AlignRight;
            indent = 0;
        }
        if (rules & flow::AlignLeft) align = Qt::AlignLeft | Qt::AlignAbsolute;
        if (rules & flow::AlignRight) align = Qt::AlignRight | Qt::AlignAbsolute;
        if (rules & flow::Justify) align = Qt::AlignJustify;
        if (origBf.hasProperty(QTextFormat::TextIndent)) indent = qBound(-m_contentW * .25, origBf.textIndent(), m_contentW * .45);
        if (origBf.lineHeightType() == QTextBlockFormat::ProportionalHeight && origBf.lineHeight() > 0)
            lineFac = qBound(1., origBf.lineHeight() / 100., 3.0);
        // Qt normally supplies 12px paragraph margins. Apply the reader's
        // rhythm for those defaults, and preserve explicit CSS (including 0).
        if (!isList && !inTable && !heading && !imageOnly) {
            if (origBf.hasProperty(QTextFormat::BlockTopMargin) && origBf.topMargin() != 12.)
                top = qBound(0., origBf.topMargin(), m_contentH * .45);
            if (origBf.hasProperty(QTextFormat::BlockBottomMargin) && origBf.bottomMargin() != 12.)
                bottom = qBound(0., origBf.bottomMargin(), m_contentH * .45);
        }
        bf.setLeftMargin(qBound(0., origBf.leftMargin(), m_contentW * .4));
        bf.setRightMargin(qBound(0., origBf.rightMargin(), m_contentW * .4));
        bf.setAlignment(align);
        bf.setLineHeight(qRound(lineFac * 100.0), QTextBlockFormat::ProportionalHeight);
        bf.setTextIndent(indent);
        bf.setTopMargin(top);
        bf.setBottomMargin(bottom);
        blockCursor.setBlockFormat(bf);

        // Apply fragment modifications after scanning (avoids iterator invalidation).
        QTextCursor fc(doc);
        for (const FragMod &mod : std::as_const(fragMods)) {
            fc.setPosition(mod.start);
            fc.setPosition(mod.start + mod.len, QTextCursor::KeepAnchor);
            fc.mergeCharFormat(mod.fmt);
        }
        block = block.next();
    }

    doc->setDefaultFont(base);
    doc->setDocumentMargin(0);

    // Style tables with theme-aware borders.
    std::function<void(QTextFrame *)> walkFrames = [&](QTextFrame *frame) {
        for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
            QTextFrame *child = it.currentFrame();
            if (!child)
                continue;
            if (auto *table = qobject_cast<QTextTable *>(child)) {
                QTextTableFormat tf = table->format();
                tf.setBorder(0.5);
                tf.setBorderBrush(withAlpha(theme.muted, 120));
                tf.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                tf.setCellPadding(qBound(2., m_contentW / (qMax(1, table->columns()) * 20.), 7.));
                tf.setWidth(QTextLength(QTextLength::PercentageLength, 100));
                if (tf.headerRowCount() == 0 && table->rows() > 1) {
                    bool firstIsHeader = true;
                    for (int c = 0; c < table->columns(); ++c) {
                        auto cursor = table->cellAt(0, c).firstCursorPosition();
                        firstIsHeader &= cursor.charFormat().fontWeight() >= QFont::DemiBold;
                    }
                    if (firstIsHeader) tf.setHeaderRowCount(1);
                }
                tf.setCellSpacing(0);
                table->setFormat(tf);
                tintTableCells(table, theme);
            }
            walkFrames(child);
        }
    };
    walkFrames(doc->rootFrame());

    const bool verticalLtr = m_writingMode == QStringLiteral("vertical-lr") ||
                             (m_writingMode == QStringLiteral("auto") && chapter.verticalLtr);
    const bool vertical = verticalLtr || m_writingMode == QStringLiteral("vertical") ||
                    (m_writingMode == QStringLiteral("auto") && chapter.vertical);
    // Grids need the table layout's independent column and continuation logic.
    if (vertical && allowVertical) {
        doc->vertical = std::make_unique<VerticalLayout>();
        doc->vertical->layout(doc, doc->typesetter, pageSize, base, m_lineHeight, pageStarts, blockPages, verticalLtr);
        return qMax(1, int(pageStarts.size()));
    }
    doc->setPageSize(pageSize);
    doc->setLayoutEnabled(true);
    // Keep headings with their following text and avoid single-line paragraph orphans.
    if (balance) flow::balanceLines(doc);
    flow::refinePages(doc, m_contentH);
    int pages = qMax(1, doc->pageCount());
    QVector<int> blockPage;
    blockPage.reserve(doc->blockCount());
    // A single paragraph can span hundreds of pages. Index the laid-out
    // lines, not just the paragraph's bounding box, for every navigation path.
    bool interleaved = false;
    QVector<QPair<int, int>> lineRuns;
    QVector<int> starts(pages, doc->characterCount() - 1);
    starts[0] = 0;
    const auto *layout = doc->documentLayout();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const qreal top = layout->blockBoundingRect(b).top();
        const QTextLayout *lines = b.layout();
        const int count = lines ? lines->lineCount() : 0;
        for (int i = 0; i < qMax(1, count); ++i) {
            const QTextLine line = count ? lines->lineAt(i) : QTextLine();
            const qreal y = top + (line.isValid() ? line.y() + line.height() * 0.5 : 0.0);
            const int page = qBound(0, int(std::floor(y / m_contentH)), pages - 1);
            const int pos = b.position() + (line.isValid() ? line.textStart() : 0);
            starts[page] = qMin(starts.at(page), pos);
            if (lineRuns.isEmpty() || lineRuns.last().second != page) {
                interleaved |= !lineRuns.isEmpty() && page < lineRuns.last().second;
                lineRuns.append({pos, page});
            }
            if (i == 0)
                blockPage.append(page);
        }
    }
    // Cells are stored in logical order, but adjacent columns can independently
    // continue on the next page. Keep those page transitions even after eviction.
    if (interleaved) runs = std::move(lineRuns);
    for (int p = pages - 2; p >= 0; --p)
        if (starts.at(p) == doc->characterCount() - 1) starts[p] = starts.at(p + 1);
    pageStarts = std::move(starts);
    blockPages = std::move(blockPage);
    return pages;
}

bool ReaderEngine::ensureWindow(int chapter, int localPage)
{
    if (!m_incremental || m_docs.empty()) return false;
    bool changed = false;
    // Cover a spread, its partial successor during continuous scrolling and
    // the immediately preceding page even for one-page chapters.
    const int ahead = m_activeDual ? 3 : 1;
    for (int i = qMax(0, chapter - 1); i <= qMin(int(m_docs.size()) - 1, chapter + ahead); ++i) {
        changed |= layoutChapter(i);
        if (!m_fragments.at(i).isEmpty()) {
            int target = i == chapter ? localPage : (i < chapter ? INT_MAX : 0);
            changed |= ensureFragments(i, target);
        }
    }
    trimChapters(chapter);
    return changed;
}

void ReaderEngine::trimChapters(int center)
{
    if (!m_incremental) return;
    for (auto it = m_resident.begin(); it != m_resident.end();) {
        const int n = *it;
        if ((n >= center - 2 && n <= center + 3) || n == m_selChapter || n == m_currentChapter ||
            (n == m_paginationCursor && !m_fragments.at(n).isEmpty())) {
            ++it;
        } else {
            m_docs[n].reset();
            it = m_resident.erase(it);
        }
    }
}

void ReaderEngine::updatePaginationIndex(bool publish)
{
    const int local = m_currentPage - chapterStart(m_currentChapter);
    const int previousPage = m_currentPage;
    const int before = m_totalPages;
    m_chapterStart.resize(m_chapterPages.size() + 1);
    m_chapterStart[0] = 0;
    for (int i = 0; i < m_chapterPages.size(); ++i)
        m_chapterStart[i + 1] = m_chapterStart.at(i) + m_chapterPages.at(i);
    m_totalPages = m_chapterStart.last();
    if (!publish || !m_totalPages) return;
    const int first = chapterStart(m_currentChapter);
    m_currentPage = qBound(first, first + local, first + m_chapterPages.value(m_currentChapter, 1) - 1);
    if (m_activeDual && (m_currentPage & 1)) --m_currentPage;
    m_currentChapter = chapterForGlobalPage(m_currentPage);
    buildToc();
    buildAnnotationsVariant();
    if (!m_hits.isEmpty()) {
        for (auto &h : m_hits) {
            h.localPage = pageForPosition(h.chapter, h.pos);
            h.globalPage = chapterStart(h.chapter) + h.localPage;
        }
        m_searchVariants = buildSearchVariant();
        emit searchChanged();
    }
    if (before != m_totalPages) emit totalPagesChanged();
    emit tocChanged();
    emit bookmarksChanged();
    emit annotationsChanged();
    if (m_currentPage != previousPage || before != m_totalPages) emit currentPageChanged();
    emit paginationChanged();
    emit presentationChanged();
}

void ReaderEngine::continuePagination()
{
    if (!m_book || m_book->fixedLayout || !m_incremental || m_cachePaused || m_resizePending) return;
    QElapsedTimer time;
    time.start();
    bool changed = false;
    while (m_paginationCursor < int(m_docs.size())) {
        const int next = m_paginationCursor;
        if (!m_measured.at(next)) {
            changed |= layoutChapter(next);
            const auto &parts = m_fragments.at(next);
            while (m_fragmentCursor < parts.size() && parts.at(m_fragmentCursor).measured) ++m_fragmentCursor;
            if (m_fragmentCursor < parts.size()) changed |= measureFragment(next, m_fragmentCursor++, false);
        }
        if (m_measured.at(next)) {
            ++m_paginationCursor;
            m_fragmentCursor = 0;
        }
        trimChapters(m_currentChapter);
        if (time.elapsed() >= 6) break;
    }
    if (m_paginationCursor < int(m_docs.size())) m_paginationTimer.start();
    if (changed) updatePaginationIndex(true);
    else emit paginationChanged();
}

void ReaderEngine::preprocessText(BookTextDocument *doc) const
{
    if (!doc)
        return;
    struct Replacement {
        int start;
        int length;
        QString text;
        QTextCharFormat format;
    };
    QVector<Replacement> edits;
    QVector<int> insertions;
    QVector<TextProjection::Expansion> objects;
    static const QString closing = QStringLiteral("，。、；：？！）》」』】〉…—・,.!?:;)]}％‰℃");
    static const QString opening = QStringLiteral("（《「『【〈([{￥$");
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid()) continue;
            const QTextCharFormat cf = f.charFormat();
            if (cf.isImageFormat()) {
                const auto uri = cf.toImageFormat().name();
                if (doc->typesetter && uri.startsWith(QStringLiteral("mread-inline:/"))) {
                    for (int i = 0; i < f.length(); ++i) {
                        QTextCharFormat object;
                        QString original;
                        if (doc->typesetter->decode(uri, &object, &original)) {
                            objects.append({f.position() + i, original});
                            edits.append({f.position() + i, 1, QString(QChar::ObjectReplacementCharacter), object});
                        }
                    }
                }
                continue;
            }
            const QString t = f.text();
            for (int i = 0; i < t.size(); ++i)
                if (flow::directionControl(t.at(i))) objects.append(TextProjection::Expansion{f.position() + i, QString()});
            if (isCodeFragment(cf))
                continue;
            if (t.isEmpty())
                continue;
            const bool isAnchor = cf.isAnchor();
            QString result;
            qsizetype start = 0;
            for (qsizetype i = 1; i < t.size(); ++i) {
                const QChar left = t.at(i - 1), right = t.at(i);
                QChar insertion;
                if ((closing.contains(right) && !left.isSpace() && left != kWordJoiner)
                    || (opening.contains(left) && !right.isSpace() && right != kWordJoiner))
                    insertion = kWordJoiner;
                else if (!isAnchor && ((isCjkChar(left) && isLatinAlnum(right)) || (isLatinAlnum(left) && isCjkChar(right))))
                    insertion = kNarrowNbsp;
                if (insertion.isNull())
                    continue;
                result.append(QStringView(t).sliced(start, i - start));
                insertions.append(f.position() + int(i));
                result.append(insertion);
                start = i;
            }
            if (start > 0) {
                result.append(QStringView(t).sliced(start));
                edits.append({f.position(), f.length(), std::move(result), cf});
            }
        }
    }
    doc->projection.build(doc->toPlainText(), insertions, objects);
    if (edits.isEmpty())
        return;
    // One edit per styled fragment, in reverse order so positions stay valid.
    QTextCursor cur(doc);
    cur.beginEditBlock();
    for (auto it = edits.crbegin(); it != edits.crend(); ++it) {
        cur.setPosition(it->start);
        cur.setPosition(it->start + it->length, QTextCursor::KeepAnchor);
        cur.insertText(it->text, it->format);
    }
    cur.endEditBlock();
}

void ReaderEngine::applyThemeToDocuments()
{
    if (!m_book || m_book->fixedLayout)
        return;
    const ThemeSpec &theme = currentTheme();
    QList<QTextDocument *> visible;
    for (int index : std::as_const(m_resident)) {
        const auto &source = m_docs.at(index);
        if (!source) continue;
        if (source->typesetter) source->typesetter->setColor(theme.text);
        if (m_fragments.at(index).isEmpty()) visible.append(source.get());
        else for (const auto &part : source->fragments) visible.append(part.second.get());
    }
    for (auto *doc : std::as_const(visible)) {
        std::function<void(QTextFrame *)> recolor = [&](QTextFrame *parent) {
            for (auto *frame : parent->childFrames()) {
                if (auto *table = qobject_cast<QTextTable *>(frame)) {
                    auto format = table->format();
                    format.setBorderBrush(withAlpha(theme.muted, 120));
                    table->setFormat(format);
                    tintTableCells(table, theme);
                }
                recolor(frame);
            }
        };
        recolor(doc->rootFrame());
        for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
            auto blockFormat = b.blockFormat();
            if (tintBackground(blockFormat, theme)) QTextCursor(b).setBlockFormat(blockFormat);
            const int heading = b.blockFormat().headingLevel();
            QVector<QPair<int, int>> ranges;
            for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (f.isValid() && !f.charFormat().isImageFormat())
                    ranges.append({f.position(), f.length()});
            }
            QTextCursor c(doc);
            for (const auto &r : ranges) {
                c.setPosition(r.first);
                c.setPosition(r.first + r.second, QTextCursor::KeepAnchor);
                QTextCharFormat cf;
                cf.setForeground(heading == 1 || !c.charFormat().anchorHref().isEmpty() ? theme.accent : theme.text);
                if (c.charFormat().hasProperty(originalInkProperty))
                    cf.setForeground(readableInk(c.charFormat().property(originalInkProperty).value<QColor>(), theme));
                const auto old = c.charFormat();
                if (old.hasProperty(originalPaperProperty)) {
                    cf.setProperty(originalPaperProperty, old.property(originalPaperProperty));
                    tintBackground(cf, theme);
                }
                c.mergeCharFormat(cf);
            }
        }
    }
}

void ReaderEngine::setViewSize(qreal width, qreal height, qreal dpr)
{
    if (width < 80.0 || height < 80.0)
        return;
    const bool wasValid = m_geometryValid;
    const bool wasActiveDual = m_activeDual;
    const QSizeF oldSize = m_stageSize;
    const auto previousPan = panFraction();
    m_stageSize = QSizeF(width, height);
    m_dpr = dpr > 0.0 ? dpr : 1.0;
    m_activeDual = m_dualPage && !stripMode() && width >= kDualMinWidth;
    computeLayoutMetrics();
    m_geometryValid = true;

    if (wasActiveDual != m_activeDual)
        emit viewChanged();
    if (!m_book)
        return;
    if (m_book->fixedLayout) {
        if (wasActiveDual != m_activeDual) {
            const int target = pageForLocator(m_anchor);
            Locator position = m_anchor;
            position.panFraction = previousPan;
            position.scrollOffset = m_scrollOffset;
            updateCurrentFromGlobal(target < 0 ? m_currentPage : target, false, true, position);
        } else {
            restorePan(previousPan);
        }
        if (stripMode()) m_scrollOffset = restoredScroll(m_scrollOffset);
        else if (canPan())
            settleScrollForZoom();
        emit zoomChanged();
        emit presentationChanged();
        return;
    }

    const bool sizeChanged = !qFuzzyCompare(oldSize.width(), width) || !qFuzzyCompare(oldSize.height(), height);
    if (!wasValid || m_docs.empty()) {
        repaginateNow();
        return;
    }
    if (wasActiveDual != m_activeDual
        || qAbs(m_paginatedContentSize.width() - m_contentW) > 0.6
        || qAbs(m_paginatedContentSize.height() - m_contentH) > 0.6) {
        if (sizeChanged) {
            m_resizePending = true;
            m_resizeTimer.start(110);
        } else {
            repaginateNow();
        }
    }
}

void ReaderEngine::repaginateNow()
{
    if (!m_book || m_book->fixedLayout)
        return;
    if (!m_geometryValid) {
        m_pendingLocationRestore = true;
        return;
    }
    const bool hadDocs = !m_docs.empty();
    m_resizeTimer.stop();
    m_resizePending = false;
    const bool preserveSelection = hasSelection();
    const Locator anchor = preserveSelection
        ? buildLocator(m_selChapter, qMin(m_selAnchor, m_selPos), m_selText, progress(), -1)
        : (hadDocs ? currentLocation() : m_anchor);
    const int selectionEnd = preserveSelection && m_docs.at(m_selChapter)
        ? m_docs.at(m_selChapter)->projection.toSource(qMax(m_selAnchor, m_selPos)) : -1;
    const int oldChapter = m_currentChapter;
    const int oldLocal = hadDocs ? localPageForGlobal(m_currentPage) : 0;
    const qreal oldRatio = hadDocs ? chapterRatio(oldChapter, oldLocal) : m_savedRatio;
    m_activeDual = m_dualPage && m_stageSize.width() >= kDualMinWidth;
    computeLayoutMetrics();
    if (m_inkActive)
        clearInkState();
    emit inkStateChanged();

    buildChapterPages(anchor);
    if (preserveSelection) {
        if (hasSelection() && m_docs.at(m_selChapter) && anchor.textOffset >= 0 && selectionEnd > anchor.textOffset &&
            selectionEnd <= m_docs.at(m_selChapter)->projection.text().size()) {
            const auto &projection = m_docs.at(m_selChapter)->projection;
            const bool backwards = m_selAnchor > m_selPos;
            m_selAnchor = projection.toView(int(anchor.textOffset));
            m_selPos = projection.toView(selectionEnd, true);
            if (backwards) std::swap(m_selAnchor, m_selPos);
            m_selStartPage = pageForPosition(m_selChapter, m_selAnchor);
            const auto text = m_selText;
            updateSelectedTextForRange();
            if (m_selText == text) emit selectionChanged();
            else clearSelectionInternal();
        } else {
            clearSelectionInternal();
        }
    }
    buildToc();
    m_paginatedContentSize = QSizeF(m_contentW, m_contentH);
    m_paginatedDual = m_activeDual;

    const int targetChapter = qBound(0, hadDocs ? oldChapter : m_savedChapter, qMax(0, static_cast<int>(m_book->chapters.size()) - 1));
    const qreal targetRatio = hadDocs ? oldRatio : m_savedRatio;
    const int local = pageForRatioInChapter(targetChapter, targetRatio);
    const int anchoredPage = pageForLocator(anchor);
    m_anchor = anchoredPage >= 0 ? anchor : Locator();
    int newPage = anchoredPage >= 0 ? anchoredPage : chapterStart(targetChapter) + local;
    newPage = qBound(0, newPage, qMax(0, m_totalPages - 1));
    if (m_activeDual)
        newPage -= newPage % 2;
    m_currentPage = newPage;
    m_currentChapter = chapterForGlobalPage(newPage);
    if (ensureWindow(m_currentChapter, localPageForGlobal(newPage))) updatePaginationIndex(false);
    m_scrollOffset = newPage + spreadStep() < m_totalPages ? m_anchor.scrollOffset : 0.0;
    m_pendingLocationRestore = false;
    buildAnnotationsVariant();
    emit annotationsChanged();
    emit bookmarksChanged();
    emit inkStateChanged();

    if (!m_searchQuery.isEmpty()) {
        if (!hadDocs) {
            runSearch();
        } else {
            // Reflow changes page numbers, not text offsets. Keep the current
            // match and any in-progress scan instead of scanning the book again.
            for (auto &hit : m_hits) {
                hit.localPage = pageForPosition(hit.chapter, hit.pos);
                hit.globalPage = chapterStart(hit.chapter) + hit.localPage;
            }
            m_searchVariants = buildSearchVariant();
            emit searchChanged();
        }
    } else {
        m_highlight = Highlight();
    }
    emit totalPagesChanged();
    emit currentPageChanged();
    emit tocChanged();
    emit presentationChanged();
    if (!hadDocs)
        setReadingActive(true);
    // Resizing an idle window should never replace the position of a
    // different window reading the same book. The stored text offset
    // already survives a change of typography.
    if (!hadDocs || m_scrollSaveTimer.isActive())
        saveReadingState();
}

void ReaderEngine::buildToc()
{
    m_toc.clear();
    if (!m_book) {
        buildTocVariant();
        return;
    }
    if (m_book->isPdf) {
        if (m_pdf) {
            const auto rows = m_pdf->outline();
            for (const auto &entry : rows) {
                if (m_toc.size() >= 2000) break;
                const auto data = entry.toMap();
                FlatToc t;
                t.title = data.value(QStringLiteral("title")).toString().left(1024);
                t.fixedPage = t.globalPage = qBound(0, data.value(QStringLiteral("page")).toInt(), qMax(0, m_totalPages - 1));
                t.level = qBound(0, data.value(QStringLiteral("level")).toInt(), 8);
                if (!t.title.isEmpty()) m_toc.append(t);
            }
        }
        buildTocVariant();
        return;
    }
    if (m_book->fixedLayout) {
        for (const auto &entry : std::as_const(m_book->toc)) {
            FlatToc t;
            t.title = entry.title;
            t.level = entry.level;
            t.globalPage = t.fixedPage = qBound(0, entry.fixedPage >= 0 ? entry.fixedPage : entry.chapter, qMax(0, m_totalPages - 1));
            m_toc.append(t);
        }
        buildTocVariant();
        return;
    }
    if (m_book->toc.isEmpty()) {
        for (int ch = 0; ch < m_book->chapters.size(); ++ch) {
            FlatToc t;
            t.title = m_book->chapters.at(ch).title;
            t.level = 0;
            t.chapter = ch;
            t.globalPage = chapterStart(ch);
            m_toc.append(t);
        }
    } else {
        for (const TocEntry &e : std::as_const(m_book->toc)) {
            if (e.chapter < 0 || e.chapter >= m_book->chapters.size())
                continue;
            FlatToc t;
            t.title = e.title;
            t.level = e.level;
            t.chapter = e.chapter;
            t.anchor = e.anchor;
            t.block = qMax(0, e.block);
            if (!e.anchor.isEmpty())
                t.block = m_book->chapters.at(e.chapter).anchorBlocks.value(e.anchor, t.block);
            t.globalPage = chapterStart(e.chapter) + pageForBlock(e.chapter, t.block);
            m_toc.append(t);
        }
    }
    buildTocVariant();
}

void ReaderEngine::buildTocVariant()
{
    QVariantList list;
    for (int i = 0; i < m_toc.size(); ++i) {
        const FlatToc &t = m_toc.at(i);
        QVariantMap m;
        m.insert(QStringLiteral("index"), i);
        m.insert(QStringLiteral("title"), t.title);
        m.insert(QStringLiteral("level"), t.level);
        m.insert(QStringLiteral("chapter"), t.chapter);
        m.insert(QStringLiteral("pageIndex"), t.globalPage);
        m.insert(QStringLiteral("page"), t.globalPage + 1);
        m.insert(QStringLiteral("fixedPage"), t.fixedPage);
        list.append(m);
    }
    m_tocVariant = list;
}

void ReaderEngine::normalizeCurrentPage()
{
    if (!m_book)
        return;
    m_currentPage = qBound(0, m_currentPage, qMax(0, m_totalPages - 1));
    if (m_activeDual && m_currentPage % 2 == 1)
        --m_currentPage;
    if (m_book->fixedLayout)
        m_currentChapter = m_currentPage;
    else
        m_currentChapter = chapterForGlobalPage(m_currentPage);
}

void ReaderEngine::saveReadingState()
{
    m_scrollSaveTimer.stop();
    if (!m_library || !m_book || m_bookId.isEmpty() || m_totalPages <= 0)
        return;
    const int local = localPageForGlobal(m_currentPage);
    const qreal ratio = m_book->fixedLayout ? progress() : chapterRatio(m_currentChapter, local);
    m_library->updateReadingState(m_bookId, progress(), m_currentChapter, ratio, currentLocatorVariant());
}

Locator ReaderEngine::buildLocator(int chapter, int pos, const QString &exact, double progression, int page,
                                   const QRectF &rect) const
{
    Locator loc;
    loc.bookId = m_bookId;
    loc.progression = qBound(0.0, progression, 1.0);
    loc.exactText = exact.left(200);
    if (page >= 0) {
        loc.page = page;
        loc.resourceId = QString::number(page);
        loc.rect = rect;
        loc.textOffset = -1;
    } else {
        const int ch = qMax(0, chapter);
        loc.resourceId = QString::number(ch);
        loc.fragment = QStringLiteral("ch%1").arg(ch);
        loc.textOffset = qMax(0, pos);
        if (ch < int(m_docs.size()) && m_docs.at(ch)) {
            const auto &projection = m_docs.at(ch)->projection;
            loc.textOffset = projection.toSource(qMax(0, pos));
            loc.sourceLength = 0;
            const auto &s = projection.text();
            loc.prefix = s.mid(qMax<qint64>(0, loc.textOffset - 32), qMin<qint64>(32, loc.textOffset));
            loc.suffix = s.mid(loc.textOffset + exact.size(), 32);
        }
        loc.cfi = Locator::makeCfi(ch, loc.textOffset);
    }
    return loc;
}

Locator ReaderEngine::currentLocation() const
{
    if (!m_book || m_totalPages <= 0)
        return {};
    Locator loc = m_anchor;
    const int page = pageForLocator(loc);
    // While the window is crossing the dual-page threshold, the existing
    // documents still refer to the layout before the resize.
    const int shown = m_book->fixedLayout ? spreadStep() : (m_paginatedDual ? 2 : 1);
    if (page < m_currentPage || page >= m_currentPage + shown) {
        if (m_book->fixedLayout) {
            loc = buildLocator(m_currentPage, -1, {}, progress(), m_currentPage, QRectF(0, 0, 1, 1));
        } else {
            const int local = localPageForGlobal(m_currentPage);
            const int pos = m_pageStarts.at(m_currentChapter).value(local);
            loc = buildLocator(m_currentChapter, pos, excerptForCurrentPage(), progress(), -1);
        }
    }
    loc.bookId = m_bookId;
    loc.progression = progress();
    loc.scrollOffset = m_scrollOffset;
    if (m_book->fixedLayout)
        loc.panFraction = panFraction();
    return loc;
}

QVariantMap ReaderEngine::currentLocatorVariant() const
{
    return m_totalPages > 0 ? currentLocation().toVariant() : QVariantMap();
}

bool ReaderEngine::goToLocator(const QVariantMap &locatorMap)
{
    const Locator loc = Locator::fromVariant(locatorMap);
    if (m_incremental) {
        bool ok = false;
        int chapter = loc.resourceId.toInt(&ok);
        if (!ok) ok = Locator::parseCfi(loc.cfi, &chapter, nullptr);
        if (ok && chapter >= 0 && chapter < int(m_docs.size()) && layoutChapter(chapter)) updatePaginationIndex(true);
    }
    const int page = pageForLocator(loc);
    if (page < 0)
        return false;
    updateCurrentFromGlobal(page, true, true, loc);
    return true;
}

void ReaderEngine::updateCurrentFromGlobal(int page, bool saveState, bool forceEmit, const Locator &anchor)
{
    if (!m_book || m_totalPages <= 0)
        return;
    if (m_incremental && !m_docs.empty()) {
        const int chapter = chapterForGlobalPage(qBound(0, page, m_totalPages - 1));
        const int previous = m_chapterPages.value(chapter, 1);
        const int local = qBound(0, page - chapterStart(chapter), previous - 1);
        const bool atEnd = page == m_totalPages - 1 && !anchor.isValid();
        const int from = m_fragments.at(chapter).isEmpty() ? -1 : m_pageStarts.at(chapter).value(local, -1);
        if (ensureWindow(chapter, atEnd && local > 0 ? INT_MAX : local)) {
            updatePaginationIndex(true);
            const int count = m_chapterPages.value(chapter, 1);
            const int anchored = pageForLocator(anchor);
            const int adjusted = from >= 0 ? pageForPosition(chapter, from) : qMin(local, count - 1);
            page = anchored >= 0 ? anchored : chapterStart(chapter) + (atEnd && local > 0 ? count - 1 : adjusted);
        }
    }
    const int oldPage = m_currentPage;
    const int target = qBound(0, page, m_totalPages - 1);
    m_currentPage = target;
    if (m_activeDual && m_currentPage % 2 == 1)
        --m_currentPage;
    if (m_book->fixedLayout)
        m_currentChapter = m_currentPage;
    else
        m_currentChapter = chapterForGlobalPage(m_currentPage);
    m_anchor = anchor;
    if (m_book->fixedLayout && m_anchor.page < 0) {
        m_anchor = buildLocator(target, -1, {}, progress(), target);
    } else if (!m_book->fixedLayout && target != m_currentPage && pageForLocator(m_anchor) < 0) {
        const int chapter = chapterForGlobalPage(target);
        const int pos = m_pageStarts.at(chapter).value(localPageForGlobal(target));
        m_anchor = buildLocator(chapter, pos, {}, progress(), -1);
    }
    m_scrollOffset = restoredScroll(anchor.scrollOffset);
    const bool changed = m_currentPage != oldPage;
    if (m_book->fixedLayout && (changed || forceEmit || anchor.panFraction)) {
        restorePan(anchor.panFraction);
        emit zoomChanged();
    }
    if (changed) {
        if (hasSelection())
            clearSelectionInternal();
        if (m_inkActive)
            clearInkState();
        emit currentPageChanged();
        emit bookmarksChanged();
        emit inkStateChanged();
        prefetchPdfNeighbors();
        emit pageNavigated();
    } else if (forceEmit) {
        emit currentPageChanged();
    }
    if (saveState)
        saveReadingState();
    emit presentationChanged();
}

void ReaderEngine::nextPage()
{
    if (!m_book || m_totalPages <= 0)
        return;
    const int target = m_currentPage + spreadStep();
    if (target >= m_totalPages) {
        emit notice(uiTr("已经是最后一页了"));
        return;
    }
    updateCurrentFromGlobal(target, true);
}

void ReaderEngine::prevPage()
{
    if (!m_book || m_totalPages <= 0)
        return;
    if (m_currentPage <= 0) {
        emit notice(uiTr("已经是第一页了"));
        return;
    }
    updateCurrentFromGlobal(qMax(0, m_currentPage - spreadStep()), true);
}

void ReaderEngine::goToPage(int page)
{
    if (!m_book || m_totalPages <= 0)
        return;
    updateCurrentFromGlobal(page, true);
}

// A content position divides the book by chapter, then by original text
// within each chapter. Reflow and synthetic spacing do not move saved pairs.
qreal ReaderEngine::parallelPosition(bool byContent) const
{
    if (!m_book || m_totalPages <= 0) return 0;
    const auto offset = m_currentPage + spreadStep() * m_scrollOffset;
    if (!byContent) return offset;
    if (m_book->fixedLayout) return offset / m_totalPages;
    auto coordinate = [this](int page) -> qreal {
        if (page >= m_totalPages) return 1.;
        const auto ch = chapterForGlobalPage(page);
        const auto local = page - chapterStart(ch);
        qreal fraction = qreal(local) / qMax(1, m_chapterPages.value(ch, 1));
        if (m_docs[ch] && m_pageRuns.at(ch).isEmpty()) {
            const auto &p = m_docs[ch]->projection;
            if (!p.text().isEmpty())
                fraction = qreal(p.toSource(m_pageStarts.at(ch).value(local))) / p.text().size();
        }
        return (ch + fraction) / m_docs.size();
    };
    const auto first = coordinate(m_currentPage);
    if (m_scrollOffset <= 0) return first;
    return first + m_scrollOffset * (coordinate(m_currentPage + spreadStep()) - first);
}

void ReaderEngine::followParallel(qreal position, bool byContent)
{
    if (!m_book || m_totalPages <= 0 || !std::isfinite(position) || m_resizePending) return;
    if (byContent) {
        position = qBound(0., position, 1.);
        if (m_book->fixedLayout) position *= m_totalPages;
        else {
            const auto value = position * m_docs.size();
            const int chapter = qBound(0, int(value), int(m_docs.size()) - 1);
            bool changed = layoutChapter(chapter);
            if (!m_docs[chapter]) return;
            const auto &p = m_docs[chapter]->projection;
            const auto fraction = value - chapter;
            const auto raw = fraction * p.text().size();
            changed |= ensureWindow(chapter, pageForPosition(chapter, p.toView(qRound(raw))));
            if (changed) updatePaginationIndex(true);
            const auto &starts = m_pageStarts.at(chapter);
            if (p.text().isEmpty() || !m_pageRuns.at(chapter).isEmpty()) {
                position = chapterStart(chapter) + fraction * starts.size();
            } else {
                const int page = pageForPosition(chapter, p.toView(qRound(raw)));
                const int left = p.toSource(starts.value(page));
                const int right = page + 1 < starts.size() ? p.toSource(starts.at(page + 1)) : int(p.text().size());
                position = chapterStart(chapter) + page + qBound(0., (raw - left) / qMax(1, right - left), 1.);
            }
        }
    }
    const auto step = spreadStep();
    const auto spread = qBound(0., position / step, qreal(m_totalPages) / step);
    const auto target = qMin((m_totalPages - 1) / step, int(std::floor(spread + 1e-8))) * step;
    const qreal shift = qBound(0., spread - target / step, .999999);
    if (target == m_currentPage) {
        const auto offset = restoredScroll(shift);
        if (qAbs(m_scrollOffset - offset) < .00001) return;
        m_scrollOffset = offset;
        emit presentationChanged();
    } else {
        Locator loc;
        loc.scrollOffset = shift;
        m_scrolling = true;
        updateCurrentFromGlobal(target, false, false, loc);
        m_scrolling = false;
    }
    m_scrollSaveTimer.start();
}

void ReaderEngine::jumpToPage(int page)
{
    if (!m_book || page < 0 || page >= m_totalPages)
        return;
    if (m_incremental && page == m_totalPages - 1 && !m_docs.empty()) {
        if (ensureWindow(int(m_docs.size()) - 1, INT_MAX)) updatePaginationIndex(true);
        page = m_totalPages - 1;
    }
    if (page / spreadStep() != m_currentPage / spreadStep() || m_scrollOffset > 0.0)
        recordHistory();
    goToPage(page);
}

void ReaderEngine::goToChapter(int chapter, int localPage)
{
    if (!m_book || m_book->fixedLayout || m_docs.empty())
        return;
    const int ch = qBound(0, chapter, static_cast<int>(m_book->chapters.size()) - 1);
    if (m_incremental && layoutChapter(ch)) updatePaginationIndex(true);
    const int count = m_chapterPages.value(ch, 1);
    const int local = qBound(0, localPage, qMax(0, count - 1));
    updateCurrentFromGlobal(chapterStart(ch) + local, true);
}

void ReaderEngine::goToToc(int tocIndex)
{
    if (tocIndex < 0 || tocIndex >= m_toc.size() || !m_book)
        return;
    const FlatToc &t = m_toc.at(tocIndex);
    if (m_book->fixedLayout) {
        recordHistory();
        updateCurrentFromGlobal(t.fixedPage, true);
        return;
    }
    goToBlock(t.chapter, t.block);
}

void ReaderEngine::goToBlock(int chapter, int block)
{
    if (chapter < 0 || chapter >= int(m_docs.size()))
        return;
    if (layoutChapter(chapter)) updatePaginationIndex(true);
    const auto target = m_docs.at(chapter)->findBlockByNumber(block);
    const int pos = target.isValid() ? target.position() : 0;
    recordHistory();
    updateCurrentFromGlobal(chapterStart(chapter) + pageForBlock(chapter, block), true, true,
                            buildLocator(chapter, pos, {}, progress(), -1));
}

int ReaderEngine::searchPercent() const
{
    const int count = fixedLayout() ? m_totalPages : int(m_docs.size());
    return count > 0 ? qBound(0, qRound(100.0 * m_searchCursor / count), 100) : 0;
}

void ReaderEngine::runSearch()
{
    m_searchTimer.stop();
    m_hits.clear();
    m_searchVariants.clear();
    m_searchCursor = 0;
    m_searchHeading = true;
    m_searchOffset = 0;
    m_searchLimit = 200;
    m_moreHits = false;
    m_currentSearchIndex = -1;
    m_highlight = Highlight();
    m_fixedHighlightPage = -1;
    m_fixedHighlightRects.clear();
    m_searchNeedle = normalizedForSearch(m_searchQuery, nullptr, fixedLayout()).trimmed();
    m_searching = m_book && !m_searchNeedle.isEmpty() && (!fixedLayout() || hasFixedText());
    if (m_searching)
        continueSearch();
    else
        emit searchChanged();
    emit presentationChanged();
}

// Work in short slices on the owning thread of QPdfDocument/QTextDocument.
// Keep the first unreported match as the cursor for "more" so that a later
// batch never needs to scan the earlier chapters again.
void ReaderEngine::continueSearch()
{
    if (!m_searching || !m_book)
        return;
    QElapsedTimer slice;
    slice.start();
    const bool pdf = fixedLayout();
    const int count = pdf ? m_totalPages : int(m_docs.size());
    const int first = m_searchCursor;
    const auto oldCount = m_hits.size();
    while (m_searchCursor < count) {
        int chapter = m_searchCursor;
        if (m_preferredChapter > 0 && m_preferredChapter < count && chapter <= m_preferredChapter)
            chapter = chapter == 0 ? m_preferredChapter : chapter - 1;

        if (!pdf && m_searchHeading && m_book->chapters.at(chapter).separateTitle) {
            const auto &title = m_book->chapters.at(chapter).title;
            if (collapseWhitespace(title).contains(m_searchNeedle, Qt::CaseInsensitive)) {
                if (m_hits.size() == m_searchLimit) {
                    m_moreHits = true;
                    break;
                }
                SearchHit heading;
                heading.chapter = chapter;
                heading.globalPage = chapterStart(chapter);
                heading.chapterTitle = title;
                heading.snippet = title;
                heading.pos = -1;
                m_hits.append(std::move(heading));
            }
        }
        m_searchHeading = false;
        if (!pdf && !m_docs.at(chapter)) {
            if (layoutChapter(chapter)) updatePaginationIndex(true);
        }
        QString raw = pdf ? fixedText(chapter) : m_docs.at(chapter)->projection.text();
        const auto imageBase = raw.size() + 1;
        if (!pdf && m_ocrPages.contains(chapter)) raw += QLatin1Char('\n') + pageWords(chapter).text;
        QVector<int> rawMap;
        const QString plain = normalizedForSearch(raw, &rawMap, pdf);
        qsizetype start = m_searchOffset;
        while (start < plain.size()) {
            const auto idx = plain.indexOf(m_searchNeedle, start, Qt::CaseInsensitive);
            if (idx < 0)
                break;
            if (m_hits.size() == m_searchLimit) {
                m_moreHits = true;
                m_searchOffset = idx;
                break;
            }
            start = idx + m_searchNeedle.size();
            SearchHit hit;
            hit.chapter = chapter;
            hit.pos = rawMap.at(idx);
            hit.length = rawMap.at(start - 1) - hit.pos + 1;
            const int sourcePos = hit.pos, sourceEnd = hit.pos + hit.length;
            if (!pdf && sourcePos >= imageBase) {
                hit.imageText = true;
                hit.pos = int(sourcePos - imageBase);
            } else if (!pdf) {
                if (sourceEnd > imageBase) continue;
                const auto &projection = m_docs.at(chapter)->projection;
                hit.pos = projection.toView(sourcePos);
                hit.length = projection.toView(sourceEnd, true) - hit.pos;
            }
            hit.localPage = pdf ? chapter : hit.imageText ? 0 : pageForPosition(chapter, hit.pos);
            hit.globalPage = pdf ? chapter : chapterStart(chapter) + hit.localPage;
            hit.chapterTitle = pdf ? uiTr("第 %1 页").arg(chapter + 1)
                                   : m_book->chapters.at(chapter).title;
            if (hit.imageText || (pdf && m_ocrPages.contains(chapter))) hit.chapterTitle += QStringLiteral(" · OCR");
            const int from = qMax(0, sourcePos - (pdf ? 40 : 16));
            const int to = sourceEnd + (pdf ? 52 : 16);
            hit.snippet = collapseWhitespace(raw.mid(from, to - from));
            if (hit.snippet.size() > 160)
                hit.snippet = hit.snippet.left(159) + QStringLiteral("…");
            m_hits.append(std::move(hit));
        }
        if (m_moreHits)
            break;
        m_searchOffset = 0;
        m_searchHeading = true;
        ++m_searchCursor;
        if (m_searchCursor - first >= (pdf ? 16 : 48) || slice.elapsed() >= 8)
            break;
    }

    if (m_incremental) trimChapters(m_currentChapter);
    m_searching = !m_moreHits && m_searchCursor < count;
    if (m_hits.size() != oldCount) {
        if (m_preferredChapter > 0) {
            const auto selected = m_hits.value(m_currentSearchIndex);
            std::stable_sort(m_hits.begin(), m_hits.end(), [](const SearchHit &a, const SearchHit &b) {
                return a.chapter < b.chapter;
            });
            if (m_currentSearchIndex >= 0) {
                for (int i = 0; i < m_hits.size(); ++i) {
                    const auto &hit = m_hits.at(i);
                    if (selected.chapter == hit.chapter && selected.pos == hit.pos) {
                        m_currentSearchIndex = i;
                        break;
                    }
                }
            }
        }
        m_searchVariants = buildSearchVariant();
    }
    if (m_searching)
        m_searchTimer.start();
    emit searchChanged();
}

QVariantList ReaderEngine::buildSearchVariant() const
{
    QVariantList list;
    for (int i = 0; i < m_hits.size(); ++i) {
        const SearchHit &h = m_hits.at(i);
        QVariantMap m;
        m.insert(QStringLiteral("index"), i);
        m.insert(QStringLiteral("chapter"), h.chapter);
        m.insert(QStringLiteral("page"), h.globalPage + 1);
        m.insert(QStringLiteral("pageIndex"), h.globalPage);
        m.insert(QStringLiteral("localPage"), h.localPage);
        m.insert(QStringLiteral("snippet"), h.snippet);
        m.insert(QStringLiteral("chapterTitle"), h.chapterTitle);
        list.append(m);
    }
    return list;
}

void ReaderEngine::setSearchQuery(const QString &query)
{
    if (m_searchQuery != query.trimmed())
        searchFromChapter(query, -1);
}

void ReaderEngine::searchFromChapter(const QString &query, int chapter)
{
    m_preferredChapter = chapter;
    m_searchQuery = query.trimmed();
    runSearch();
}

void ReaderEngine::loadMoreSearchResults()
{
    if (!m_moreHits || m_searching || !m_book)
        return;
    m_searchLimit += 200;
    m_moreHits = false;
    m_searching = true;
    continueSearch();
}

void ReaderEngine::clearSearch()
{
    setSearchQuery(QString());
}

void ReaderEngine::jumpToHit(int index)
{
    if (index < 0 || index >= m_hits.size() || !m_book)
        return;
    recordHistory();
    m_currentSearchIndex = index;
    if (m_incremental && layoutChapter(m_hits.at(index).chapter)) updatePaginationIndex(true);
    const SearchHit hit = m_hits.at(index);
    if (hit.imageText) {
        updateCurrentFromGlobal(chapterStart(hit.chapter), true);
        emit ocrPreview(pageWords(hit.chapter).text, hit.chapterTitle);
        emit searchChanged();
        return;
    }
    if (m_book->fixedLayout) {
        m_highlight = Highlight();
        m_fixedHighlightPage = hit.globalPage;
        m_fixedHighlightRects.clear();
        // Calculating glyph bounds for every match can dominate a PDF search.
        // Only the result the reader actually navigates to needs its geometry.
        if (m_pdf && !m_ocrPages.contains(hit.globalPage)) {
            const auto sel = m_pdf->getSelectionAtIndex(hit.globalPage, hit.pos, hit.length);
            if (sel.isValid() && !sel.bounds().isEmpty())
                m_fixedHighlightRects = normalizedRectList(pdfSelectionPolygons(sel, hit.globalPage));
        } else if (m_ocrPages.contains(hit.globalPage) || m_book->wordPage) {
            const auto layer = pageWords(hit.globalPage);
            m_fixedHighlightRects = normalizedRectList(layer.regions(hit.pos, hit.pos + hit.length));
        }
        updateCurrentFromGlobal(hit.globalPage, true);
        if (!m_fixedHighlightRects.isEmpty() && canPan()) {
            QRectF bbox;
            for (const QRectF &r : std::as_const(m_fixedHighlightRects))
                bbox = bbox.isNull() ? r : bbox.united(r);
            centerOnNormalized(hit.globalPage, bbox.center());
        }
        emit presentationChanged();
    } else {
        m_highlight.valid = true;
        m_highlight.chapter = hit.chapter;
        m_highlight.pos = hit.pos;
        m_highlight.length = hit.length;
        const int targetPage = chapterStart(hit.chapter) + hit.localPage;
        updateCurrentFromGlobal(targetPage, true, true, buildLocator(hit.chapter, hit.pos, hit.snippet, progress(), -1));
    }
    emit searchChanged();
}

void ReaderEngine::goToSearchResult(int resultIndex)
{
    jumpToHit(resultIndex);
}

void ReaderEngine::nextSearchResult()
{
    if (m_searching && (m_hits.isEmpty() || m_currentSearchIndex + 1 == m_hits.size())) {
        emit notice(uiTr("仍在查找后面的匹配内容"));
        return;
    }
    if (m_hits.isEmpty()) {
        emit notice(uiTr("没有找到匹配的内容"));
        return;
    }
    if (m_currentSearchIndex == m_hits.size() - 1 && m_moreHits)
        loadMoreSearchResults();
    if (!m_hits.isEmpty())
        jumpToHit((m_currentSearchIndex + 1) % m_hits.size());
}

void ReaderEngine::prevSearchResult()
{
    if (m_hits.isEmpty())
        return;
    int idx = m_currentSearchIndex - 1;
    if (idx < 0)
        idx = m_hits.size() - 1;
    jumpToHit(idx);
}

int ReaderEngine::bookmarkPage(const QVariantMap &bookmark) const
{
    const int page = pageForLocator(Locator::fromVariant(bookmark.value(QStringLiteral("locator")).toMap()));
    if (page >= 0)
        return page;
    const int chapter = bookmark.value(QStringLiteral("chapter")).toInt();
    if (fixedLayout())
        return chapter;
    if (chapter < 0 || chapter >= int(m_docs.size()))
        return -1;
    return chapterStart(chapter) + pageForRatioInChapter(chapter, bookmark.value(QStringLiteral("ratio")).toDouble());
}

int ReaderEngine::currentBookmarkIndex() const
{
    if (!m_book || !m_library || m_totalPages <= 0)
        return -1;
    const auto list = m_library->bookmarks(m_bookId);
    for (int i = 0; i < list.size(); ++i) {
        const int page = bookmarkPage(list.at(i).toMap());
        if (page >= m_currentPage && page < m_currentPage + spreadStep())
            return i;
    }
    return -1;
}

bool ReaderEngine::isCurrentPageBookmarked() const
{
    return currentBookmarkIndex() >= 0;
}

QVariantList ReaderEngine::bookmarks() const
{
    if (!m_library || m_bookId.isEmpty())
        return {};
    auto list = m_library->bookmarks(m_bookId);
    for (auto &v : list) {
        auto bookmark = v.toMap();
        const int page = bookmarkPage(bookmark);
        if (page >= 0)
            bookmark.insert(QStringLiteral("page"), page + 1);
        v = bookmark;
    }
    return list;
}

QString ReaderEngine::excerptForCurrentPage() const
{
    if (!m_book)
        return QString();
    if (m_book->fixedLayout) {
        if (hasFixedText() && allowsTextCopy()) {
            const QString t = collapseWhitespace(textForReading(0));
            if (!t.isEmpty())
                return t.left(72);
        }
        return uiTr("第 %1 页").arg(m_currentPage + 1);
    }
    const QString text = currentPageText(72);
    return text.isEmpty() ? currentChapterTitle() : text;
}

bool ReaderEngine::toggleBookmark()
{
    if (!m_book || !m_library || m_bookId.isEmpty() || m_totalPages <= 0)
        return false;
    const int existing = currentBookmarkIndex();
    const auto before = m_library->bookmarks(m_bookId).size();
    if (existing >= 0) {
        if (m_library->removeBookmark(m_bookId, existing).size() < before) {
            emit bookmarksChanged();
            emit notice(uiTr("已移除书签"));
        }
        return false;
    }
    const auto excerpt = excerptForCurrentPage();
    Locator loc = currentLocation();
    loc.exactText = excerpt;
    const qreal ratio = fixedLayout() ? progress() : chapterRatio(m_currentChapter, localPageForGlobal(m_currentPage));
    if (m_library->addBookmark(m_bookId, m_currentChapter, ratio, m_currentPage + 1, excerpt, loc.toVariant()).size() <= before)
        return false;
    emit bookmarksChanged();
    emit notice(uiTr("已添加书签"));
    return true;
}

void ReaderEngine::removeBookmark(int index)
{
    if (!m_library || m_bookId.isEmpty())
        return;
    m_library->removeBookmark(m_bookId, index);
    emit bookmarksChanged();
    emit presentationChanged();
}

void ReaderEngine::goToBookmark(int index)
{
    if (!m_book || !m_library || m_bookId.isEmpty())
        return;
    const QVariantList list = m_library->bookmarks(m_bookId);
    if (index < 0 || index >= list.size())
        return;
    recordHistory();
    const QVariantMap bm = list.at(index).toMap();
    if (!goToLocator(bm.value(QStringLiteral("locator")).toMap())) {
        const auto chapter = bm.value(QStringLiteral("chapter")).toInt();
        if (m_incremental && layoutChapter(chapter)) updatePaginationIndex(true);
        const int page = bookmarkPage(bm);
        if (page >= 0)
            goToPage(page);
    }
}

bool ReaderEngine::loadFixedPdf(const QString &path, const QString &password)
{
    stopPdfRender();
    m_pdfPath = path;
    m_pdf = std::make_unique<PdfReadSession>();
    if (!password.isEmpty())
        m_pdf->setPassword(password);
    const auto err = m_pdf->load(path, m_bookId, LibraryStore::managedPdfIds(m_bookId));
    if (err != QPdfDocument::Error::None) {
        const bool needPwd = err == QPdfDocument::Error::IncorrectPassword;
        const auto openMessage = m_pdf->nativeError();
        m_nativePdf = nullptr;
        m_pdf.reset();
        m_pdfPasswordRequired = needPwd;
        emit passwordChanged();
        if (needPwd) {
            setError(password.isEmpty() ? uiTr("此 PDF 受密码保护，请输入密码解锁")
                                        : uiTr("密码不正确，请重试"));
            return false;
        }
        setError(openMessage.isEmpty() ? uiTr("无法打开 PDF 文件") : openMessage);
        return false;
    }
    m_pdfPasswordRequired = false;
    emit passwordChanged();
    m_totalPages = m_pdf->pageCount();
    m_pdfOpenError = m_pdf->nativeError();
    m_nativePdf = m_pdf->available() ? m_pdf.get() : nullptr;
    if (m_nativePdf && m_nativePdf->properties().value(QStringLiteral("scanned")).toInt() < m_totalPages)
        m_pdfScan.start();
    emit pdfToolsChanged();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_pdfCropCache.clear();
    m_thumbCache.clear();
    buildToc();
    return true;
}

bool ReaderEngine::unlockPdf(const QString &password)
{
    if (!m_book || !m_pdfPasswordRequired || recipientPdf()) return false;
    if (m_book->protectedComic) {
        if (password.isEmpty()) {
            setError(uiTr("请输入漫画的打开密码"));
            return false;
        }
        try {
            auto pages = BookLoader::load(m_book->sourcePath, password);
            if (pages.comicPages.isEmpty()) {
                setError(uiTr("密码不正确，无法读取漫画页面"));
                return false;
            }
            *m_book = std::move(pages);
            m_totalPages = int(m_book->comicPages.size());
            m_rtlPages = m_book->rightToLeft;
            loadBookSettingsForCurrent();
            buildToc();
            m_pdfPasswordRequired = false;
            emit passwordChanged();
        } catch (const BookLoadError &e) {
            setError(e.message());
            return false;
        } catch (const std::exception &) {
            setError(uiTr("漫画解码失败，请检查可用内存和文件完整性"));
            return false;
        }
    } else if (!m_book->isPdf || m_pdfPath.isEmpty() || !loadFixedPdf(m_pdfPath, password)) {
        return false;
    }
    finishUnlock();
    return true;
}

void ReaderEngine::cancelRecipient()
{
    if (m_recipientWork.joinable()) m_recipientWork.request_stop();
    if (!m_recipientBusy) return;
    m_recipientBusy = false;
    emit recipientBusyChanged();
}

void ReaderEngine::unlockRecipient(const QUrl &identity, const QString &password)
{
    if (!recipientPdf() || !m_pdfPasswordRequired || m_recipientBusy || m_pdfPath.isEmpty()) return;
    const QFileInfo cert(identity.toLocalFile());
    if (!identity.isLocalFile() || !identity.host().isEmpty() || identity.hasQuery() || identity.hasFragment() ||
        !cert.isAbsolute() || !cert.isFile() || cert.isSymLink() || cert.size()<=0 || cert.size()>(16LL<<20) ||
        (cert.suffix().toLower()!=u"pfx" && cert.suffix().toLower()!=u"p12") || cert==QFileInfo(m_pdfPath)) {
        setError(uiTr("请选择收件人的 PFX 或 P12 证书"));
        return;
    }
    m_recipientBusy = true;
    setError({});
    emit recipientBusyChanged();
    // Do not put the certificate, its file name or password into a model,
    // a persistent task queue or the PDF workspace.
    m_recipientWork = std::jthread([this, path=m_pdfPath, key=cert.absoluteFilePath(), password=QString(password),
                                   gui=thread()](std::stop_token stop) mutable {
        std::unique_ptr<PdfReadSession> pdf;
        try {
            pdf=std::make_unique<PdfReadSession>();
            if (!pdf->openRecipient(path,key,password,stop)) pdf.reset();
        } catch (...) { pdf.reset(); }
        password.clear();
        key.clear();
        if (stop.stop_requested()) return;
        if (pdf) pdf->moveToThread(gui);
        QMetaObject::invokeMethod(this, [this, pdf=std::move(pdf), stop]() mutable {
            if (stop.stop_requested() || !m_recipientBusy || !recipientPdf() || !m_pdfPasswordRequired) return;
            m_recipientBusy=false;
            emit recipientBusyChanged();
            if (!pdf || !pdf->sourceUnchanged()) {
                setError(uiTr("无法用该证书打开。请核对收件人、私钥和证书口令。"));
                emit passwordChanged();
                return;
            }
            m_pdf=std::move(pdf);
            m_nativePdf=nullptr;
            m_totalPages=m_pdf->pageCount();
            m_pdfPasswordRequired=false;
            buildToc();
            emit pdfToolsChanged();
            finishUnlock();
            emit passwordChanged();
        }, Qt::QueuedConnection);
    });
}

void ReaderEngine::finishUnlock()
{
    m_activeDual = m_dualPage && !stripMode() && m_stageSize.width() >= kDualMinWidth;
    m_currentPage = qBound(0, m_savedChapter, qMax(0, m_totalPages - 1));
    if (m_activeDual && m_currentPage % 2 == 1)
        --m_currentPage;
    m_currentChapter = m_currentPage;
    m_scrollOffset = restoredScroll(m_anchor.scrollOffset);
    restorePan(m_anchor.panFraction);
    setReadingActive(true);
    buildAnnotationsVariant();
    setError(QString());
    emit annotationsChanged();
    emit bookmarksChanged();
    emit zoomChanged();
    emit totalPagesChanged();
    emit currentPageChanged();
    emit tocChanged();
    emit bookChanged();
    emit viewChanged();
    emit presentationChanged();
    saveReadingState();
}

QString ReaderEngine::pdfThumbnail(int page, int width)
{
    if (!m_book || (!comic() && !m_pdf) || m_pdfPasswordRequired || page < 0 || page >= m_totalPages)
        return QString();
    const int w = qBound(40, width, 320);
    const QString key = QStringLiteral("%1:%2:%3:%4:%5").arg(page).arg(w).arg(m_rotation).arg(m_cropMargins).arg(m_pdfDark);
    const auto it = m_thumbCache.constFind(key);
    if (it != m_thumbCache.constEnd())
        return it.value();
    qreal pw = 0, ph = 0;
    if (!fixedPageSize(page, &pw, &ph))
        return QString();
    const auto crop = rotatedCropRect(page);
    const auto scale = qMin(2.0 * w / (pw * crop.width()), 4.0 * w / (ph * crop.height()));
    const QSize size(qBound(1, qRound(pw * scale), 2048), qBound(1, qRound(ph * scale), 2048));
    QImage img;
    if (comic()) {
        img = m_book->previewPage ? m_book->previewPage(page, qMax(size.width(), size.height())) : comicImage(page);
        if (m_rotation) img = img.transformed(QTransform().rotate(m_rotation));
    } else img = renderPdfPage(page, size);
    if (img.isNull())
        return QString();
    if (m_cropMargins)
        img = img.copy(QTransform::fromScale(img.width(), img.height()).mapRect(crop).toAlignedRect().intersected(img.rect()));
    img = img.scaled(w, w * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (img.hasAlphaChannel()) {
        QPainter p(&img);
        p.setCompositionMode(QPainter::CompositionMode_DestinationOver);
        p.fillRect(img.rect(), Qt::white);
    }
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    const QString url = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.toBase64());
    if (m_thumbCache.size() >= 240)
        m_thumbCache.clear();
    m_thumbCache.insert(key, url);
    return url;
}

bool ReaderEngine::openBook(const QString &bookId)
{
    if (!m_library)
        return false;
    setError(QString());
    if (m_scrollSaveTimer.isActive())
        saveReadingState();
    m_library->refreshIfChanged();
    const QVariantMap info = m_library->getBook(bookId);
    if (info.isEmpty()) {
        setError(uiTr("找不到这本书"));
        return false;
    }

    m_loading = true;
    emit loadingChanged();
    // Keep the current document intact until the replacement is readable.
    // This also keeps its selection, notes and history on a failed Ctrl+O.
    std::unique_ptr<BookData> loaded;
    const QString path = info.value(QStringLiteral("filePath")).toString();
    try {
        loaded = std::make_unique<BookData>(BookLoader::load(path, {}, {},
            m_library->preferences().value(QStringLiteral("bookFonts")).toBool()));
    } catch (const BookLoadError &e) {
        m_loading = false;
        emit loadingChanged();
        setError(e.message());
        return false;
    } catch (const std::exception &e) {
        m_loading = false;
        emit loadingChanged();
        setError(QString::fromUtf8(e.what()));
        return false;
    }

    clearLoaded();
    m_book = std::move(loaded);
    if (!m_book->isolated && !m_book->embeddedFonts.isEmpty() &&
        m_library->preferences().value(QStringLiteral("bookFonts")).toBool())
        m_book->trustedFonts=[fonts=m_book->embeddedFonts]{ return fonts; };
    m_book->embeddedFonts.clear();
    emit fontsChanged();
    m_bookId = bookId;
    m_title = info.value(QStringLiteral("title")).toString();
    m_author = info.value(QStringLiteral("author")).toString();
    m_formatLabel = info.value(QStringLiteral("formatLabel")).toString();
    m_annotations = m_library->annotationRecords(bookId);
    buildAnnotationsVariant();

    m_savedChapter = qMax(0, info.value(QStringLiteral("chapter")).toInt());
    m_savedRatio = qBound(0.0, info.value(QStringLiteral("chapterProgress")).toDouble(), 1.0);
    m_currentPage = 0;
    m_currentChapter = 0;
    m_totalPages = 0;
    m_highlight = Highlight();
    m_searchQuery.clear();
    m_moreHits = false;
    m_preferredChapter = -1;
    m_searchLimit = 200;
    m_hits.clear();
    m_searchVariants.clear();
    m_currentSearchIndex = -1;
    if (hasSelection())
        clearSelectionInternal();
    if (m_inkActive)
        clearInkState();
    m_pendingLocationRestore = false;
    m_paginationTimer.stop();
    m_incremental = false;
    m_paginationCursor = 0;
    m_resident.clear();
    m_measured.clear();
    m_fragments.clear();
    m_docs.clear();
    m_chapterPages.clear();
    m_blockPages.clear();
    m_pageStarts.clear();
    m_pageRuns.clear();
    m_chapterStart.clear();
    m_fixedZoom = 1.0;
    m_panX = 0.0;
    m_panY = 0.0;
    m_fitWidth = false;
    m_fitHeight = false;
    m_cropMargins = false;
    m_pdfDark = false;
    m_continuous = false;
    m_scrollOffset = 0.0;
    m_rotation = 0;
    m_pdfPath.clear();
    m_pdfPasswordRequired = false;
    m_pdfCropCache.clear();
    m_thumbCache.clear();
    m_footnoteText.clear();
    m_footnoteVisible = false;
    m_fixedHighlightPage = -1;
    m_fixedHighlightRects.clear();
    m_history.clear();
    m_historyIndex = -1;
    emit historyChanged();
    emit passwordChanged();
    emit footnoteChanged();
    // Per-book typography / view settings (falls back to global defaults when absent).
    applySettingsMap(m_defaultSettings);
    m_rtlPages = m_book->rightToLeft;
    m_stripMode = false;
    loadBookSettingsForCurrent();
    emit settingsChanged();
    emit themeChanged();
    emit viewChanged();
    const QVariantMap savedLocatorMap = info.value(QStringLiteral("progressLocator")).toMap();
    m_anchor = Locator::fromVariant(savedLocatorMap);
    if (m_book->fixedLayout && !savedLocatorMap.isEmpty()) {
        const int lp = savedLocatorMap.value(QStringLiteral("page"), -1).toInt();
        if (lp >= 0)
            m_savedChapter = lp;
    }

    bool ok = true;
    if (m_book->isPdf) {
        m_pdfLinked = info.value(QStringLiteral("linkMode")).toBool();
        if (m_book->recipientPdf) {
            m_pdfPath=path;
            m_pdfPasswordRequired=true;
            setPenMode(false);
            ok=false;
            emit passwordChanged();
        } else ok = loadFixedPdf(path);
        if (!ok && m_pdfPasswordRequired) {
            // Keep the book open in a locked state; the UI asks for the password.
            ok = true;
            m_totalPages = 0;
            m_currentPage = 0;
            m_currentChapter = 0;
            emit tocChanged();
        } else if (ok) {
            m_activeDual = m_dualPage && m_stageSize.width() >= kDualMinWidth;
            m_currentPage = qBound(0, m_savedChapter, qMax(0, m_totalPages - 1));
            if (m_activeDual && m_currentPage % 2 == 1)
                --m_currentPage;
            m_currentChapter = m_currentPage;
        }
    } else if (m_book->protectedComic && m_book->comicPages.isEmpty()) {
        m_pdfPasswordRequired = true;
        m_totalPages = m_currentPage = m_currentChapter = 0;
        emit passwordChanged();
        emit tocChanged();
    } else if (m_book->fixedLayout) {
        m_totalPages = m_book->comicPages.size();
        if (!m_book->fixedPages.isEmpty()) {
            m_fixedBuffer = std::make_unique<QBuffer>();
            m_fixedBuffer->setData(printFixedPages(*m_book));
            m_fixedBuffer->open(QIODevice::ReadOnly);
            m_pdf = std::make_unique<PdfReadSession>();
            m_pdf->load(m_fixedBuffer.get());
            ok = m_pdf->status() == QPdfDocument::Status::Ready && m_pdf->pageCount() == m_book->fixedPages.size();
            if (ok) m_totalPages = m_pdf->pageCount();
            else setError(uiTr("无法建立固定版式页面"));
        }
        buildToc();
        m_activeDual = m_dualPage && !stripMode() && m_stageSize.width() >= kDualMinWidth;
        m_currentPage = qBound(0, m_savedChapter, qMax(0, m_totalPages - 1));
        if (m_activeDual && m_currentPage % 2 == 1)
            --m_currentPage;
        m_currentChapter = m_currentPage;
        emit tocChanged();
    } else {
        if (m_geometryValid) {
            repaginateNow();
        } else {
            m_pendingLocationRestore = true;
            m_currentChapter = m_savedChapter;
            m_totalPages = 0;
        }
    }

    if (!ok) {
        m_loading = false;
        emit loadingChanged();
        closeBook();
        return false;
    }
    if (m_book->fixedLayout && !m_pdfPasswordRequired) {
        restorePan(m_anchor.panFraction);
        m_scrollOffset = restoredScroll(m_anchor.scrollOffset);
        setReadingActive(true);
        buildAnnotationsVariant();
    }
    m_loading = false;
    emit loadingChanged();
    emit bookChanged();
    emit bookmarksChanged();
    emit searchChanged();
    emit annotationsChanged();
    emit selectionChanged();
    emit zoomChanged();
    if (m_book && m_book->fixedLayout) {
        emit totalPagesChanged();
        emit currentPageChanged();
        emit viewChanged();
        emit presentationChanged();
        if (ok && !m_pdfPasswordRequired)
            saveReadingState();
    } else if (ok && m_geometryValid && !m_pendingLocationRestore) {
        emit presentationChanged();
    }
    if (ok && m_book && m_book->missingLocalAssets) {
        emit notice(m_book->format == BookFormat::Epub
            ? uiTr("EPUB 清单中的部分文件缺失，请检查原书文件")
            : uiTr("部分图片或样式未加载，可在书架的“编辑书籍信息”中重新关联原文件夹"));
    }
    return ok;
}

void ReaderEngine::clearLoaded()
{
    if (m_recipientWork.joinable()) {
        m_recipientWork.request_stop();
        m_recipientWork.join();
    }
    if (m_recipientBusy) {
        m_recipientBusy=false;
        emit recipientBusyChanged();
    }
    stopPdfRender();
    m_ocrTimer.stop();
    m_ocrRequest.clear();
    m_ocrPages.clear();
    m_ocrCache.clear();
    m_ocrStamp.clear();
    m_comicSerials.clear();
    m_styleCommand.clear();
    m_extensionCss.clear();
    m_searchTimer.stop();
    m_searching = false;
    m_searchCursor = 0;
    m_searchOffset = 0;
    m_searchNeedle.clear();
    if (m_scrollSaveTimer.isActive())
        saveReadingState();
    setReadingActive(false);
    if (m_readMilliseconds >= 2000 && !m_bookId.isEmpty())
        LibraryStore::recordSession(m_bookId, m_readMilliseconds / 1000);
    m_readMilliseconds = 0;
    stopSpeaking();
    closeLookup();
    m_lookupQuery.clear();
    m_lookupResult.clear();
    m_lookupLoading = false;
    setFocusMode(false);
    setPenMode(false);
    setPenEraser(false);
    m_anchor = {};
    m_paginationTimer.stop();
    m_incremental = false;
    m_paginationCursor = 0;
    m_resident.clear();
    m_measured.clear();
    m_fragments.clear();
    m_docs.clear();
    m_chapterPages.clear();
    m_chapterStart.clear();
    m_blockPages.clear();
    m_pageStarts.clear();
    m_pageRuns.clear();
    m_toc.clear();
    m_tocVariant.clear();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_comicCache.clear();
    m_comicSizes.clear();
    m_pdfScan.stop();
    if (m_studio->active()) m_studio->stop();
    m_organizer->cancel();
    m_trust->reset();
    m_inspector->reset();
    m_publication->close();
    m_nativePdf = nullptr;
    m_pdfOpenError.clear();
    m_pdfLinked = false;
    m_cachePaused = false;
    m_pdf.reset();
    m_fixedBuffer.reset();
    m_book.reset();
    for (int id : std::as_const(m_publicationFontIds)) QFontDatabase::removeApplicationFont(id);
    m_publicationFontIds.clear();
    if (m_book) m_book->trustedFonts={};
    emit fontsChanged();
    m_hits.clear();
    m_searchVariants.clear();
    m_currentSearchIndex = -1;
    m_highlight = Highlight();
    m_searchQuery.clear();
    m_moreHits = false;
    m_preferredChapter = -1;
    m_searchLimit = 200;
    m_totalPages = 0;
    m_currentPage = 0;
    m_currentChapter = 0;
    m_pendingLocationRestore = false;
    m_resizePending = false;
    m_resizeTimer.stop();
    m_panX = 0.0;
    m_panY = 0.0;
    m_fixedZoom = 1.0;
    m_checkedTextPage = m_emptyPageNotice = -1;
    m_pageHasText = false;
    m_selActive = false;
    m_selChapter = -1;
    m_selAnchor = 0;
    m_selPos = 0;
    m_selStartPage = -1;
    m_selSourceRanges.clear();
    m_selIsImage = false;
    m_selFixedPage = -1;
    m_selFixedAnchor = QPointF();
    m_selFixedRect = QRectF();
    m_selText.clear();
    m_pdfSelPage = -1;
    m_anchorGlyph = -1;
    m_pdfSelAnchorPt = QPointF();
    m_pdfSelPolys.clear();
    m_fixedHighlightPage = -1;
    m_fixedHighlightRects.clear();
    m_inkActive = false;
    m_inkFixedPage = -1;
    m_inkChapter = -1;
    m_inkLocal = -1;
    m_inkAnchorPos = -1;
    m_inkPoints.clear();
    m_history.clear();
    m_historyIndex = -1;
    m_fitWidth = false;
    m_fitHeight = false;
    m_cropMargins = false;
    m_pdfDark = false;
    m_continuous = false;
    m_scrollOffset = 0.0;
    m_rotation = 0;
    m_pdfPath.clear();
    m_pdfPasswordRequired = false;
    m_pdfCropCache.clear();
    m_thumbCache.clear();
    m_footnoteText.clear();
    m_footnoteVisible = false;
    m_annotations.clear();
    m_annotationVariants.clear();
    emit historyChanged();
    emit inkChanged();
    emit inkStateChanged();
    emit passwordChanged();
    emit footnoteChanged();
}

void ReaderEngine::closeBook()
{
    clearLoaded();
    m_bookId.clear();
    m_title.clear();
    m_author.clear();
    m_formatLabel.clear();
    emit bookChanged();
    emit totalPagesChanged();
    emit currentPageChanged();
    emit tocChanged();
    emit bookmarksChanged();
    emit searchChanged();
    emit annotationsChanged();
    emit selectionChanged();
    emit zoomChanged();
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::setFontSize(int value)
{
    const int v = qBound(14, value, 32);
    if (m_fontSize == v)
        return;
    m_fontSize = v;
    persistBookSettings();
    emit settingsChanged();
    emit zoomChanged();
    if (m_book && !m_book->fixedLayout)
        scheduleRepaginate(0);
    emit presentationChanged();
}

void ReaderEngine::setLineHeight(qreal value)
{
    const qreal v = qBound(1.25, qRound(value * 20.0) / 20.0, 2.3);
    if (qFuzzyCompare(m_lineHeight, v))
        return;
    m_lineHeight = v;
    persistBookSettings();
    emit settingsChanged();
    if (m_book && !m_book->fixedLayout)
        scheduleRepaginate(0);
    emit presentationChanged();
}

void ReaderEngine::setMarginLevel(int value)
{
    const int v = qBound(0, value, 2);
    if (m_marginLevel == v)
        return;
    m_marginLevel = v;
    persistBookSettings();
    emit settingsChanged();
    if (m_book && !m_book->fixedLayout)
        scheduleRepaginate(0);
    emit presentationChanged();
}

void ReaderEngine::setWritingMode(const QString &mode)
{
    if (m_writingMode == mode || (mode != QStringLiteral("auto") && mode != QStringLiteral("horizontal")
                                  && mode != QStringLiteral("vertical") && mode != QStringLiteral("vertical-lr"))) return;
    m_writingMode = mode;
    persistBookSettings();
    emit settingsChanged();
    scheduleRepaginate(0);
}

void ReaderEngine::toggleExtensionStyle(const QString &command, const QString &css)
{
    if (command.isEmpty() || m_styleCommand == command) {
        m_styleCommand.clear();
        m_extensionCss.clear();
    } else {
        m_styleCommand = command;
        m_extensionCss = CssLite::safeStyleSheet(css);
    }
    emit settingsChanged();
    scheduleRepaginate(0);
}

void ReaderEngine::setCustomCss(const QString &css)
{
    if (m_customCss == css) return;
    // The original EPUB view can also apply browser-native selectors and
    // properties. The ordinary Qt view still consumes only safeStyleSheet().
    const bool browserStyle = m_publication->supported() && css.contains(u'{') && css.contains(u'}');
    if (css.size() > 32768 || css.contains(QChar::Null) ||
        (!browserStyle && !css.trimmed().isEmpty() && CssLite::safeStyleSheet(css).isEmpty())) {
        emit notice(uiTr("样式为空或包含不支持的属性，请检查 CSS"));
        return;
    }
    m_customCss = css;
    persistBookSettings();
    emit settingsChanged();
    scheduleRepaginate(0);
}

void ReaderEngine::setFontChoice(const QString &value)
{
    if (value.isEmpty())
        return;
    if (value != QStringLiteral("serif") && value != QStringLiteral("sans") && value != QStringLiteral("kai")
        && value != QStringLiteral("system") && !m_customFontFamilies.contains(value))
        return;
    if (m_fontChoice == value)
        return;
    m_fontChoice = value;
    persistBookSettings();
    emit settingsChanged();
    if (m_book && !m_book->fixedLayout)
        scheduleRepaginate(0);
    emit presentationChanged();
}

void ReaderEngine::setTheme(const QString &value)
{
    const QString id = themeById(value).id;
    if (m_theme == id)
        return;
    m_theme = id;
    persistBookSettings();
    applyThemeToDocuments();
    emit themeChanged();
    emit presentationChanged();
}

void ReaderEngine::setDualPage(bool value)
{
    if (value && stripMode()) setStripMode(false);
    if (m_dualPage == value)
        return;
    const auto position = currentLocation();
    m_dualPage = value;
    persistBookSettings();
    const bool newActive = m_dualPage && m_stageSize.width() >= kDualMinWidth;
    const bool activeChanged = newActive != m_activeDual;
    m_activeDual = newActive;
    emit settingsChanged();
    if (activeChanged)
        emit viewChanged();
    if (!m_book)
        return;
    if (m_book->fixedLayout) {
        const int target = pageForLocator(position);
        updateCurrentFromGlobal(target < 0 ? m_currentPage : target, true, true, position);
        return;
    }
    if (!m_docs.empty() && m_geometryValid)
        repaginateNow();
    else
        emit presentationChanged();
}

void ReaderEngine::setPageAnimation(bool value)
{
    if (m_pageAnimation == value)
        return;
    m_pageAnimation = value;
    persistBookSettings();
    emit settingsChanged();
}

void ReaderEngine::scheduleRepaginate(int delayMs)
{
    if (!m_book || m_book->fixedLayout)
        return;
    if (!m_geometryValid) {
        m_pendingLocationRestore = true;
        return;
    }
    if (delayMs <= 0) {
        repaginateNow();
    } else {
        m_resizePending = true;
        m_resizeTimer.start(delayMs);
    }
}

QVariantMap ReaderEngine::currentSettingsMap() const
{
    QVariantMap m;
    m.insert(QStringLiteral("writingMode"), m_writingMode);
    m.insert(QStringLiteral("customCss"), m_customCss);
    m.insert(QStringLiteral("fontSize"), m_fontSize);
    m.insert(QStringLiteral("lineHeight"), m_lineHeight);
    m.insert(QStringLiteral("marginLevel"), m_marginLevel);
    m.insert(QStringLiteral("fontChoice"), m_fontChoice);
    m.insert(QStringLiteral("theme"), m_theme);
    m.insert(QStringLiteral("dualPage"), m_dualPage);
    m.insert(QStringLiteral("pageAnimation"), m_pageAnimation);
    m.insert(QStringLiteral("continuous"), m_continuous);
    m.insert(QStringLiteral("stripMode"), m_stripMode);
    m.insert(QStringLiteral("rightToLeftPages"), m_rtlPages);
    m.insert(QStringLiteral("fitWidth"), m_fitWidth);
    m.insert(QStringLiteral("fitHeight"), m_fitHeight);
    m.insert(QStringLiteral("fixedZoom"), m_fixedZoom);
    m.insert(QStringLiteral("cropMargins"), m_cropMargins);
    m.insert(QStringLiteral("pdfDark"), m_pdfDark);
    m.insert(QStringLiteral("rotation"), m_rotation);
    return m;
}

void ReaderEngine::applySettingsMap(const QVariantMap &m)
{
    if (m.contains(QStringLiteral("writingMode"))) m_writingMode = m.value(QStringLiteral("writingMode")).toString();
    if (m.contains(QStringLiteral("customCss"))) m_customCss = m.value(QStringLiteral("customCss")).toString().left(32768);
    if (m.contains(QStringLiteral("fontSize")))
        m_fontSize = qBound(14, m.value(QStringLiteral("fontSize")).toInt(), 32);
    if (m.contains(QStringLiteral("lineHeight")))
        m_lineHeight = qBound(1.25, m.value(QStringLiteral("lineHeight")).toDouble(), 2.3);
    if (m.contains(QStringLiteral("marginLevel")))
        m_marginLevel = qBound(0, m.value(QStringLiteral("marginLevel")).toInt(), 2);
    if (m.contains(QStringLiteral("fontChoice")))
        m_fontChoice = m.value(QStringLiteral("fontChoice")).toString();
    if (m.contains(QStringLiteral("theme")))
        m_theme = themeById(m.value(QStringLiteral("theme")).toString()).id;
    if (m.contains(QStringLiteral("dualPage")))
        m_dualPage = m.value(QStringLiteral("dualPage")).toBool();
    if (m.contains(QStringLiteral("pageAnimation")))
        m_pageAnimation = m.value(QStringLiteral("pageAnimation")).toBool();
    if (m.contains(QStringLiteral("continuous")))
        m_continuous = m.value(QStringLiteral("continuous")).toBool();
    if (m.contains(QStringLiteral("stripMode"))) m_stripMode = comic() && m.value(QStringLiteral("stripMode")).toBool();
    if (m.contains(QStringLiteral("rightToLeftPages"))) m_rtlPages = m.value(QStringLiteral("rightToLeftPages")).toBool();
    if (m.contains(QStringLiteral("fitWidth")))
        m_fitWidth = m.value(QStringLiteral("fitWidth")).toBool();
    if (m.contains(QStringLiteral("fitHeight")))
        m_fitHeight = m.value(QStringLiteral("fitHeight")).toBool();
    if (m.contains(QStringLiteral("fixedZoom")))
        m_fixedZoom = qBound(0.5, m.value(QStringLiteral("fixedZoom")).toDouble(), isPdf() ? 12.0 : 4.0);
    if (m.contains(QStringLiteral("cropMargins")))
        m_cropMargins = m.value(QStringLiteral("cropMargins")).toBool();
    if (m.contains(QStringLiteral("pdfDark")))
        m_pdfDark = m.value(QStringLiteral("pdfDark")).toBool();
    if (m.contains(QStringLiteral("rotation"))) {
        const int r = m.value(QStringLiteral("rotation")).toInt();
        m_rotation = (r == 90 || r == 180 || r == 270) ? r : 0;
    }
}

void ReaderEngine::persistBookSettings()
{
    if (!m_book || m_bookId.isEmpty()) {
        m_defaultSettings = currentSettingsMap();
        return;
    }
    if (!LibraryStore::saveBookSettings(m_bookId, QString::fromUtf8(QJsonDocument::fromVariant(currentSettingsMap()).toJson(QJsonDocument::Compact))))
        emit notice(uiTr("阅读设置未保存，请检查书库权限和磁盘空间"));
}

void ReaderEngine::loadBookSettingsForCurrent()
{
    if (m_bookId.isEmpty())
        return;
    const QString json = LibraryStore::loadBookSettings(m_bookId);
    if (json.isEmpty())
        return;
    const QJsonDocument jd = QJsonDocument::fromJson(json.toUtf8());
    if (jd.isObject())
        applySettingsMap(jd.object().toVariantMap());
}

void ReaderEngine::resetTypography()
{
    const auto anchor = currentLocation();
    m_theme = QStringLiteral("paper");
    m_fontSize = 19;
    m_lineHeight = 1.72;
    m_marginLevel = 1;
    m_fontChoice = QStringLiteral("serif");
    m_dualPage = false;
    m_pageAnimation = true;
    m_continuous = false;
    m_stripMode = false;
    m_rtlPages = m_book && m_book->rightToLeft;
    m_customCss.clear();
    m_styleCommand.clear();
    m_extensionCss.clear();
    m_writingMode = QStringLiteral("auto");
    m_scrollOffset = 0.0;
    m_activeDual = false;
    m_fixedZoom = 1.0;
    m_fitWidth = false;
    m_fitHeight = false;
    m_cropMargins = false;
    m_pdfDark = false;
    m_rotation = 0;
    m_panX = m_panY = 0.0;
    m_thumbCache.clear();
    m_pdfCropCache.clear();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    if (m_book && m_book->fixedLayout && m_totalPages > 0) {
        const int page = pageForLocator(anchor);
        updateCurrentFromGlobal(page < 0 ? m_currentPage : page, true, true);
    }
    persistBookSettings();
    emit zoomChanged();
    emit settingsChanged();
    emit themeChanged();
    emit viewChanged();
    if (m_book && !m_book->fixedLayout) {
        applyThemeToDocuments();
        if (m_geometryValid)
            repaginateNow();
    }
    emit presentationChanged();
}

void ReaderEngine::paintStageBackground(QPainter *painter, const QRectF &rect) const
{
    const ThemeSpec &t = currentTheme();
    QLinearGradient g(rect.topLeft(), rect.bottomLeft());
    g.setColorAt(0.0, t.bg.lighter(t.dark ? 118 : 104));
    g.setColorAt(0.55, t.bg);
    g.setColorAt(1.0, t.bg.darker(t.dark ? 110 : 103));
    painter->fillRect(rect, g);
    QRadialGradient glow(rect.center() - QPointF(0, rect.height() * 0.12), qMax(rect.width(), rect.height()) * 0.62);
    QColor glowColor = t.dark ? QColor(255, 255, 255) : QColor(255, 255, 255);
    glowColor.setAlpha(t.dark ? 8 : 36);
    glow.setColorAt(0.0, glowColor);
    glowColor.setAlpha(0);
    glow.setColorAt(1.0, glowColor);
    painter->fillRect(rect, glow);
}

void ReaderEngine::paintReflowPaper(QPainter *p, const QRectF &rect) const
{
    const ThemeSpec &t = currentTheme();
    p->save();
    const QRectF paperRect = rect.adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal radius = 7.0;
    QPainterPath path;
    path.addRoundedRect(paperRect, radius, radius);
    p->fillPath(path, t.paper);

    // Soft top sheen.
    p->save();
    p->setClipPath(path);
    QLinearGradient sheen(paperRect.topLeft(), paperRect.bottomLeft());
    sheen.setColorAt(0.0, QColor(255, 255, 255, t.dark ? 10 : 70));
    sheen.setColorAt(0.16, QColor(255, 255, 255, 0));
    sheen.setColorAt(1.0, QColor(0, 0, 0, t.dark ? 16 : 8));
    p->fillRect(paperRect, sheen);

    if (m_activeDual) {
        const qreal cx = paperRect.center().x();
        QLinearGradient gutter(cx - 34.0, 0, cx + 34.0, 0);
        const int shadowAlpha = t.dark ? 70 : 26;
        gutter.setColorAt(0.0, QColor(0, 0, 0, 0));
        gutter.setColorAt(0.47, QColor(0, 0, 0, shadowAlpha / 2));
        gutter.setColorAt(0.5, QColor(0, 0, 0, shadowAlpha));
        gutter.setColorAt(0.53, QColor(0, 0, 0, shadowAlpha / 2));
        gutter.setColorAt(1.0, QColor(0, 0, 0, 0));
        p->fillRect(QRectF(cx - 34.0, paperRect.top(), 68.0, paperRect.height()), gutter);
        p->setPen(QPen(withAlpha(t.paperEdge.darker(130), 150), 1.0));
        p->drawLine(QPointF(cx, paperRect.top() + 1), QPointF(cx, paperRect.bottom() - 1));
    }
    p->restore();

    p->setPen(QPen(t.paperEdge, 1.0));
    p->setBrush(Qt::NoBrush);
    p->drawPath(path);
    p->restore();
}

void ReaderEngine::paintReflowContent(QPainter *p, const QRectF &slotRect, int globalPage) const
{
    if (!m_book || globalPage < 0 || globalPage >= m_totalPages || m_docs.empty())
        return;
    const int ci = chapterForGlobalPage(globalPage);
    if (ci < 0 || ci >= static_cast<int>(m_docs.size()))
        return;
    const int local = qBound(0, globalPage - chapterStart(ci), m_chapterPages.value(ci, 1) - 1);
    int flowPage = local, basePos = 0;
    auto *doc = pageDocument(ci, flowPage, basePos);
    if (!doc) return;
    const ThemeSpec &theme = currentTheme();

    const QPointF origin(slotRect.left() + m_marginX, slotRect.top() + m_marginTop);
    // Keep TXT headings in the page header. Older annotations and book-
    // marks refer to the body's original offsets, starting at character 0.
    const auto &chapter = m_book->chapters.at(ci);
    if (local == 0 && chapter.separateTitle) {
        p->save();
        QFont header = baseFont();
        header.setPixelSize(qBound(10, int(m_marginTop * 0.48), qMin(22, m_fontSize)));
        header.setWeight(QFont::DemiBold);
        p->setFont(header);
        p->setPen(theme.accent);
        const QFontMetricsF metrics(header);
        const QString label = metrics.elidedText(chapter.title, Qt::ElideRight, m_contentW);
        const QRectF titleRect(origin.x(), slotRect.top(), m_contentW, m_marginTop);
        if (m_highlight.valid && m_highlight.chapter == ci && m_highlight.pos < 0) {
            auto bounds = metrics.boundingRect(titleRect, Qt::AlignCenter, label);
            p->fillRect(bounds.adjusted(-3, 0, 3, 0), theme.highlight);
        }
        p->drawText(titleRect, Qt::AlignCenter, label);
        p->restore();
    }
    QRectF contentRect(origin, QSizeF(m_contentW, m_contentH));
    p->save();
    p->setClipRect(contentRect.intersected(slotRect.adjusted(2, 2, -2, -2)));
    p->translate(origin);

    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.clip = QRectF(0, flowPage * m_contentH, m_contentW, m_contentH);
    ctx.palette.setColor(QPalette::Text, theme.text);

    const int maxPos = qMax(0, doc->characterCount() - 1);
    auto appendRangeSelection = [&](int start, int length, const QTextCharFormat &format) {
        if (length <= 0)
            return;
        start -= basePos;
        if (start >= maxPos || start + length <= 0) return;
        QTextCursor cur(doc);
        cur.setPosition(qBound(0, start, maxPos));
        cur.setPosition(qBound(0, start + length, maxPos), QTextCursor::KeepAnchor);
        auto appendCursor = [&]() {
            if (!cur.hasSelection()) return;
            QAbstractTextDocumentLayout::Selection sel;
            sel.cursor = cur;
            sel.format = format;
            ctx.selections.append(sel);
        };
        if (cur.hasComplexSelection()) {
            // QTextCursor otherwise expands a drag across cells to a rectangle
            // of whole cells, including lines above/below the selected text.
            const int end = qMin(maxPos, start + length);
            for (auto block = doc->findBlock(start); block.isValid() && block.position() < end; block = block.next()) {
                cur.setPosition(qMax(start, block.position()));
                cur.setPosition(qMin(end, block.position() + block.length() - 1), QTextCursor::KeepAnchor);
                appendCursor();
            }
        } else {
            appendCursor();
        }
    };
    auto appendSourceSelection = [&](const SourceRanges &ranges, int start, int length, const QTextCharFormat &format) {
        if (ranges.isEmpty()) return appendRangeSelection(start, length, format);
        const auto &projection = m_docs.at(ci)->projection;
        for (const auto &[from, to] : ranges) {
            const int left = projection.toView(from);
            appendRangeSelection(left, projection.toView(to, true) - left, format);
        }
    };

    if (m_highlight.valid && m_highlight.chapter == ci) {
        QTextCharFormat fmt;
        fmt.setBackground(theme.highlight);
        fmt.setForeground(theme.text);
        appendRangeSelection(m_highlight.pos, m_highlight.length, fmt);
    }

    // Persistent user annotations (highlight / underline / note).
    for (const AnnotationRecord &a : m_annotations) {
        if (a.isArea() || a.isInk() || a.chapter != ci || a.length <= 0)
            continue;
        QTextCharFormat fmt;
        if (a.type == QStringLiteral("underline")) {
            fmt.setUnderlineStyle(QTextCharFormat::SingleUnderline);
            fmt.setUnderlineColor(annotationColor(a.color));
            fmt.setForeground(theme.text);
        } else {
            fmt.setBackground(annotationFill(a.color));
            fmt.setForeground(theme.text);
        }
        appendSourceSelection(a.sourceRanges, a.pos, a.length, fmt);
    }

    // Active text selection.
    if (m_selActive && m_selChapter == ci) {
        const int a = qMin(m_selAnchor, m_selPos);
        const int b = qMax(m_selAnchor, m_selPos);
        QColor selBg = theme.accent;
        selBg.setAlpha(theme.dark ? 105 : 78);
        QTextCharFormat fmt;
        fmt.setBackground(selBg);
        fmt.setForeground(theme.text);
        appendSourceSelection(m_selSourceRanges, a, b - a, fmt);
    }

    p->translate(0.0, -flowPage * m_contentH);
    if (doc->plate) {
        doc->plate->draw(p, ctx);
    } else if (doc->vertical) {
        p->translate(0., flowPage * m_contentH);
        doc->vertical->draw(p, ctx, flowPage);
        p->translate(0., -flowPage * m_contentH);
    } else {
        doc->documentLayout()->draw(p, ctx);
    }

    // Freehand ink anchored to this reflow page (points are normalized to the content rect).
    const QRectF inkRect(0.0, 0.0, m_contentW, m_contentH);
    p->translate(0.0, flowPage * m_contentH);
    for (const AnnotationRecord &a : m_annotations) {
        if (a.isInk() && a.page < 0 && a.chapter == ci && pageForPosition(ci, a.pos) == local)
            drawInkStroke(p, inkRect, a.points, a.stroke, annotationColor(a.color));
    }
    p->restore();
}

void ReaderEngine::clearPageCache()
{
    stopPdfRender();
    if (m_nativePdf) m_nativePdf->trim();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_thumbCache.clear();
    m_comicCache.clear();
    m_pdfCropCache.clear();
    if (!m_cachePaused) emit presentationChanged();
}

qint64 ReaderEngine::pageCacheBytes() const
{
    qint64 bytes = m_pdfCacheBytes + 1024LL * m_comicCache.totalCost();
    for (const auto &entry : m_thumbCache) bytes += 2 * entry.size();
    return bytes;
}

int ReaderEngine::pageCacheLimitMiB() const { return int(pdfCacheLimit() >> 20); }

qint64 ReaderEngine::pdfCacheLimit() const
{
    const int configured = m_library ? m_library->preferences().value(QStringLiteral("pageCacheMiB")).toInt() : 0;
    if (configured > 0) return qint64(configured) << 20;
    // At most a small share of current free memory per visible pane. Sample
    // infrequently so panning across tile boundaries never polls the OS per tile.
    static thread_local QElapsedTimer clock;
    static thread_local qint64 budget = 80LL << 20;
    if (clock.isValid() && clock.elapsed() < 5000) return budget;
    clock.start();
    qint64 available = 0;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) available = qint64(status.ullAvailPhys);
#elif defined(_SC_AVPHYS_PAGES) && defined(_SC_PAGESIZE)
    available = qint64(sysconf(_SC_AVPHYS_PAGES)) * sysconf(_SC_PAGESIZE);
#endif
    if (available > 0) budget = qBound<qint64>(24LL << 20, available / 64, 144LL << 20);
    return budget;
}

bool ReaderEngine::paintPdfTiles(QPainter *p, int page, const QRectF &target, const QRectF &crop,
                                 const QSize &pixelSize, PageLayers *layers, const QRectF &slotClip) const
{
    if ((!m_nativePdf && !recipientPdf()) || pixelSize.isEmpty() || crop.isEmpty()) return false;
    if (qint64(pixelSize.width()) * pixelSize.height() < 1800000 && m_fixedZoom <= 1.25) return false;
    const auto visible = target.intersected(layers ? slotClip : p->clipBoundingRect()).intersected(QRectF(QPointF(), m_stageSize));
    if (visible.isEmpty()) return true;
    const auto w = target.width() / crop.width(), h = target.height() / crop.height();
    const QPointF origin = target.topLeft() - QPointF(crop.x() * w, crop.y() * h);
    const auto sx = w / pixelSize.width(), sy = h / pixelSize.height();
    const QRect full(QPoint(), pixelSize);
    const auto pixels = QTransform::fromScale(1.0 / sx, 1.0 / sy).mapRect(visible.translated(-origin)).toAlignedRect().intersected(full);
    if (pixels.isEmpty()) return true;
    constexpr int side = 512;
    const auto start = layers ? layers->size() : 0;
    bool preview = false;
    const bool schedule = layers && qint64(pixels.width() + 1024) * (pixels.height() + 1024) * 4 < pdfCacheLimit();
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (int y = pixels.top() / side * side; y <= pixels.bottom(); y += side) {
        for (int x = pixels.left() / side * side; x <= pixels.right(); x += side) {
            // A one-pixel overlap keeps the interpolation kernel inside the
            // source image at fractional device ratios and crop boundaries.
            const QRect core = QRect(x, y, side, side).intersected(full);
            const QRect tile = core.adjusted(-1, -1, 1, 1).intersected(full);
            QImage bitmap;
            if (schedule) {
                bitmap = cachedPdfImage(page, pixelSize, tile, m_rotation + (m_pdfDark ? 1000 : 0));
                if (bitmap.isNull() && queuePdfRender(page, pixelSize, tile)) {
                    if (!preview) {
                        const auto scaled = pixelSize.scaled(720, 720, Qt::KeepAspectRatio).expandedTo(QSize(1,1));
                        const auto sample = renderPdfCached(page, scaled);
                        if (!sample.isNull()) {
                            PageLayers background;
                            const QRectF sampleArea(crop.x() * sample.width(), crop.y() * sample.height(),
                                                    crop.width() * sample.width(), crop.height() * sample.height());
                            appendImage(background, sample, m_pdfCache.first().serial, sampleArea, target, visible);
                            if (!background.isEmpty()) layers->insert(start, background.first());
                            preview = true;
                        }
                    }
                    if (preview) continue;
                }
            }
            if (bitmap.isNull()) bitmap = renderPdfCached(page, pixelSize, tile);
            if (bitmap.isNull()) {
                if (layers) layers->resize(start);
                return false;
            }
            const auto dest = QRectF(origin.x() + x * sx, origin.y() + y * sy, core.width() * sx, core.height() * sy);
            const auto part = QRectF(core.translated(-tile.topLeft()));
            if (layers) appendImage(*layers, bitmap, m_pdfCache.first().serial, part, dest, visible);
            else p->drawImage(dest, bitmap, part);
        }
    }
    return true;
}

QImage ReaderEngine::renderPdfCached(int page, const QSize &pixelSize, const QRect &tile) const
{
    if (!m_pdf || m_pdfPasswordRequired)
        return QImage();
    QSize sz = pixelSize;
    constexpr qint64 kMaxRenderPixels = 16000000; // ≈ 64 MB RGBA for one page at most
    if (tile.isEmpty() && qint64(sz.width()) * sz.height() > kMaxRenderPixels) {
        const double s = std::sqrt(double(kMaxRenderPixels) / (double(sz.width()) * double(sz.height())));
        sz = QSize(qMax(1, qRound(sz.width() * s)), qMax(1, qRound(sz.height() * s)));
    }
    const int appearance = m_rotation + (m_pdfDark ? 1000 : 0);
    auto img = cachedPdfImage(page, sz, tile, appearance);
    if (!img.isNull()) return img;
    if (tile.isEmpty()) img = renderPdfPage(page, sz);
    else if (m_nativePdf || recipientPdf()) {
        img = m_pdf->render(page, sz, m_rotation, tile);
        if (!img.isNull() && m_pdfDark) img.invertPixels();
    }
    if (!img.isNull()) cachePdfImage(page, sz, tile, appearance, img);
    return img;
}

QImage ReaderEngine::cachedPdfImage(int page, const QSize &size, const QRect &tile, int appearance) const
{
    for (int i = 0; i < m_pdfCache.size(); ++i) {
        const auto &entry = m_pdfCache.at(i);
        if (entry.page == page && entry.size == size && entry.rotation == appearance && entry.clip == tile) {
            if (i > 0) m_pdfCache.move(i, 0);
            return m_pdfCache.first().image;
        }
    }
    return {};
}

void ReaderEngine::cachePdfImage(int page, const QSize &sz, const QRect &tile, int appearance, const QImage &img) const
{
    PdfCacheItem item;
    item.serial = PageLayer::allocate();
    item.page = page;
    item.size = sz;
    item.rotation = appearance;
    item.clip = tile;
    item.image = img;
    item.bytes = static_cast<qint64>(img.sizeInBytes());
    m_pdfCache.prepend(item);
    m_pdfCacheBytes += item.bytes;
    const qint64 kMaxCacheBytes = pdfCacheLimit();
    while (m_pdfCache.size() > 1 && (m_pdfCache.size() > 144 || m_pdfCacheBytes > kMaxCacheBytes)) {
        m_pdfCacheBytes -= m_pdfCache.last().bytes;
        m_pdfCache.removeLast();
    }
    if (m_pdfCacheBytes < 0)
        m_pdfCacheBytes = 0;
}

QImage ReaderEngine::renderPdfPage(int page, const QSize &pixelSize) const
{
    QPdfDocumentRenderOptions opts;
    if (m_rotation == 90)
        opts.setRotation(QPdfDocumentRenderOptions::Rotation::Clockwise90);
    else if (m_rotation == 180)
        opts.setRotation(QPdfDocumentRenderOptions::Rotation::Clockwise180);
    else if (m_rotation == 270)
        opts.setRotation(QPdfDocumentRenderOptions::Rotation::Clockwise270);
    QImage img;
    if (m_nativePdf) img = m_nativePdf->render(page, pixelSize, m_rotation, QRect(QPoint(), pixelSize));
    if (img.isNull()) {
        opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        img = m_pdf->render(page, pixelSize, opts);
    }
    if (img.isNull())
        return {};
    if (m_cropMargins && !m_pdfCropCache.contains(page))
        computePdfCrop(page, img);
    if (m_pdfDark) {
        QImage opaque(img.size(), QImage::Format_RGB32);
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, img);
        painter.end();
        opaque.invertPixels();
        return opaque;
    }
    return img;
}

QTransform ReaderEngine::pdfRotationTransform() const
{
    switch (m_rotation) {
    case 90:
        return QTransform(0, 1, -1, 0, 1, 0);
    case 180:
        return QTransform(-1, 0, 0, -1, 1, 1);
    case 270:
        return QTransform(0, -1, 1, 0, 0, 1);
    default:
        return QTransform();
    }
}

void ReaderEngine::computePdfCrop(int page, const QImage &rotatedImage) const
{
    if (rotatedImage.isNull())
        return;
    // Downscale for a fast scan, then find the non-white, opaque content bounding box.
    // Keep the alpha channel: QPdfDocument may hand back a transparent page background.
    const QImage small = rotatedImage.scaledToWidth(qMin(240, rotatedImage.width()), Qt::FastTransformation)
                             .convertToFormat(QImage::Format_ARGB32);
    int minX = small.width(), minY = small.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < small.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            const QRgb p = line[x];
            if (qAlpha(p) < 24)
                continue;
            const int lum = (qRed(p) * 299 + qGreen(p) * 587 + qBlue(p) * 114) / 1000;
            if (lum < 242) {
                if (x < minX)
                    minX = x;
                if (x > maxX)
                    maxX = x;
                if (y < minY)
                    minY = y;
                if (y > maxY)
                    maxY = y;
            }
        }
    }
    QRectF crop(0.0, 0.0, 1.0, 1.0);
    if (maxX >= minX && maxY >= minY) {
        const qreal pad = 0.012;
        QRectF rotNorm(qreal(minX) / small.width(), qreal(minY) / small.height(),
                       qreal(maxX - minX + 1) / small.width(), qreal(maxY - minY + 1) / small.height());
        rotNorm = rotNorm.adjusted(-pad, -pad, pad, pad).intersected(QRectF(0.0, 0.0, 1.0, 1.0));
        const QRectF unrot = pdfRotationTransform().inverted().mapRect(rotNorm);
        const QRectF clamped = unrot.intersected(QRectF(0.0, 0.0, 1.0, 1.0));
        // Only crop when it actually removes a meaningful white margin.
        if (clamped.width() > 0.15 && clamped.height() > 0.15 && clamped.width() * clamped.height() < 0.985)
            crop = clamped;
    }
    m_pdfCropCache.insert(page, crop);
}

QRectF ReaderEngine::pdfCropRect(int page) const
{
    if (!m_cropMargins || !m_book || !m_book->isPdf || !m_pdf || m_pdfPasswordRequired)
        return QRectF(0.0, 0.0, 1.0, 1.0);
    auto it = m_pdfCropCache.constFind(page);
    if (it != m_pdfCropCache.constEnd())
        return it.value();
    // Render a small rotated thumbnail to estimate the content box.
    const QSizeF pts = m_pdf->pagePointSize(page);
    if (pts.width() <= 0.0 || pts.height() <= 0.0)
        return QRectF(0.0, 0.0, 1.0, 1.0);
    const bool swap = (m_rotation == 90 || m_rotation == 270);
    const auto size = (swap ? pts.transposed() : pts).scaled(240, 720, Qt::KeepAspectRatio);
    renderPdfPage(page, size.toSize().expandedTo(QSize(1, 1)));
    return m_pdfCropCache.value(page, QRectF(0.0, 0.0, 1.0, 1.0));
}

QRectF ReaderEngine::rotatedCropRect(int page) const
{
    const QRectF crop = pdfCropRect(page);
    if (crop == QRectF(0.0, 0.0, 1.0, 1.0))
        return crop;
    return pdfRotationTransform().mapRect(crop);
}

void ReaderEngine::prefetchPdfNeighbors()
{
    if (m_library && !m_library->preferences().value(QStringLiteral("prefetch")).toBool()) return;
    if (!m_book || !m_book->isPdf || !m_pdf || m_pdfPasswordRequired || m_totalPages <= 0)
        return;
    const int page = m_currentPage + spreadStep();
    if (page < 0 || page >= m_totalPages || !m_geometryValid)
        return;
    const int pageSlots = m_activeDual ? 2 : 1;
    const QRectF avail = fixedSlotAvail(QRectF(0, 0, m_stageSize.width(), m_stageSize.height()), 0, pageSlots);
    qreal pw = 0.0, ph = 0.0;
    if (!fixedPageSize(page, &pw, &ph))
        return;
    const qreal scale = fixedBaseScale(page, avail) * m_fixedZoom;
    const QSize px(qMax(1, qRound(pw * scale * m_dpr)), qMax(1, qRound(ph * scale * m_dpr)));
    if (m_cachePaused || ((m_nativePdf || recipientPdf()) && (m_fixedZoom > 1.25 || qint64(px.width()) * px.height() >= 1800000))) return;
    const auto appearance = m_rotation + (m_pdfDark ? 1000 : 0);
    QTimer::singleShot(60, m_pdf.get(), [this, page, px, appearance]() {
        if (m_cachePaused || page != m_currentPage + spreadStep() || m_pdfPasswordRequired || page >= m_pdf->pageCount()
            || appearance != m_rotation + (m_pdfDark ? 1000 : 0) || !cachedPdfImage(page, px, {}, appearance).isNull()) return;
        if (m_library && !m_library->preferences().value(QStringLiteral("prefetch")).toBool()) return;
        if (queuePdfRender(page, px, {}, true)) dispatchPdfRender();
    });
}

QImage ReaderEngine::comicImage(int page) const
{
    if (!m_book || page < 0 || page >= m_book->comicPages.size())
        return QImage();
    if (const QImage *cached = m_comicCache.object(page))
        return *cached;
    m_comicCache.setMaxCost(qMax<qint64>(24576, pdfCacheLimit() / 1024));
    if (m_book->imagePage) {
        QImage img = m_book->imagePage(page);
        if (!img.isNull()) {
            m_comicSizes.insert(page, img.size());
            m_comicCache.insert(page, new QImage(img), qMax<qint64>(1, (img.sizeInBytes() + 1023) / 1024));
            return img;
        }
    }
    const auto &key = m_book->comicPages.at(page);
    QBuffer buffer;
    buffer.setData(m_book->comicArchive ? m_book->comicArchive->read(key) : m_book->resources.value(key));
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isValid() && (qint64(size.width()) * size.height() > 16LL * 1024 * 1024 || qMax(size.width(), size.height()) > 32760)) {
        const qreal factor = qMin(32760.0 / qMax(size.width(), size.height()),
                                   std::sqrt((16.0 * 1024 * 1024) / (size.width() * qreal(size.height()))));
        reader.setScaledSize(QSize(qMax(1, int(factor * size.width())), qMax(1, int(factor * size.height()))));
    }
    QImage img = reader.read();
    if (img.isNull()) {
        // Keep navigation and saved annotations usable when a single page is corrupt.
        img = QImage(800, 1100, QImage::Format_RGB32);
        img.fill(QColor(QStringLiteral("#FAF6ED")));
        QPainter painter(&img);
        painter.setPen(QColor(QStringLiteral("#655744")));
        QFont font = baseFont();
        font.setPixelSize(26);
        painter.setFont(font);
        painter.drawText(img.rect(), Qt::AlignCenter, uiTr("第 %1 页图片无法读取，请继续翻页").arg(page + 1));
    }
    m_comicSizes.insert(page, img.size());
    m_comicCache.insert(page, new QImage(img), qMax<qint64>(1, (img.sizeInBytes() + 1023) / 1024));
    return img;
}

void ReaderEngine::paintFixedContent(QPainter *p, const QRectF &stageRect, int firstPage, PageLayers *layers) const
{
    if (!m_book || m_totalPages <= 0)
        return;
    const int pageSlots = m_activeDual ? 2 : 1;
    const qreal slotW = stageRect.width() / pageSlots;
    const ThemeSpec &theme = currentTheme();

    for (int slot = 0; slot < pageSlots; ++slot) {
        const int page = firstPage + readingSlot(slot);
        if (page < 0 || page >= m_totalPages)
            continue;
        const QRectF slotRect(stageRect.left() + slot * slotW, stageRect.top(), slotW, stageRect.height());
        const QRectF avail = fixedSlotAvail(stageRect, slot, pageSlots);

        qreal pw = 0.0, ph = 0.0;
        if (!fixedPageSize(page, &pw, &ph))
            continue;
        const QRectF target = stripMode() ? stageRect : fixedPageTarget(page, avail);
        if (target.width() <= 0.0 || target.height() <= 0.0)
            continue;
        const qreal dw = target.width();
        const qreal dh = target.height();
        const bool zoomed = m_fixedZoom > 1.001 || m_fitWidth;

        const auto slotClip = (stripMode() ? slotRect : slotRect.adjusted(4, 4, -4, -4)).intersected(QRectF(QPointF(), m_stageSize));
        if (slotClip.isEmpty()) continue;
        p->save();
        p->setClipRect(slotClip, Qt::IntersectClip);
        p->setPen(Qt::NoPen);
        const int baseShadow = theme.dark ? 90 : 34;
        QPainterPath pagePath;
        if (stripMode()) pagePath.addRect(target);
        else pagePath.addRoundedRect(target, zoomed ? 1.0 : 2.5, zoomed ? 1.0 : 2.5);
        if (layers) {
            const auto surface = [&](const QRectF &area, QColor fill) {
                const auto visible = area.intersected(slotClip);
                if (!visible.isEmpty()) layers->append(PageLayer{visible, {}, {}, fill});
            };
            if (!stripMode()) {
                surface(target.adjusted(-9, -5, 9, 15), QColor(0, 0, 0, baseShadow / 3));
                surface(target.adjusted(-4, 0, 4, 9), QColor(0, 0, 0, baseShadow / 2));
            }
            surface(target, Qt::white);
        } else {
            p->setBrush(QColor(0, 0, 0, baseShadow / 3));
            p->drawRoundedRect(target.adjusted(-9, -5, 9, 15), 9, 9);
            p->setBrush(QColor(0, 0, 0, baseShadow / 2));
            p->drawRoundedRect(target.adjusted(-4, 0, 4, 9), 5, 5);
            p->fillPath(pagePath, QColor(255, 255, 255));
        }
        p->setClipPath(pagePath, Qt::IntersectClip);

        if (m_pdf) {
            const QRectF crop = rotatedCropRect(page);
            const QSize pixelSize(qMax(1, qRound(dw * m_dpr / crop.width())), qMax(1, qRound(dh * m_dpr / crop.height())));
            QImage img;
            if (!paintPdfTiles(p, page, target, crop, pixelSize, layers, slotClip)) img = renderPdfCached(page, pixelSize);
            if (layers && !img.isNull()) {
                const QRectF src(crop.x() * img.width(), crop.y() * img.height(), crop.width() * img.width(), crop.height() * img.height());
                appendImage(*layers, img, m_pdfCache.first().serial, src, target, slotClip);
            } else if (!img.isNull()) {
                img.setDevicePixelRatio(m_dpr);
                p->setRenderHint(QPainter::SmoothPixmapTransform, true);
                const QRectF rotCrop = rotatedCropRect(page);
                if (rotCrop != QRectF(0.0, 0.0, 1.0, 1.0) && rotCrop.width() > 0.01 && rotCrop.height() > 0.01) {
                    img.setDevicePixelRatio(1.0);
                    const QRectF src(rotCrop.x() * img.width(), rotCrop.y() * img.height(),
                                     rotCrop.width() * img.width(), rotCrop.height() * img.height());
                    p->drawImage(target, img, src);
                } else {
                    p->drawImage(target, img);
                }
            }
        } else {
            const QImage img = comicImage(page);
            if (layers && !img.isNull() && m_rotation == 0) {
                if (!m_comicSerials.contains(page)) m_comicSerials.insert(page, PageLayer::allocate());
                appendImage(*layers, img, m_comicSerials.value(page), img.rect(), target, slotClip);
            } else if (!img.isNull()) {
                p->setRenderHint(QPainter::SmoothPixmapTransform, true);
                if (m_rotation != 0) {
                    p->save();
                    p->translate(target.center());
                    p->rotate(m_rotation);
                    const bool swap = m_rotation == 90 || m_rotation == 270;
                    const QSizeF size = swap ? target.size().transposed() : target.size();
                    p->drawImage(QRectF(-size.width() * 0.5, -size.height() * 0.5, size.width(), size.height()), img);
                    p->restore();
                } else {
                    p->drawImage(target, img);
                }
            }
        }

        // All overlays below use normalized unrotated page coordinates, mapped through this transform.
        const QTransform normT = pageNormToTarget(page, target);

        // Full-text search match on a fixed-layout page.
        if (m_fixedHighlightPage == page && !m_fixedHighlightRects.isEmpty()) {
            QColor hi = theme.highlight;
            hi.setAlpha(theme.dark ? 130 : 165);
            p->setPen(Qt::NoPen);
            p->setBrush(hi);
            for (const QRectF &nr : m_fixedHighlightRects) {
                const QRectF r = normT.mapRect(nr);
                if (r.width() > 0.5 && r.height() > 0.5)
                    p->drawRoundedRect(r, 2.0, 2.0);
            }
        }

        drawFixedAnnotations(p, page, target);

        // PDF text-layer selection.
        if (m_pdfSelPage == page && !m_pdfSelPolys.isEmpty()) {
            QColor fill = theme.accent;
            fill.setAlpha(theme.dark ? 105 : 78);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            for (const QPolygonF &poly : m_pdfSelPolys) {
                const QPolygonF mapped = normT.map(poly);
                if (mapped.size() >= 3)
                    p->drawPolygon(mapped);
            }
        }

        // Box area selection.
        if (m_selFixedPage == page && m_selFixedRect.width() > 0.0 && m_selFixedRect.height() > 0.0) {
            const QRectF selRect = normT.mapRect(m_selFixedRect);
            QColor fill = theme.accent;
            fill.setAlpha(theme.dark ? 55 : 40);
            p->fillRect(selRect, fill);
            QPen pen(theme.accent);
            pen.setWidthF(1.6);
            pen.setStyle(Qt::DashLine);
            p->setPen(pen);
            p->setBrush(Qt::NoBrush);
            p->drawRect(selRect);
        }

        p->setPen(QPen(withAlpha(Qt::black, theme.dark ? 80 : 24), 1.0));
        p->setBrush(Qt::NoBrush);
        if (!layers && !stripMode()) p->drawPath(pagePath);
        p->restore();
    }
}

void ReaderEngine::paintSpread(QPainter *p, const QRectF &stageRect, int firstPage, qreal opacity, PageLayers *layers) const
{
    if (!m_book || m_totalPages <= 0)
        return;
    p->save();
    p->setOpacity(p->opacity() * opacity);
    if (layers && (m_nativePdf || recipientPdf())) beginPdfFrame();
    if (stripMode()) {
        p->setClipRect(stageRect, Qt::IntersectClip);
        const auto visible = stripTiles();
        for (const auto &tile : visible)
            paintFixedContent(p, tile.second.translated(stageRect.topLeft()), tile.first, layers);
        p->restore();
        return;
    }
    auto drawOne = [&](const QRectF &rect, int page) {
        if (m_book->fixedLayout) {
            paintFixedContent(p, rect, page, layers);
        } else {
            paintReflowPaper(p, rect);
            const int pageSlots = m_activeDual ? 2 : 1;
            const qreal slotW = rect.width() / pageSlots;
            for (int slot = 0; slot < pageSlots; ++slot) {
                const QRectF slotRect(rect.left() + slot * slotW, rect.top(), slotW, rect.height());
                paintReflowContent(p, slotRect, page + readingSlot(slot));
            }
        }
    };
    if (m_continuous || m_scrollOffset > 0.0005) {
        const qreal shift = m_scrollOffset * stageRect.height();
        drawOne(stageRect.translated(0.0, -shift), firstPage);
        const int next = firstPage + spreadStep();
        if (next < m_totalPages)
            drawOne(stageRect.translated(0.0, stageRect.height() - shift), next);
    } else {
        drawOne(stageRect, firstPage);
    }
    if (layers && (m_nativePdf || recipientPdf())) dispatchPdfRender();
    p->restore();
}

int ReaderEngine::zoomPercent() const
{
    if (m_book && m_book->fixedLayout)
        return qRound(m_fixedZoom * 100.0);
    return qRound(static_cast<qreal>(m_fontSize) * 100.0 / 19.0);
}

void ReaderEngine::setFixedZoom(qreal zoom)
{
    const qreal v = qBound(0.5, qRound(zoom * 100.0) / 100.0, m_nativePdf ? 12.0 : 4.0);
    if (qAbs(m_fixedZoom - v) < 0.001)
        return;
    settleScrollForZoom();
    const auto position = panFraction();
    m_fixedZoom = v;
    restorePan(position);
    if (stripMode()) m_scrollOffset = restoredScroll(m_scrollOffset);
    persistBookSettings();
    m_scrollSaveTimer.start();
    emit zoomChanged();
    emit presentationChanged();
}

void ReaderEngine::zoomAt(qreal x, qreal y, bool enlarge)
{
    const QPointF cursor(x, y);
    const auto hit = hitTestFixedPoint(cursor);
    const auto before = m_fixedZoom;
    if (enlarge)
        zoomIn();
    else
        zoomOut();
    if (hit.page < 0 || !hit.target.contains(cursor) || before == m_fixedZoom || !canPan())
        return;
    if (stripMode()) {
        const QPointF relative = (cursor - hit.target.topLeft()) * (m_fixedZoom / before);
        const QPointF shift = cursor - relative - QPointF((m_stageSize.width() * (1.0 - m_fixedZoom)) / 2.0 + m_panX,
                                                           hit.target.top() * (m_fixedZoom / before));
        panBy(shift.x(), shift.y());
        return;
    }
    if (hit.page < m_currentPage || hit.page >= m_currentPage + spreadStep())
        updateCurrentFromGlobal(hit.page, true);
    const auto target = fixedPageTargetAt(hit.page);
    if (!target.isEmpty()) {
        const auto shift = cursor - pageNormToTarget(hit.page, target).map(hit.norm);
        panBy(shift.x(), shift.y());
    }
}

void ReaderEngine::zoomIn()
{
    if (!m_book)
        return;
    if (m_book->fixedLayout) {
        static const qreal levels[] = {0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 12.0};
        for (qreal level : levels) {
            if (level > m_fixedZoom + 0.01) {
                setFixedZoom(level);
                return;
            }
        }
        return;
    }
    setFontSize(m_fontSize + 1);
}

void ReaderEngine::zoomOut()
{
    if (!m_book)
        return;
    if (m_book->fixedLayout) {
        static const qreal levels[] = {0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 12.0};
        qreal target = 0.5;
        for (qreal level : levels) {
            if (level < m_fixedZoom - 0.01)
                target = level;
        }
        setFixedZoom(target);
        return;
    }
    setFontSize(m_fontSize - 1);
}

void ReaderEngine::resetZoom()
{
    if (!m_book)
        return;
    if (m_book->fixedLayout) {
        setFixedZoom(1.0);
        resetPan();
        m_scrollSaveTimer.start();
        emit zoomChanged();
        return;
    }
    setFontSize(19);
}

void ReaderEngine::fitPage()
{
    if (!m_book || !m_book->fixedLayout)
        return;
    if (stripMode()) setStripMode(false);
    if (m_fitWidth)
        setFitWidth(false);
    else if (m_fitHeight)
        setFitHeight(false);
    else
        resetZoom();
}

void ReaderEngine::panBy(qreal dx, qreal dy)
{
    if (stripMode()) {
        setPan(m_panX + dx, 0.0);
        scrollStrip(-dy);
        return;
    }
    setPan(m_panX + dx, m_panY + dy);
}

bool ReaderEngine::canPan() const
{
    if (stripMode()) return true;
    qreal mx, my;
    panRange(&mx, &my);
    return mx > 0.5 || my > 0.5;
}

void ReaderEngine::settleScrollForZoom()
{
    if (stripMode() || m_scrollOffset <= 0.0)
        return;
    const int page = m_currentPage + (m_scrollOffset >= 0.5 ? spreadStep() : 0);
    m_scrolling = true;
    updateCurrentFromGlobal(page, true, true);
    m_scrolling = false;
}

void ReaderEngine::resetPan()
{
    m_panX = m_fitHeight ? panMaxX() : 0.0;
    m_panY = m_fitWidth ? panMaxY() : 0.0;
}

std::optional<QPointF> ReaderEngine::panFraction() const
{
    if (!m_book || !m_book->fixedLayout)
        return std::nullopt;
    if (!m_geometryValid)
        return m_anchor.panFraction;
    qreal mx, my;
    panRange(&mx, &my);
    if (mx <= 0.5 && my <= 0.5)
        return std::nullopt;
    return QPointF(mx > 0.5 ? m_panX / mx : 0.0, my > 0.5 ? m_panY / my : 0.0);
}

void ReaderEngine::restorePan(const std::optional<QPointF> &fraction)
{
    if (!fraction) {
        resetPan();
        return;
    }
    qreal mx, my;
    panRange(&mx, &my);
    m_panX = mx * qBound(-1.0, fraction->x(), 1.0);
    m_panY = my * qBound(-1.0, fraction->y(), 1.0);
}

void ReaderEngine::setFitWidth(bool value)
{
    if (value && stripMode()) setStripMode(false);
    if (m_fitWidth == value)
        return;
    m_fitWidth = value;
    if (value)
        m_fitHeight = false;
    settleScrollForZoom();
    m_fixedZoom = 1.0;
    resetPan();
    m_scrollSaveTimer.start();
    persistBookSettings();
    emit viewChanged();
    emit zoomChanged();
    emit presentationChanged();
}

void ReaderEngine::setFitHeight(bool value)
{
    if (value && stripMode()) setStripMode(false);
    if (m_fitHeight == value)
        return;
    m_fitHeight = value;
    if (value)
        m_fitWidth = false;
    settleScrollForZoom();
    m_fixedZoom = 1.0;
    resetPan();
    m_scrollSaveTimer.start();
    persistBookSettings();
    emit viewChanged();
    emit zoomChanged();
    emit presentationChanged();
}

void ReaderEngine::setCropMargins(bool value)
{
    if (m_cropMargins == value)
        return;
    m_cropMargins = value;
    if (value)
        m_pdfCropCache.clear();
    settleScrollForZoom();
    resetPan();
    m_scrollSaveTimer.start();
    emit zoomChanged();
    persistBookSettings();
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::setPdfDark(bool value)
{
    if (m_pdfDark == value)
        return;
    m_pdfDark = value;
    persistBookSettings();
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::setContinuous(bool value)
{
    if (stripMode()) {
        if (!value) setStripMode(false);
        return;
    }
    if (m_continuous == value)
        return;
    m_continuous = value;
    settleScrollForZoom();
    persistBookSettings();
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::setFocusMode(bool value)
{
    if (m_focusMode == value)
        return;
    m_focusMode = value;
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::scrollBy(qreal dy)
{
    if (!m_book || m_totalPages <= 0 || m_stageSize.height() <= 0.0)
        return;
    if (stripMode()) { scrollStrip(dy); return; }
    if (canPan())
        return;
    if (!std::isfinite(dy) || qFuzzyIsNull(dy))
        return;
    const int step = spreadStep();
    const qreal last = (m_totalPages - 1) / step;
    const qreal position = qBound(0.0, m_currentPage / step + m_scrollOffset + dy / m_stageSize.height(), last);
    const int spread = int(std::floor(position));
    const qreal offset = position - spread;
    if (spread * step == m_currentPage && qFuzzyCompare(1.0 + offset, 1.0 + m_scrollOffset))
        return;
    m_scrolling = true;
    if (spread * step != m_currentPage) {
        Locator scroll;
        scroll.scrollOffset = offset;
        updateCurrentFromGlobal(spread * step, false, false, scroll);
    } else {
        m_scrollOffset = offset;
        emit presentationChanged();
        emit readingScrolled();
    }
    m_scrolling = false;
    m_scrollSaveTimer.start();
}

qreal ReaderEngine::panMaxX() const
{
    qreal mx = 0.0, my = 0.0;
    panRange(&mx, &my);
    return mx;
}

qreal ReaderEngine::panMaxY() const
{
    qreal mx = 0.0, my = 0.0;
    panRange(&mx, &my);
    return my;
}

void ReaderEngine::panRange(qreal *maxX, qreal *maxY) const
{
    *maxX = 0.0;
    *maxY = 0.0;
    if (!m_book || !m_book->fixedLayout || m_totalPages <= 0 || m_stageSize.width() <= 0.0)
        return;
    if (stripMode()) {
        *maxX = qMax(0.0, m_stageSize.width() * (m_fixedZoom - 1.0) * 0.5);
        return;
    }
    const int count = spreadStep();
    const QRectF stage(QPointF(), m_stageSize);
    for (int i = 0; i < count && m_currentPage + i < m_totalPages; ++i) {
        const QRectF avail = fixedSlotAvail(stage, i, count);
        const QRectF target = fixedPageTarget(m_currentPage + i, avail);
        *maxX = qMax(*maxX, (target.width() - avail.width()) * 0.5);
        *maxY = qMax(*maxY, (target.height() - avail.height()) * 0.5);
    }
}

void ReaderEngine::setPan(qreal x, qreal y)
{
    if (!m_book || !m_book->fixedLayout || !std::isfinite(x) || !std::isfinite(y))
        return;
    qreal mx, my;
    panRange(&mx, &my);
    x = qBound(-mx, x, mx);
    y = qBound(-my, y, my);
    if (m_panX == x && m_panY == y)
        return;
    m_panX = x;
    m_panY = y;
    m_scrollSaveTimer.start();
    emit zoomChanged();
}

void ReaderEngine::rotateClockwise()
{
    if (!m_book || !m_book->fixedLayout)
        return;
    settleScrollForZoom();
    m_rotation = (m_rotation + 90) % 360;
    resetPan();
    if (stripMode()) m_scrollOffset = restoredScroll(m_scrollOffset);
    m_scrollSaveTimer.start();
    m_pdfCache.clear();
    m_pdfCacheBytes = 0;
    m_thumbCache.clear();
    persistBookSettings();
    emit viewChanged();
    emit zoomChanged();
    emit presentationChanged();
}

bool ReaderEngine::fixedPageRawSize(int page, qreal *pw, qreal *ph) const
{
    if (!m_book)
        return false;
    if (m_pdf) {
        if (page < 0 || page >= m_pdf->pageCount())
            return false;
        const QSizeF pts = m_pdf->pagePointSize(page);
        if (pts.width() <= 0.0 || pts.height() <= 0.0)
            return false;
        *pw = pts.width();
        *ph = pts.height();
        return true;
    }
    if (page < 0 || page >= m_book->comicPages.size())
        return false;
    if (m_book->rasterSize) {
        const auto size = m_book->rasterSize(page);
        if (size.isEmpty()) return false;
        *pw = size.width();
        *ph = size.height();
        return true;
    }
    const QSize size = m_comicSizes.contains(page) ? m_comicSizes.value(page) : comicImage(page).size();
    if (size.width() <= 0 || size.height() <= 0)
        return false;
    *pw = size.width();
    *ph = size.height();
    return true;
}

bool ReaderEngine::fixedPageSize(int page, qreal *pw, qreal *ph) const
{
    qreal rw = 0.0, rh = 0.0;
    if (!fixedPageRawSize(page, &rw, &rh))
        return false;
    if (m_rotation == 90 || m_rotation == 270) {
        *pw = rh;
        *ph = rw;
    } else {
        *pw = rw;
        *ph = rh;
    }
    return true;
}

QRectF ReaderEngine::fixedSlotAvail(const QRectF &stageRect, int slot, int pageSlots) const
{
    const qreal slotW = stageRect.width() / pageSlots;
    const QRectF slotRect(stageRect.left() + slot * slotW, stageRect.top(), slotW, stageRect.height());
    return slotRect.adjusted(pageSlots == 1 ? 26.0 : 18.0, 18.0, pageSlots == 1 ? -26.0 : -18.0, -20.0);
}

qreal ReaderEngine::fixedBaseScale(int page, const QRectF &avail) const
{
    qreal pw = 0.0, ph = 0.0;
    if (!fixedPageSize(page, &pw, &ph) || pw <= 0.0 || ph <= 0.0)
        return 1.0;
    // With auto-crop enabled the page target shows only the cropped content box.
    const QRectF rc = rotatedCropRect(page);
    const qreal visW = qMax(1.0, pw * qBound(0.1, rc.width(), 1.0));
    const qreal visH = qMax(1.0, ph * qBound(0.1, rc.height(), 1.0));
    if (m_fitWidth)
        return avail.width() / visW;
    if (m_fitHeight)
        return avail.height() / visH;
    return qMin(avail.width() / visW, avail.height() / visH);
}

QRectF ReaderEngine::fixedPageTarget(int page, const QRectF &avail) const
{
    qreal pw = 0.0, ph = 0.0;
    if (!fixedPageSize(page, &pw, &ph))
        return QRectF();
    const qreal scale = fixedBaseScale(page, avail) * m_fixedZoom;
    const QRectF crop = rotatedCropRect(page);
    const qreal dw = pw * scale * crop.width();
    const qreal dh = ph * scale * crop.height();
    const qreal mx = qMax(0.0, (dw - avail.width()) * 0.5);
    const qreal my = qMax(0.0, (dh - avail.height()) * 0.5);
    return QRectF(avail.center().x() - dw * 0.5 + qBound(-mx, m_panX, mx),
                  avail.center().y() - dh * 0.5 + qBound(-my, m_panY, my), dw, dh);
}

QRectF ReaderEngine::fixedPageTargetAt(int page) const
{
    if (!m_book || !m_book->fixedLayout || m_totalPages <= 0 || page < 0 || page >= m_totalPages)
        return QRectF();
    if (stripMode()) return stripPageRect(page);
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = readingSlot(page % pageSlots);
    const int delta = page / pageSlots - m_currentPage / pageSlots;
    const QRectF stage(0, delta * m_stageSize.height() - scrollShiftY(), m_stageSize.width(), m_stageSize.height());
    return fixedPageTarget(page, fixedSlotAvail(stage, slot, pageSlots));
}

QTransform ReaderEngine::pageNormToTarget(int page, const QRectF &t) const
{
    const qreal W = t.width();
    const qreal H = t.height();
    const qreal L = t.left();
    const qreal T = t.top();
    QTransform base;
    switch (m_rotation) {
    case 90:
        base = QTransform(0.0, H, -W, 0.0, L + W, T);
        break;
    case 180:
        base = QTransform(-W, 0.0, 0.0, -H, L + W, T + H);
        break;
    case 270:
        base = QTransform(0.0, -H, W, 0.0, L, T + H);
        break;
    default:
        base = QTransform(W, 0.0, 0.0, H, L, T);
        break;
    }
    if (m_book && m_book->isPdf && m_cropMargins) {
        const QRectF crop = pdfCropRect(page);
        if (crop.width() > 0.01 && crop.height() > 0.01 && crop != QRectF(0.0, 0.0, 1.0, 1.0)) {
            const QTransform cropT(1.0 / crop.width(), 0.0, 0.0, 1.0 / crop.height(),
                                   -crop.x() / crop.width(), -crop.y() / crop.height());
            return cropT * base;
        }
    }
    return base;
}

QColor ReaderEngine::swatchColor(const QString &key, bool dark) const
{
    return AnnotationColors::stroke(key, dark);
}

QColor ReaderEngine::annotationColor(const QString &key) const
{
    return swatchColor(key, currentTheme().dark);
}

QColor ReaderEngine::annotationFill(const QString &key) const
{
    const bool dark = currentTheme().dark;
    QColor c = AnnotationColors::fill(key, dark);
    c.setAlpha(AnnotationColors::isRgb(key) ? 98 : (dark ? 125 : 175));
    return c;
}

ReaderEngine::DocHit ReaderEngine::hitTestDocPoint(const QPointF &pt) const
{
    DocHit out;
    if (!m_book || m_book->fixedLayout || m_docs.empty() || m_totalPages <= 0)
        return out;
    const qreal stageW = m_stageSize.width();
    const qreal stageH = m_stageSize.height();
    qreal py = pt.y();
    int spreadDelta = 0;
    if ((m_continuous || m_scrollOffset > 0.0005) && stageH > 0.0) {
        qreal yy = pt.y() + m_scrollOffset * stageH;
        while (yy < 0.0) {
            yy += stageH;
            --spreadDelta;
        }
        while (yy >= stageH) {
            yy -= stageH;
            ++spreadDelta;
        }
        py = yy;
    }
    if (pt.x() < 0.0 || py < 0.0 || pt.x() > stageW || py > stageH)
        return out;
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = (pageSlots == 2 && pt.x() >= stageW * 0.5) ? 1 : 0;
    int globalPage = m_currentPage + spreadDelta * pageSlots + readingSlot(slot);
    if (globalPage < 0 || globalPage >= m_totalPages)
        return out;
    const int ci = chapterForGlobalPage(globalPage);
    if (ci < 0 || ci >= static_cast<int>(m_docs.size()))
        return out;
    const int local = qBound(0, globalPage - chapterStart(ci), qMax(0, m_chapterPages.value(ci, 1) - 1));
    const qreal slotW = stageW / pageSlots;
    const QRectF slotRect(slot * slotW, 0.0, slotW, stageH);
    const QPointF origin(slotRect.left() + m_marginX, m_marginTop);
    if (pt.x() < origin.x() - 26.0 || pt.x() > origin.x() + m_contentW + 26.0
        || py < origin.y() - 26.0 || py > origin.y() + m_contentH + 26.0)
        return out;
    int flowPage = local, basePos = 0;
    auto *doc = pageDocument(ci, flowPage, basePos);
    if (!doc) return out;
    const QPointF docPt(pt.x() - origin.x(), py - origin.y() + flowPage * m_contentH);
    int pos = doc->plate ? doc->plate->hitTest(docPt)
                        : doc->vertical ? doc->vertical->hitTest(QPointF(docPt.x(), py - origin.y()), flowPage)
                                     : doc->documentLayout()->hitTest(docPt, Qt::FuzzyHit);
    if (pos < 0)
        return out;
    if (!doc->vertical && !doc->plate && m_pageRuns.at(ci).isEmpty()) {
        const auto &starts = m_pageStarts.at(ci);
        const int from = qMax(0, starts.value(local) - basePos);
        const int to = qMin(doc->characterCount() - 1, starts.value(local + 1, basePos + doc->characterCount() - 1) - basePos);
        if (to > from && (pos <= from || pos >= to)) {
            // Qt's fuzzy hit in the leading above a continued paragraph
            // returns the same start offset across the entire page width.
            // Snap to the closest visible line and preserve the horizontal
            // caret, including for shaped and bidirectional text.
            const auto block = doc->findBlock(pos <= from ? from : to - 1);
            if (block.isValid() && !QTextCursor(block).currentTable() && block.layout()) {
                const int at = pos <= from ? from : to - 1;
                const auto line = block.layout()->lineForTextPosition(at - block.position());
                if (line.isValid()) {
                    const auto origin = doc->documentLayout()->blockBoundingRect(block).topLeft();
                    const qreal gap = docPt.y() - origin.y() - line.y() - line.height() * .5;
                    if (qAbs(gap) <= qMax(line.height(), m_fontSize * m_lineHeight))
                        pos = block.position() + line.xToCursor(docPt.x() - origin.x());
                }
            }
            pos = qBound(from, pos, to);
        }
    }
    out.chapter = ci;
    out.point = docPt;
    out.local = local;
    out.pos = basePos + qBound(0, pos, qMax(0, doc->characterCount() - 1));
    return out;
}

ReaderEngine::FixedHit ReaderEngine::hitTestFixedPoint(const QPointF &pt) const
{
    FixedHit out;
    if (!m_book || !m_book->fixedLayout || m_totalPages <= 0)
        return out;
    if (stripMode()) {
        for (const auto &tile : stripTiles()) {
            if (!tile.second.contains(pt)) continue;
            out.page = tile.first;
            out.target = tile.second;
            out.norm = pageNormToTarget(out.page, out.target).inverted().map(pt);
            break;
        }
        return out;
    }
    const qreal stageW = m_stageSize.width();
    const qreal stageH = m_stageSize.height();
    qreal py = pt.y();
    int spreadDelta = 0;
    if ((m_continuous || m_scrollOffset > 0.0005) && stageH > 0.0) {
        qreal yy = pt.y() + m_scrollOffset * stageH;
        while (yy < 0.0) {
            yy += stageH;
            --spreadDelta;
        }
        while (yy >= stageH) {
            yy -= stageH;
            ++spreadDelta;
        }
        py = yy;
    }
    if (pt.x() < 0.0 || py < 0.0 || pt.x() > stageW || py > stageH)
        return out;
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = (pageSlots == 2 && pt.x() >= stageW * 0.5) ? 1 : 0;
    const int page = m_currentPage + spreadDelta * pageSlots + readingSlot(slot);
    if (page < 0 || page >= m_totalPages)
        return out;
    const QRectF target = fixedPageTargetAt(page);
    if (target.width() <= 0.0 || target.height() <= 0.0)
        return out;
    out.page = page;
    out.target = target;
    const QPointF n = pageNormToTarget(page, target).inverted().map(pt);
    out.norm.setX(qBound(0.0, n.x(), 1.0));
    out.norm.setY(qBound(0.0, n.y(), 1.0));
    return out;
}

bool ReaderEngine::hasSelection() const
{
    if (!m_book)
        return false;
    if (m_book->fixedLayout) {
        if (m_pdfSelPage >= 0)
            return !m_pdfSelPolys.isEmpty() && !m_selText.isEmpty();
        return selectedIsPageArea();
    }
    return m_selActive && m_selChapter >= 0 && m_selChapter < static_cast<int>(m_docs.size())
           && qAbs(m_selPos - m_selAnchor) > 0 && !m_selText.isEmpty();
}

bool ReaderEngine::selectedIsPageArea() const
{
    return m_book && m_book->fixedLayout && m_pdfSelPage < 0 && m_selFixedPage >= 0
           && !m_selFixedRect.isEmpty();
}

void ReaderEngine::clearSelectionInternal()
{
    m_selActive = false;
    m_selChapter = -1;
    m_selAnchor = 0;
    m_selPos = 0;
    m_selStartPage = -1;
    m_selSourceRanges.clear();
    m_selIsImage = false;
    m_selFixedPage = -1;
    m_selFixedAnchor = QPointF();
    m_selFixedRect = QRectF();
    m_pdfSelPage = -1;
    m_anchorGlyph = -1;
    m_pdfSelAnchorPt = QPointF();
    m_pdfSelPolys.clear();
    m_selText.clear();
    emit selectionChanged();
}

void ReaderEngine::clearSelection()
{
    if (m_selActive || m_selFixedPage >= 0 || m_pdfSelPage >= 0 || !m_selText.isEmpty())
        clearSelectionInternal();
}

void ReaderEngine::updateSelectedTextForRange(int endPage)
{
    m_selText.clear();
    m_selIsImage = false;
    if (m_selChapter < 0 || m_selChapter >= static_cast<int>(m_docs.size()))
        return;
    QTextDocument *doc = m_docs.at(m_selChapter).get();
    const int maxPos = qMax(0, doc->characterCount() - 1);
    const int a = qBound(0, qMin(m_selAnchor, m_selPos), maxPos);
    const int b = qBound(0, qMax(m_selAnchor, m_selPos), maxPos);
    if (endPage >= 0) m_selSourceRanges.clear();
    if (a == b) return;
    const auto &projection = m_docs.at(m_selChapter)->projection;
    if (endPage >= 0 && m_selStartPage >= 0 && !m_pageRuns.at(m_selChapter).isEmpty()) {
        const int from = projection.toSource(a), to = projection.toSource(b);
        const auto ranges = sourceRangesForPages(m_selChapter, qMin(m_selStartPage, endPage),
                                                qMax(m_selStartPage, endPage));
        for (const auto &[start, last] : ranges) {
            const int left = qMax(start, from), right = qMin(last, to);
            if (right > left) m_selSourceRanges.append({left, right});
        }
        if (m_selSourceRanges.isEmpty()) return;
    }
    QString text;
    if (m_selSourceRanges.isEmpty()) {
        text = projection.selected(a, b);
    } else {
        for (const auto &[from, to] : std::as_const(m_selSourceRanges)) {
            const auto part = QStringView(projection.text()).mid(from, to - from);
            if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')) && !part.isEmpty() && !part.front().isSpace())
                text += QLatin1Char('\n');
            text += part;
        }
    }
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    text.replace(QChar::LineSeparator, QLatin1Char('\n'));
    text.remove(QChar::ObjectReplacementCharacter);
    bool hasText = !text.trimmed().isEmpty();
    bool hasImage = false;
    if (!hasText) {
        for (QTextBlock blk = doc->begin(); blk.isValid(); blk = blk.next()) {
            if (blk.position() + blk.length() <= a)
                continue;
            if (blk.position() >= b)
                break;
            for (QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (!f.isValid() || !f.charFormat().isImageFormat())
                    continue;
                if (f.position() + f.length() > a && f.position() < b) {
                    hasImage = true;
                    break;
                }
            }
            if (hasImage)
                break;
        }
    }
    m_selIsImage = hasImage && !hasText;
    if (hasText)
        m_selText = text.trimmed();
    else if (hasImage)
        m_selText = uiTr("图片");
}

bool ReaderEngine::beginSelection(qreal x, qreal y, bool forceBox)
{
    if (!m_book || m_totalPages <= 0 || recipientPdf() || (!forceBox && !allowsTextCopy()))
        return false;
    if (m_selActive || m_selFixedPage >= 0 || m_pdfSelPage >= 0 || !m_selText.isEmpty())
        clearSelectionInternal();
    const QPointF pt(x, y);
    if (m_book->fixedLayout) {
        const FixedHit h = hitTestFixedPoint(pt);
        if (h.page < 0 || !h.target.contains(pt))
            return false;
        if (!forceBox && hasFixedText()) {
            // Build one selectable page inside the existing reader sandbox.
            // Glyph indices refer only to this layer, never to Qt search offsets.
            const bool words = m_ocrPages.contains(h.page) || m_book->wordPage;
            if (!words && m_nativePdf) {
                const auto &layer = m_nativePdf->selectionLayer(h.page);
                if (!layer.spans.isEmpty()) {
                    m_checkedTextPage = h.page;
                    m_pageHasText = true;
                    m_pdfSelPage = h.page;
                    m_anchorGlyph = layer.nearestSpan(h.norm, m_pdf->pagePointSize(h.page), false);
                    m_selPos = -1;
                    m_selActive = true;
                    return true;
                }
            }
            if (m_checkedTextPage != h.page) {
                m_checkedTextPage = h.page;
                m_pageHasText = !fixedText(h.page).trimmed().isEmpty();
            }
            if (m_pageHasText && words) {
                const auto layer = pageWords(h.page);
                const auto paper = pageNormToTarget(h.page, h.target).mapRect(QRectF(0, 0, 1, 1)).size();
                const int pos = layer.caret(h.norm, false, m_rotation % 180 ? paper.transposed() : paper);
                if (pos < 0) return false;
                m_selAnchor = pos;
            } else if (m_pageHasText && m_pdf) {
                // Generated pages and unsupported layouts keep the Qt fallback.
                const auto size = m_pdf->pagePointSize(h.page);
                m_pdfSelAnchorPt = {h.norm.x()*size.width(), h.norm.y()*size.height()};
            }
            // Image-only pages still accept clicks on links, fields and notes.
            m_pdfSelPage = h.page;
            m_selActive = true;
            return true;
        }
        m_selFixedPage = h.page;
        m_selFixedAnchor = h.norm;
        m_selFixedRect = QRectF(h.norm, h.norm);
        m_selActive = true;
        m_selIsImage = true;
        m_selText = uiTr("页面区域");
        emit selectionChanged();
        return true;
    }
    const DocHit h = hitTestDocPoint(pt);
    if (h.chapter < 0 || h.pos < 0)
        return false;
    m_selActive = true;
    m_selChapter = h.chapter;
    m_selStartPage = h.local;
    m_selAnchor = h.pos;
    m_selPos = h.pos;
    m_selText.clear();
    m_selIsImage = false;
    emit selectionChanged();
    return true;
}

void ReaderEngine::updateSelection(qreal x, qreal y)
{
    if (!m_selActive || !m_book)
        return;
    const QPointF pt(x, y);
    if (m_book->fixedLayout) {
        if (m_pdfSelPage >= 0 && m_pdfSelPage == m_checkedTextPage && !m_pageHasText) return;
        if (m_pdfSelPage >= 0 && (m_ocrPages.contains(m_pdfSelPage) || m_book->wordPage)) {
            const auto layer = pageWords(m_pdfSelPage);
            const auto target = fixedPageTargetAt(m_pdfSelPage);
            if (target.isEmpty()) return;
            const auto transform = pageNormToTarget(m_pdfSelPage, target);
            const auto cursor = transform.inverted().map(pt);
            const auto paper = transform.mapRect(QRectF(0, 0, 1, 1)).size();
            const auto pos = layer.caret(cursor, true, m_rotation % 180 ? paper.transposed() : paper);
            if (pos < 0) return;
            const int from = qMin(m_selAnchor, pos), to = qMax(m_selAnchor, pos);
            m_selText = layer.text.mid(from, to - from).trimmed();
            m_pdfSelPolys = layer.regions(from, to);
            emit selectionChanged();
            return;
        }
        if (m_pdfSelPage >= 0 && m_pdf && hasFixedText()) {
            const QRectF target = fixedPageTargetAt(m_pdfSelPage);
            if (target.isEmpty())
                return;
            const auto size = m_pdf->pagePointSize(m_pdfSelPage);
            const auto n = pageNormToTarget(m_pdfSelPage, target).inverted().map(pt);
            if (m_nativePdf) {
                const auto &layer = m_nativePdf->selectionLayer(m_pdfSelPage);
                if (!layer.spans.isEmpty()) {
                    if (m_anchorGlyph < 0 || m_anchorGlyph >= layer.spans.size()) return;
                    const int pos = layer.nearestSpan(n, size, true);
                    if (pos < 0 || pos == m_selPos) return;
                    m_selPos = pos;
                    const int first = qMin(pos, m_anchorGlyph), last = qMax(pos, m_anchorGlyph);
                    const int from = layer.spans[first].start, to = layer.spans[last].end;
                    m_selText = layer.text.mid(from, to - from).trimmed();
                    m_selText.replace(QStringLiteral(" \n"), QStringLiteral("\n"));
                    m_pdfSelPolys.clear();
                    for (int i = first; i <= last; ++i)
                        m_pdfSelPolys.append(QPolygonF(layer.spans[i].box));
                    emit selectionChanged();
                    return;
                }
            }
            const QPointF pagePt(qBound(0., n.x(), 1.) * size.width(), qBound(0., n.y(), 1.) * size.height());
            const auto sel = m_pdf->getSelection(m_pdfSelPage, m_pdfSelAnchorPt, pagePt);
            m_pdfSelPolys = pdfSelectionPolygons(sel, m_pdfSelPage);
            m_selText = sel.text().trimmed();
            emit selectionChanged();
            return;
        }
        if (m_selFixedPage < 0)
            return;
        const QRectF target = fixedPageTargetAt(m_selFixedPage);
        const QPointF clamped(qBound(target.left(), pt.x(), target.right()), qBound(target.top(), pt.y(), target.bottom()));
        const QPointF cur = pageNormToTarget(m_selFixedPage, target).inverted().map(clamped);
        m_selFixedRect = QRectF(m_selFixedAnchor, cur).normalized().intersected(QRectF(0, 0, 1, 1));
        // A small diagram can still occupy many screen pixels at high zoom.
        const auto visible = pageNormToTarget(m_selFixedPage, target).mapRect(m_selFixedRect);
        if (visible.width() < 2 || visible.height() < 2) m_selFixedRect = {};
        emit selectionChanged();
        return;
    }
    const DocHit h = hitTestDocPoint(pt);
    if (h.chapter < 0 || h.pos < 0)
        return;
    if (h.chapter != m_selChapter) {
        QTextDocument *doc = m_docs.at(m_selChapter).get();
        m_selPos = h.chapter > m_selChapter ? doc->characterCount() - 1 : 0;
    } else {
        m_selPos = h.pos;
    }
    const int endPage = h.chapter == m_selChapter ? h.local :
                        (h.chapter < m_selChapter ? 0 : m_chapterPages.value(m_selChapter, 1) - 1);
    updateSelectedTextForRange(endPage);
    emit selectionChanged();
}

void ReaderEngine::finishSelection()
{
    if (!m_book)
        return;
    if (!hasSelection()) {
        if (m_pdfSelPage >= 0 && m_pdfSelPage == m_checkedTextPage && !m_pageHasText && m_emptyPageNotice != m_pdfSelPage) {
            m_emptyPageNotice = m_pdfSelPage;
            emit notice(ocrSupported() ? uiTr("本页没有可选文字。可使用「文字识别」，或按 Shift 拖动框选图像。")
                                       : uiTr("本页没有可选文字。按住 Shift 拖动，或切换到「框选」复制图像。"));
        }
        if (m_selActive || m_selFixedPage >= 0 || m_pdfSelPage >= 0)
            clearSelectionInternal();
        return;
    }
    emit selectionChanged();
}

bool ReaderEngine::copySelection()
{
    if (!hasSelection() || !m_book || !allowsTextCopy())
        return false;
    if (m_book->fixedLayout) {
        if (selectedIsPageArea()) {
            const int page = m_selFixedPage;
            const QRectF normalized = pdfRotationTransform().mapRect(m_selFixedRect);
            QImage image;
            if (hasFixedText() && m_pdf) {
                const QSizeF size = m_pdf->pagePointSize(page);
                const bool swap = m_rotation == 90 || m_rotation == 270;
                const auto paper = swap ? size.transposed() : size;
                if (paper.isEmpty()) return false;
                if (m_nativePdf && QGuiApplication::clipboard()) {
                    // Copy only the requested region at the displayed resolution,
                    // never a full poster-sized bitmap just to crop a small figure.
                    const qreal display = fixedPageTargetAt(page).width() * m_dpr / rotatedCropRect(page).width();
                    const qreal scale = qMin(qMax(2., display / paper.width()),
                                             65536. / qMax(paper.width(), paper.height()));
                    const auto pixels = (paper * scale).toSize();
                    const auto clip = QTransform::fromScale(pixels.width(), pixels.height()).mapRect(normalized)
                                          .toAlignedRect().intersected(QRect(QPoint(), pixels));
                    if (!clip.isEmpty() && qint64(clip.width()) * clip.height() <= 16000000) {
                        auto region = m_nativePdf->render(page, pixels, m_rotation, clip);
                        if (!region.isNull()) {
                            if (m_pdfDark) region.invertPixels();
                            QGuiApplication::clipboard()->setImage(region);
                            return true;
                        }
                    }
                }
                image = renderPdfCached(page, (paper * 2.0).toSize());
            } else {
                image = comicImage(page);
                if (m_rotation != 0)
                    image = image.transformed(QTransform().rotate(m_rotation));
            }
            if (image.isNull())
                return false;
            const QRect area = QTransform::fromScale(image.width(), image.height()).mapRect(normalized)
                                   .toAlignedRect().intersected(image.rect());
            if (area.isEmpty() || !QGuiApplication::clipboard())
                return false;
            QImage clipped(area.size(), QImage::Format_RGB32);
            clipped.fill(Qt::white);
            QPainter painter(&clipped);
            painter.drawImage(QPoint(), image, area);
            painter.end();
            QGuiApplication::clipboard()->setImage(clipped);
            return true;
        }
        if (m_pdfSelPage >= 0 && !m_selText.isEmpty()) {
            if (QClipboard *cb = QGuiApplication::clipboard()) {
                cb->setText(m_selText);
                return true;
            }
        }
        return false;
    }
    QTextDocument *doc = m_docs.at(m_selChapter).get();
    const int maxPos = qMax(0, doc->characterCount() - 1);
    const int a = qBound(0, qMin(m_selAnchor, m_selPos), maxPos);
    const int b = qBound(0, qMax(m_selAnchor, m_selPos), maxPos);
    if (a == b)
        return false;
    if (!m_selIsImage) {
        if (m_selText.isEmpty() || !QGuiApplication::clipboard()) return false;
        QGuiApplication::clipboard()->setText(m_selText);
        return true;
    }
    // Image selection.
    for (QTextBlock blk = doc->begin(); blk.isValid(); blk = blk.next()) {
        if (blk.position() + blk.length() <= a)
            continue;
        if (blk.position() >= b)
            break;
        for (QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid() || !f.charFormat().isImageFormat())
                continue;
            if (f.position() + f.length() <= a || f.position() >= b)
                continue;
            const QString name = f.charFormat().toImageFormat().name();
            QVariant res = doc->resource(QTextDocument::ImageResource, QUrl(name));
            if (!res.isValid())
                res = doc->resource(QTextDocument::ImageResource, name);
            QImage img;
            if (res.canConvert<QImage>())
                img = res.value<QImage>();
            if (img.isNull())
                img.load(name);
            if (!img.isNull()) {
                if (QClipboard *cb = QGuiApplication::clipboard()) {
                    cb->setImage(img);
                    return true;
                }
            }
        }
    }
    return false;
}

QString ReaderEngine::addAnnotationFromSelection(const QString &type, const QString &color, const QString &note)
{
    if (!hasSelection() || !m_book || !m_library || m_bookId.isEmpty())
        return QString();
    AnnotationRecord a;
    a.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    a.type = type == QStringLiteral("underline") ? QStringLiteral("underline")
             : (type == QStringLiteral("note") ? QStringLiteral("note") : QStringLiteral("highlight"));
    a.color = AnnotationColors::normalized(color);
    if (a.color.isEmpty()) return {};
    a.note = note;
    if (a.type == QStringLiteral("note") && a.note.trimmed().isEmpty())
        a.type = QStringLiteral("highlight");
    a.createdAt = QDateTime::currentMSecsSinceEpoch();

    if (m_book->fixedLayout) {
        if (m_pdfSelPage >= 0 && !m_pdfSelPolys.isEmpty()) {
            // Scanned pages often provide one box per word. Bridge adjacent
            // fragments on a common baseline, never a gutter or another line.
            a.page = m_pdfSelPage;
            a.chapter = m_pdfSelPage;
            qreal pw = 0, ph = 0;
            fixedPageRawSize(a.page, &pw, &ph);
            a.rects = annotationLines(normalizedRectList(m_pdfSelPolys), QSizeF(pw, ph));
            if (a.rects.isEmpty())
                return QString();
            QRectF bbox;
            for (const auto &r : std::as_const(a.rects)) bbox = bbox.united(r);
            a.x = bbox.x();
            a.y = bbox.y();
            a.w = bbox.width();
            a.h = bbox.height();
            a.text = m_selText;
            a.globalPage = m_pdfSelPage;
            a.progress = m_totalPages > 1 ? qBound(0.0, qreal(a.page) / qreal(m_totalPages - 1), 1.0) : 1.0;
        } else {
            a.page = m_selFixedPage;
            a.chapter = m_selFixedPage;
            a.x = m_selFixedRect.x();
            a.y = m_selFixedRect.y();
            a.w = m_selFixedRect.width();
            a.h = m_selFixedRect.height();
            a.text = uiTr("页面区域");
            a.globalPage = m_selFixedPage;
            a.progress = m_totalPages > 1 ? qBound(0.0, qreal(a.page) / qreal(m_totalPages - 1), 1.0) : 1.0;
            if (a.type == QStringLiteral("underline"))
                a.rects.append(m_selFixedRect);
        }
    } else {
        QTextDocument *doc = m_docs.at(m_selChapter).get();
        const int maxPos = qMax(0, doc->characterCount() - 1);
        const int start = qBound(0, qMin(m_selAnchor, m_selPos), maxPos);
        const int end = qBound(0, qMax(m_selAnchor, m_selPos), maxPos);
        if (end <= start)
            return QString();
        if (m_selText.isEmpty()) return {};
        a.chapter = m_selChapter;
        a.pos = start;
        a.length = end - start;
        a.text = m_selText;
        a.sourceRanges = m_selSourceRanges;
        const int local = pageForPosition(a.chapter, start);
        a.globalPage = chapterStart(a.chapter) + local;
        a.progress = progress();
    }
    if (m_book->fixedLayout) {
        a.locator = buildLocator(a.chapter, -1, a.text, a.progress, a.page, QRectF(a.x, a.y, a.w, a.h));
    } else {
        a.locator = buildLocator(a.chapter, a.pos, a.text, a.progress, -1);
        a.locator.sourceLength = m_docs.at(a.chapter)->projection.toSource(a.pos + a.length) - int(a.locator.textOffset);
    }
    const QString saved = m_library->addAnnotation(m_bookId, a.toVariant());
    if (saved.isEmpty())
        return QString();
    reloadAnnotations();
    clearSelectionInternal();
    return saved;
}

void ReaderEngine::reloadAnnotations()
{
    m_annotations.clear();
    if (m_library && !m_bookId.isEmpty())
        m_annotations = m_library->annotationRecords(m_bookId);
    buildAnnotationsVariant();
    emit annotationsChanged();
    emit inkStateChanged();
}

void ReaderEngine::buildAnnotationsVariant()
{
    QVariantList list;
    for (AnnotationRecord &a : m_annotations) {
        if (a.page < 0 && a.locator.sourceLength >= 0 && a.locator.textOffset >= 0 &&
            a.chapter >= 0 && a.chapter < int(m_docs.size()) && m_docs.at(a.chapter)) {
            const auto &projection = m_docs.at(a.chapter)->projection;
            const int start = int(qMin<qint64>(a.locator.textOffset, projection.text().size()));
            a.pos = projection.toView(start);
            a.length = qMax(0, projection.toView(start + qMin(a.locator.sourceLength, INT_MAX - start), true) - a.pos);
        }
        QVariantMap m = a.toVariant();
        QString typeLabel = uiTr("高亮");
        if (a.type == QStringLiteral("underline"))
            typeLabel = uiTr("下划线");
        else if (a.type == QStringLiteral("note"))
            typeLabel = uiTr("笔记");
        else if (a.isInk())
            typeLabel = uiTr("手绘");
        m.insert(QStringLiteral("typeLabel"), typeLabel);
        if (a.isInk() && m.value(QStringLiteral("text")).toString().trimmed().isEmpty())
            m.insert(QStringLiteral("text"), uiTr("自由手绘笔迹"));
        QString loc;
        if (m_book && m_book->fixedLayout) {
            loc = uiTr("第 %1 页").arg(qMax(0, a.page) + 1);
        } else {
            int gp = a.globalPage;
            if (m_book && a.chapter >= 0 && a.chapter < static_cast<int>(m_docs.size())) {
                gp = chapterStart(a.chapter) + pageForPosition(a.chapter, a.pos);
                m.insert(QStringLiteral("globalPage"), gp);
            }
            QString chTitle;
            if (m_book && a.chapter >= 0 && a.chapter < m_book->chapters.size())
                chTitle = m_book->chapters.at(a.chapter).title;
            if (chTitle.isEmpty())
                loc = uiTr("第 %1 页").arg(gp + 1);
            else
                loc = uiTr("%1 · 第 %2 页").arg(chTitle).arg(gp + 1);
        }
        m.insert(QStringLiteral("location"), loc);
        m.insert(QStringLiteral("isArea"), a.isArea());
        m.insert(QStringLiteral("isInk"), a.isInk());
        m.insert(QStringLiteral("hasNote"), !a.note.trimmed().isEmpty());
        m.insert(QStringLiteral("colorHex"), annotationColor(a.color).name());
        list.append(m);
    }
    m_annotationVariants = list;
}

void ReaderEngine::removeAnnotation(const QString &annotationId)
{
    if (!m_library || m_bookId.isEmpty())
        return;
    if (m_library->removeAnnotation(m_bookId, annotationId))
        reloadAnnotations();
}

bool ReaderEngine::updateAnnotationNote(const QString &annotationId, const QString &note, const QString &color)
{
    if (!m_library || m_bookId.isEmpty() || !m_library->updateAnnotationNote(m_bookId, annotationId, note, color))
        return false;
    reloadAnnotations();
    return true;
}

bool ReaderEngine::saveNoteCopy(const QVariantMap &original, const QString &note)
{
    if (!m_library || m_bookId.isEmpty() || note.trimmed().isEmpty())
        return false;
    AnnotationRecord copy = AnnotationRecord::fromVariant(original);
    if (copy.id.isEmpty() || (!copy.locator.bookId.isEmpty() && copy.locator.bookId != m_bookId))
        return false;
    copy.id.clear();
    copy.createdAt = 0;
    copy.type = QStringLiteral("note");
    copy.note = note;
    copy.points.clear();
    copy.stroke = 0;
    if (m_library->addAnnotation(m_bookId, copy.toVariant()).isEmpty())
        return false;
    reloadAnnotations();
    return true;
}

void ReaderEngine::goToAnnotation(const QString &annotationId)
{
    if (!m_book)
        return;
    for (const AnnotationRecord &a : std::as_const(m_annotations)) {
        if (a.id != annotationId)
            continue;
        if (m_incremental && layoutChapter(a.chapter)) updatePaginationIndex(true);
        recordHistory();
        if (m_book->fixedLayout) {
            goToPage(qBound(0, a.page, qMax(0, m_totalPages - 1)));
            if (a.isInk() && !a.points.isEmpty())
                centerOnNormalized(a.page, QPolygonF(a.points).boundingRect().center());
            else if (a.w > 0 && a.h > 0)
                centerOnNormalized(a.page, QRectF(a.x, a.y, a.w, a.h).center());
        } else {
            if (a.chapter < 0 || a.chapter >= static_cast<int>(m_docs.size()))
                return;
            const int resolved = pageForLocator(a.locator);
            if (resolved >= 0) updateCurrentFromGlobal(resolved, true, true, a.locator);
            else {
                const int page = chapterStart(a.chapter) + pageForPosition(a.chapter, a.pos);
                updateCurrentFromGlobal(page, true, true, buildLocator(a.chapter, a.pos, a.text, progress(), -1));
            }
        }
        return;
    }
}

void ReaderEngine::drawInkStroke(QPainter *p, const QRectF &rect, const QList<QPointF> &pts, qreal stroke,
                                 const QColor &color, int fixedPage) const
{
    if (pts.size() < 2 || rect.width() <= 0.0 || rect.height() <= 0.0)
        return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color);
    pen.setWidthF(qMax(1.3, stroke * rect.width()));
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);
    const QTransform transform = fixedPage < 0 ? QTransform() : pageNormToTarget(fixedPage, rect);
    auto toStage = [&](const QPointF &n) {
        if (fixedPage >= 0)
            return transform.map(n);
        return QPointF(rect.left() + n.x() * rect.width(), rect.top() + n.y() * rect.height());
    };
    QPainterPath path;
    path.moveTo(toStage(pts.first()));
    if (pts.size() == 2) {
        path.lineTo(toStage(pts.last()));
    } else {
        // Smooth the polyline using quadratic curves through the segment midpoints.
        for (int i = 1; i + 1 < pts.size(); ++i) {
            const QPointF mid((pts.at(i).x() + pts.at(i + 1).x()) * 0.5, (pts.at(i).y() + pts.at(i + 1).y()) * 0.5);
            path.quadTo(toStage(pts.at(i)), toStage(mid));
        }
        path.lineTo(toStage(pts.last()));
    }
    p->drawPath(path);
    p->restore();
}

void ReaderEngine::drawFixedTextRects(QPainter *p, const QTransform &t, const AnnotationRecord &a) const
{
    const bool dark = currentTheme().dark;
    QColor fill = annotationFill(a.color);
    fill.setAlpha(AnnotationColors::isRgb(a.color) ? 95 : (dark ? 105 : 145));
    const QColor stroke = annotationColor(a.color);
    // Keep older fragmented marks readable without rewriting the library.
    const bool underline = a.type == u"underline";
    const auto lines = underline && a.rects.size() > 1
        ? annotationLines(a.rects, QSizeF(std::hypot(t.m11(), t.m12()), std::hypot(t.m21(), t.m22())))
        : a.rects;
    for (const QRectF &nr : lines) {
        const QRectF r = t.mapRect(nr);
        if (r.width() <= 0.0 || r.height() <= 0.0)
            continue;
        if (underline) {
            // A lone horizontal/vertical drawLine can have an empty recorded
            // QPicture extent. The scene graph then discards the whole overlay.
            // Paint a solid band with real area, even for rotated pages.
            const QPointF left = t.map(nr.bottomLeft());
            const QPointF right = t.map(nr.bottomRight());
            const QPointF down = left - t.map(nr.topLeft());
            const auto height = std::hypot(down.x(), down.y());
            if (height <= 0) continue;
            const qreal thickness = qBound(2.0, height * 0.115, 4.5);
            const auto pad = thickness / 2;
            QRectF band = QRectF(left, right).normalized().adjusted(-pad, -pad, pad, pad);
            band.translate(down * (qMin(1.5, pad) / height));
            p->setPen(Qt::NoPen);
            const auto lightness = qGray(stroke.rgb());
            if (lightness > 200 || (m_pdfDark && lightness < 85)) {
                // Keep a contrasting rim without changing the chosen sRGB.
                p->setBrush(lightness > 200 ? QColor(0, 0, 0, 105) : QColor(255, 255, 255, 155));
                p->drawRoundedRect(band.adjusted(-0.8, -0.8, 0.8, 0.8), pad + 0.8, pad + 0.8);
            }
            p->setBrush(stroke);
            p->drawRoundedRect(band, pad, pad);
        } else {
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(r, 2.0, 2.0);
        }
    }
}

void ReaderEngine::drawFixedAnnotations(QPainter *p, int page, const QRectF &target) const
{
    if (target.width() <= 0.0 || target.height() <= 0.0)
        return;
    const QTransform t = pageNormToTarget(page, target);
    // Draw translucent fills first and keep strokes readable on top.
    for (auto it = m_annotations.crbegin(); it != m_annotations.crend(); ++it) {
        const auto &a = *it;
        if (a.page != page)
            continue;
        if (a.isInk() || a.type == u"underline") continue;
        if (a.hasRects()) {
            drawFixedTextRects(p, t, a);
            continue;
        }
        if (!a.isArea())
            continue;
        const QRectF r = t.mapRect(QRectF(a.x, a.y, a.w, a.h));
        QColor fill = annotationFill(a.color);
        fill.setAlpha(currentTheme().dark ? 100 : 120);
        QColor stroke = annotationColor(a.color);
        QPen pen(stroke, 1.4);
        p->setPen(pen);
        p->setBrush(fill);
        p->drawRoundedRect(r, 3.0, 3.0);
    }
    for (auto it = m_annotations.crbegin(); it != m_annotations.crend(); ++it) {
        const auto &a = *it;
        if (a.page != page) continue;
        if (a.isInk())
            drawInkStroke(p, target, a.points, a.stroke > 0.0 ? a.stroke : 0.0065, annotationColor(a.color), page);
        else if (a.type == u"underline")
            drawFixedTextRects(p, t, a);
    }
}

// ---------------------------------------------------------------------------
// Pen (freehand ink)
// ---------------------------------------------------------------------------

void ReaderEngine::setPenMode(bool value)
{
    if (value && recipientPdf()) return;
    if (m_penMode == value)
        return;
    m_penMode = value;
    if (!m_penMode && m_inkActive)
        cancelInk();
    if (m_penMode && hasSelection())
        clearSelectionInternal();
    emit penModeChanged();
}

void ReaderEngine::setPenWidth(int value)
{
    const int v = qBound(0, value, 2);
    if (m_penWidth == v)
        return;
    m_penWidth = v;
    emit penSettingsChanged();
}

void ReaderEngine::setPenColor(const QString &value)
{
    const auto key = AnnotationColors::normalized(value);
    if (key.isEmpty() || m_penColor == key) return;
    if (m_library) {
        m_library->setPreference(QStringLiteral("penColor"), key);
        return;
    }
    m_penColor = key;
    emit penSettingsChanged();
}

void ReaderEngine::setPenEraser(bool value)
{
    if (m_penEraser == value)
        return;
    m_penEraser = value;
    emit penSettingsChanged();
}

qreal ReaderEngine::scrollShiftY() const
{
    if (!m_book || m_stageSize.height() <= 0.0)
        return 0.0;
    if (!(m_continuous || m_scrollOffset > 0.0005))
        return 0.0;
    return m_scrollOffset * m_stageSize.height();
}

void ReaderEngine::paintActiveInk(QPainter *p, const QRectF &stageRect) const
{
    if (!m_inkActive || m_inkPoints.isEmpty() || !m_book)
        return;
    const qreal stroke = penStrokeForWidth(m_penWidth);
    const QColor color = annotationColor(m_penColor);
    const qreal off = scrollShiftY();
    const qreal stageH = stageRect.height();
    if (m_book->fixedLayout) {
        if (m_inkFixedPage < 0)
            return;
        const QRectF target = fixedPageTargetAt(m_inkFixedPage).translated(stageRect.topLeft());
        if (target.width() > 0.0 && target.height() > 0.0)
            drawInkStroke(p, target, m_inkPoints, stroke, color, m_inkFixedPage);
        return;
    }
    if (m_inkChapter < 0)
        return;
    const int inkGlobal = chapterStart(m_inkChapter) + m_inkLocal;
    int delta = 0;
    if (inkGlobal >= m_currentPage + spreadStep() && inkGlobal < m_currentPage + 2 * spreadStep())
        delta = 1;
    else if (inkGlobal < m_currentPage)
        delta = -1;
    const int pageSlots = m_activeDual ? 2 : 1;
    const qreal slotW = stageRect.width() / pageSlots;
    const QRectF stage = stageRect.translated(0.0, delta * stageH - off);
    const QRectF contentRect(stage.left() + m_inkSlot * slotW + m_marginX, stage.top() + m_marginTop,
                             m_contentW, m_contentH);
    drawInkStroke(p, contentRect, m_inkPoints, stroke, color);
}

void ReaderEngine::clearInkState()
{
    m_inkActive = false;
    m_inkFixedPage = -1;
    m_inkChapter = -1;
    m_inkLocal = -1;
    m_inkAnchorPos = -1;
    m_inkSlot = 0;
    m_inkPoints.clear();
}

bool ReaderEngine::beginInk(qreal x, qreal y)
{
    if (!m_book || !m_penMode || m_totalPages <= 0)
        return false;
    const QPointF pt(x, y);
    if (m_inkActive)
        clearInkState();
    if (m_book->fixedLayout) {
        const FixedHit h = hitTestFixedPoint(pt);
        if (h.page < 0 || !h.target.contains(pt))
            return false;
        m_inkActive = true;
        m_inkFixedPage = h.page;
        m_inkPoints.append(h.norm);
        emit inkChanged();
        return true;
    }
    const DocHit h = hitTestDocPoint(pt);
    if (h.chapter < 0 || h.pos < 0)
        return false;
    const qreal stageW = m_stageSize.width();
    const qreal stageH = m_stageSize.height();
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = (pageSlots == 2 && pt.x() >= stageW * 0.5) ? 1 : 0;
    // Account for wheel/continuous scroll: map the point back into page-local coordinates.
    qreal py = pt.y() + scrollShiftY();
    int spreadDelta = 0;
    if (stageH > 0.0) {
        while (py < 0.0) {
            py += stageH;
            --spreadDelta;
        }
        while (py >= stageH) {
            py -= stageH;
            ++spreadDelta;
        }
    }
    const int globalPage = m_currentPage + spreadDelta * pageSlots + readingSlot(slot);
    if (globalPage < 0 || globalPage >= m_totalPages)
        return false;
    const qreal slotW = stageW / pageSlots;
    const qreal originX = slot * slotW + m_marginX;
    const qreal originY = m_marginTop;
    if (pt.x() < originX - 8.0 || pt.x() > originX + m_contentW + 8.0 || py < originY - 8.0
        || py > originY + m_contentH + 8.0)
        return false;
    const int ci = chapterForGlobalPage(globalPage);
    if (ci != h.chapter)
        return false;
    m_inkActive = true;
    m_inkChapter = ci;
    m_inkLocal = qBound(0, globalPage - chapterStart(ci), qMax(0, m_chapterPages.value(ci, 1) - 1));
    m_inkAnchorPos = h.pos;
    m_inkSlot = slot;
    m_inkPoints.append(QPointF(qBound(0.0, (pt.x() - originX) / m_contentW, 1.0),
                               qBound(0.0, (py - originY) / m_contentH, 1.0)));
    emit inkChanged();
    return true;
}

void ReaderEngine::updateInk(qreal x, qreal y)
{
    if (!m_inkActive || !m_book)
        return;
    const QPointF pt(x, y);
    QPointF norm;
    const qreal stageH = m_stageSize.height();
    const qreal off = scrollShiftY();
    if (m_book->fixedLayout) {
        if (m_inkFixedPage < 0)
            return;
        const QRectF target = fixedPageTargetAt(m_inkFixedPage);
        if (target.isEmpty())
            return;
        norm = pageNormToTarget(m_inkFixedPage, target).inverted().map(pt);
    } else {
        const qreal slotW = m_stageSize.width() / (m_activeDual ? 2 : 1);
        const qreal originX = m_inkSlot * slotW + m_marginX;
        const qreal originY = m_marginTop;
        const int inkGlobal = chapterStart(m_inkChapter) + m_inkLocal;
        const int delta = inkGlobal / spreadStep() - m_currentPage / spreadStep();
        const qreal py = pt.y() + off - delta * stageH;
        norm = QPointF((pt.x() - originX) / m_contentW, (py - originY) / m_contentH);
    }
    norm.setX(qBound(0.0, norm.x(), 1.0));
    norm.setY(qBound(0.0, norm.y(), 1.0));
    if (!m_inkPoints.isEmpty()) {
        const QPointF last = m_inkPoints.last();
        const qreal dx = norm.x() - last.x();
        const qreal dy = norm.y() - last.y();
        if (dx * dx + dy * dy < 0.000006)
            return;
    }
    m_inkPoints.append(norm);
    emit inkChanged();
}

void ReaderEngine::finishInk()
{
    if (!m_inkActive || !m_book || !m_library || m_bookId.isEmpty()) {
        clearInkState();
        return;
    }
    if (m_inkPoints.size() < 2) {
        cancelInk();
        return;
    }
    AnnotationRecord a;
    a.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    a.type = QStringLiteral("ink");
    a.color = m_penColor;
    a.stroke = penStrokeForWidth(m_penWidth);
    a.points = m_inkPoints;
    a.createdAt = QDateTime::currentMSecsSinceEpoch();
    if (m_book->fixedLayout) {
        a.page = m_inkFixedPage;
        a.chapter = m_inkFixedPage;
        a.globalPage = m_inkFixedPage;
        a.progress = m_totalPages > 1 ? qBound(0.0, qreal(a.page) / qreal(m_totalPages - 1), 1.0) : 1.0;
    } else {
        a.page = -1;
        a.chapter = m_inkChapter;
        a.pos = m_inkAnchorPos;
        a.globalPage = chapterStart(m_inkChapter) + m_inkLocal;
        a.progress = progress();
    }
    a.locator = buildLocator(a.chapter, a.pos, {}, a.progress, a.page, QPolygonF(a.points).boundingRect());
    const QString saved = m_library->addAnnotation(m_bookId, a.toVariant());
    clearInkState();
    if (!saved.isEmpty()) {
        reloadAnnotations();
        emit notice(uiTr("已添加手绘标注"));
    }
    emit inkChanged();
    emit inkStateChanged();
}

void ReaderEngine::cancelInk()
{
    if (!m_inkActive && m_inkPoints.isEmpty())
        return;
    clearInkState();
    emit inkChanged();
    emit inkStateChanged();
}

int ReaderEngine::inkAnchorLocalPage(const AnnotationRecord &a, int chapter) const
{
    if (chapter < 0 || chapter >= static_cast<int>(m_docs.size()))
        return 0;
    return pageForPosition(chapter, a.pos);
}

bool ReaderEngine::inkOnVisiblePage(const AnnotationRecord &a) const
{
    if (!a.isInk() || !m_book)
        return false;
    const int global = m_book->fixedLayout ? a.page : chapterStart(a.chapter) + inkAnchorLocalPage(a, a.chapter);
    if (stripMode()) return !stripPageRect(global).isEmpty();
    const int visible = spreadStep() * (m_scrollOffset > 0.0005 ? 2 : 1);
    return global >= m_currentPage && global < qMin(m_currentPage + visible, m_totalPages);
}

int ReaderEngine::inkCountOnPage() const
{
    int n = 0;
    for (const AnnotationRecord &a : m_annotations) {
        if (a.isInk() && inkOnVisiblePage(a))
            ++n;
    }
    return n;
}

bool ReaderEngine::canUndoInk() const
{
    return inkCountOnPage() > 0;
}

bool ReaderEngine::undoInk()
{
    if (!m_library || m_bookId.isEmpty() || !m_book)
        return false;
    QString targetId;
    qint64 newest = -1;
    for (const AnnotationRecord &a : m_annotations) {
        if (!a.isInk() || !inkOnVisiblePage(a))
            continue;
        if (a.createdAt > newest) {
            newest = a.createdAt;
            targetId = a.id;
        }
    }
    if (targetId.isEmpty())
        return false;
    if (m_inkActive)
        clearInkState();
    if (!m_library->removeAnnotation(m_bookId, targetId))
        return false;
    reloadAnnotations();
    emit inkChanged();
    emit notice(uiTr("已撤销上一笔手绘"));
    return true;
}

int ReaderEngine::clearInkOnCurrentPage()
{
    if (!m_library || m_bookId.isEmpty() || !m_book)
        return 0;
    QStringList ids;
    for (const AnnotationRecord &a : m_annotations) {
        if (a.isInk() && inkOnVisiblePage(a))
            ids.append(a.id);
    }
    if (!ids.isEmpty()) {
        if (!m_library->replaceAnnotations(m_bookId, ids))
            return 0;
        if (m_inkActive)
            clearInkState();
        reloadAnnotations();
        emit notice(uiTr("已清除本页手绘"));
    }
    return static_cast<int>(ids.size());
}

static qreal pointSegmentDistance(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const QPointF ap = p - a;
    const qreal len2 = ab.x() * ab.x() + ab.y() * ab.y();
    if (len2 <= 1e-12)
        return std::hypot(ap.x(), ap.y());
    const qreal t = qBound(0.0, (ap.x() * ab.x() + ap.y() * ab.y()) / len2, 1.0);
    const QPointF c = a + ab * t;
    return std::hypot(p.x() - c.x(), p.y() - c.y());
}

void ReaderEngine::removeInkNear(int page, int chapter, int localPage, const QPointF &p0, const QPointF &p1,
                                 qreal radius)
{
    if (!m_library || !m_book || m_bookId.isEmpty())
        return;
    QStringList affected;
    QList<AnnotationRecord> replacements;
    for (const AnnotationRecord &a : std::as_const(m_annotations)) {
        if (!a.isInk() || a.points.size() < 2)
            continue;
        if (page >= 0) {
            if (a.page != page)
                continue;
        } else {
            if (a.page >= 0 || a.chapter != chapter)
                continue;
            if (inkAnchorLocalPage(a, chapter) != localPage)
                continue;
        }
        // A fast stroke can have just two distant samples. Check each segment
        // at a finer interval than the eraser radius, keeping only the original
        // vertices and the two edges of each cut.
        QList<QList<QPointF>> runs;
        QList<QPointF> current;
        bool inside = pointSegmentDistance(a.points.first(), p0, p1) <= radius;
        bool removed = inside;
        if (!inside)
            current.append(a.points.first());
        for (qsizetype i = 1; i < a.points.size(); ++i) {
            const auto start = a.points.at(i - 1);
            const auto end = a.points.at(i);
            const int count = qBound(1, qCeil(QLineF(start, end).length() * 4.0 / radius), 512);
            for (int j = 1; j <= count; ++j) {
                const auto p = start + (end - start) * (qreal(j) / count);
                const bool hit = pointSegmentDistance(p, p0, p1) <= radius;
                if (hit && !inside) {
                    const auto edge = start + (end - start) * (qreal(j - 1) / count);
                    if (!current.isEmpty() && edge != current.last())
                        current.append(edge);
                    if (current.size() > 1)
                        runs.append(current);
                    current.clear();
                }
                if (!hit && (inside || j == count))
                    current.append(p);
                inside = hit;
                removed |= hit;
            }
        }
        if (!removed)
            continue;
        if (current.size() > 1)
            runs.append(current);
        affected.append(a.id);
        for (const auto &run : std::as_const(runs)) {
            AnnotationRecord part = a;
            part.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            part.points = run;
            if (part.page >= 0)
                part.locator.rect = QPolygonF(run).boundingRect();
            replacements.append(part);
        }
    }
    if (affected.isEmpty() || !m_library->replaceAnnotations(m_bookId, affected, replacements))
        return;
    reloadAnnotations();
    emit inkChanged();
    emit inkStateChanged();
}

void ReaderEngine::eraseInkAt(qreal x, qreal y, qreal lastX, qreal lastY)
{
    if (!m_book || !m_penMode)
        return;
    if (m_book->fixedLayout) {
        const FixedHit h = hitTestFixedPoint(QPointF(x, y));
        if (h.page < 0)
            return;
        const QTransform inv = pageNormToTarget(h.page, h.target).inverted();
        const QPointF p1 = inv.map(QPointF(x, y));
        const QPointF p0 = inv.map(QPointF(lastX, lastY));
        removeInkNear(h.page, -1, 0, p0, p1, 0.024);
        return;
    }
    const qreal stageW = m_stageSize.width();
    const qreal stageH = m_stageSize.height();
    if (stageH <= 0.0 || m_docs.empty())
        return;
    const qreal off = scrollShiftY();
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = (pageSlots == 2 && x >= stageW * 0.5) ? 1 : 0;
    auto mapPoint = [&](qreal px, qreal py0, qreal *outY, int *delta) {
        qreal py = py0 + off;
        int d = 0;
        while (py < 0.0) {
            py += stageH;
            --d;
        }
        while (py >= stageH) {
            py -= stageH;
            ++d;
        }
        *outY = py;
        *delta = d;
        return QPointF(px, py);
    };
    qreal py = 0.0, py0 = 0.0;
    int delta = 0, delta0 = 0;
    mapPoint(x, y, &py, &delta);
    mapPoint(lastX, lastY, &py0, &delta0);
    if (delta0 != delta)
        return;
    const int globalPage = m_currentPage + delta * pageSlots + readingSlot(slot);
    if (globalPage < 0 || globalPage >= m_totalPages)
        return;
    const int ci = chapterForGlobalPage(globalPage);
    if (ci < 0 || ci >= static_cast<int>(m_docs.size()))
        return;
    const int local = qBound(0, globalPage - chapterStart(ci), qMax(0, m_chapterPages.value(ci, 1) - 1));
    const qreal slotW = stageW / pageSlots;
    const qreal originX = slot * slotW + m_marginX;
    auto toNorm = [&](qreal px, qreal pyy) {
        return QPointF(qBound(0.0, (px - originX) / m_contentW, 1.0), qBound(0.0, (pyy - m_marginTop) / m_contentH, 1.0));
    };
    removeInkNear(-1, ci, local, toNorm(lastX, py0), toNorm(x, py), 0.038);
}

// ---------------------------------------------------------------------------
// PDF links and navigation history
// ---------------------------------------------------------------------------

QString ReaderEngine::textLinkAt(const DocHit &h) const
{
    if (h.chapter < 0 || h.pos < 0 || h.chapter >= int(m_docs.size()) || h.point.x() < 0 || h.point.x() > m_contentW)
        return {};
    int flowPage = h.local, basePos = 0;
    auto *doc = pageDocument(h.chapter, flowPage, basePos);
    if (!doc) return {};
    if (doc->vertical || doc->plate) {
        QTextCursor cursor(doc);
        cursor.setPosition(qBound(0, h.pos - basePos + 1, doc->characterCount() - 1));
        return readingLink(cursor.charFormat().anchorHref());
    }
    return readingLink(doc->documentLayout()->anchorAt(h.point));
}

bool ReaderEngine::hasLinkAt(qreal x, qreal y)
{
    if (!m_book)
        return false;
    if (!m_book->fixedLayout)
        return !textLinkAt(hitTestDocPoint(QPointF(x, y))).isEmpty();
    if (!m_book->isPdf || !m_pdf)
        return false;
    const QPointF pt(x, y);
    const FixedHit h = hitTestFixedPoint(pt);
    if (h.page < 0 || !h.target.contains(pt))
        return false;
    if (m_nativePdf && !m_nativePdf->interactiveItem(h.page, h.norm).isEmpty()) return true;
    qreal pw = 0.0, ph = 0.0;
    fixedPageRawSize(h.page, &pw, &ph);
    return m_pdf->linkAt(h.page, QPointF(h.norm.x() * pw, h.norm.y() * ph)).isValid();
}

void ReaderEngine::closeFootnote()
{
    if (!m_footnoteVisible)
        return;
    m_footnoteVisible = false;
    emit footnoteChanged();
}

bool ReaderEngine::activateLinkAt(qreal x, qreal y)
{
    if (!m_book)
        return false;
    if (!m_book->fixedLayout) {
        const DocHit h = hitTestDocPoint(QPointF(x, y));
        const QString href = textLinkAt(h);
        if (href.isEmpty())
            return false;
        const QUrl url(href);
        if (!url.scheme().isEmpty()) {
            const bool opened = QDesktopServices::openUrl(url);
            emit notice(opened ? uiTr("已打开外部链接") : uiTr("无法打开外部链接"));
            return true;
        }

        const auto &chapters = m_book->chapters;
        const QString fragment = url.fragment(QUrl::FullyDecoded);
        const QString path = url.path(QUrl::FullyEncoded);
        int target = h.chapter;
        if (!path.isEmpty()) {
            const QString full = joinZipPath(dirName(chapters.at(h.chapter).id), path);
            target = -1;
            for (int i = 0; i < chapters.size(); ++i) {
                if (chapters.at(i).id == full || (m_book->format == BookFormat::Chm
                    && chapters.at(i).id.compare(full, Qt::CaseInsensitive) == 0)) {
                    target = i;
                    break;
                }
                if (target < 0 && chapters.at(i).id.compare(full, Qt::CaseInsensitive) == 0)
                    target = i;
            }
            if (target < 0 && m_book->format == BookFormat::Html && full == QFileInfo(m_book->sourcePath).fileName())
                target = 0;
        } else if (m_book->format == BookFormat::Markdown && !chapters.at(target).anchorBlocks.contains(fragment)) {
            // Markdown headings are split into virtual chapters, but share one URL space.
            for (int i = 0; i < chapters.size(); ++i) {
                if (chapters.at(i).anchorBlocks.contains(fragment)) {
                    target = i;
                    break;
                }
            }
        }
        if (target >= 0 && !fragment.isEmpty() && !chapters.at(target).footnotes.value(fragment).isEmpty()) {
            m_footnoteText = chapters.at(target).footnotes.value(fragment);
            m_footnoteVisible = true;
            emit footnoteChanged();
            return true;
        }
        if (target < 0 || (!fragment.isEmpty() && !chapters.at(target).anchorBlocks.contains(fragment))) {
            emit notice(uiTr("没有找到链接指向的章节或段落"));
            return true;
        }
        goToBlock(target, chapters.at(target).anchorBlocks.value(fragment, 0));
        return true;
    }
    if (!m_book->isPdf || !m_pdf)
        return false;
    const QPointF pt(x, y);
    const FixedHit h = hitTestFixedPoint(pt);
    if (h.page < 0 || !h.target.contains(pt))
        return false;
    if (m_nativePdf) {
        const auto item = m_nativePdf->interactiveItem(h.page, h.norm);
        if (!item.isEmpty()) {
            emit pdfItemActivated(item);
            return true;
        }
    }
    qreal pw = 0.0, ph = 0.0;
    fixedPageRawSize(h.page, &pw, &ph);
    const auto link = m_pdf->linkAt(h.page, QPointF(h.norm.x() * pw, h.norm.y() * ph));
    if (!link.isValid())
        return false;
    if (link.page() >= 0 && link.page() < m_totalPages) {
        recordHistory();
        const QPointF loc = link.location();
        fixedPageRawSize(link.page(), &pw, &ph);
        updateCurrentFromGlobal(link.page(), true, true);
        if (pw > 0.0 && ph > 0.0 && canPan()) {
            const QPointF norm(qBound(0.0, loc.x() / pw, 1.0), qBound(0.0, loc.y() / ph, 1.0));
            centerOnNormalized(link.page(), norm);
            emit presentationChanged();
        }
        return true;
    }
    const QUrl url = link.url();
    if (url.isValid() && (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http")
                          || url.scheme() == QStringLiteral("mailto"))) {
        const bool opened = QDesktopServices::openUrl(url);
        emit notice(opened ? uiTr("已打开外部链接") : uiTr("无法打开外部链接"));
        return true;
    }
    return false;
}

ReaderEngine::NavEntry ReaderEngine::currentHistoryEntry() const
{
    NavEntry e;
    if (!m_book || m_totalPages <= 0)
        return e;
    e.anchor = currentLocation();
    if (m_book->fixedLayout) {
        e.page = m_currentPage;
        e.chapter = m_currentPage;
    } else {
        e.chapter = m_currentChapter;
        const int local = localPageForGlobal(m_currentPage);
        e.ratio = chapterRatio(m_currentChapter, local);
        e.page = m_currentPage;
    }
    return e;
}

void ReaderEngine::recordHistory()
{
    if (!m_book || m_totalPages <= 0)
        return;
    const NavEntry e = currentHistoryEntry();
    // A new jump drops any forward entries.
    while (m_history.size() > m_historyIndex + 1)
        m_history.removeLast();
    if (!m_history.isEmpty()) {
        const NavEntry &top = m_history.last();
        if (top.page == e.page && top.anchor.toVariant() == e.anchor.toVariant()
            && m_historyIndex == m_history.size() - 1) {
            emit historyChanged();
            return;
        }
    }
    m_history.append(e);
    if (m_history.size() > 120)
        m_history.removeFirst();
    m_historyIndex = m_history.size() - 1;
    emit historyChanged();
}

void ReaderEngine::applyHistoryEntry(const NavEntry &e)
{
    if (!m_book)
        return;
    if (goToLocator(e.anchor.toVariant()))
        return;
    if (m_book->fixedLayout) {
        updateCurrentFromGlobal(e.page, true, true);
        emit presentationChanged();
        return;
    }
    if (m_docs.empty())
        return;
    const int ch = qBound(0, e.chapter, static_cast<int>(m_book->chapters.size()) - 1);
    const int local = pageForRatioInChapter(ch, e.ratio);
    updateCurrentFromGlobal(chapterStart(ch) + local, true, true);
}

void ReaderEngine::goBack()
{
    if (!canGoBack() || !m_book)
        return;
    const NavEntry cur = currentHistoryEntry();
    const NavEntry target = m_history.at(m_historyIndex);
    m_history[m_historyIndex] = cur;
    --m_historyIndex;
    applyHistoryEntry(target);
    emit historyChanged();
}

void ReaderEngine::goForward()
{
    if (!canGoForward() || !m_book)
        return;
    const NavEntry cur = currentHistoryEntry();
    const NavEntry target = m_history.at(m_historyIndex + 1);
    m_history[m_historyIndex + 1] = cur;
    ++m_historyIndex;
    applyHistoryEntry(target);
    emit historyChanged();
}

// ---------------------------------------------------------------------------
// PDF text-layer helpers
// ---------------------------------------------------------------------------

QList<QPolygonF> ReaderEngine::pdfSelectionPolygons(const ReadSelection &sel, int page) const
{
    QList<QPolygonF> out;
    qreal pw = 0.0, ph = 0.0;
    if (!fixedPageRawSize(page, &pw, &ph) || pw <= 0.0 || ph <= 0.0)
        return out;
    const QList<QPolygonF> bounds = sel.bounds();
    for (const QPolygonF &poly : bounds) {
        QPolygonF norm;
        norm.reserve(poly.size());
        for (const QPointF &pt : poly)
            norm.append(QPointF(qBound(0.0, pt.x() / pw, 1.0), qBound(0.0, pt.y() / ph, 1.0)));
        if (norm.size() >= 3)
            out.append(norm);
    }
    return out;
}

QList<QRectF> ReaderEngine::normalizedRectList(const QList<QPolygonF> &polys) const
{
    QList<QRectF> out;
    for (const QPolygonF &poly : polys) {
        const QRectF r = poly.boundingRect();
        if (r.width() > 0.0008 && r.height() > 0.0008)
            out.append(r);
    }
    return out;
}

void ReaderEngine::centerOnNormalized(int page, const QPointF &norm)
{
    if (!m_book || !m_book->fixedLayout || !canPan())
        return;
    const QRectF target = fixedPageTargetAt(page);
    if (target.isEmpty())
        return;
    const QPointF ptNow = pageNormToTarget(page, target).map(norm);
    if (stripMode()) {
        panBy(m_stageSize.width() / 2 - ptNow.x(), m_stageSize.height() / 2 - ptNow.y());
        return;
    }
    const int pageSlots = m_activeDual ? 2 : 1;
    const int slot = readingSlot((pageSlots == 2 && page == m_currentPage + 1) ? 1 : 0);
    const QRectF avail = fixedSlotAvail(QRectF(0, 0, m_stageSize.width(), m_stageSize.height()), slot, pageSlots);
    const QPointF delta = avail.center() - ptNow;
    setPan(m_panX + delta.x(), m_panY + delta.y());
}

// ---------------------------------------------------------------------------
// Custom fonts
// ---------------------------------------------------------------------------

bool ReaderEngine::allowCurrentBookFonts()
{
    if (!bookFontsOffered() || m_loading || !m_library ||
        !m_library->preferences().value(QStringLiteral("bookFonts")).toBool()) return false;
    try {
        const auto fonts=m_book->trustedFonts();
        for (const auto &font : fonts) {
            const int id=QFontDatabase::addApplicationFontFromData(font.bytes);
            if (id<0) continue;
            m_publicationFontIds.append(id);
            const auto names=QFontDatabase::applicationFontFamilies(id);
            if (!names.isEmpty()) for (const auto &alias:font.families)
                m_book->fontAliases.insert(alias.toCaseFolded(),names.first());
        }
    } catch (const BookLoadError &e) { setError(e.message()); return false; }
    if (m_publicationFontIds.isEmpty()) return false;
    m_book->trustedFonts={};
    emit fontsChanged();
    if (!m_book->fixedLayout) repaginateNow();
    emit presentationChanged();
    return true;
}

// Only explicitly imported local SFNT fonts are eligible for registration.
// Apply the same checks after a library restore as during the first import.
static bool supportedPersonalFont(const QFileInfo &file)
{
    const auto suffix = file.suffix().toLower();
    if (suffix != u"ttf" && suffix != u"otf" && suffix != u"ttc") return false;
    if (file.isSymLink() || !file.isFile() || file.size() < 12 || file.size() > (128LL << 20)) return false;
    QFile input(file.absoluteFilePath());
    if (!input.open(QIODevice::ReadOnly)) return false;
    const auto header = input.read(4);
    return header == QByteArray("\0\1\0\0", 4) || header == "OTTO" || header == "ttcf" || header == "true";
}

void ReaderEngine::reloadCustomFonts()
{
    for (int id : std::as_const(m_customFontIds))
        QFontDatabase::removeApplicationFont(id);
    m_customFontIds.clear();
    m_customFontFiles.clear();
    m_customFontFamilies.clear();
    const QDir dir(LibraryStore::fontsDir());
    const QStringList filters = {QStringLiteral("*.ttf"), QStringLiteral("*.otf"), QStringLiteral("*.ttc")};
    for (const QFileInfo &file : dir.entryInfoList(filters, QDir::Files | QDir::NoSymLinks)) {
        if (!supportedPersonalFont(file)) continue;
        const QString path = file.absoluteFilePath();
        const int id = QFontDatabase::addApplicationFont(path);
        if (id < 0)
            continue;
        m_customFontIds.append(id);
        for (const QString &fam : QFontDatabase::applicationFontFamilies(id)) {
            if (!m_customFontFamilies.contains(fam))
                m_customFontFamilies.append(fam);
            m_customFontFiles.insert(fam, path);
        }
    }
    emit fontsChanged();
}

void ReaderEngine::importFontFile(const QString &path)
{
    const QFileInfo file(path);
    if (!file.isReadable()) {
        emit notice(uiTr("无法读取字体文件"));
        return;
    }
    if (!supportedPersonalFont(file)) {
        emit notice(uiTr("请选择不超过 128 MiB 的本地 TTF、OTF 或 TTC 字体文件。"));
        return;
    }
    const int fontId = QFontDatabase::addApplicationFont(path);
    const auto families = fontId >= 0 ? QFontDatabase::applicationFontFamilies(fontId) : QStringList();
    if (fontId >= 0)
        QFontDatabase::removeApplicationFont(fontId);
    if (families.isEmpty()) {
        emit notice(uiTr("无法识别字体，请选择有效的 TTF、OTF 或 TTC 文件"));
        return;
    }
    if (std::all_of(families.cbegin(), families.cend(), [this](const QString &family) {
            return m_customFontFamilies.contains(family);
        })) {
        emit notice(uiTr("该字体已在字体列表中"));
        return;
    }
    QDir().mkpath(LibraryStore::fontsDir());
    const QString target = LibraryStore::uniqueFilePath(LibraryStore::fontsDir(), file.fileName());
    if (!QFile::copy(path, target)) {
        emit notice(uiTr("无法导入字体"));
        return;
    }
    reloadCustomFonts();
    if (!m_customFontFiles.values().contains(target)) {
        QFile::remove(target);
        emit notice(uiTr("字体加载失败"));
        return;
    }
    emit notice(uiTr("字体已导入"));
}

QVariantList ReaderEngine::customFonts() const
{
    QVariantList list;
    for (const QString &fam : m_customFontFamilies) {
        QVariantMap m;
        m.insert(QStringLiteral("family"), fam);
        m.insert(QStringLiteral("file"), m_customFontFiles.value(fam));
        list.append(m);
    }
    return list;
}

// ---------------------------------------------------------------------------
// Customisable keyboard shortcuts
// ---------------------------------------------------------------------------

namespace {
struct ShortcutDef {
    const char *action;
    const char *label;
    const char *sequence;
};
const ShortcutDef kShortcutDefs[] = {
    {"nextPage", "下一页", "Right"},
    {"prevPage", "上一页", "Left"},
    {"bookmark", "添加书签", "Ctrl+B"},
    {"search", "全文搜索", "Ctrl+F"},
    {"nextMatch", "下一处匹配", "F3"},
    {"prevMatch", "上一处匹配", "Shift+F3"},
    {"zoomIn", "放大", "Ctrl+="},
    {"zoomOut", "缩小", "Ctrl+-"},
    {"resetZoom", "重置缩放", "Ctrl+0"},
    {"back", "后退", "Alt+Left"},
    {"forward", "前进", "Alt+Right"},
    {"pen", "画笔", "P"},
    {"selectTool", "选择文字", "V"},
    {"handTool", "拖动页面", "H"},
    {"areaTool", "框选区域", "A"},
    {"continuous", "连续滚动", "C"},
    {"fitWidth", "适合宽度", "W"},
    {"rotate", "旋转页面", "R"},
    {"lookup", "划词查词", "D"},
};
bool isReservedShortcut(const QString &clean)
{
    static const QStringList reserved = {QStringLiteral("Up"), QStringLiteral("Down"), QStringLiteral("Space"), QStringLiteral("PgDown"), QStringLiteral("PgUp"),
        QStringLiteral("Home"), QStringLiteral("End"), QStringLiteral("Esc"), QStringLiteral("F11"),
        QStringLiteral("Ctrl+,"), QStringLiteral("Ctrl+G"), QStringLiteral("Ctrl+O"), QStringLiteral("Ctrl+C"), QStringLiteral("Ctrl+Shift+="),
        QStringLiteral("Ctrl+Tab"), QStringLiteral("Ctrl+Shift+Tab"), QStringLiteral("Ctrl+W"), QStringLiteral("Ctrl+T"),
        QStringLiteral("F6"), QStringLiteral("Ctrl+Shift+P"), QStringLiteral("Ctrl+A"), QStringLiteral("Tab"),
        QStringLiteral("Ctrl+K"), QStringLiteral("Ctrl+U"), QStringLiteral("Ctrl+H"),
        QStringLiteral("Ctrl+S"), QStringLiteral("Ctrl+Shift+S"), QStringLiteral("Ctrl+\\")};
    return reserved.contains(clean);
}

// A key chosen before a new tool was introduced may now collide with
// its default. Use working defaults without rewriting the user's settings.
QMap<QString, QString> effectiveShortcuts()
{
    QSettings settings;
    QMap<QString, QString> assigned, defaults;
    for (const auto &d : kShortcutDefs) {
        const auto action = QString::fromLatin1(d.action);
        const auto def = QString::fromLatin1(d.sequence);
        defaults.insert(action, def);
        const auto value = settings.value(QStringLiteral("shortcuts/") + action, def).toString();
        const auto key = QKeySequence::fromString(value, QKeySequence::PortableText);
        const auto clean = key.toString(QKeySequence::PortableText);
        const bool ok = key.count() == 1 && key[0].key() != Qt::Key_unknown && !clean.isEmpty() && !isReservedShortcut(clean);
        assigned.insert(action, ok ? clean : def);
    }
    bool changed;
    do {
        changed = false;
        QMap<QString, QString> owner;
        for (auto it = assigned.begin(); it != assigned.end(); ++it) {
            if (!owner.contains(it.value())) {
                owner.insert(it.value(), it.key());
                continue;
            }
            const auto restore = it.value() == defaults.value(it.key()) ? owner.value(it.value()) : it.key();
            assigned[restore] = defaults.value(restore);
            changed = true;
            break;
        }
    } while (changed);
    return assigned;
}
} // namespace

QString ReaderEngine::shortcut(const QString &action, const QString &defaultSequence) const
{
    return effectiveShortcuts().value(action, defaultSequence);
}

bool ReaderEngine::setShortcut(const QString &action, const QString &sequence)
{
    QString def;
    for (const auto &d : kShortcutDefs) {
        if (action == QLatin1String(d.action))
            def = QString::fromLatin1(d.sequence);
    }
    if (def.isEmpty())
        return false;
    const QString input = sequence.trimmed().isEmpty() ? def : sequence.trimmed();
    const QKeySequence key = QKeySequence::fromString(input, QKeySequence::PortableText);
    const QString clean = key.toString(QKeySequence::PortableText);
    if (key.count() != 1 || key[0].key() == Qt::Key_unknown || clean.isEmpty()) {
        emit notice(uiTr("快捷键无效，请输入一个按键组合，如 Ctrl+Shift+F"));
        return false;
    }
    if (isReservedShortcut(clean)) {
        emit notice(uiTr("此快捷键已用于其他操作"));
        return false;
    }
    const auto assigned = effectiveShortcuts();
    for (const auto &d : kShortcutDefs) {
        const auto other = QString::fromLatin1(d.action);
        if (action != other && assigned.value(other) == clean) {
            emit notice(uiTr("此快捷键已用于“%1”").arg(uiTr(d.label)));
            return false;
        }
    }
    QSettings s;
    if (clean == def)
        s.remove(QStringLiteral("shortcuts/") + action);
    else
        s.setValue(QStringLiteral("shortcuts/") + action, clean);
    if (m_library) emit m_library->readerShortcutsChanged();
    else emit shortcutsChanged();
    return true;
}

QVariantList ReaderEngine::shortcutList() const
{
    QVariantList out;
    const auto assigned = effectiveShortcuts();
    for (const ShortcutDef &d : kShortcutDefs) {
        QVariantMap m;
        const QString action = QString::fromLatin1(d.action);
        const QString def = QString::fromLatin1(d.sequence);
        m.insert(QStringLiteral("action"), action);
        m.insert(QStringLiteral("label"), uiTr(d.label));
        m.insert(QStringLiteral("defaultSequence"), def);
        m.insert(QStringLiteral("sequence"), assigned.value(action, def));
        out.append(m);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Page text for the built-in reading tools and the platform accessibility service
// ---------------------------------------------------------------------------

QString ReaderEngine::pageSpeechText() const
{
    if (!m_book)
        return QString();
    if (m_book->fixedLayout) {
        if (hasFixedText() && !m_pdfPasswordRequired) {
            const QString t = cleanInsertedChars(collapseWhitespace(textForReading(0)));
            return t.isEmpty() ? uiTr("本页没有可朗读的文本") : t;
        }
        return uiTr("本页为图片内容，没有可朗读的文本");
    }
    return currentPageText();
}

void ReaderEngine::speakCurrentPage()
{
    const auto text = collapseWhitespace(textForReading(0));
    if (text.isEmpty()) {
        emit notice(uiTr("本页没有可朗读的文字层"));
        return;
    }
    readAloud(text);
}

void ReaderEngine::speakSelection()
{
    if (m_selIsImage || m_selText.trimmed().isEmpty()) {
        emit notice(uiTr("请先选中要朗读的文字"));
        return;
    }
    readAloud(m_selText);
}

void ReaderEngine::readAloud(const QString &text)
{
    stopSpeaking();
#ifdef Q_OS_WIN
    // Close stdin after one request so a completed page can leave the playing
    // state. Pass book content as data, never as part of the command line.
    auto *proc = new QProcess(this);
    m_ttsProcess = proc;
    auto complete = [this, proc](bool failed) {
        proc->deleteLater();
        if (m_ttsProcess != proc) return;
        m_ttsProcess = nullptr;
        m_speaking = false;
        emit speechChanged();
        if (failed) emit notice(uiTr("系统语音暂时不可用，可按 F6 打开无障碍正文"));
    };
    connect(proc, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError) { complete(true); });
    connect(proc, &QProcess::finished, this, [complete](int code, QProcess::ExitStatus exit) {
        complete(code != 0 || exit != QProcess::NormalExit);
    });
    connect(proc, &QProcess::started, this, [this, proc, text] {
        if (m_ttsProcess != proc) return;
        proc->write(text.toUtf8());
        proc->closeWriteChannel();
    });
    m_speaking = true;
    emit speechChanged();
    const QString script = QStringLiteral(
        "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.Speech; "
        "[Console]::InputEncoding = [System.Text.Encoding]::UTF8; "
        "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
        "try { $s.Speak([Console]::In.ReadToEnd()) } finally { $s.Dispose() }");
    proc->start(QStringLiteral("powershell.exe"),
                {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"), script});
#else
    if (QAccessible::isActive() && QGuiApplication::focusWindow()) {
        QAccessibleAnnouncementEvent request(QGuiApplication::focusWindow(), text);
        QAccessible::updateAccessibility(&request);
    } else {
        emit notice(uiTr("请开启系统读屏服务，或按 F6 查看可选择的正文"));
    }
#endif
}

void ReaderEngine::stopSpeaking()
{
    if (auto *proc = qobject_cast<QProcess *>(m_ttsProcess)) {
        m_ttsProcess = nullptr;
        proc->kill();
        proc->deleteLater();
    }
    if (m_speaking) {
        m_speaking = false;
        emit speechChanged();
    }
}

// ---------------------------------------------------------------------------
// Dictionary lookup / translation (on-demand network; nothing is sent until invoked)
// ---------------------------------------------------------------------------

void ReaderEngine::setAllowNetwork(bool value)
{
#ifdef MOREAD_LITE
    return;
#endif
    if (m_library) {
        m_library->setPreference(QStringLiteral("allowLookup"), value);
        return;
    }
    if (m_allowNetwork == value) return;
    m_allowNetwork = value;
    if (!value && m_lookupLoading) closeLookup();
    QSettings().setValue(QStringLiteral("network/allowLookup"), value);
    emit networkChanged();
}

void ReaderEngine::lookupText(const QString &text) { lookup(text, false, false, false); }
void ReaderEngine::lookupOffline(const QString &text) { lookup(text, true, false, false); }
#ifdef MOREAD_LITE
bool ReaderEngine::localTranslationAvailable() const { return false; }
void ReaderEngine::translateLocal(const QString &) {}
void ReaderEngine::translateText(const QString &, bool) {}
#else
bool ReaderEngine::localTranslationAvailable() const { return TranslationClient::localAvailable(); }
void ReaderEngine::translateLocal(const QString &text) { lookup(text, true, true, false); }
void ReaderEngine::translateText(const QString &text, bool once) { lookup(text, false, true, once); }
#endif

void ReaderEngine::lookup(const QString &text, bool localOnly, bool forceTranslation, bool once)
{
    const QString query = cleanInsertedChars(text).simplified();
    if (query.isEmpty()) {
        emit notice(uiTr("请先选中或输入要查询的文字"));
        return;
    }
    closeLookup();
    m_lookupVisible = true;
    m_lookupQuery = query;
    const auto finish = [this](const QString &value, const QString &status, bool success) {
        m_lookupLoading = false;
        m_lookupSuccess = success;
        m_lookupResult = value;
        m_lookupStatus = status;
        emit lookupChanged();
        emit lookupsUpdated();
    };
#ifdef MOREAD_LITE
    const auto local=m_library && query.size()<=4096 ? m_library->localDefinition(query) : QString{};
    if (local.isEmpty()) return finish(uiTr("离线词典未收录这段文字，请尝试选取单个词语。"),uiTr("未找到释义"),false);
    return finish(local,uiTr("本地释义"),true);
#else
    if (query.size() > 4096)
        return finish(uiTr("一次可翻译至多 4096 个字符。请缩小选区，原文没有发送。"), uiTr("选区过长"), false);
    if (!forceTranslation && m_library) {
        const auto local = m_library->localDefinition(query);
        if (!local.isEmpty()) return finish(local, uiTr("本地释义"), true);
    }
    const bool sentence = !forceTranslation && !localOnly && !m_allowNetwork && query.size() > 3
        && (query.contains(QLatin1Char(' ')) || isCjkChar(query.front()));
    const bool offline = (localOnly && forceTranslation)
        || ((sentence || (forceTranslation && !m_allowNetwork && !once)) && localTranslationAvailable());
    if (!offline && (localOnly || (!m_allowNetwork && !once))) {
        const bool missing = m_library && !m_library->lexiconInfo().value(QStringLiteral("heads")).toInt();
        const auto hint = missing ? uiTr("未找到可用的 English.lex，请将随包词库放在程序同目录。")
                                  : uiTr("离线词典未收录这段文字。可以调整选词，或翻译整个句子。");
        return finish(hint + (!m_allowNetwork ? uiTr("\n自动联网翻译已关闭，可点「单次翻译」。") : QString()),
                      missing ? uiTr("词库不可用") : uiTr("未找到释义"), false);
    }
    if (!m_translator) {
        m_translator = new TranslationClient(this);
        connect(m_translator, &TranslationClient::progress, this, [this](const QString &status) {
            m_lookupStatus = status;
            emit lookupChanged();
        });
        connect(m_translator, &TranslationClient::finished, this, finish);
    }
    m_lookupLoading = true;
    m_lookupResult = uiTr("正在翻译…");
    auto prefs = m_library ? m_library->preferences() : QVariantMap();
    if (offline) prefs.insert(QStringLiteral("translationService"), QStringLiteral("local"));
    m_translator->start(query, prefs);
#endif
}

void ReaderEngine::closeLookup()
{
    if (!m_lookupVisible) return;
#ifndef MOREAD_LITE
    if (m_translator) m_translator->cancel();
#endif
    m_lookupVisible = m_lookupLoading = m_lookupSuccess = false;
    m_lookupQuery.clear();
    m_lookupResult.clear();
    m_lookupStatus.clear();
    emit lookupChanged();
}

// ---------------------------------------------------------------------------
// Annotation export (Markdown / JSON)
// ---------------------------------------------------------------------------

QString ReaderEngine::exportAnnotations(const QString &format)
{
    if (!m_library || m_bookId.isEmpty() || !m_book)
        return QString();
    QDir().mkpath(LibraryStore::exportDir());
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const bool review = format == QStringLiteral("pdf-json") || format == QStringLiteral("pdf-md");
    const bool json = format.compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0 || format == QStringLiteral("pdf-json");
    const QString name = QStringLiteral("notes-%1-%2.%3").arg(LibraryStore::safeFileName(m_title, 24), stamp,
                                                              json ? QStringLiteral("json") : QStringLiteral("md"));
    const QString path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), name);
    QVariantMap margin;
    if (!m_library->refreshNotes(m_bookId, margin)) {
        emit notice(uiTr("无法读取这本书的最新笔记，未生成导出文件"));
        return {};
    }
    QVariantList list = m_annotationVariants;
    if (review && m_nativePdf) {
        const auto info = m_nativePdf->properties();
        if (info.value(QStringLiteral("scanned")).toInt() < m_totalPages) {
            emit notice(uiTr("正在读取内嵌批注，请稍后导出"));
            return {};
        }
        const auto embedded = m_nativePdf->annotations();
        for (const auto &note : embedded) {
            auto item = note.toMap();
            const auto page = item.value(QStringLiteral("page")).toInt();
            const auto author = item.value(QStringLiteral("author")).toString();
            item.insert(QStringLiteral("source"), QStringLiteral("pdf"));
            item.insert(QStringLiteral("text"), pdfMarkupText(item));
            item.insert(QStringLiteral("typeLabel"), uiTr("PDF 内嵌") + item.value(QStringLiteral("label")).toString());
            item.insert(QStringLiteral("location"), uiTr("第 %1 页").arg(page + 1)
                        + (author.isEmpty() ? QString() : QStringLiteral(" · ") + author));
            const auto rect = item.take(QStringLiteral("rect")).toRectF();
            item.insert(QStringLiteral("x"), rect.x());
            item.insert(QStringLiteral("y"), rect.y());
            item.insert(QStringLiteral("w"), rect.width());
            item.insert(QStringLiteral("h"), rect.height());
            const auto regions = item.take(QStringLiteral("regions")).toList();
            QVariantList lines;
            for (const auto &r : regions) {
                const auto line = r.toRectF();
                lines.append(QVariant(QVariantList{line.x(), line.y(), line.width(), line.height()}));
            }
            if (!lines.isEmpty()) item.insert(QStringLiteral("rects"), lines);
            list.append(item);
        }
    }
    const QVariantList markers = bookmarks();
    QByteArray data;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        emit notice(uiTr("无法写入导出文件"));
        return QString();
    }
    if (json) {
        QVariantMap root;
        if (review && m_nativePdf) root.insert(QStringLiteral("pdfAssociations"), m_nativePdf->associatedObjects());
        root.insert(QStringLiteral("bookId"), m_bookId);
        root.insert(QStringLiteral("title"), m_title);
        root.insert(QStringLiteral("author"), m_author);
        root.insert(QStringLiteral("exportedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
        root.insert(QStringLiteral("annotations"), list);
        root.insert(QStringLiteral("bookmarks"), markers);
        root.insert(QStringLiteral("marginNote"), margin);
        data = QJsonDocument::fromVariant(root).toJson(QJsonDocument::Indented);
    } else {
        QString md;
        md += uiTr("# 《%1》读书笔记\n\n").arg(m_title);
        md += uiTr("- 作者：%1\n- 导出时间：%2\n- 标注数量：%3\n\n")
                  .arg(m_author.isEmpty() ? QStringLiteral("佚名") : m_author,
                       QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")), QString::number(list.size()));
        int idx = 0;
        for (const QVariant &v : list) {
            const QVariantMap a = v.toMap();
            ++idx;
            const QString type = a.value(QStringLiteral("typeLabel")).toString();
            const QString loc = a.value(QStringLiteral("location")).toString();
            md += QStringLiteral("## %1. %2 · %3\n\n").arg(idx).arg(type, loc);
            if (a.value(QStringLiteral("source")) == QStringLiteral("pdf")) {
                QStringList details;
                details << uiTr("对象 #%1").arg(a.value(QStringLiteral("number")).toInt());
                if (a.value(QStringLiteral("replyTo")).toInt() > 0)
                    details << uiTr("回复 #%1").arg(a.value(QStringLiteral("replyTo")).toInt());
                for (auto k : {"created", "modified", "attachment"}) {
                    const auto v = a.value(QString::fromLatin1(k)).toString();
                    if (!v.isEmpty()) details << v;
                }
                md += details.join(QStringLiteral(" · ")) + QStringLiteral("\n\n");
            }
            const QString text = a.value(QStringLiteral("text")).toString().trimmed();
            if (!text.isEmpty()) {
                const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                for (const QString &line : lines)
                    md += QStringLiteral("> %1\n").arg(line);
                md += QLatin1Char('\n');
            }
            const QString note = a.value(QStringLiteral("note")).toString().trimmed();
            if (!note.isEmpty())
                md += uiTr("**笔记：** %1\n\n").arg(note);
        }
        if (!markers.isEmpty()) {
            md += uiTr("## 书签\n\n");
            for (const auto &marker : markers) {
                const auto mark = marker.toMap();
                md += uiTr("- 第 %1 页 · %2\n")
                    .arg(mark.value(QStringLiteral("page")).toInt()).arg(mark.value(QStringLiteral("excerpt")).toString());
            }
            md += QLatin1Char('\n');
        }
        const QString marginText = margin.value(QStringLiteral("text")).toString();
        if (!marginText.isEmpty())
            md += uiTr("## 边注\n\n%1\n\n").arg(marginText);
        if (!margin.value(QStringLiteral("strokes")).toList().isEmpty())
            md += uiTr("边注包含手绘内容，请导出 JSON 以保留笔迹坐标。\n");
        data = md.toUtf8();
    }
    if (f.write(data) != data.size() || !f.commit()) {
        emit notice(uiTr("导出失败，请检查可用空间和文件权限"));
        return {};
    }
    emit m_library->fileCreated(uiTr("读书笔记已导出"), path);
    return path;
}

} // namespace mread
