#include <QtTest>
#include <QWindow>
#include <QSqlDatabase>
#include "core/PublicationView.h"
#include "core/DocumentInspector.h"
#include <QPainter>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QDirIterator>
#include <QStandardPaths>
#include <QtEndian>
#include <QPdfDocument>
#include <QScopeGuard>
#if defined(MOREAD_HAS_ARCHIVE) && !defined(Q_MOC_RUN)
#include <archive.h>
#include <archive_entry.h>
#endif
#if defined(MOREAD_HAS_DJVU) && !defined(Q_MOC_RUN)
#include <ddjvuapi.h>
#endif
#include "core/FixedPage.h"
#include "core/OcrService.h"
#include "core/BookLoader.h"
#include "core/LocalAssets.h"
#include "core/LibraryModel.h"
#include "core/ReaderEngine.h"
#include "core/ReaderDocument_p.h"
#include "core/TextUtils.h"

namespace mread {
class FormatTests : public QObject
{
    Q_OBJECT
    QTemporaryDir library;
    static bool container(const QString &path, const QMap<QByteArray, QByteArray> &files, bool zip,const char *pass=nullptr)
    {
#ifdef MOREAD_HAS_ARCHIVE
        auto *archive = archive_write_new();
        if (!archive) return false;
        const auto free = qScopeGuard([&] { archive_write_free(archive); });
        if (zip) archive_write_set_format_zip(archive);
        else archive_write_set_format_7zip(archive);
        if (pass && (archive_write_set_options(archive,"zip:encryption=zipcrypt")!=ARCHIVE_OK ||
                     archive_write_set_passphrase(archive,pass)!=ARCHIVE_OK)) return false;
        QByteArray data(256 * 1024, Qt::Uninitialized);
        size_t used = 0;
        if (archive_write_open_memory(archive, data.data(), data.size(), &used) != ARCHIVE_OK) return false;
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            auto *entry = archive_entry_new();
            const auto freeEntry = qScopeGuard([&] { archive_entry_free(entry); });
            archive_entry_set_pathname(entry, it.key().constData());
            archive_entry_set_size(entry, it.value().size());
            archive_entry_set_filetype(entry, AE_IFREG);
            archive_entry_set_perm(entry, 0644);
            if (archive_write_header(archive, entry) != ARCHIVE_OK
                || archive_write_data(archive, it.value().constData(), it.value().size()) != it.value().size()) return false;
        }
        if (archive_write_close(archive) != ARCHIVE_OK) return false;
        QFile out(path);
        return out.open(QIODevice::WriteOnly) && out.write(data.constData(), used) == qint64(used);
#else
        Q_UNUSED(files);
        Q_UNUSED(path);
        Q_UNUSED(zip);
        return false;
#endif
    }
private slots:
    void initTestCase()
    {
        QVERIFY(library.isValid());
        qputenv("MOREAD_DATA_DIR", library.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("MoReadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FormatIntegration"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, library.path());
    }
    void cleanupTestCase()
    {
        QSqlDatabase::removeDatabase(QStringLiteral("moread_library"));
    }
    void missingCompanionsKeepTextReadable()
    {
        using namespace Qt::StringLiterals;
        QFile web(library.filePath(u"missing-style.html"_s));
        QVERIFY(web.open(QFile::WriteOnly));
        QVERIFY(web.write("<html><head><link rel='stylesheet' href='absent.css'/></head>"
                          "<body><p>Weather log</p></body></html>") > 0);
        web.close();
        QFile notes(library.filePath(u"missing-image.md"_s));
        QVERIFY(notes.open(QFile::WriteOnly));
        QVERIFY(notes.write("# Field guide\n\n![Map](gone.png)\n") > 0);
        notes.close();
        try {
            const auto html = BookLoader::load(web.fileName());
            QVERIFY(html.missingLocalAssets && !html.chapters.isEmpty());
            const auto markdown = parseMarkdownBook(notes.fileName());
            QVERIFY(markdown.missingLocalAssets && !markdown.chapters.isEmpty());
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
    }
#ifdef MOREAD_HAS_ARCHIVE
    void missingEpubManifestFile()
    {
        const auto path = library.filePath(QStringLiteral("incomplete.epub"));
        const QMap<QByteArray, QByteArray> files{
            {"book.opf", "<package><manifest><item id='s' href='s.xhtml' media-type='application/xhtml+xml'/>"
                         "<item id='m' href='maps/port.png' media-type='image/png'/></manifest>"
                         "<spine><itemref idref='s'/></spine></package>"},
            {"s.xhtml", "<html><body><p>Harbor</p></body></html>"}};
        QVERIFY(container(path, files, true));
        try {
            const auto book = BookLoader::load(path);
            QVERIFY(book.missingLocalAssets);
            QCOMPARE(book.chapters.size(), 1);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
    }
#endif
    void isolatedCompanionsAndStream()
    {
#ifdef MOREAD_READER_SANDBOX
        using namespace Qt::StringLiterals;
        const auto folder=library.filePath(u"local"_s);
        QVERIFY(QDir().mkpath(folder));
        QImage stamp(34,52,QImage::Format_RGB32);
        stamp.fill(Qt::darkCyan);
        QVERIFY(stamp.save(QDir(folder).filePath(u"figure 一.png"_s)));
        QVERIFY(stamp.save(library.filePath(u"outside.png"_s)));
        QFile css(QDir(folder).filePath(u"book.css"_s));
        QVERIFY(css.open(QFile::WriteOnly));
        css.write("p{font-style:italic;}");
        css.close();
        QFile html(QDir(folder).filePath(u"notes.html"_s));
        QVERIFY(html.open(QFile::WriteOnly));
        html.write(u"<html><head><link rel='stylesheet' href='book.css'/></head><body><p>Review</p>"
                   "<img src='figure%20一.png'/><img src='../outside.png'/></body></html>"_s.toUtf8());
        html.close();
        try {
            const auto book=BookLoader::load(html.fileName());
            QVERIFY(book.isolated);
            QCOMPARE(book.localAssetFiles.size(),2);
            QCOMPARE(book.resources.size(),1);
            QCOMPARE(book.title,u"notes"_s);
            QVERIFY(book.chapters.constFirst().html.contains(u"<i>Review</i>"));
            const auto copy=library.filePath(u"copy.html"_s);
            QVERIFY(html.copy(copy));
            QString error;
            QVERIFY2(LocalAssets::save(book,copy,&error),qPrintable(error));
            const auto reflow=BookLoader::load(copy);
            QVERIFY(reflow.localAssetFiles.isEmpty() && !reflow.missingLocalAssets);
            QCOMPARE(reflow.resources.size(),1);
            QFile stream(library.filePath(u"Longform.txt"_s));
            QVERIFY(stream.open(QFile::WriteOnly));
            const QByteArray paragraph("Streamed prose and marker.\n");
            stream.write(paragraph.repeated(175000));
            stream.write("\nLast paragraph\n");
            stream.close();
            const auto text=BookLoader::load(stream.fileName());
            QVERIFY(text.streamedHtml && text.chapters.size()>60 && text.isolated);
            QVERIFY(text.chapters.at(2).html.isEmpty());
            QVERIFY(text.toc.at(1).title.contains(u"Longform"));
            QVERIFY(chapterHtml(text,int(text.chapters.size())-1).contains(u"Last paragraph"));
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#endif
    }

    void isolatedRarPages()
    {
#if defined(MOREAD_READER_SANDBOX) && defined(MOREAD_HAS_ARCHIVE)
        try {
            const auto book=BookLoader::load(QStringLiteral(MOREAD_SOURCE_DIR "/examples/Estuary.cbr"));
            QVERIFY(book.isolated && !book.comicArchive && !book.cover.isEmpty());
            QVERIFY(!book.comicPages.isEmpty() && book.previewPage && book.imagePage);
            const auto thumb=book.previewPage(int(book.comicPages.size())-1,192);
            QVERIFY(!thumb.isNull() && qMax(thumb.width(),thumb.height())<=192);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#endif
    }

    void chromiumBookLayout()
    {
#if defined(MOREAD_HAS_ARCHIVE) && defined(Q_OS_WIN)
        if (QGuiApplication::platformName()!=u"windows") QSKIP("Requires WebView2 and an HWND");
        const auto source=library.filePath(QStringLiteral("publisher.epub"));
        const QMap<QByteArray,QByteArray> files{
            {"book.opf","<package><manifest><item id='main' href='content/start.xhtml' media-type='application/xhtml+xml'/>"
                        "<item id='end' href='end.html' media-type='text/html'/></manifest>"
                        "<spine><itemref idref='main'/><itemref idref='end'/></spine></package>"},
            {"style/shared.css","@media screen { .grid {display:grid;grid-template-columns:1fr 2fr;} .chapter { break-before:column } }"},
            {"content/start.xhtml","<html xmlns='http://www.w3.org/1999/xhtml'><head><link rel='stylesheet' href='../style/shared.css'/>"
                        "<title>Opening</title></head><body><div class='grid'><p>Left</p><p>Right</p></div>"
                        "<p class='chapter'>Page two</p><p class='chapter'>Page three</p>"
                        "<script>location='../end.html'</script></body></html>"},
            {"end.html","<html><body><h2>Afterword</h2><p>Here we are.</p></body></html>"}};
        QVERIFY(container(source,files,true));
        LibraryModel model;
        const auto id=model.importFilesLinked({source}).value(QStringLiteral("firstId")).toString();
        ReaderEngine engine(&model);
        engine.setViewSize(820,700);
        QVERIFY(engine.openBook(id));
#ifdef MOREAD_READER_SANDBOX
        QVERIFY(engine.m_book->isolated && engine.m_book->publication);
#endif
        auto *view=qobject_cast<PublicationView*>(engine.publication());
        QTRY_VERIFY(view && view->supported());
        QWindow window;
        window.resize(820,650);
        window.show();
        QSignalSpy loaded(view,&PublicationView::loaded);
        view->open(&window,55);
        QTRY_VERIFY_WITH_TIMEOUT(!view->message().isEmpty() || loaded.size()>0,17000);
        QVERIFY2(view->message().isEmpty(),qPrintable(view->message()));
        QCOMPARE(view->chapter(),0);
        QCOMPARE(view->leaves(),3);
        view->step(1);
        QTRY_COMPARE(view->leaf(),2);
        view->configure(false,1.1);
        QTRY_COMPARE(view->leaves(),1);
        view->jump(1);
        QTRY_VERIFY(view->active() && view->chapter()==1);
        view->sync();
        QCOMPARE(engine.currentChapter(),1);
        view->close();
#endif
    }

    void isolatedVectorArtAtDifferentScales()
    {
#if defined(MOREAD_HAS_ARCHIVE) && defined(MOREAD_READER_SANDBOX)
        const auto path=library.filePath(QStringLiteral("tides.epub"));
        const QMap<QByteArray,QByteArray> files{
            {"book.opf","<package><metadata><meta property='rendition:layout'>pre-paginated</meta></metadata>"
                        "<manifest><item id='p' media-type='application/xhtml+xml' href='p.xhtml'/></manifest>"
                        "<spine><itemref idref='p' properties='rendition:layout-pre-paginated'/></spine></package>"},
            {"p.xhtml","<html><head><meta name='viewport' content='width=310,height=260'/></head><body>"
                       "<svg width='240' height='120' viewBox='0 0 240 120' style='position:absolute;left:20px;top:20px'>"
                       "<rect x='20' y='10' width='100' height='85' fill='#197457'/>"
                       "<circle cx='174' cy='55' r='28' fill='#cb723a'/>"
                       "<text x='14' y='114' font-size='16'>Low tide</text></svg></body></html>"}};
        QVERIFY(container(path,files,true));
        try {
            const auto book=BookLoader::load(path);
            QVERIFY(book.isolated && book.drawVector);
            QCOMPARE(book.fixedPages.size(),1);
            int art=0;
            bool selectable=false;
            for (const auto &node:book.fixedPages.first().items) {
                QVERIFY(node.vectorArt.isEmpty());
                if (node.vectorId) art=node.vectorId;
                if (node.html.contains(QStringLiteral("Low tide"))) selectable=true;
            }
            QVERIFY(art>0 && selectable);
            const auto mini=book.drawVector(art,QSize(120,60));
            QCOMPARE(mini.size(),QSize(120,60));
            QCOMPARE(mini.pixelColor(28,18),QColor(QStringLiteral("#197457")));
            const auto large=book.drawVector(art,QSize(960,480));
            QCOMPARE(large.size(),QSize(960,480));
            QCOMPARE(large.pixelColor(696,220),QColor(QStringLiteral("#cb723a")));
            QCOMPARE(large.pixelColor(920,375).alpha(),0);
            QVERIFY(book.drawVector(art,QSize(4000,3000)).isNull());
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("Requires isolated reader and EPUB support");
#endif
    }

    void fixedSpineTransformAndImage()
    {
#ifdef MOREAD_HAS_ARCHIVE
        QImage photo(90, 140, QImage::Format_RGB32);
        photo.fill(QColor(QStringLiteral("#14712D")));
        QByteArray png;
        QBuffer temp(&png);
        temp.open(QIODevice::WriteOnly);
        QVERIFY(photo.save(&temp, "PNG"));
        const auto file = library.filePath(QStringLiteral("plate.epub"));
        const QMap<QByteArray, QByteArray> files{
            {"book.opf", "<package><manifest><item id='photo' media-type='image/png' href='first.png'/>"
                         "<item id='index' media-type='application/xhtml+xml' href='art.xhtml'/></manifest>"
                         "<spine><itemref idref='photo'/><itemref idref='index' properties='rendition:layout-pre-paginated'/></spine></package>"},
            {"first.png", png},
            {"art.xhtml", "<html><head><meta name='viewport' content='width=440,height=250'/></head><body>"
                          "<div style='position:absolute;left:20px;top:10px;width:120px;height:130px;overflow:hidden;"
                          "transform-origin:0 0;transform:translate(90px,20px) scale(1.5)'>"
                          "<img src='first.png' style='width:220px;height:80px;object-fit:cover'/>"
                          "</div><svg width='160' height='100' viewBox='0 0 320 200' style='position:absolute;left:270px;top:130px'>"
                          "<g transform='translate(20 15)'><text x='10' y='110' font-size='34'>Bridge</text></g></svg></body></html>"}};
        QVERIFY(container(file, files, true));
        try {
            const auto book = BookLoader::load(file);
            QVERIFY(book.fixedLayout);
            QCOMPARE(book.fixedPages.size(), 2);
            QCOMPARE(book.fixedPages.first().viewport, QSizeF(90, 140));
            QBuffer buf;
            buf.setData(printFixedPages(book));
            QVERIFY(buf.open(QIODevice::ReadOnly));
            QPdfDocument doc;
            doc.load(&buf);
            const auto image = doc.render(1, QSize(440,250));
            QVERIFY(!image.isNull());
            QVERIFY(image.pixelColor(120,55).red() < 64);
            QVERIFY(image.pixelColor(300,55).red() > 220);
            const auto text = doc.getAllText(1);
            QCOMPARE(text.text().trimmed(), QStringLiteral("Bridge"));
            QVERIFY(text.boundingRectangle().left() >= 282 && text.boundingRectangle().left() < 295);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No archive fixture writer");
#endif
    }

    void mixedSpineFixedPlateWithSelectableCaption()
    {
#ifdef MOREAD_HAS_ARCHIVE
        const auto path = library.filePath(QStringLiteral("mixed-spine.epub"));
        const QMap<QByteArray,QByteArray> files{
            {"book.opf","<package><metadata><meta property='rendition:layout'>pre-paginated</meta></metadata>"
                "<manifest><item id='intro' href='intro.xhtml' media-type='application/xhtml+xml'/>"
                "<item id='map' href='map.xhtml' media-type='application/xhtml+xml'/>"
                "<item id='after' href='after.xhtml' media-type='application/xhtml+xml'/></manifest>"
                "<spine><itemref idref='intro' properties='rendition:layout-reflowable'/>"
                "<itemref idref='map'/><itemref idref='after' properties='rendition:layout-reflowable'/></spine></package>"},
            {"intro.xhtml","<html><body><p>Travel notes for the coast.</p></body></html>"},
            {"map.xhtml","<html><head><meta name='viewport' content='width=600,height=400'/></head><body>"
                "<div style='position:absolute;left:34px;top:40px;width:220px;height:80px;background-color:#238569'></div>"
                "<p style='position:absolute;left:40px;top:230px;width:270px;height:62px;font-size:32px;"
                "z-index:5;transform:translateX(220px)'>Harbour</p>"
                "<p style='position:absolute;left:360px;top:48px;width:210px;height:60px;font-size:24px'>Lagoon</p>"
                "</body></html>"},
            {"after.xhtml","<html><body><h2>Index</h2><p>Names of islands.</p></body></html>"}};
        QVERIFY(container(path,files,true));
        BookRecord book;
        book.id = book.title = QStringLiteral("CoastalAtlas");
        book.fileName = path;
        book.format = QStringLiteral("epub");
        book.formatLabel = QStringLiteral("EPUB");
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel model;
        ReaderEngine e(&model);
        e.setViewSize(880,650);
        QVERIFY(e.openBook(book.id));
        QVERIFY(!e.fixedLayout());
        QCOMPARE(e.totalPages(),3);
        QVERIFY(e.m_docs[1]->plate && !e.m_docs[0]->plate && !e.m_docs[2]->plate);
        e.goToChapter(1);
        const auto text = e.textForReading(0);
        QVERIFY(text.contains(QStringLiteral("Harbour")) && text.contains(QStringLiteral("Lagoon")));
        const auto scale = qMin(e.m_contentW/600.,e.m_contentH/400.);
        const QPointF offset(e.m_marginX+(e.m_contentW-600*scale)/2.,e.m_marginTop+(e.m_contentH-400*scale)/2.);
        const auto point = [&](int x,int y){ return offset+QPointF(x,y)*scale; };
        QImage frame(880,650,QImage::Format_RGB32);
        frame.fill(Qt::white);
        QPainter painter(&frame);
        e.paintSpread(&painter,frame.rect(),e.currentPage());
        painter.end();
        QCOMPARE(frame.pixelColor(point(80,65).toPoint()),QColor(QStringLiteral("#238569")));
        const auto a = point(261,246), b = point(465,246);
        QVERIFY(e.beginSelection(a.x(),a.y()));
        e.updateSelection(b.x(),b.y());
        QCOMPARE(e.selectedText(),QStringLiteral("Harbour"));
        const auto note = e.addAnnotationFromSelection(QStringLiteral("highlight"),QStringLiteral("blue"),{});
        QVERIFY(!note.isEmpty());
        e.setFontSize(28);
        e.setViewSize(655,740);
        e.goToChapter(2);
        QVERIFY(e.textForReading(0).contains(QStringLiteral("Index")));
        e.setSearchQuery(QStringLiteral("Lagoon"));
        QCOMPARE(e.searchCount(),1);
        e.goToSearchResult(0);
        QCOMPARE(e.currentChapter(),1);
        QCOMPARE(e.textForReading(0),text);
        e.goToAnnotation(note);
        QVERIFY(e.m_docs[1]->plate);
        QCOMPARE(e.m_chapterPages.at(1),1);
#else
        QSKIP("No archive fixture writer");
#endif
    }

    void nestedEpubStylesAndTypeface()
    {
#ifndef MOREAD_HAS_ARCHIVE
        QSKIP("No archive fixture writer");
#endif
        QByteArray font;
        auto folders = QStandardPaths::standardLocations(QStandardPaths::FontsLocation);
#ifdef Q_OS_WIN
        folders.prepend(qEnvironmentVariable("SystemRoot") + QStringLiteral("/Fonts"));
#endif
        for (const auto &location : std::as_const(folders)) {
            QDirIterator fonts(location, {QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files, QDirIterator::Subdirectories);
            while (fonts.hasNext()) {
                QFile file(fonts.next());
                if (file.size() < 20480 || file.size() > 200000 || !file.open(QIODevice::ReadOnly)) continue;
                font = file.readAll();
                break;
            }
            if (!font.isEmpty()) break;
        }
        if (font.isEmpty()) QSKIP("No small local font for the temporary EPUB");
        BookRecord book;
        book.id = book.title = QStringLiteral("Print");
        book.fileName = library.filePath(QStringLiteral("print.epub"));
        book.format = QStringLiteral("epub");
        book.formatLabel = QStringLiteral("EPUB");
        book.coverName = QStringLiteral("print.png");
        book.linkMode = true;
        const QMap<QByteArray, QByteArray> content{
            {"mimetype", "application/epub+zip"},
            {"META-INF/container.xml","<container><rootfiles><rootfile full-path='OPS/book.opf'/></rootfiles></container>"},
            {"OPS/book.opf","<package><metadata><title>Print</title></metadata><manifest>"
                "<item id='one' href='a.xhtml' media-type='application/xhtml+xml'/>"
                "</manifest><spine><itemref idref='one'/></spine></package>"},
            {"OPS/a.xhtml", "<html><head><style>@import 'css/common.css' screen;</style></head>"
                "<body><p>Printed example</p><p class='hide'>Hidden</p></body></html>"},
            {"OPS/css/common.css", "@import url(sub/text.css);.hide{display:none}"},
            {"OPS/css/sub/text.css", "@import '../common.css'; @font-face { font-family: 'ExampleTypeface';"
                "src: url('../../fonts/face.ttf') format('truetype');} p{font: italic 700 16px/1.5 'ExampleTypeface', serif}"},
            {"OPS/fonts/face.ttf",font}
        };
        QVERIFY(container(book.fileName, content, true));
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel model;
        ReaderEngine e(&model);
        e.setViewSize(660, 540);
        const auto previous=model.preferences().value(QStringLiteral("bookFonts"));
        QVERIFY(model.setPreference(QStringLiteral("bookFonts"),true));
        const auto restore=qScopeGuard([&] { model.setPreference(QStringLiteral("bookFonts"),previous); });
        QVERIFY2(e.openBook(book.id), qPrintable(e.errorMessage()));
        QVERIFY(e.m_publicationFontIds.isEmpty());
        QVERIFY(e.bookFontsOffered());
        QVERIFY(e.m_book->embeddedFonts.isEmpty());
        QVERIFY(e.allowCurrentBookFonts());
        QVERIFY(!e.bookFontsOffered());
        QCOMPARE(e.m_publicationFontIds.size(), 1);
        const auto family = e.m_book->fontAliases.value(QStringLiteral("exampletypeface"));
        QVERIFY(!family.isEmpty());
        QCOMPARE(e.textForReading(0).trimmed(), QStringLiteral("Printed example"));
        const auto format = e.m_docs[0]->begin().begin().fragment().charFormat();
        QCOMPARE(format.fontFamilies().toStringList().value(0), family);
        QVERIFY(format.fontItalic() && format.fontWeight() >= QFont::DemiBold);
        e.closeBook();
        QVERIFY(e.m_publicationFontIds.isEmpty());
    }

    void longChapterPositions()
    {
        BookRecord book;
        book.id = book.title = QStringLiteral("ChapterWindow");
        book.fileName = library.filePath(QStringLiteral("flow.html"));
        book.format = QStringLiteral("html");
        book.formatLabel = QStringLiteral("HTML");
        book.linkMode = true;
        book.coverName = QStringLiteral("flow.png");
        const auto para = QStringLiteral("从窗前向远处望去，灯光慢慢亮了起来。书架上有一本文集。").repeated(12);
        const auto needle = QStringLiteral("向北的列车");
        const auto html = QStringLiteral("<html><body>") + (QStringLiteral("<p>") + para + QStringLiteral("</p>")).repeated(100)
            + QStringLiteral("<p>") + para.repeated(48) + QStringLiteral("<b>") + needle + QStringLiteral("</b>。")
            + para.repeated(15) + QStringLiteral("</p><p>终章。</p></body></html>");
        QFile file(book.fileName);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(html.toUtf8()) > 0);
        file.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        QImage img(48, 64, QImage::Format_RGB32);
        img.fill(Qt::gray);
        QVERIFY(img.save(LibraryStore::coversDir() + QLatin1Char('/') + book.coverName));
        LibraryModel model;
        ReaderEngine e(&model);
        e.setViewSize(670, 590);
        QVERIFY(e.openBook(book.id));
        QCOMPARE(e.m_docs.size(), 1u);
        QVERIFY(e.m_fragments.first().size() > 2);
        QVERIFY(e.paginating());
        QVERIFY(!e.m_fragments.first().last().measured);
        e.setSearchQuery(needle);
        QCOMPARE(e.searchCount(), 1);
        e.goToSearchResult(0);
        const auto position = e.currentLocation();
        QCOMPARE(position.resourceId, QStringLiteral("0"));
        QCOMPARE(position.textOffset, e.m_docs[0]->projection.text().indexOf(needle));
        const auto at = e.textForReading(0).indexOf(needle);
        QVERIFY2(at >= 0, qPrintable(e.textForReading(0).left(96)));
        QVERIFY(e.selectPageRange(0, int(at), int(at + needle.size())));
        const auto note = e.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("yellow"), {});
        QVERIFY(!note.isEmpty());
        QVERIFY(e.toggleBookmark());
        auto *source = e.m_docs[0].get();
        e.setFontSize(23);
        QCOMPARE(e.m_docs[0].get(), source);
        QTRY_VERIFY_WITH_TIMEOUT(!e.paginating(), 4000);
        QCOMPARE(e.currentLocation().textOffset, position.textOffset);
        e.jumpToPage(e.totalPages() - 1);
        QVERIFY(e.textForReading(0).contains(QStringLiteral("终章")));
        e.goToBookmark(0);
        QCOMPARE(e.currentLocation().textOffset, position.textOffset);
        e.closeBook();
        QVERIFY(e.openBook(book.id));
        QCOMPARE(e.currentLocation().textOffset, position.textOffset);
        e.goToAnnotation(note);
        QCOMPARE(e.currentLocation().textOffset, position.textOffset);
        int page = e.currentPage(), offset = 0;
        auto *piece = e.pageDocument(0, page, offset);
        QVERIFY(piece && offset > 0);
        const int view = e.m_docs[0]->projection.toView(int(position.textOffset)) - offset;
        QVERIFY(piece->toPlainText().mid(view, needle.size()) == needle);
        QVERIFY(e.m_docs[0]->fragments.size() < size_t(e.m_fragments.first().size()));
    }

    void dualFlowBoundary()
    {
        ReaderEngine e(nullptr);
        e.setViewSize(1180, 620);
        e.setDualPage(true);
        e.m_book = std::make_unique<BookData>();
        Chapter chunk;
        chunk.title = QStringLiteral("联动阅读");
        chunk.html = QStringLiteral("<p>") + QStringLiteral("镜头里是倒映着树影的水面。晨光照在湖畔，一只白鹭飞起。").repeated(1820)
                   + QStringLiteral("</p>");
        e.m_book->chapters.append(chunk);
        e.repaginateNow();
        QVERIFY(e.activeDual());
        e.followParallel(.71, true);
        e.setTheme(QStringLiteral("night"));
        const auto &parts = e.m_fragments.first();
        QVERIFY(parts.size() >= 5);
        const auto nearest = e.parallelPosition(true);
        QVERIFY(qAbs(nearest - .71) < .02);
        e.followParallel(nearest + .00001, true);
        int page = e.currentPage(), offset = 0;
        const auto *visible = e.pageDocument(0, page, offset);
        QVERIFY(visible && offset > 0);
        const auto ink = visible->begin().begin().fragment().charFormat().foreground().color();
        QVERIFY(ink.lightness() > 125);
        const int boundary = parts.at(2).page;
        e.goToPage(boundary - 1);
        const auto edge = parts.at(2).page;
        int left = edge - 1, right = edge, first = 0, second = 0;
        auto *before = e.pageDocument(0, left, first);
        auto *after = e.pageDocument(0, right, second);
        QVERIFY(before && after && before != after);
        QCOMPARE(first + before->characterCount() - 1, second);
        const auto expected = e.m_docs[0]->projection.selected(second - 8, second + 8);
        const auto actual = (before->toPlainText().right(8) + after->toPlainText().left(8)).remove(QChar(0x2060));
        QCOMPARE(actual, expected);
        QVERIFY(e.beginSelection(e.m_marginX + 6, e.m_marginTop + 6));
        e.updateSelection(e.m_marginX + 195, e.m_marginTop + 12);
        auto selectionInfo = QStringLiteral("page %1, pageStart %2, selected %3-%4, text %5, pane %6, h %7")
            .arg(e.currentPage()).arg(e.m_pageStarts[0][e.currentPage()]).arg(e.m_selAnchor).arg(e.m_selPos)
            .arg(e.textForReading(0).left(38)).arg(edge).arg(e.m_contentH);
        e.finishSelection();
        QVERIFY2(!e.selectedText().isEmpty(), qPrintable(selectionInfo));
        QCOMPARE(e.m_selChapter, 0);
        QVERIFY(e.m_selAnchor >= first);
    }

    void interleavedCellsAndSelections()
    {
        BookRecord book;
        book.id = book.title = QStringLiteral("TwoColumns");
        book.fileName = library.filePath(QStringLiteral("table.html"));
        book.format = QStringLiteral("html");
        book.formatLabel = QStringLiteral("HTML");
        book.linkMode = true;
        book.coverName = QStringLiteral("table.png");
        QStringList left, right;
        for (int i = 0; i < 32; ++i) {
            left.append(QStringLiteral("Left%1X").arg(i));
            right.append(QStringLiteral("Right%1Y").arg(i));
        }
        const auto html = QStringLiteral("<html><body><table><caption>Records</caption>"
            "<thead><tr><th>Left</th><th>Right</th></tr></thead>"
            "<tr><td width='45%'>%1</td><td>%2</td></tr>"
            "<tr><td colspan='2'>End of table</td></tr></table></body></html>")
            .arg(left.join(QStringLiteral("<br/>")), right.join(QStringLiteral("<br/>")));
        QFile file(book.fileName);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(html.toUtf8()) > 0);
        file.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        QImage img(48, 64, QImage::Format_RGB32);
        img.fill(Qt::gray);
        QVERIFY(img.save(LibraryStore::coversDir() + QLatin1Char('/') + book.coverName));
        LibraryModel model;
        ReaderEngine e(&model);
        e.setViewSize(660, 435);
        QVERIFY(e.openBook(book.id));
        e.setDualPage(false);
        QVERIFY(e.totalPages() >= 3);
        QVERIFY(!e.m_pageRuns.at(0).isEmpty());
        QString all;
        int rightPage = -1;
        for (int i = 0; i < e.totalPages(); ++i) {
            e.goToPage(i);
            const auto part = e.textForReading(0);
            if (part.contains(right.at(16))) rightPage = i;
            all += part;
            if (i != 1) continue;
            QVERIFY2(part.contains(QStringLiteral("Left")) && part.contains(QStringLiteral("Right")), qPrintable(part));
            QVERIFY(e.selectPageRange(0, 0, -1));
            QCOMPARE(e.selectedText().simplified(), part.simplified());
            QVERIFY(!e.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("green"), {}).isEmpty());
            const auto marks = model.annotationRecords(book.id);
            QCOMPARE(marks.size(), 1);
            QCOMPARE(marks.first().text.simplified(), part.simplified());
            QVERIFY(marks.first().sourceRanges.size() >= 2);
        }
        for (const auto &word : left + right) QCOMPARE(all.count(word), 1);
        QVERIFY(rightPage > 0);
        e.setSearchQuery(right.at(16));
        QTRY_COMPARE_WITH_TIMEOUT(e.searchCount(), 1, 2000);
        e.goToSearchResult(0);
        QCOMPARE(e.currentPage(), rightPage);
        QVERIFY(e.textForReading(0).contains(right.at(16)));
    }

    void reconnectIllustrationsAndSharedKeys()
    {
        BookRecord book;
        book.id = book.title = QStringLiteral("Illustrations");
        book.fileName = QStringLiteral("paper.md");
        book.format = QStringLiteral("markdown");
        book.formatLabel = QStringLiteral("Markdown");
        book.coverName = QStringLiteral("refresh.png");
        book.linkMode = false;
        QVERIFY(LibraryStore::saveRecords({book}));
        QFile copy(QDir(LibraryStore::booksDir()).filePath(book.fileName));
        QVERIFY(copy.open(QIODevice::WriteOnly));
        copy.write("# Paper\n\nFirst diagram\n\n![A](fig1.png)\n\n![B](fig2.png)\n");
        copy.close();
        QImage tile(64, 86, QImage::Format_RGB32);
        tile.fill(Qt::red);
        QVERIFY(tile.save(QDir(LibraryStore::coversDir()).filePath(book.coverName)));
        QVERIFY(tile.save(library.filePath(QStringLiteral("fig1.png"))));
        tile.fill(Qt::blue);
        QVERIFY(tile.save(library.filePath(QStringLiteral("fig2.png"))));
        LibraryModel model;
        const auto result = model.reconnectAssets(book.id, QUrl::fromLocalFile(library.path()));
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("message")).toString()));
        const auto loaded = parseMarkdownBook(copy.fileName());
        QCOMPARE(loaded.resources.size(), 2);
        QVERIFY(!loaded.missingLocalAssets);
        ReaderEngine left(&model), right(&model);
        QSignalSpy changed(&right, &ReaderEngine::shortcutsChanged);
        QVERIFY(!left.setShortcut(QStringLiteral("handTool"), QStringLiteral("Ctrl+Shift+P")));
        QVERIFY(left.setShortcut(QStringLiteral("handTool"), QStringLiteral("K")));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(right.shortcut(QStringLiteral("handTool"), QStringLiteral("H")), QStringLiteral("K"));
    }

    void wordTableAndReview()
    {
#ifdef MOREAD_HAS_ARCHIVE
        const auto file = library.filePath(QStringLiteral("review.docx"));
        const QByteArray body = R"(<w:document xmlns:w="urn:word" xmlns:m="urn:math"><w:body>
            <w:p><w:r><w:t>Chapter</w:t><w:commentReference w:id="4"/></w:r>
            <w:del><w:r><w:delText>Before</w:delText></w:r></w:del>
            <w:ins><w:r><w:t>After</w:t></w:r></w:ins>
            <m:oMath><m:f><m:num><m:r><m:t>x</m:t></m:r></m:num><m:den><m:r><m:t>y</m:t></m:r></m:den></m:f></m:oMath></w:p>
            <w:tbl><w:tblGrid><w:gridCol w:w="300"/><w:gridCol w:w="700"/></w:tblGrid>
            <w:tr><w:trPr><w:tblHeader/></w:trPr><w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr>
            <w:p><w:r><w:t>Header</w:t></w:r></w:p></w:tc></w:tr>
            <w:tr><w:tc><w:tcPr><w:vMerge w:val="restart"/></w:tcPr><w:p><w:r><w:t>Vertical</w:t></w:r></w:p></w:tc>
            <w:tc><w:tcPr><w:shd w:fill="bbccff"/></w:tcPr><w:p><w:r><w:t>Outer</w:t></w:r></w:p>
            <w:tbl><w:tr><w:tc><w:p><w:r><w:t>Inner</w:t></w:r></w:p></w:tc></w:tr></w:tbl></w:tc></w:tr>
            <w:tr><w:tc><w:tcPr><w:vMerge/></w:tcPr></w:tc><w:tc><w:p><w:r><w:t>Tail</w:t></w:r></w:p></w:tc></w:tr>
            </w:tbl></w:body></w:document>)";
        const QByteArray comments = R"(<w:comments xmlns:w="urn:word"><w:comment w:author="Jo" w:id="4"><w:p><w:r><w:t>Check detail</w:t></w:r></w:p></w:comment></w:comments>)";
        QVERIFY(container(file, {{"word/document.xml", body}, {"word/comments.xml", comments}}, true));
        const auto book = parseDocx(file);
        const auto &chapter = book.chapters.first();
        const auto &html = chapter.html;
        QCOMPARE(html.count(QStringLiteral("<table")), 2);
        QVERIFY2(html.contains(QStringLiteral("Inner")) && html.contains(QStringLiteral("rowspan=\"2\"")), qPrintable(html));
        QVERIFY(html.contains(QStringLiteral("colspan=\"2\"")) && html.contains(QStringLiteral("<thead>")));
        QVERIFY(html.contains(QStringLiteral("mread-inline:/math/")));
        QVERIFY(html.contains(QStringLiteral("<s>Before")) && html.contains(QStringLiteral("<u>After")));
        QVERIFY(chapter.footnotes.value(QStringLiteral("comment4")).contains(QStringLiteral("Check detail")));
#else
        QSKIP("Fixture writer requires libarchive");
#endif
    }

