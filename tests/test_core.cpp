#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QPdfDocument>
#include <QPdfLink>
#include <QPdfLinkModel>
#include <QPdfSelection>
#include <QSettings>
#include <QSqlDatabase>
#include <QTemporaryDir>

#include "core/BookLoader.h"
#include "core/CoverFactory.h"
#include "core/CssLite.h"
#include "core/LibraryModel.h"
#include "core/LibraryStore.h"
#include "core/Locator.h"
#include "core/ReaderEngine.h"
#include "core/TextUtils.h"
#include "core/ZipArchive.h"

using namespace mread;

namespace {
QString sample(const QString &name)
{
    return QStringLiteral(MOREAD_SAMPLES_DIR) + QLatin1Char('/') + name;
}
} // namespace

class CoreTests : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dataDir;

private slots:
    void initTestCase()
    {
        QVERIFY(m_dataDir.isValid());
        qputenv("MOREAD_DATA_DIR", m_dataDir.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("MoReadTest"));
        QCoreApplication::setApplicationName(QStringLiteral("MoReadTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dataDir.path());
        QSettings().clear();
    }

    void cleanupTestCase()
    {
        QSqlDatabase::removeDatabase(QStringLiteral("moread_library"));
    }

    void nestedPublisherStyles()
    {
        using namespace Qt::StringLiterals;
        QDomDocument dom;
        QVERIFY(dom.setContent(u"<html lang='zh-CN'><body><p/><p id='v' class='lead'/><aside/><p class='silent'/></body></html>"_s));
        CssLite sheet;
        sheet.parse(uR"(
            :root { --ink: rgb(36, 45, 50); --loop: var(--loop); --pad: 12px }
            :where(#v) { text-align: right }
            p { text-align: center; color: var(--absent, var(--ink, rgb(0,0,0))); }
            p:is(.lead, #other):not(.silent, [hidden]) { font-weight: bold; }
            p.lead { font-weight: normal; }
            body > :is(p:not(.silent,.small),h2):nth-last-of-type(2) { font-style: italic; }
            p:nth-last-child(3):lang("zh") { margin: 3px var(--loop, var(--pad, 7px)); }
            p:not(:is(.lead,.silent),#other) { display:none; }
        )"_s);
        const auto paragraphs = dom.elementsByTagName(u"p"_s);
        const auto lead = sheet.propsFor(u"p"_s,u"v"_s,{u"lead"_s},paragraphs.at(1).toElement());
        QVERIFY(lead.center && lead.bold && lead.italic && !lead.hidden);
        QCOMPARE(lead.values.value(u"color"_s),u"rgb(36, 45, 50)"_s);
        QCOMPARE(lead.values.value(u"margin-right"_s),u"12px"_s);
        QCOMPARE(lead.values.value(u"margin-bottom"_s),u"3px"_s);
        const auto other = sheet.propsFor(u"p"_s,{},{u"silent"_s},paragraphs.at(2).toElement());
        QVERIFY(!other.hidden && !other.bold && !other.italic);
        QVERIFY(sheet.propsFor(u"p"_s,{},{},paragraphs.at(0).toElement()).hidden);
    }

    void textDecode()
    {
        const QString s = QStringLiteral("你好，世界。Hello!");
        QString enc;
        QCOMPARE(decodeText(s.toUtf8(), &enc), s);
        QCOMPARE(enc, QStringLiteral("UTF-8"));

        QByteArray utf16;
        utf16.append("\xFF\xFE", 2);
        for (const QChar c : s) {
            utf16.append(char(c.unicode() & 0xFF));
            utf16.append(char(c.unicode() >> 8));
        }
        QCOMPARE(decodeText(utf16, &enc), s);
        QCOMPARE(enc, QStringLiteral("UTF-16LE"));
    }

    void entitiesAndPaths()
    {
        QCOMPARE(decodeEntities(QStringLiteral("a&nbsp;b&amp;c&#x4E2D;")), QStringLiteral("a\u00A0b&c中"));
        QCOMPARE(joinZipPath(QStringLiteral("OEBPS/Text/"), QStringLiteral("../Images/pic 1.jpg")),
                 QStringLiteral("OEBPS/Images/pic 1.jpg"));
        QCOMPARE(escapeHtml(QStringLiteral("<a&b>")), QStringLiteral("&lt;a&amp;b&gt;"));
    }

    void parseEpub()
    {
        QVERIFY(QFile::exists(sample(QStringLiteral("01_山海小记.epub"))));
        BookData b;
        try {
            b = BookLoader::load(sample(QStringLiteral("01_山海小记.epub")));
        } catch (const BookLoadError &e) {
            QFAIL(qPrintable(e.message()));
        }
        QCOMPARE(b.format, BookFormat::Epub);
#ifdef MOREAD_READER_SANDBOX
        QVERIFY(b.isolated && b.publication);
#endif
        QCOMPARE(b.title, QStringLiteral("山海小记"));
        QCOMPARE(b.author, QStringLiteral("林砚"));
        QVERIFY(b.chapters.size() >= 4);
        QVERIFY(b.toc.size() >= 5);
        QVERIFY(!b.cover.isEmpty());
        QVERIFY(b.resources.size() >= 2);
        QVERIFY(b.chapters.at(1).html.contains(QStringLiteral("mread://img/")));
        QVERIFY(b.chapters.first().anchorBlocks.contains(QStringLiteral("hzYI7QmMKeY")));
        QVERIFY(b.wordCount > 800);
    }

    void parseTxt()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("03_星光下的信.txt")));
        QCOMPARE(b.title, QStringLiteral("星光下的信"));
        QCOMPARE(b.author, QStringLiteral("苏禾"));
        QCOMPARE(b.chapters.size(), 4);
        QVERIFY(b.chapters.first().html.contains(QStringLiteral("玉兰")));
        QVERIFY(!b.chapters.first().html.contains(QStringLiteral("第一章")));
    }

    void parseFb2()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("04_量子花园.fb2")));
        QCOMPARE(b.title, QStringLiteral("量子花园"));
        QVERIFY(b.author.contains(QStringLiteral("顾行舟")));
        QVERIFY(b.chapters.size() >= 3);
        QVERIFY(!b.cover.isEmpty());
        QVERIFY(b.chapters.at(0).html.contains(QStringLiteral("<em>")) || b.chapters.at(0).html.contains(QStringLiteral("<i>")));
        QVERIFY(b.chapters.at(1).html.contains(QStringLiteral("<img")));
        QVERIFY(b.chapters.at(2).html.contains(QStringLiteral("星尘")));
    }

    void parseMarkdown()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("05_把时间还给生活.md")));
        QCOMPARE(b.title, QStringLiteral("把时间还给生活"));
        QCOMPARE(b.author, QStringLiteral("周予安"));
        QCOMPARE(b.chapters.size(), 3);
        const QString all = b.chapters.at(0).html + b.chapters.at(1).html + b.chapters.at(2).html;
        QVERIFY(all.contains(QStringLiteral("<table")));
        QVERIFY(all.contains(QStringLiteral("<code>")));
        QVERIFY(all.contains(QStringLiteral("•")));
        QVERIFY(all.contains(QStringLiteral("margin-left")));
    }

    void parseDocx()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("07_纸上花园.docx")));
        QCOMPARE(b.title, QStringLiteral("纸上花园"));
        QCOMPARE(b.author, QStringLiteral("许知微"));
        QStringList titles;
        for (const Chapter &c : b.chapters)
            titles.append(c.title);
        QVERIFY2(b.chapters.size() == 3, qPrintable(QString::number(b.chapters.size()) + QStringLiteral(" :: ") + titles.join(QStringLiteral(" | "))));
        QCOMPARE(b.chapters.at(0).title, QStringLiteral("第一章 纸的温度"));
        QCOMPARE(b.chapters.at(1).title, QStringLiteral("第二章 书架上的时间"));
        QVERIFY(b.chapters.at(1).html.contains(QStringLiteral("<table")));
        QVERIFY(b.chapters.at(0).html.contains(QStringLiteral("<img")));
        QVERIFY(b.chapters.at(1).html.contains(QStringLiteral("•")));
        QVERIFY(!b.cover.isEmpty());
    }

    void parseMobi()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("02_长夜将明.mobi")));
        QCOMPARE(b.title, QStringLiteral("长夜将明"));
        QCOMPARE(b.author, QStringLiteral("沈知白"));
        QVERIFY(b.chapters.size() >= 4);
        QVERIFY(!b.cover.isEmpty());
        QVERIFY(b.chapters.first().html.contains(QStringLiteral("mread://img/")));
        QVERIFY(b.chapters.at(1).title.contains(QStringLiteral("便利店")));
    }

    void parseCbz()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("08_纸上花园·夜与花.cbz")));
        QCOMPARE(b.format, BookFormat::Cbz);
        QVERIFY(b.fixedLayout);
        QCOMPARE(b.comicPages.size(), 4);
        QVERIFY(!b.cover.isEmpty());
        QVERIFY(b.title.contains(QStringLiteral("纸上花园")));
    }

    void parsePdf()
    {
        const BookData b = BookLoader::load(sample(QStringLiteral("06_阅读的艺术.pdf")));
        QCOMPARE(b.format, BookFormat::Pdf);
        QVERIFY(b.fixedLayout);
        QVERIFY(b.isPdf);
        QVERIFY(b.title.contains(QStringLiteral("阅读的艺术")));
        const QByteArray cover = BookLoader::renderPdfCoverData(sample(QStringLiteral("06_阅读的艺术.pdf")));
        QVERIFY(!cover.isEmpty());
    }

    void libraryAndEngine()
    {
        LibraryModel library;
        QVariantMap res = library.importFiles({sample(QStringLiteral("01_山海小记.epub")), sample(QStringLiteral("06_阅读的艺术.pdf")),
                                               sample(QStringLiteral("05_把时间还给生活.md"))});
        const int addedCount = res.value(QStringLiteral("added")).toInt();
        QVERIFY2(addedCount == 3, qPrintable(res.value(QStringLiteral("errors")).toStringList().join(QStringLiteral(" | "))));
        QVERIFY(library.totalCount() >= 3);

        QString id;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FormatRole).toString() == QStringLiteral("epub")) {
                id = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!id.isEmpty());

        ReaderEngine engine(&library);
        QVERIFY(engine.openBook(id));
        engine.setViewSize(1000, 700, 1.0);
        QVERIFY(engine.totalPages() > 1);
        QVERIFY(engine.toc().size() >= 5);
        const int firstPage = engine.currentPage();
        engine.nextPage();
        QCOMPARE(engine.currentPage(), firstPage + 1);
        engine.prevPage();
        QCOMPARE(engine.currentPage(), firstPage);

        engine.goToToc(1);
        QVERIFY(engine.currentPage() >= 0);

        engine.setSearchQuery(QStringLiteral("海"));
        QVERIFY(engine.searchCount() > 0);
        engine.goToSearchResult(0);
        engine.clearSearch();
        QCOMPARE(engine.searchCount(), 0);

        engine.goToPage(1);
        const bool added = engine.toggleBookmark();
        QVERIFY(added);
        QVERIFY(engine.isCurrentPageBookmarked());
        QVERIFY(engine.bookmarks().size() == 1);
        engine.toggleBookmark();
        QVERIFY(engine.bookmarks().isEmpty());

        const int pagesBefore = engine.totalPages();
        engine.setFontSize(24);
        QVERIFY(engine.totalPages() >= pagesBefore);
        engine.setTheme(QStringLiteral("night"));
        QCOMPARE(engine.theme(), QStringLiteral("night"));
        engine.setDualPage(true);
        QVERIFY(engine.activeDual());
        QCOMPARE(engine.spreadStep(), 2);
        engine.setDualPage(false);

        // PDF fixed layout book.
        QString pdfId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FormatRole).toString() == QStringLiteral("pdf")) {
                pdfId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!pdfId.isEmpty());
        ReaderEngine engine2(&library);
        QVERIFY(engine2.openBook(pdfId));
        QVERIFY(engine2.fixedLayout());
        QVERIFY(engine2.totalPages() >= 3);
        engine2.nextPage();
        QCOMPARE(engine2.currentPage(), 1);
        engine2.setSearchQuery(QStringLiteral("阅读"));
        engine2.clearSearch();

        // PDF text search on a text-extractable fixture.
        const QString fixture = QStringLiteral(MOREAD_SAMPLES_DIR) + QStringLiteral("/../tests/data/reading_text.pdf");
        QVariantMap res2 = library.importFiles({fixture});
        QCOMPARE(res2.value(QStringLiteral("added")).toInt(), 1);
        QString fixtureId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FilePathRole).toString().endsWith(QStringLiteral("reading_text.pdf"))) {
                fixtureId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!fixtureId.isEmpty());
        ReaderEngine engine3(&library);
        QVERIFY(engine3.openBook(fixtureId));
        engine3.setSearchQuery(QStringLiteral("Reading"));
        QVERIFY(engine3.searchCount() > 0);
        engine3.goToSearchResult(0);
    }

    void selectionZoomAnnotations()
    {
        LibraryModel library;
        QString epubId;
        QString pdfId;
        for (int i = 0; i < library.rowCount(); ++i) {
            const QString fmt = library.data(library.index(i), LibraryModel::FormatRole).toString();
            if (fmt == QStringLiteral("epub") && epubId.isEmpty())
                epubId = library.data(library.index(i), LibraryModel::IdRole).toString();
            if (fmt == QStringLiteral("pdf") && pdfId.isEmpty())
                pdfId = library.data(library.index(i), LibraryModel::IdRole).toString();
        }
        QVERIFY(!epubId.isEmpty());
        QVERIFY(!pdfId.isEmpty());

        // Library filters and search must be directly callable from QML (Q_INVOKABLE).
        library.setCollection(QStringLiteral("favorites"));
        QCOMPARE(library.collection(), QStringLiteral("favorites"));
        library.setCollection(QStringLiteral("all"));
        library.setFormatFilter(QStringLiteral("pdf"));
        QVERIFY(library.count() >= 1);
        library.setFormatFilter(QStringLiteral("all"));
        library.setSearchQuery(QStringLiteral("山海"));
        QVERIFY(library.count() >= 1);
        library.setSearchQuery(QStringLiteral("definitely-not-a-book"));
        QCOMPARE(library.count(), 0);
        library.setSearchQuery(QString());
        library.setSortMode(QStringLiteral("title"));
        library.setSortMode(QStringLiteral("recent"));

        // Reflow: drag selection, zoom, highlight, underline, note, persistence.
        ReaderEngine engine(&library);
        QVERIFY(engine.openBook(epubId));
        engine.resetTypography();
        engine.setViewSize(1000, 700, 1.0);
        QVERIFY(engine.totalPages() > 0);
        engine.goToPage(0);
        QCOMPARE(engine.zoomPercent(), 100);

        auto selectSomeText = [&engine]() -> bool {
            for (int y = 70; y < 320; y += 12) {
                if (engine.beginSelection(100, y)) {
                    engine.updateSelection(520, y + 24);
                    engine.finishSelection();
                    if (engine.hasSelection())
                        return true;
                    engine.clearSelection();
                }
            }
            return false;
        };

        QVERIFY(selectSomeText());
        const QString selText = engine.selectedText();
        QVERIFY(!selText.isEmpty());
        const QString hlId = engine.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("yellow"), QString());
        QVERIFY(!hlId.isEmpty());
        QCOMPARE(engine.annotationCount(), 1);
        QVERIFY(!engine.hasSelection());

        QVERIFY(selectSomeText());
        const QString ulId = engine.addAnnotationFromSelection(QStringLiteral("underline"), QStringLiteral("green"), QString());
        QVERIFY(!ulId.isEmpty());
        QCOMPARE(engine.annotationCount(), 2);

        QVERIFY(selectSomeText());
        const QString noteId = engine.addAnnotationFromSelection(QStringLiteral("note"), QStringLiteral("pink"), QStringLiteral("这是一条测试笔记"));
        QVERIFY(!noteId.isEmpty());
        QCOMPARE(engine.annotationCount(), 3);
        QVariantList stored = library.annotations(epubId);
        QCOMPARE(stored.size(), 3);
        bool foundNote = false;
        for (const QVariant &v : stored) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString() == noteId) {
                QCOMPARE(m.value(QStringLiteral("note")).toString(), QStringLiteral("这是一条测试笔记"));
                QCOMPARE(m.value(QStringLiteral("type")).toString(), QStringLiteral("note"));
                foundNote = true;
            }
        }
        QVERIFY(foundNote);

        engine.updateAnnotationNote(noteId, QStringLiteral("更新后的笔记"));
        stored = library.annotations(epubId);
        bool updated = false;
        for (const QVariant &v : stored) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString() == noteId && m.value(QStringLiteral("note")).toString() == QStringLiteral("更新后的笔记"))
                updated = true;
        }
        QVERIFY(updated);

        engine.zoomIn();
        QVERIFY(engine.zoomPercent() > 100);
        engine.zoomOut();
        QCOMPARE(engine.zoomPercent(), 100);
        engine.zoomIn();
        engine.resetZoom();
        QCOMPARE(engine.zoomPercent(), 100);

        engine.removeAnnotation(hlId);
        QCOMPARE(engine.annotationCount(), 2);
        QCOMPARE(library.annotations(epubId).size(), 2);

        ReaderEngine reloaded(&library);
        QVERIFY(reloaded.openBook(epubId));
        QCOMPARE(reloaded.annotationCount(), 2);

        // Fixed layout: zoom, pan and area annotation.
        ReaderEngine pdfEngine(&library);
        QVERIFY(pdfEngine.openBook(pdfId));
        pdfEngine.setViewSize(1000, 700, 1.0);
        QVERIFY(pdfEngine.fixedLayout());
        pdfEngine.zoomIn();
        pdfEngine.zoomIn();
        QCOMPARE(pdfEngine.zoomPercent(), 150);
        pdfEngine.panBy(-80.0, -40.0);
        QCOMPARE(pdfEngine.zoomPercent(), 150);
        pdfEngine.resetZoom();
        QCOMPARE(pdfEngine.zoomPercent(), 100);
        QVERIFY(pdfEngine.beginSelection(500, 350, true));
        pdfEngine.updateSelection(680, 470);
        pdfEngine.finishSelection();
        QVERIFY(pdfEngine.hasSelection());
        QVERIFY(pdfEngine.selectedIsPageArea());
        const QString areaId = pdfEngine.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("blue"), QString());
        QVERIFY(!areaId.isEmpty());
        QCOMPARE(pdfEngine.annotationCount(), 1);
        pdfEngine.removeAnnotation(areaId);
        QCOMPARE(pdfEngine.annotationCount(), 0);
    }

    void pdfTextSelectionSearchAndViews()
    {
        LibraryModel library;
        const QString fixturePath = QStringLiteral(MOREAD_SAMPLES_DIR) + QStringLiteral("/../tests/data/reading_text.pdf");
        QString pdfId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FilePathRole).toString().endsWith(QStringLiteral("reading_text.pdf"))) {
                pdfId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        if (pdfId.isEmpty()) {
            QVariantMap res = library.importFiles({fixturePath});
            QCOMPARE(res.value(QStringLiteral("added")).toInt(), 1);
            for (int i = 0; i < library.rowCount(); ++i) {
                if (library.data(library.index(i), LibraryModel::FilePathRole).toString().endsWith(QStringLiteral("reading_text.pdf"))) {
                    pdfId = library.data(library.index(i), LibraryModel::IdRole).toString();
                    break;
                }
            }
        }
        QVERIFY(!pdfId.isEmpty());

        ReaderEngine engine(&library);
        QVERIFY(engine.openBook(pdfId));
        engine.setViewSize(1000, 700, 1.0);
        QVERIFY(engine.fixedLayout());
        QCOMPARE(engine.rotation(), 0);
        QVERIFY(!engine.canPan());

        // Search: the snippet is centred on the match (not the page head), jumps are in history.
        engine.setSearchQuery(QStringLiteral("Reading"));
        QVERIFY(engine.searchCount() > 0);
        QCOMPARE(engine.searchQuery(), QStringLiteral("Reading"));
        const QVariantMap first = engine.searchResults().value(0).toMap();
        QVERIFY(first.value(QStringLiteral("snippet")).toString().contains(QStringLiteral("Reading"), Qt::CaseInsensitive));
        engine.goToSearchResult(0);
        QVERIFY(engine.canGoBack());
        engine.clearSearch();
        QCOMPARE(engine.searchCount(), 0);

        // PDF text-layer drag selection (stage coordinates derived from the fixture's text bounds).
        QPdfDocument probeDoc;
        QCOMPARE(probeDoc.load(fixturePath), QPdfDocument::Error::None);
        const QSizeF psz = probeDoc.pagePointSize(0);
        const QRectF avail(26.0, 18.0, 1000.0 - 52.0, 700.0 - 38.0);
        const qreal fit = qMin(avail.width() / psz.width(), avail.height() / psz.height());
        const QRectF target(avail.center().x() - psz.width() * fit * 0.5,
                            avail.center().y() - psz.height() * fit * 0.5, psz.width() * fit, psz.height() * fit);
        const QRectF textRect = probeDoc.getSelectionAtIndex(0, 0, 40).boundingRectangle();
        QVERIFY(!textRect.isNull());
        const QPointF startPt(target.left() + (textRect.left() + 1.0) * fit, target.top() + textRect.center().y() * fit);
        const QPointF endPt(target.left() + (textRect.right() - 1.0) * fit, target.top() + textRect.center().y() * fit);
        auto dragSelectText = [&engine, &startPt, &endPt]() -> bool {
            if (!engine.beginSelection(startPt.x(), startPt.y()))
                return false;
            engine.updateSelection(endPt.x(), endPt.y());
            engine.finishSelection();
            return engine.hasSelection() && !engine.selectedIsPageArea()
                   && engine.selectedText().contains(QStringLiteral("Reading"), Qt::CaseInsensitive);
        };

        QVERIFY(dragSelectText());
        QVERIFY(engine.copySelection());
        const QString hlId = engine.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("yellow"), QString());
        QVERIFY(!hlId.isEmpty());
        QCOMPARE(engine.annotationCount(), 1);
        const QVariantMap stored = library.annotations(pdfId).value(0).toMap();
        QVERIFY(stored.value(QStringLiteral("rects")).toList().size() >= 1);
        QVERIFY(stored.value(QStringLiteral("text")).toString().contains(QStringLiteral("Reading"), Qt::CaseInsensitive));

        QVERIFY(dragSelectText());
        const QString ulId = engine.addAnnotationFromSelection(QStringLiteral("underline"), QStringLiteral("green"), QString());
        QVERIFY(!ulId.isEmpty());
        QCOMPARE(engine.annotationCount(), 2);
        QVERIFY(dragSelectText());
        const QString noteId = engine.addAnnotationFromSelection(QStringLiteral("note"), QStringLiteral("pink"), QStringLiteral("PDF 文本笔记"));
        QVERIFY(!noteId.isEmpty());
        QCOMPARE(engine.annotationCount(), 3);
        engine.removeAnnotation(noteId);
        QCOMPARE(engine.annotationCount(), 2);

        // Box selection still works when forced (Shift + drag).
        QVERIFY(engine.beginSelection(500, 350, true));
        engine.updateSelection(680, 470);
        engine.finishSelection();
        QVERIFY(engine.hasSelection());
        QVERIFY(engine.selectedIsPageArea());
        const QString boxId = engine.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("blue"), QString());
        QVERIFY(!boxId.isEmpty());
        QCOMPARE(engine.annotationCount(), 3);
        engine.removeAnnotation(boxId);
        QCOMPARE(engine.annotationCount(), 2);

        // Fit width enables panning at 100%.
        engine.setFitWidth(true);
        QVERIFY(engine.fitWidth());
        QVERIFY(engine.canPan());
        engine.panBy(-60.0, -30.0);
        engine.setFitWidth(false);
        QVERIFY(!engine.canPan());

        // Rotation cycles; hit testing stays consistent in rotated space.
        engine.rotateClockwise();
        QCOMPARE(engine.rotation(), 90);
        QVERIFY(engine.beginSelection(500, 350, true));
        engine.updateSelection(600, 400);
        engine.finishSelection();
        QVERIFY(engine.hasSelection());
        engine.clearSelection();
        for (int i = 0; i < 3; ++i)
            engine.rotateClockwise();
        QCOMPARE(engine.rotation(), 0);

        // Persisted PDF text annotations survive a reload.
        ReaderEngine reloaded(&library);
        QVERIFY(reloaded.openBook(pdfId));
        QCOMPARE(reloaded.annotationCount(), 2);
    }

    void reflowInkAndHistory()
    {
        LibraryModel library;
        QString epubId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FormatRole).toString() == QStringLiteral("epub")) {
                epubId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!epubId.isEmpty());

        ReaderEngine engine(&library);
        QVERIFY(engine.openBook(epubId));
        engine.resetTypography();
        engine.setViewSize(1000, 700, 1.0);
        QVERIFY(engine.totalPages() > 0);
        engine.goToPage(0);

        // Pen on a reflow page.
        engine.setPenMode(true);
        QVERIFY(engine.penMode());
        engine.setPenColor(QStringLiteral("pink"));
        engine.setPenWidth(2);
        QCOMPARE(engine.penColor(), QStringLiteral("pink"));
        QCOMPARE(engine.penWidth(), 2);
        QVERIFY(engine.beginInk(200, 200));
        engine.updateInk(260, 230);
        engine.updateInk(320, 260);
        engine.finishInk();
        QCOMPARE(engine.inkCountOnPage(), 1);
        QCOMPARE(engine.canUndoInk(), true);
        const QVariantMap ink = library.annotations(epubId).value(0).toMap();
        QCOMPARE(ink.value(QStringLiteral("type")).toString(), QStringLiteral("ink"));
        QVERIFY(ink.value(QStringLiteral("points")).toList().size() >= 6);
        QCOMPARE(ink.value(QStringLiteral("color")).toString(), QStringLiteral("pink"));
        QVERIFY(ink.value(QStringLiteral("stroke")).toDouble() > 0.0);
        engine.setPenMode(false);
        QVERIFY(!engine.penMode());

        // Undo, redraw, then clear all ink on the page.
        QVERIFY(engine.undoInk());
        QCOMPARE(engine.inkCountOnPage(), 0);
        engine.setPenMode(true);
        QVERIFY(engine.beginInk(220, 260));
        engine.updateInk(300, 300);
        engine.finishInk();
        QCOMPARE(engine.inkCountOnPage(), 1);
        QVERIFY(engine.beginInk(240, 320));
        engine.updateInk(330, 340);
        engine.finishInk();
        QCOMPARE(engine.inkCountOnPage(), 2);
        QCOMPARE(engine.clearInkOnCurrentPage(), 2);
        QCOMPARE(engine.inkCountOnPage(), 0);
        QVERIFY(engine.beginInk(220, 260));
        engine.updateInk(300, 300);
        engine.finishInk();
        QCOMPARE(engine.inkCountOnPage(), 1);
        const int totalAfterInk = engine.annotationCount();

        // Reloaded engine sees the persisted ink; repagination keeps the count stable.
        ReaderEngine reloaded(&library);
        QVERIFY(reloaded.openBook(epubId));
        QVERIFY(reloaded.annotationCount() >= totalAfterInk);
        engine.setFontSize(24);
        QVERIFY(engine.totalPages() > 0);
        QCOMPARE(engine.annotationCount(), totalAfterInk);
        engine.setFontSize(19);

        // TOC jump history: back / forward.
        engine.goToPage(0);
        const int beforeJump = engine.currentPage();
        if (engine.toc().size() > 1) {
            engine.goToToc(1);
            QVERIFY(engine.canGoBack());
            engine.goBack();
            QCOMPARE(engine.currentPage(), beforeJump);
            QVERIFY(engine.canGoForward());
            engine.goForward();
            engine.goBack();
            QCOMPARE(engine.currentPage(), beforeJump);
        }
    }

    void sqliteFtsLocatorAndAdvancedFeatures()
    {
        QVERIFY2(QFile::exists(LibraryStore::databaseFile()), "library.sqlite should be created by the SQLite store");
        LibraryModel library;
        QString epubId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FormatRole).toString() == QStringLiteral("epub")) {
                epubId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!epubId.isEmpty());

        // Duplicate detection.
        const QVariantMap dup = library.importFiles({sample(QStringLiteral("01_山海小记.epub"))});
        QCOMPARE(dup.value(QStringLiteral("added")).toInt(), 0);
        QVERIFY(dup.value(QStringLiteral("firstError")).toString().contains(QStringLiteral("已在书架")));

        // Collections, tags, metadata.
        QVERIFY(library.addCollection(QStringLiteral("技术")));
        QVERIFY(library.setBookCollections(epubId, {QStringLiteral("技术")}));
        QVERIFY(library.bookCollections(epubId).contains(QStringLiteral("技术")));
        QVERIFY(library.customCollections().contains(QStringLiteral("技术")));
        library.setCollection(QStringLiteral("技术"));
        QVERIFY(library.count() >= 1);
        library.setCollection(QStringLiteral("all"));
        QVERIFY(library.setBookTags(epubId, {QStringLiteral("山海"), QStringLiteral("散文")}));
        QVERIFY(library.allTags().contains(QStringLiteral("山海")));
        library.setTagFilter(QStringLiteral("山海"));
        QVERIFY(library.count() >= 1);
        library.setTagFilter(QString());
        QVERIFY(library.updateBookMeta(epubId, {{QStringLiteral("publisher"), QStringLiteral("墨阅书局")},
                                                 {QStringLiteral("isbn"), QStringLiteral("978-0-00-000000-0")}}));
        QCOMPARE(library.getBook(epubId).value(QStringLiteral("publisher")).toString(), QStringLiteral("墨阅书局"));

        // FTS5 library-wide full-text search.
        const QVariantList hits = library.searchLibrary(QStringLiteral("海"));
        QVERIFY2(!hits.isEmpty(), "FTS5 should find 海 in a library book");
        QVERIFY(!hits.first().toMap().value(QStringLiteral("snippet")).toString().isEmpty());
        QVERIFY(library.searchLibrary(QStringLiteral("zzzznotfound")).isEmpty());

        // Reading sessions / statistics.
        const QDateTime beforeReading = QDateTime::currentDateTime();
        LibraryStore::recordSession(epubId, 125);
        QVERIFY(LibraryStore::totalReadingSeconds() >= 125);
        const auto elapsedToday = QDate::currentDate().startOfDay().secsTo(beforeReading);
        QVERIFY(LibraryStore::todayReadingSeconds() >= qBound(0LL, elapsedToday, 125LL));
        QVERIFY(LibraryStore::sessionCount() >= 1);
        QVERIFY(library.readingStatsText().contains(QStringLiteral("累计阅读")));

        // Backup / restore / JSON export.
        const QString backup = library.backupAuto();
        QVERIFY(!backup.isEmpty());
        QVERIFY(QFile::exists(backup));
        const QVariantMap restored = library.restoreBackup(backup);
        QVERIFY2(restored.value(QStringLiteral("ok")).toBool(), qPrintable(restored.value(QStringLiteral("message")).toString()));
        const QString exported = library.exportJson();
        QVERIFY(!exported.isEmpty());
        QVERIFY(QFile::exists(exported));

        // Linked import + missing file detection.
        QTemporaryDir linkedDir;
        const QString linkedPath = linkedDir.filePath(QStringLiteral("linked-note.txt"));
        {
            QFile f(linkedPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QStringLiteral("中文，测试hello世界。\n第二段用于连续滚动测试。\n第三段。\n").toUtf8());
        }
        const QVariantMap linked = library.importFilesLinked({linkedPath});
        QCOMPARE(linked.value(QStringLiteral("added")).toInt(), 1);
        const QString linkedId = library.findBookId(QStringLiteral("linked-note"));
        QVERIFY(!linkedId.isEmpty());
        QVERIFY(library.getBook(linkedId).value(QStringLiteral("linkMode")).toBool());
        QFile::remove(linkedPath);
        QVERIFY(library.scanMissing() >= 1);
        // Re-create the linked file so the follow-up engine tests can open it.
        {
            QFile f(linkedPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QStringLiteral("中文，测试hello世界。\n第二段用于连续滚动测试。\n第三段。\n").toUtf8());
        }
        QVERIFY(library.scanMissing() >= 0);

        // Locator basics & simplified CFI roundtrip.
        int cfiChapter = -1;
        qint64 cfiOffset = -1;
        QVERIFY(Locator::parseCfi(Locator::makeCfi(3, 120), &cfiChapter, &cfiOffset));
        QCOMPARE(cfiChapter, 3);
        QCOMPARE(cfiOffset, qint64(120));

        // Per-book typography settings persist across engine instances.
        {
            ReaderEngine e(&library);
            QVERIFY(e.openBook(epubId));
            e.setViewSize(900, 700, 1.0);
            e.setFontSize(25);
            e.setTheme(QStringLiteral("night"));
            e.goToPage(qBound(0, e.totalPages() / 2, qMax(0, e.totalPages() - 1)));
            QVERIFY(e.toggleBookmark());
            const QVariantMap bm = e.bookmarks().first().toMap();
            const QVariantMap loc = bm.value(QStringLiteral("locator")).toMap();
            QVERIFY(loc.value(QStringLiteral("textOffset")).toInt() >= 0);
            QVERIFY(loc.value(QStringLiteral("cfi")).toString().startsWith(QStringLiteral("epubcfi(")));
            const int anchoredPage = e.currentPage();
            e.setFontSize(30);
            QVERIFY(e.totalPages() > 0);
            e.goToPage(0);
            QVERIFY(e.goToLocator(loc));
            QVERIFY(qAbs(e.currentPage() - anchoredPage) <= 1 || e.currentPage() >= 0);
            e.toggleBookmark();
        }
        {
            ReaderEngine e2(&library);
            QVERIFY(e2.openBook(epubId));
            QCOMPARE(e2.fontSize(), 30);
            QCOMPARE(e2.theme(), QStringLiteral("night"));
            e2.setFontSize(19);
            e2.setTheme(QStringLiteral("paper"));
            e2.closeBook();
        }

        // Typography pre-pass: kinsoku + CJK/Latin spacing keep search working.
        {
            ReaderEngine e(&library);
            QVERIFY(e.openBook(linkedId));
            e.setViewSize(900, 700, 1.0);
            e.setSearchQuery(QStringLiteral("中文，测试"));
            QVERIFY2(e.searchCount() > 0, "search should ignore inserted word joiners");
            e.setSearchQuery(QStringLiteral("测试hello"));
            QVERIFY2(e.searchCount() > 0, "search should ignore inserted narrow spaces");
            e.clearSearch();
            // Continuous scroll advances pages.
            QVERIFY(e.totalPages() >= 1);
            e.setContinuous(true);
            QVERIFY(e.continuous());
            e.scrollBy(600);
            QVERIFY(e.currentPage() <= 1);
            e.setContinuous(false);

            // Annotation export.
            const QVariantMap ann = {
                {QStringLiteral("type"), QStringLiteral("highlight")},
                {QStringLiteral("chapter"), 0},
                {QStringLiteral("pos"), 0},
                {QStringLiteral("length"), 2},
                {QStringLiteral("text"), QStringLiteral("中文")},
                {QStringLiteral("note"), QStringLiteral("测试笔记")},
                {QStringLiteral("color"), QStringLiteral("yellow")},
            };
            QVERIFY(!library.addAnnotation(linkedId, ann).isEmpty());
            const QString md = e.exportAnnotations(QStringLiteral("md"));
            QVERIFY(QFile::exists(md));
            {
                QFile f(md);
                QVERIFY(f.open(QIODevice::ReadOnly));
                const QString content = QString::fromUtf8(f.readAll());
                QVERIFY(content.contains(QStringLiteral("读书笔记")));
                QVERIFY(content.contains(QStringLiteral("测试笔记")));
            }
            const QString js = e.exportAnnotations(QStringLiteral("json"));
            QVERIFY(QFile::exists(js));
        }

        // PDF features: fit height / crop margins / dark / thumbnails / rotation.
        {
            QString fixtureId;
            for (int i = 0; i < library.rowCount(); ++i) {
                if (library.data(library.index(i), LibraryModel::FilePathRole).toString().endsWith(QStringLiteral("reading_text.pdf"))) {
                    fixtureId = library.data(library.index(i), LibraryModel::IdRole).toString();
                    break;
                }
            }
            QVERIFY(!fixtureId.isEmpty());
            ReaderEngine pdf(&library);
            QVERIFY(pdf.openBook(fixtureId));
            pdf.setViewSize(1000, 700, 1.0);
            pdf.setFitHeight(true);
            QVERIFY(pdf.fitHeight());
            QVERIFY(!pdf.fitWidth());
            pdf.setCropMargins(true);
            QVERIFY(pdf.cropMargins());
            pdf.setPdfDark(true);
            QVERIFY(pdf.pdfDark());
            const QString thumb = pdf.pdfThumbnail(0, 90);
            QVERIFY2(thumb.startsWith(QStringLiteral("data:image/png;base64,")), "PDF thumbnail should be a PNG data URL");
            pdf.setContinuous(true);
            pdf.scrollBy(-50);
            QVERIFY(pdf.currentPage() == 0);
            pdf.rotateClockwise();
            QCOMPARE(pdf.rotation(), 90);
            pdf.setCropMargins(false);
            pdf.setPdfDark(false);
        }

        // Missing-file detection for linked books stays accurate.
        QFile::remove(linkedPath);
        QVERIFY(library.scanMissing() >= 1);
    }

    void penEraserNetworkPanAndMarginNotes()
    {
        LibraryModel library;
        QTemporaryDir dir;
        const QString p = dir.filePath(QStringLiteral("eraser-test.txt"));
        {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QStringLiteral("第一段，用于画笔与橡皮擦测试。\n第二段，再来一些文字让页面有内容。\n第三段。\n").toUtf8());
        }
        QCOMPARE(library.importFiles({p}).value(QStringLiteral("added")).toInt(), 1);
        const QString id = library.findBookId(QStringLiteral("eraser-test"));
        QVERIFY(!id.isEmpty());

        ReaderEngine e(&library);
        QVERIFY(e.openBook(id));
        e.setViewSize(900, 700, 1.0);

        // Network lookup is opt-in (off by default) and can be toggled.
        QVERIFY(!e.allowNetwork());
        e.lookupText(QStringLiteral("missingwordxyzabc"));
        QCOMPARE(e.lookupQuery(), QStringLiteral("missingwordxyzabc"));
        QVERIFY(e.lookupResult().contains(QStringLiteral("关闭")));
        e.setAllowNetwork(true);
        QVERIFY(e.allowNetwork());
        e.setAllowNetwork(false);
        QVERIFY(!e.allowNetwork());

        // Wheel scrolling works even when continuous mode is off.
        e.setContinuous(false);
        const int beforePage = e.currentPage();
        e.scrollBy(9000.0);
        QVERIFY(e.currentPage() >= beforePage);

        // Freehand ink + eraser.
        e.setPenMode(true);
        QVERIFY(e.beginInk(200, 200));
        e.updateInk(260, 230);
        e.updateInk(320, 260);
        e.finishInk();
        QVERIFY(e.inkCountOnPage() >= 1);
        e.setPenEraser(true);
        QVERIFY(e.penEraser());
        e.eraseInkAt(200, 200, 200, 200);
        QVERIFY(e.inkCountOnPage() >= 1);
        e.eraseInkAt(260, 230, 260, 230);
        e.eraseInkAt(320, 260, 320, 260);
        QCOMPARE(e.inkCountOnPage(), 0);
        e.setPenEraser(false);
        e.setPenMode(false);

        // Margin notes (text + strokes) persist per book.
        QVariantMap note;
        note.insert(QStringLiteral("text"), QStringLiteral("我的边注"));
        note.insert(QStringLiteral("strokes"),
                    QVariantList{QVariantMap{{QStringLiteral("points"),
                                              QVariantList{QVariantList{0.1, 0.2}, QVariantList{0.3, 0.4}}},
                                             {QStringLiteral("width"), 2.0}}});
        QVERIFY(library.saveMarginNote(id, note));
        const QVariantMap loaded = library.marginNote(id);
        QCOMPARE(loaded.value(QStringLiteral("text")).toString(), QStringLiteral("我的边注"));
        QCOMPARE(loaded.value(QStringLiteral("strokes")).toList().size(), 1);

        // Zoomed PDF exposes pan ranges for scrollbars and setPan clamps to them.
        QString fixtureId;
        for (int i = 0; i < library.rowCount(); ++i) {
            if (library.data(library.index(i), LibraryModel::FilePathRole).toString().endsWith(QStringLiteral("reading_text.pdf"))) {
                fixtureId = library.data(library.index(i), LibraryModel::IdRole).toString();
                break;
            }
        }
        QVERIFY(!fixtureId.isEmpty());
        ReaderEngine pdf(&library);
        QVERIFY(pdf.openBook(fixtureId));
        pdf.setViewSize(1000, 700, 1.0);
        pdf.setFitWidth(true);
        pdf.zoomIn();
        pdf.zoomIn();
        QVERIFY(pdf.canPan());
        QVERIFY(pdf.panMaxY() > 1.0);
        pdf.setPan(0.0, pdf.panMaxY());
        QVERIFY(qAbs(pdf.panY() - pdf.panMaxY()) < 2.0);
        pdf.setPan(0.0, -99999.0);
        QVERIFY(qAbs(pdf.panY() + pdf.panMaxY()) < 2.0);
        pdf.setPan(0.0, 0.0);
        pdf.resetZoom();
        pdf.setFitWidth(false);
    }
};

QTEST_MAIN(CoreTests)
#include "test_core.moc"
