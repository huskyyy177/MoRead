#include <QtTest>
#include <QPainter>
#include <QPdfWriter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QClipboard>
#include "core/OcrEngine.h"
#include "core/OcrService.h"
#include "core/PdfWorkspace.h"
#include "core/LibraryModel.h"
#include "core/ReaderEngine.h"

using namespace mread;

class OcrTests : public QObject {
    Q_OBJECT
    QTemporaryDir root;
private slots:
    void initTestCase() {
        QVERIFY(root.isValid());
        qputenv("MOREAD_DATA_DIR", root.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("MoReadTests"));
        QCoreApplication::setApplicationName(QStringLiteral("OcrIntegration"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
    }
    void scannedTextbookToShelfAndAnnotation() {
#ifdef MOREAD_HAS_MUPDF
        const auto file = root.filePath(QStringLiteral("scanned-textbook.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(144);
            pdf.setPageSize(QPageSize(QSizeF(480, 336), QPageSize::Point));
            pdf.setPageMargins(QMarginsF(0,0,0,0));
            QImage scan(pdf.width(),pdf.height(),QImage::Format_RGB32);
            scan.fill(Qt::white);
            {
                QPainter ink(&scan);
                QFont font(QStringLiteral("Georgia"));
                font.setPixelSize(48);
                ink.setFont(font);
                ink.drawText(54,165,QStringLiteral("The ocean and the atmosphere"));
                font.setPixelSize(33);
                ink.setFont(font);
                ink.drawText(54,272,QStringLiteral("Sunlight warms the surface of the water."));
                ink.drawText(54,342,QStringLiteral("Evaporation creates clouds in the sky."));
            }
            QPainter draw(&pdf);
            draw.drawImage(0,0,scan);
            pdf.newPage();
            draw.drawText(52,100,QStringLiteral("Original digital text"));
        }
        LibraryModel shelf;
        QVERIFY(shelf.setPreference(QStringLiteral("ocrAuto"), false));
        QVERIFY(shelf.setPreference(QStringLiteral("ocrEnglish"), true));
        const auto imported = shelf.importFiles({file});
        QCOMPARE(imported.value(QStringLiteral("added")).toInt(), 1);
        const auto id = imported.value(QStringLiteral("firstId")).toString();
        ReaderEngine reader(&shelf);
        QVERIFY(reader.openBook(id));
        QVERIFY(reader.ocrSupported());
        QVERIFY(reader.textForReading(0).trimmed().isEmpty());
        QVERIFY(reader.recognizeBook());
        QTRY_VERIFY_WITH_TIMEOUT(!shelf.ocrService()->busy(), 30000);
        const auto text = reader.textForReading(0);
        qInfo().noquote() << text << shelf.ocrService()->status();
        QCOMPARE(reader.ocrCount(), 1);
        const auto term = QStringLiteral("ocean");
        const auto begin = text.indexOf(term, 0, Qt::CaseInsensitive);
        QVERIFY2(begin >= 0, qPrintable(text));
        reader.setSearchQuery(term);
        QTRY_VERIFY(reader.searchCount() == 1);
        reader.goToSearchResult(0);
        QVERIFY(reader.selectPageRange(0, begin, begin + term.size()));
        QCOMPARE(reader.selectedText().toLower(), term);
        QVERIFY(reader.copySelection());
        QCOMPARE(QGuiApplication::clipboard()->text().toLower(), term);
        reader.lookupText(reader.selectedText());
        QTRY_VERIFY(!reader.lookupResult().isEmpty());
        QVERIFY(reader.lookupResult().contains(QStringLiteral("洋")));
        QVERIFY(!reader.addAnnotationFromSelection(QStringLiteral("highlight"),QStringLiteral("yellow"),QStringLiteral("OCR note")).isEmpty());
        auto copy = qEnvironmentVariable("MOREAD_SCAN_OUT", root.filePath(QStringLiteral("scan-highlight.pdf")));
        QVERIFY(!reader.savePdf(copy,false).isEmpty());
        PdfWorkspace external;
        QString err;
        QVERIFY2(external.open(copy,{},QStringLiteral("external"),&err),qPrintable(err));
        QVERIFY(external.scan(0));
        auto note = external.annotations().first().toMap();
        QVERIFY(note.value(QStringLiteral("quadPoints")).toList().size() >= 8);
        auto matches = shelf.searchLibrary(term);
        QVERIFY(!matches.isEmpty());
        QVERIFY(matches.first().toMap().value(QStringLiteral("ocr")).toBool());
        reader.goToPage(1);
        QVERIFY(reader.textForReading(0).contains(QStringLiteral("digital")));
        QVERIFY(shelf.ocrService()->clear(id));
        QCOMPARE(reader.ocrCount(),0);
        QVERIFY(shelf.searchLibrary(term).isEmpty());
        QVERIFY(!shelf.searchLibrary(QStringLiteral("digital")).isEmpty());
#endif
    }
    void libraryScanIncludesImageOnlyDjvu() {
#ifdef MOREAD_HAS_DJVU
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrEnglish"), false);
        shelf.setPreference(QStringLiteral("ocrAuto"), false);
        const auto item = shelf.importFiles({QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/field-notes.djvu")});
        const auto id = item.value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        ReaderEngine reader(&shelf);
        reader.setViewSize(815, 690);
        QVERIFY(reader.openBook(id));
        QVERIFY(reader.textForReading(0).isEmpty());
        QVERIFY(shelf.scanLibraryOcr() >= 1);
        QTRY_VERIFY_WITH_TIMEOUT(!shelf.ocrService()->busy(), 45000);
        QVERIFY2(reader.ocrHere(), qPrintable(shelf.ocrService()->status()));
        const auto text = reader.recognizedText();
        qInfo().noquote() << text;
        const auto term = QStringLiteral("森林");
        QVERIFY2(text.contains(term), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("river"), Qt::CaseInsensitive), qPrintable(text));
        reader.setSearchQuery(term);
        QTRY_VERIFY(reader.searchCount() > 0);
        reader.goToSearchResult(0);
        QCOMPARE(reader.currentPage(), 0);
        const auto result = shelf.searchLibrary(term);
        QVERIFY(!result.isEmpty());
        QCOMPARE(result.first().toMap().value(QStringLiteral("bookId")).toString(), id);
        QVERIFY(result.first().toMap().value(QStringLiteral("ocr")).toBool());
        reader.closeBook();
        QVERIFY(shelf.removeBook(id));
#else
        QSKIP("DjVuLibre unavailable");
#endif
    }

    void incrementalReviewRetainsLocalCoordinates() {
#ifdef MOREAD_HAS_MUPDF
        const auto file = root.filePath(QStringLiteral("plate.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(72);
            pdf.setPageSize(QPageSize(QSize(360,480),QStringLiteral("Plate")));
            pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
            QImage image(720,960,QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter ink(&image);
            QFont font(QStringLiteral("Arial"));
            font.setPixelSize(54);
            ink.setFont(font);
            ink.drawText(90,180,QStringLiteral("Orchard"));
            ink.end();
            QPainter page(&pdf);
            page.drawImage(0,0,image.scaled(360,480));
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"), false);
        const auto entry = shelf.importFilesLinked({file});
        const auto id = entry.value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        const auto before = LibraryStore::ocrRevision(file);
        WordLayer layer;
        layer.text = QStringLiteral("Orchard");
        layer.spans.append({0,7,QRectF(.125,.14,.26,.05)});
        QVERIFY(LibraryStore::storeOcr(id, before, 0, layer));
        ReaderEngine reader(&shelf);
        reader.setViewSize(730,580);
        QVERIFY(reader.openBook(id));
        QVERIFY(reader.ocrHere());
        QVERIFY(reader.selectPageRange(0,0,-1));
        QVERIFY(!reader.addAnnotationFromSelection(QStringLiteral("underline"),QStringLiteral("blue"),QStringLiteral("Area A")).isEmpty());
        QTRY_VERIFY(reader.pdfInfo().value(QStringLiteral("scanned")).toInt() == 1);
        QVERIFY(!reader.savePdf({}, true).isEmpty());
        const auto after = LibraryStore::ocrRevision(file);
        QVERIFY(before != after);
        QVERIFY(LibraryStore::ocrPages(id, before).isEmpty());
        const auto stored = LibraryStore::ocrLayer(id, after, 0);
        QCOMPARE(stored.text, layer.text);
        QCOMPARE(stored.spans.size(), 1);
        QCOMPARE(reader.recognizedText(), layer.text);
        QVERIFY(!shelf.searchLibrary(layer.text).isEmpty());
        reader.closeBook();
        QVERIFY(shelf.removeBook(id));
#else
        QSKIP("MuPDF required");
#endif
    }

    void verticalColumnsAndReviewOnSecondPage() {
#ifdef MOREAD_HAS_MUPDF
        const auto file = root.filePath(QStringLiteral("vertical-columns.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(144);
            pdf.setPageSize(QPageSize(QSize(420,540),QStringLiteral("Manuscript")));
            pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
            QPainter page(&pdf);
            page.drawText(42, 86, QStringLiteral("Preface"));
            pdf.newPage();
            QImage scan(840,1080,QImage::Format_RGB32);
            scan.fill(QColor(QStringLiteral("#fcf7ea")));
            QPainter ink(&scan);
            QFont font(QStringLiteral("SimSun"));
            font.setPixelSize(62);
            ink.setFont(font);
            const QStringList columns{QStringLiteral("春日山中清泉流水"),
                                      QStringLiteral("江南草木日夜生長"),
                                      QStringLiteral("明月清風相伴讀書")};
            for (int i = 0; i < columns.size(); ++i)
                for (int j = 0; j < columns[i].size(); ++j)
                    ink.drawText(620 - i*200, 205 + j*82, columns[i].mid(j, 1));
            ink.end();
            page.drawImage(0, 0, scan);
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"), false);
        shelf.setPreference(QStringLiteral("ocrEnglish"), false);
        const auto id = shelf.importFilesLinked({file}).value(QStringLiteral("firstId")).toString();
        ReaderEngine reader(&shelf);
        reader.setViewSize(790, 680);
        QVERIFY(reader.openBook(id));
        reader.goToPage(1);
        QVERIFY(reader.recognizePage(true));
        QTRY_VERIFY_WITH_TIMEOUT(!shelf.ocrService()->busy(), 30000);
        auto text = reader.recognizedText();
        qInfo().noquote() << text << shelf.ocrService()->status();
        const auto right = text.indexOf(QStringLiteral("春日"));
        const auto mid = text.indexOf(QStringLiteral("江南"));
        const auto left = text.indexOf(QStringLiteral("明月"));
        QVERIFY(right >= 0 && mid > right && left > mid);
        auto layer = LibraryStore::ocrLayer(id, LibraryStore::ocrRevision(file), 1);
        const auto region = layer.regions(mid, mid+2);
        QCOMPARE(region.size(), 2);
        auto first = region.first().boundingRect().center();
        auto second = region.last().boundingRect().center();
        QVERIFY(first.x() > .43 && first.x() < .63 && first.y() < second.y());
        QVERIFY(reader.selectPageRange(0,mid,mid+2));
        QCOMPARE(reader.selectedText(), QStringLiteral("江南"));
        QVERIFY(!reader.addAnnotationFromSelection(QStringLiteral("highlight"),QStringLiteral("yellow"),QStringLiteral("地名")).isEmpty());
        QTRY_COMPARE(reader.pdfInfo().value(QStringLiteral("scanned")).toInt(), 2);
        QVERIFY(!reader.savePdf({}, true).isEmpty());
        QCOMPARE(reader.currentPage(), 1);
        QCOMPARE(reader.recognizedText(), text);
        reader.setSearchQuery(QStringLiteral("明月"));
        QTRY_COMPARE(reader.searchCount(), 1);
        QVERIFY(!shelf.searchLibrary(QStringLiteral("江南")).isEmpty());
        reader.closeBook();
        QVERIFY(shelf.removeBook(id));
#else
        QSKIP("MuPDF required");
#endif
    }

    void printedFolioOverScannedParagraph() {
#ifdef MOREAD_HAS_MUPDF
        QVERIFY(OcrEngine::needsRecognition(QStringLiteral("第 10 页")));
        QVERIFY(OcrEngine::needsRecognition(QStringLiteral("— 72 —")));
        QVERIFY(!OcrEngine::needsRecognition(QStringLiteral("Chapter 12")));
        const auto file = root.filePath(QStringLiteral("Folio.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(144);
            pdf.setPageSize(QPageSize(QSize(600, 420),QStringLiteral("Landscape")));
            pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
            QImage scan(1200, 840, QImage::Format_RGB32);
            scan.fill(Qt::white);
            QPainter ink(&scan);
            QFont font(QStringLiteral("Georgia"));
            font.setPixelSize(42);
            ink.setFont(font);
            ink.drawText(75, 175, QStringLiteral("Rain falls on the northern slopes."));
            ink.drawText(75, 252, QStringLiteral("Small streams flow into the valley."));
            ink.end();
            QPainter page(&pdf);
            page.drawImage(0, 0, scan);
            page.setFont(QFont(QStringLiteral("Arial"), 13));
            page.drawText(500, 790, QStringLiteral("Page 4 of 28"));
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"), true);
        shelf.setPreference(QStringLiteral("ocrEnglish"), false);
        const auto id = shelf.importFiles({file}).value(QStringLiteral("firstId")).toString();
        ReaderEngine reader(&shelf);
        reader.setViewSize(810, 700);
        QVERIFY(reader.openBook(id));
        QCOMPARE(reader.textForReading(0).trimmed(), QStringLiteral("Page 4 of 28"));
        QTRY_VERIFY_WITH_TIMEOUT(reader.ocrHere(), 18000);
        const auto text = reader.recognizedText();
        qInfo().noquote() << text;
        const auto term = QStringLiteral("the northern slopes");
        const auto index = text.indexOf(term, 0, Qt::CaseInsensitive);
        QVERIFY2(index >= 0, qPrintable(text));
        QVERIFY(reader.selectPageRange(0, index, index + term.size()));
        QCOMPARE(reader.selectedText().toLower(), term);
        QVERIFY(!reader.addAnnotationFromSelection(QStringLiteral("underline"), QStringLiteral("blue"), QString()).isEmpty());
        QVERIFY(!reader.savePdf({}, true).isEmpty());
        QCOMPARE(reader.recognizedText(), text);
        QVERIFY(!shelf.searchLibrary(term).isEmpty());
        reader.closeBook();
        QVERIFY(shelf.removeBook(id));
#else
        QSKIP("MuPDF required");
#endif
    }

    void searchableCopyKeepsNativeTextAndImages() {
#ifdef MOREAD_HAS_MUPDF
        const auto source = root.filePath(QStringLiteral("botany.pdf"));
        const auto output = root.filePath(QStringLiteral("research-copy.pdf"));
        {
            QPdfWriter pdf(source);
            pdf.setResolution(144);
            pdf.setPageSize(QPageSize(QSize(460, 380),QStringLiteral("Plate")));
            pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
            QImage scan(920,760,QImage::Format_RGB32);
            scan.fill(QColor(QStringLiteral("#e8f3ec")));
            QPainter ink(&scan);
            QFont font(QStringLiteral("Arial"));
            font.setPixelSize(48);
            ink.setFont(font);
            ink.drawText(82,180,QStringLiteral("Wild flowers"));
            ink.drawText(82,275,QStringLiteral("高山植物"));
            ink.end();
            QPainter page(&pdf);
            page.drawImage(0,0,scan);
            pdf.newPage();
            page.setFont(font);
            page.drawText(72,180,QStringLiteral("Original index"));
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"), false);
        const auto id = shelf.importFilesLinked({source}).value(QStringLiteral("firstId")).toString();
        const auto stamp = LibraryStore::ocrRevision(source);
        WordLayer layer;
        layer.text = QStringLiteral("Wild flowers\n高山植物");
        layer.spans = {{0,4,QRectF(.09,.18,.104,.065)}, {5,12,QRectF(.21,.18,.17,.065)},
                       {13,17,QRectF(.09,.30,.216,.068)}};
        QVERIFY(LibraryStore::storeOcr(id, stamp, 0, layer));
        // A manual scan of existing digital text should never duplicate it.
        QVERIFY(LibraryStore::storeOcr(id, stamp, 1, layer));
        ReaderEngine reader(&shelf);
        reader.setViewSize(840,640);
        QString reason;
        connect(&reader, &ReaderEngine::notice, this, [&](const QString &s) { reason = s; });
        QVERIFY(reader.openBook(id));
        QTRY_COMPARE(reader.pdfInfo().value(QStringLiteral("scanned")).toInt(), 2);
        QVERIFY(reader.saveSearchablePdf(source).isEmpty());
        QVERIFY2(!reader.saveSearchablePdf(output).isEmpty(), qPrintable(reason));
        QPdfDocument original, copy;
        QCOMPARE(original.load(source), QPdfDocument::Error::None);
        QCOMPARE(copy.load(output), QPdfDocument::Error::None);
        QCOMPARE(copy.pageCount(), 2);
        QVERIFY(original.getAllText(0).text().isEmpty());
        const auto content = copy.getAllText(0).text();
        qInfo().noquote() << content;
        QVERIFY(content.contains(QStringLiteral("Wild flowers")));
        QVERIFY(content.contains(QStringLiteral("高山植物")));
        QCOMPARE(copy.getAllText(1).text(), original.getAllText(1).text());
        const auto a = original.render(0,QSize(920,760));
        const auto b = copy.render(0,QSize(920,760));
        QVERIFY(!a.isNull() && a == b);
        const auto where = copy.getSelectionAtIndex(0, 5, 7).boundingRectangle().center();
        QVERIFY(where.x() >= 100 && where.x() <= 180 && where.y() > 58 && where.y() < 106);
        reader.closeBook();
        QVERIFY(shelf.removeBook(id));
#else
        QSKIP("MuPDF required");
#endif
    }

    void printedBilingualPage() {
        QImage page(1280, 850, QImage::Format_RGB32);
        page.fill(QColor(QStringLiteral("#FAF8F1")));
        {
            QPainter p(&page);
            p.setPen(QColor(QStringLiteral("#223C36")));
            QFont title(QStringLiteral("Microsoft YaHei UI"));
            title.setPixelSize(67); title.setBold(true);
            p.setFont(title);
            p.drawText(80, 158, QStringLiteral("图书馆的春天"));
            title.setPixelSize(43); title.setBold(false);
            p.setFont(title);
            p.drawText(80, 275, QStringLiteral("春风吹过窗台，书页轻轻翻动。"));
            p.drawText(80, 380, QStringLiteral("The library opens every morning."));
            p.drawText(80, 478, QStringLiteral("A small garden next to the window."));
        }
        QVERIFY(OcrEngine::available());
        try {
            OcrEngine engine;
            auto layer = engine.read(page, 1);
            qInfo().noquote() << layer.text;
            QVERIFY2(layer.text.contains(QStringLiteral("图书馆")), qPrintable(layer.text));
            const int index = layer.text.indexOf(QStringLiteral("library"), 0, Qt::CaseInsensitive);
            QVERIFY2(index >= 0, qPrintable(layer.text));
            const auto polygons = layer.regions(index, index + 7);
            QVERIFY(!polygons.isEmpty());
            const auto bounds = polygons.first().boundingRect();
            QVERIFY(bounds.center().x() > .10 && bounds.center().x() < .25);
            QVERIFY(bounds.center().y() > .37 && bounds.center().y() < .48);
            QVERIFY(qAbs(layer.caret(bounds.center(), false) - index - 3) < 2);
            const auto out = qEnvironmentVariable("MOREAD_OCR_DEMO");
            if (!out.isEmpty()) {
                QPainter overlay(&page);
                overlay.scale(page.width(), page.height());
                QPen pen(QColor(QStringLiteral("#197252")));
                pen.setWidthF(.0015);
                overlay.setPen(pen);
                overlay.setBrush(QColor(90, 200, 150, 42));
                for (const auto &span : layer.spans) overlay.drawRect(span.box);
                overlay.end();
                page.save(out);
            }
        } catch (const BookLoadError &e) { QFAIL(e.what()); }
    }
};
QTEST_MAIN(OcrTests)
#include "test_ocr.moc"