    void mangaAndVerticalStrip()
    {
        ReaderEngine e(nullptr);
        e.m_book = std::make_unique<BookData>();
        auto &book = *e.m_book;
        book.format = BookFormat::Cbz;
        book.fixedLayout = true;
        const QColor colors[] = {Qt::red, Qt::green, Qt::blue};
        for (int i = 0; i < 3; ++i) {
            const QString key = QString::number(i);
            book.comicPages.append(key);
            QImage img(100, i == 0 ? 50 : 200, QImage::Format_RGB32);
            img.fill(colors[i]);
            QBuffer buffer(&book.resources[key]);
            QVERIFY(buffer.open(QIODevice::WriteOnly));
            QVERIFY(img.save(&buffer, "BMP"));
        }
        e.m_totalPages = 3;
        e.setViewSize(1000, 660);
        e.setDualPage(true);
        e.setRightToLeftPages(true);
        QCOMPARE(e.hitTestFixedPoint(QPointF(750, 330)).page, 0);
        QCOMPARE(e.hitTestFixedPoint(QPointF(250, 330)).page, 1);
        e.setStripMode(true);
        QVERIFY(!e.activeDual());
        e.scrollBy(380);
        QCOMPARE(e.currentPage(), 0);
        QCOMPARE(e.hitTestFixedPoint(QPointF(500, 300)).page, 1);
        QImage canvas(1000, 660, QImage::Format_RGB32);
        QPainter p(&canvas);
        e.paintSpread(&p, canvas.rect(), e.currentPage());
        p.end();
        QCOMPARE(canvas.pixelColor(220, 110), colors[0]);
        QCOMPARE(canvas.pixelColor(220, 121), colors[1]);
        QVERIFY(e.beginSelection(100, 220, true));
        e.updateSelection(300, 420);
        e.finishSelection();
        QCOMPARE(e.m_selFixedPage, 1);
        QVERIFY(qAbs(e.m_selFixedRect.top() - 0.05) < 0.001);
        e.clearSelection();
        e.panBy(0, -360);
        QCOMPARE(e.currentPage(), 1);
        const auto locator = e.currentLocatorVariant();
        QVERIFY(qAbs(locator.value(QStringLiteral("scrollOffset")).toDouble() - 0.12) < 0.001);
        const auto before = e.hitTestFixedPoint(QPointF(480, 210));
        e.zoomAt(480, 210, true);
        QVERIFY(QLineF(before.norm, e.hitTestFixedPoint(QPointF(480, 210)).norm).length() < 0.001);
        e.scrollBy(2600);
        QCOMPARE(e.currentPage(), 2);
        QVERIFY(e.goToLocator(locator));
        QCOMPARE(e.currentPage(), 1);
        QVERIFY(qAbs(e.m_scrollOffset - 0.12) < 0.001);
    }
    void huffAndReconstructedParts()
    {
#ifdef MOREAD_HAS_MOBI
        const auto path = QStringLiteral(MOREAD_NATIVE_ROOT "/libmobi-0.12/tests/samples/sample-unicode-huffdic.mobi");
        if (!QFileInfo::exists(path)) QSKIP("Optional upstream libmobi fixture unavailable");
        try {
            const auto book = BookLoader::load(path);
            QVERIFY(book.wordCount > 100);
            QVERIFY(!book.chapters.isEmpty());
            QVERIFY(!book.toc.isEmpty());
            QVERIFY(book.chapters.first().id.startsWith(QStringLiteral("part")));
            qInfo() << "Kindle" << book.chapters.size() << "parts," << book.wordCount << "words," << book.resources.size() << "images";
        } catch (const BookLoadError &e) {
            QFAIL(e.what());
        }
#else
        QSKIP("No libmobi");
#endif
    }

    void kfxSectionAndTextReference()
    {
        const auto varint = [](int v) {
            QByteArray bytes(1, char((v & 127) | 128));
            while ((v >>= 7) > 0) bytes.prepend(char(v & 127));
            return bytes;
        };
        const auto ion = [&](int type, QByteArray b) { return QByteArray(1, char(type * 16 + 14)) + varint(int(b.size())) + b; };
        const auto num = [](int v) { return QByteArray(1, char(0x22)) + char(v >> 8) + char(v & 255); };
        const auto str = [&](const char *v) { return ion(8, v); };
        const auto field = [&](int key, QByteArray value) { return varint(key) + value; };
        const auto v1 = QByteArray("\xe0\x01\x00\xea", 4);
        const auto reference = ion(13, field(4, str("lines")) + field(403, num(0)));
        const auto block = ion(13, field(4, str("lines")) + field(146, ion(11, str("Paper lanterns"))));
        const auto story = ion(13, field(176, str("story")) + field(146, ion(11, ion(13, field(145, reference)))));
        const auto section = ion(13, field(174, str("section")) + field(141, ion(11, ion(13, field(176, str("story"))))));
        const auto info = v1 + ion(13, field(413, num(18)) + field(414, num(72)));
        QByteArray header("CONT\x02\0", 6), index, content;
        header.resize(18);
        qToLittleEndian<quint32>(90 + info.size(), header.data() + 6);
        qToLittleEndian<quint32>(90, header.data() + 10);
        qToLittleEndian<quint32>(info.size(), header.data() + 14);
        const auto entity = [&](int type, QByteArray value) {
            QByteArray e("ENTY\x01\0",6);
            e.resize(10);
            qToLittleEndian<quint32>(15, e.data() + 6);
            e += v1 + char(0xd0) + v1 + value;
            QByteArray row(24, 0);
            qToLittleEndian<quint32>(type, row.data());
            qToLittleEndian<quint32>(type, row.data() + 4);
            qToLittleEndian<quint64>(content.size(), row.data() + 8);
            qToLittleEndian<quint64>(e.size(), row.data() + 16);
            index += row;
            content += e;
        };
        entity(260, section);
        entity(259, story);
        entity(145, block);
        QFile out(library.filePath(QStringLiteral("lamp.kfx")));
        QVERIFY(out.open(QIODevice::WriteOnly));
        QVERIFY(out.write(header + index + info + content) > 0);
        out.close();
        try {
            const auto book = BookLoader::load(out.fileName());
            QCOMPARE(book.chapters.size(), 1);
            QCOMPARE(book.chapters.first().id, QStringLiteral("section"));
            QCOMPARE(htmlToPlainText(book.chapters.first().html).trimmed(), QStringLiteral("Paper lanterns"));
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
    }
    void kfxMultipleVolumesAndImageSymbols()
    {
#ifdef MOREAD_HAS_ARCHIVE
        auto v = [](int n) {
            QByteArray b(1, char(128 | (n & 127)));
            while ((n >>= 7) > 0) b.prepend(char(n & 127));
            return b;
        };
        auto ion = [&](int type, QByteArray val) { return QByteArray(1, char(type * 16 + 14)) + v(val.size()) + val; };
        auto number = [&](int n) { return ion(2, QByteArray(1, char(n))); };
        auto symbol = [&](int n) { return ion(7, QByteArray(1, char(n))); };
        auto str = [&](const char *s) { return ion(8, s); };
        auto object = [&](int n, QByteArray b) { return ion(13, v(n) + b); };
        auto volume = [&](int type, int id, QByteArray symbols, QByteArray value) {
            QByteArray header(42, 0);
            header.replace(0, 4, "CONT");
            qToLittleEndian<quint32>(id,header.data()+18);
            qToLittleEndian<quint32>(type,header.data()+22);
            auto table = object(7, ion(11, symbols));
            auto info = ion(13, v(413) + number(18) + v(414) + number(24) + v(415) + number(42) + v(416) + number(table.size()));
            qToLittleEndian<quint32>(42 + table.size() + info.size(), header.data()+6);
            qToLittleEndian<quint32>(42 + table.size(), header.data()+10);
            qToLittleEndian<quint32>(info.size(), header.data()+14);
            QByteArray entity("ENTY\1\0\12\0\0\0", 10);
            entity += value;
            qToLittleEndian<quint64>(entity.size(), header.data()+34);
            return header + table + info + entity;
        };
        QByteArray png;
        QBuffer target(&png);
        target.open(QIODevice::WriteOnly);
        QImage image(42, 62, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(&target, "PNG"));
        auto section = object(141, ion(11, symbol(11)));
        auto story = object(146, ion(11, object(145, str("Orchard")) + object(175, symbol(11))));
        auto link = object(165, symbol(11));
        const auto file = library.filePath(QStringLiteral("orchard.kfx-zip"));
        QVERIFY(container(file, {
            {"main.azw", volume(260, 10, str("chapter-one")+str("narrative"), section)},
            {"book/text.kfx", volume(259, 10, str("narrative")+str("photo"), story)},
            {"res/layout.res", volume(164, 10, str("photo")+str("orchard.png"), link)},
            {"res/picture.azw9", volume(417, 10, str("orchard.png"), png)}}, true));
        try {
            auto book = BookLoader::load(file);
            QCOMPARE(book.chapters.size(), 1);
            QCOMPARE(book.chapters.first().id, QStringLiteral("chapter-one"));
            QVERIFY(book.chapters.first().html.contains(QStringLiteral("Orchard")));
            QVERIFY(book.chapters.first().html.contains(QStringLiteral("mread://img/")));
            QVERIFY(!book.cover.isEmpty());
            QCOMPARE(book.resources.size(), 1);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No archive fixture writer");
#endif
    }
    void indirectDjvuAndPortableCopy()
    {
#ifdef MOREAD_HAS_DJVU
        const auto source = QStringLiteral(MOREAD_NATIVE_ROOT "/djvulibre-3.5.30.1/doc/lizard2007.djvu");
        if (!QFileInfo::exists(source)) QSKIP("No DjVuLibre sample");
        QTemporaryDir parts;
        QVERIFY(parts.isValid());
        const auto index = parts.filePath(QStringLiteral("index.djvu"));
        auto *ctx = ddjvu_context_create("MoRead fixture");
        QVERIFY(ctx);
        const auto dropContext = qScopeGuard([&] { ddjvu_context_release(ctx); });
        auto *doc = ddjvu_document_create_by_filename_utf8(ctx, source.toUtf8().constData(), 0);
        QVERIFY(doc);
        const auto dropDoc = qScopeGuard([&] { ddjvu_document_release(doc); });
        auto wait = [&](auto ready) {
            QElapsedTimer clock;
            clock.start();
            while (!ready()) {
                while (ddjvu_message_peek(ctx)) ddjvu_message_pop(ctx);
                if (clock.elapsed() > 12000) return false;
                QThread::msleep(4);
            }
            return true;
        };
        QVERIFY(wait([&] { return ddjvu_document_decoding_done(doc); }));
        const auto output = "-indirect=" + index.toUtf8();
        const char *args[] = {output.constData()};
        auto *save = ddjvu_document_save(doc, nullptr, 1, args);
        QVERIFY(save);
        const auto dropJob = qScopeGuard([&] { ddjvu_job_release(save); });
        QVERIFY(wait([&] { return ddjvu_job_done(save); }));
        QVERIFY(!ddjvu_job_error(save));
        try {
            const auto book = BookLoader::load(index);
            QVERIFY(book.copyForLibrary && book.rasterSize);
#ifdef MOREAD_READER_SANDBOX
            QVERIFY(book.isolated && !book.comicArchive);
#endif
            const int last = book.comicPages.size() - 1;
            QVERIFY(last > 0 && !book.rasterSize(last).isEmpty());
            const auto file = library.filePath(QStringLiteral("portable.djvu"));
            QVERIFY(book.copyForLibrary(file));
            auto merged = BookLoader::load(file);
            QVERIFY(!merged.copyForLibrary);
            QCOMPARE(merged.comicPages.size(), book.comicPages.size());
            QVERIFY(!merged.previewPage(last, 180).isNull());
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No DjVuLibre");
#endif
    }
    void djvuRaster()
    {
#ifdef MOREAD_HAS_DJVU
        const auto path = QStringLiteral(MOREAD_NATIVE_ROOT "/djvulibre-3.5.30.1/doc/lizard2007.djvu");
        if (!QFileInfo::exists(path)) QSKIP("No DjVuLibre example");
        try {
            const auto book = BookLoader::load(path);
            QVERIFY(book.fixedLayout && !book.comicPages.isEmpty());
            QVERIFY(!book.cover.isEmpty() && book.imagePage);
            if (book.comicPages.size() > 1) QVERIFY(!book.imagePage(1).isNull());
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No DjVuLibre");
#endif
    }
    void djvuEmbeddedWords()
    {
#ifdef MOREAD_HAS_DJVU
        const auto path = QStringLiteral(MOREAD_NATIVE_ROOT "/djvulibre-3.5.30.1/doc/djvulibre-book-en.djvu");
        if (!QFileInfo::exists(path)) QSKIP("No text-layer DjVu sample");
        try {
            ReaderEngine e(nullptr);
            e.m_book = std::make_unique<BookData>(BookLoader::load(path));
            e.m_totalPages = int(e.m_book->comicPages.size());
            e.setViewSize(860, 670);
            QVERIFY(e.m_book->wordPage && e.hasFixedText());
            const auto page = e.m_book->wordPage(0);
            QVERIFY(!page.spans.isEmpty());
            const auto word = std::find_if(page.spans.begin(), page.spans.end(), [](const auto &span) {
                return span.end - span.start >= 3 && span.box.width() > 0.02;
            });
            QVERIFY2(word != page.spans.end(), qPrintable(page.text.left(120)));
            const auto point = e.pageNormToTarget(0, e.fixedPageTargetAt(0));
            const auto a = point.map(QPointF(word->box.left(), word->box.center().y()));
            const auto b = point.map(QPointF(word->box.right(), word->box.center().y()));
            QVERIFY(e.beginSelection(a.x(), a.y()));
            e.updateSelection(b.x(), b.y());
            e.finishSelection();
            QCOMPARE(e.selectedText(), page.text.mid(word->start, word->end - word->start));
            QVERIFY(!e.selectedIsPageArea());
            e.setSearchQuery(e.selectedText());
            QVERIFY(e.searchCount() > 0);
            e.goToSearchResult(0);
            QVERIFY(!e.m_fixedHighlightRects.isEmpty());
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No DjVuLibre");
#endif
    }

    void helpBookContents()
    {
#if defined(Q_OS_WIN) && defined(MOREAD_HAS_MSPACK)
        const auto path = qEnvironmentVariable("WINDIR") + QStringLiteral("/Help/mui/0804/odbcinst.chm");
        if (!QFileInfo::exists(path)) QSKIP("No Chinese Windows help example");
        try {
            const auto book = BookLoader::load(path);
            QVERIFY(book.wordCount > 10 && !book.toc.isEmpty());
            qInfo() << "CHM" << book.toc.size() << "chapters," << book.wordCount << "words";
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No Windows CHM example");
#endif
    }
    void comicDialogueAndEpubIllustration()
    {
#if defined(MOREAD_HAS_ARCHIVE) && defined(MOREAD_HAS_OCR)
        auto panel = [](const QString &words) {
            QImage page(1000, 480, QImage::Format_RGB32);
            page.fill(Qt::white);
            QPainter p(&page);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 3));
            p.drawRoundedRect(45, 60, 910, 340, 120, 120);
            QFont face(QStringLiteral("Arial"));
            face.setPixelSize(54);
            p.setFont(face);
            p.drawText(page.rect(), Qt::AlignCenter, words);
            p.end();
            QByteArray png;
            QBuffer image(&png);
            image.open(QIODevice::WriteOnly);
            page.save(&image, "PNG");
            return png;
        };
        const auto cb = library.filePath(QStringLiteral("sail.cb7"));
        const auto epub = library.filePath(QStringLiteral("guide.epub"));
        QVERIFY(container(cb, {{"02.bin", panel(QStringLiteral("Follow the lighthouse!"))},
            {"01.jpeg", "bad page"}, {"ComicInfo.xml", "<ComicInfo><Title>Voyage</Title><Pages>"
            "<Page Image='1' Type='FrontCover' Bookmark='Harbour'/></Pages></ComicInfo>"}}, false));
        QVERIFY(container(epub, {{"article.opf", "<package><manifest><item id='a' href='chapter.xhtml' media-type='application/xhtml+xml'/>"
              "</manifest><spine><itemref idref='a'/></spine></package>"},
            {"chapter.xhtml", "<html><body><p>A diagram from the manual.</p><img src='map.png'/></body></html>"},
            {"map.png", panel(QStringLiteral("The blue glacier melts each summer"))}}, true));
        LibraryModel shelf;
        QVERIFY(shelf.setPreference(QStringLiteral("ocrAuto"), true));
        QVERIFY(shelf.setPreference(QStringLiteral("ocrEnglish"), true));
        auto comic = shelf.importFiles({cb}).value(QStringLiteral("firstId")).toString();
        auto guide = shelf.importFiles({epub}).value(QStringLiteral("firstId")).toString();
        QVERIFY(!comic.isEmpty() && !guide.isEmpty());
        ReaderEngine left(&shelf), right(&shelf);
        left.setViewSize(1000, 680);
        right.setViewSize(560, 670);
        QVERIFY(left.openBook(comic));
        QCOMPARE(left.totalPages(), 2);
        QCOMPARE(left.m_book->toc.first().fixedPage, 1);
        left.goToPage(1);
        QVERIFY(right.openBook(guide));
        QTRY_VERIFY_WITH_TIMEOUT(left.ocrHere() && right.ocrHere(), 30000);
        const auto clue = QStringLiteral("lighthouse");
        const auto text = left.recognizedText();
        int start = text.indexOf(clue, 0, Qt::CaseInsensitive);
        QVERIFY2(start >= 0, qPrintable(text));
        const auto rects = left.pageWords(1).regions(start, start + clue.size());
        QVERIFY(!rects.isEmpty());
        const auto map = left.pageNormToTarget(1, left.fixedPageTargetAt(1));
        const auto first = rects.first().boundingRect(), last = rects.last().boundingRect();
        const auto a = map.map(QPointF(first.left() + .00005, first.center().y()));
        const auto b = map.map(QPointF(last.right() - .00005, last.center().y()));
        QVERIFY(left.beginSelection(a.x(), a.y(), false));
        left.updateSelection(b.x(), b.y());
        left.finishSelection();
        QCOMPARE(left.selectedText().toLower(), clue);
        const auto ice = QStringLiteral("glacier");
        QVERIFY2(right.recognizedText().contains(ice, Qt::CaseInsensitive), qPrintable(right.recognizedText()));
        QSignalSpy popup(&right, &ReaderEngine::ocrPreview);
        right.setSearchQuery(ice);
        QTRY_COMPARE(right.searchCount(), 1);
        right.goToSearchResult(0);
        QVERIFY(!popup.isEmpty() && popup.last().at(0).toString().contains(ice, Qt::CaseInsensitive));
        QVERIFY(!shelf.searchLibrary(ice).isEmpty());
        QVERIFY(!shelf.searchLibrary(clue).isEmpty());
        right.closeBook();
        QVERIFY(shelf.removeBook(guide));
        QVERIFY(shelf.searchLibrary(ice).isEmpty());
        QCOMPARE(left.ocrCount(), 1);
#else
        QSKIP("OCR and test archive writer required");
#endif
    }
    void passwordComicInspection()
    {
#if defined(MOREAD_HAS_ARCHIVE) && defined(MOREAD_HAS_7ZIP)
        using namespace Qt::StringLiterals;
        const auto name=library.filePath(u"protected.cbz"_s);
        QImage image(83,47,QImage::Format_RGB32);
        image.fill(Qt::green);
        QBuffer data;
        QVERIFY(data.open(QIODevice::WriteOnly) && image.save(&data,"PNG"));
        QVERIFY(container(name,{{"cover.png",data.data()}},true,"reader-test"));
        LibraryModel shelf;
        ReaderEngine owner(&shelf);
        auto *inspector=qobject_cast<DocumentInspector*>(owner.inspector());
        if (!inspector || !inspector->available()) QSKIP("No inspection runtime");
        QVERIFY(inspector->inspectFile(name));
        QTRY_VERIFY_WITH_TIMEOUT(!inspector->busy(),20000);
        auto security=inspector->report().value(u"security"_s).toMap();
        QVERIFY2(security.value(u"access"_s)==u"passwordRequired"_s,qPrintable(inspector->message()));
        QCOMPARE(security.value(u"algorithm"_s).toString(),u"ZipCrypto"_s);
        QVERIFY(inspector->image().isEmpty() && inspector->unlock(u"reader-test"_s));
        QTRY_VERIFY_WITH_TIMEOUT(!inspector->busy(),20000);
        QVERIFY2(!inspector->image().isEmpty(),qPrintable(inspector->message()));
        QCOMPARE(inspector->page().value(u"width"_s).toInt(),83);
        QCOMPARE(inspector->report().value(u"security"_s).toMap().value(u"access"_s).toString(),u"password"_s);
        QVERIFY(!inspector->compareVisible() && !inspector->exportFiltered(library.filePath(u"restricted.txt"_s)));
        QCOMPARE(shelf.count(),0);
#else
        QSKIP("Archive support required");
#endif
    }
    void sevenZipAndComicInfo()
    {
#ifdef MOREAD_HAS_ARCHIVE
        const auto path = library.filePath(QStringLiteral("leaves.cb7"));
        QMap<QByteArray, QByteArray> files;
        files.insert("ComicInfo.xml", "<ComicInfo><Title>Leaves</Title><Manga>YesAndRightToLeft</Manga></ComicInfo>");
        for (int i : {10, 2}) {
            QImage img(100, i * 22, QImage::Format_RGB32);
            img.fill(i == 2 ? Qt::red : Qt::blue);
            QBuffer buffer(&files[QByteArray::number(i) + ".bmp"]);
            QVERIFY(buffer.open(QIODevice::WriteOnly));
            QVERIFY(img.save(&buffer, "BMP"));
        }
        QVERIFY(container(path, files, false));
        try {
            const auto book = BookLoader::load(path);
            QCOMPARE(book.title, QStringLiteral("Leaves"));
            QVERIFY(book.rightToLeft);
            QCOMPARE(book.comicPages.first(), QStringLiteral("2.bmp"));
            QCOMPARE(book.imagePage(1).height(), 220);
            QCOMPARE(book.previewPage(0,32).width(),32);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("No libarchive");
#endif
    }
    void xpsFixedCanvas()
    {
#if defined(MOREAD_HAS_MUPDF) && defined(MOREAD_HAS_ARCHIVE) && !defined(Q_MOC_RUN)
        const auto path = library.filePath(QStringLiteral("block.xps"));
        QMap<QByteArray, QByteArray> files;
        const QByteArray ns = "http://schemas.microsoft.com/xps/2005/06";
        files.insert("[Content_Types].xml", R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="fdseq" ContentType="application/vnd.ms-package.xps-fixeddocumentsequence+xml"/><Default Extension="fdoc" ContentType="application/vnd.ms-package.xps-fixeddocument+xml"/><Default Extension="fpage" ContentType="application/vnd.ms-package.xps-fixedpage+xml"/></Types>)");
        files.insert("_rels/.rels", R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="r0" Type="http://schemas.microsoft.com/xps/2005/06/fixedrepresentation" Target="/Sequence.fdseq"/></Relationships>)");
        files.insert("Sequence.fdseq", "<FixedDocumentSequence xmlns=\"" + ns + "\"><DocumentReference Source=\"/Doc.fdoc\"/></FixedDocumentSequence>");
        files.insert("Doc.fdoc", "<FixedDocument xmlns=\"" + ns + "\"><PageContent Source=\"/Page.fpage\"/></FixedDocument>");
        files.insert("Page.fpage", "<FixedPage xmlns=\"" + ns + "\" Width=\"240\" Height=\"160\" xml:lang=\"en\"><Path Fill=\"#DD1111\" Data=\"M 20,20 L 220,20 220,140 20,140 Z\"/></FixedPage>");
        QVERIFY(container(path, files, true));
        try {
            const auto book = BookLoader::load(path);
            QVERIFY(book.fixedLayout && !book.isPdf && book.imagePage && book.wordPage && book.rasterSize);
            QCOMPARE(book.pdfPageCount, 1);
            QCOMPARE(book.rasterSize(0), QSizeF(180, 120));
            const QImage img = book.previewPage(0, 300);
            QCOMPARE(img.width(), 300);
            QVERIFY(!img.isNull());
            const auto center = img.pixelColor(img.width() / 2, img.height() / 2);
            QVERIFY(center.red() > 180 && center.blue() < 60);
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
#else
        QSKIP("Native format dependencies unavailable");
#endif
    }
};
}
QTEST_MAIN(mread::FormatTests)
#include "test_formats.moc"
