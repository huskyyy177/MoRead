#include "core/OcrDocument.h"
#include <QtTest>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QPdfWriter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QClipboard>
#include <QSqlDatabase>
#include "core/OcrEngine.h"
#include "core/OcrStructure.h"
#include "core/InferenceQueue.h"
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
    void cleanupTestCase() { QSqlDatabase::removeDatabase(QStringLiteral("moread_library")); }
    void correctionHistoryAndMerge() {
        const auto file = root.filePath(QStringLiteral("revision.pdf"));
        {
            QPdfWriter pdf(file);
            QPainter painter(&pdf);
            painter.fillRect(QRect(100,100,300,300),Qt::gray);
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"),false);
        const auto id = shelf.importFilesLinked({file}).value(QStringLiteral("firstId")).toString();
        const auto stamp = LibraryStore::ocrRevision(file);
        WordLayer layer;
        layer.text = QStringLiteral("Abc\nDef\nGhi");
        layer.spans = {{0,3,{.1,.2,.2,.05}}, {4,7,{.1,.3,.2,.05}}, {8,11,{.1,.4,.2,.05}}};
        layer.uncertain = {QVariant(QVariantList{0,3,74}),QVariant(QVariantList{8,11,70})};
        QVERIFY(LibraryStore::storeOcr(id,stamp,0,layer));
        ReaderEngine reader(&shelf);
        reader.setViewSize(600,750);
        QVERIFY(reader.openBook(id));
        QTRY_VERIFY(reader.ocrHere());
        const auto revised = QStringLiteral("Manual\nDef\nGhi");
        QVERIFY(reader.correctOcr(0,layer.text,revised));
        const auto changed = LibraryStore::ocrLayer(id,stamp,0);
        QCOMPARE(changed.uncertain.size(),1);
        QCOMPARE(changed.uncertain.first().toList().first().toInt(),11);
        layer.text = QStringLiteral("New\nTwo\nGhi");
        QVERIFY(LibraryStore::storeOcr(id,stamp,0,layer,revised,false,true));
        QCOMPARE(LibraryStore::ocrLayer(id,stamp,0).text,revised);
        const auto snapshots = LibraryStore::ocrHistory(id,stamp,0);
        QCOMPARE(snapshots.size(),2);
        const auto v = snapshots[0].toMap().value(QStringLiteral("version")).toLongLong();
        auto proposal = reader.ocrVersion(0,v);
        QCOMPARE(proposal.value(QStringLiteral("merged")).toString(),QStringLiteral("Manual\nTwo\nGhi"));
        QCOMPARE(proposal.value(QStringLiteral("conflicts")).toList(),QVariantList{1});
        QVERIFY(!reader.ocrProofImage(0).isEmpty());
        QVERIFY(!reader.restoreOcrVersion(0,v,QStringLiteral("stale")));
        QVERIFY(reader.restoreOcrVersion(0,v,revised));
        QCOMPARE(reader.recognizedText(),layer.text);
        QCOMPARE(LibraryStore::ocrHistory(id,stamp,0).first().toMap().value(QStringLiteral("kind")).toString(),QStringLiteral("edit"));
    }
    void bookQueueRetryAndForce() {
        const auto file = root.filePath(QStringLiteral("scan-with-overlays.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(144);
            pdf.setPageSize(QPageSize(QSize(560,370),QStringLiteral("test")));
            pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
            QPainter page(&pdf);
            for (int i=0; i<3; ++i) {
                if (i) QVERIFY(pdf.newPage());
                QImage scan(1120,740,QImage::Format_RGB32);
                scan.fill(Qt::white);
                QPainter ink(&scan);
                QFont face(QStringLiteral("Georgia"));
                face.setPixelSize(45);
                ink.setFont(face);
                ink.drawText(80,190,QStringLiteral("Forests are home to many birds."));
                ink.drawText(80,270,QStringLiteral("Rivers run across the hills."));
                ink.end();
                page.drawImage(0,0,scan);
                page.setFont(QFont(QStringLiteral("Arial"),11));
                if (i) page.drawText(72,i==1 ? 44 : 411,QStringLiteral("Digitised by our library"));
            }
        }
        LibraryModel shelf;
        shelf.setPreference(QStringLiteral("ocrAuto"),false);
        shelf.setPreference(QStringLiteral("ocrLayout"),false);
        const auto id = shelf.importFilesLinked({file}).value(QStringLiteral("firstId")).toString();
        const auto stamp = LibraryStore::ocrRevision(file);
        QVERIFY(LibraryStore::storeOcr(id,stamp,1,WordLayer{}));
        ReaderEngine reader(&shelf);
        reader.setViewSize(800,600);
        QVERIFY(reader.openBook(id));
        QTRY_VERIFY(reader.ocrSupported());
        QVERIFY(reader.recognizePage(true));
        QVERIFY(reader.recognizeBook(false));
        auto service = shelf.ocrService();
        QTRY_VERIFY_WITH_TIMEOUT(!service->busy(),25000);
        QVERIFY2(reader.ocrCount()==2,qPrintable(service->status()));
        QVERIFY(LibraryStore::ocrLayer(id,stamp,1).text.contains(QStringLiteral("birds"),Qt::CaseInsensitive));
        QVERIFY(reader.correctOcr(0,reader.recognizedText(),reader.recognizedText()+QStringLiteral(" (checked)")));
        QVERIFY(reader.recognizeBook(true));
        service->setPaused(true);
        QVERIFY(reader.recognizeBook(true));
        QTRY_VERIFY_WITH_TIMEOUT(!service->busy(),30000);
        QCOMPARE(reader.ocrCount(),3);
        QVERIFY(reader.recognizedText().endsWith(QStringLiteral("(checked)")));
        QCOMPARE(LibraryStore::ocrHistory(id,stamp,0).first().toMap().value(QStringLiteral("kind")).toString(),QStringLiteral("candidate"));
        QVERIFY(LibraryStore::ocrLayer(id,stamp,2).text.contains(QStringLiteral("Rivers"),Qt::CaseInsensitive));
    }

    void structuredExportAndProtectedSource() {
        BookRecord book;
        book.fileName = root.filePath(QStringLiteral("chapter.html"));
        book.title = QStringLiteral("A & B <draft>");
        book.id = QStringLiteral("structured-export");
        book.linkMode = true;
        book.format = QStringLiteral("html");
        QFile original(book.fileName);
        QVERIFY(original.open(QIODevice::WriteOnly));
        original.write("original");
        original.close();
        QList<BookRecord> records;
        bool existed = false;
        QVERIFY(LibraryStore::loadRecords(records, existed));
        records.append(book);
        QVERIFY(LibraryStore::saveRecords(records));
        const auto stamp = LibraryStore::ocrRevision(book.fileName);
        WordLayer page;
        page.text = QStringLiteral("Heading\nMath\nCell\n<script>");
        page.corrected = true;
        const QVariantList cells{QVariant(QVariantList{0,0,2,1,QStringLiteral("A&B")}),
                                 QVariant(QVariantList{0,1,1,2,QStringLiteral("<value>")}),
                                 QVariant(QVariantList{1,1,1,1,QStringLiteral("row 2")})};
        page.blocks = {QVariantMap{{QStringLiteral("type"),QStringLiteral("doc_title")},{QStringLiteral("start"),0},{QStringLiteral("end"),7}},
                       QVariantMap{{QStringLiteral("type"),QStringLiteral("display_formula")},{QStringLiteral("start"),8},{QStringLiteral("end"),12},{QStringLiteral("latex"),QStringLiteral("a < b")}},
                       QVariantMap{{QStringLiteral("type"),QStringLiteral("table")},{QStringLiteral("start"),13},{QStringLiteral("end"),17},{QStringLiteral("cells"),cells}}};
        QVERIFY(LibraryStore::storeOcr(book.id, stamp, 2, page));
        page.blocks.clear();
        page.text = QStringLiteral("Chapter one");
        QVERIFY(LibraryStore::storeOcr(book.id, stamp, 0, page));
        auto save = [&](const QString &path, std::stop_token stop = {}) {
            return ocr::writeDocument(LibraryStore::databaseFile(), book.id, book.title, book.fileName,
                                      stamp, path, false, stop);
        };
        QCOMPARE(save(book.fileName), 0);
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), QByteArray("original"));
        QFile result(root.filePath(QStringLiteral("result.html")));
        QCOMPARE(save(result.fileName()), 2);
        std::stop_source cancel;
        cancel.request_stop();
        QCOMPARE(save(result.fileName(),cancel.get_token()), 0);
        QVERIFY(result.open(QIODevice::ReadOnly));
        const auto html = result.readAll();
        QVERIFY(html.contains("A &amp; B &lt;draft&gt;"));
        QVERIFY(html.contains("<h3 dir=\"auto\">Heading</h3>"));
        QVERIFY(html.contains("class=\"latex\">a &lt; b"));
        QVERIFY(html.contains("rowspan=\"2\"") && html.contains("colspan=\"2\""));
        QVERIFY(html.contains("A&amp;B") && html.contains("&lt;value&gt;"));
        QVERIFY(!html.contains("<script>") && html.contains("&lt;script&gt;"));
        QVERIFY(html.contains("Chapter one") && html.indexOf("Chapter one") < html.indexOf("Heading"));
        QVERIFY(html.contains(">Math</p>") && html.contains("<details>"));
    }

    void quantizedRecognition() {
        if (!OcrEngine::int8Available()) QSKIP("Optional CPU weights absent");
        QImage paper(1000,240,QImage::Format_RGB32);
        paper.fill(Qt::white);
        QPainter ink(&paper);
        QFont font(QStringLiteral("Microsoft YaHei"));
        font.setPixelSize(57);
        ink.setFont(font);
        ink.drawText(48,96,QStringLiteral("River delta 302"));
        ink.drawText(48,195,QStringLiteral("水文观测报告"));
        ink.end();
        for (bool english : {false, true}) {
            OcrEngine engine(english,false,false,false,false,true);
            const auto text = engine.read(english ? paper.copy(0,0,860,130) : paper, 1).text;
            QVERIFY(engine.usingInt8());
            QVERIFY2(text.contains(QStringLiteral("delta"),Qt::CaseInsensitive) && text.contains(QStringLiteral("302")),qPrintable(text));
            if (!english) QVERIFY2(text.contains(QStringLiteral("观测")),qPrintable(text));
        }
    }

    void automaticFormulaRegion() {
        if (!OcrStructure::available(QStringLiteral("formula"))) QSKIP("Optional models absent");
        QImage paper(900,600,QImage::Format_RGB32);
        paper.fill(Qt::white);
        QPainter pen(&paper);
        QFont font(QStringLiteral("Times New Roman"));
        font.setPixelSize(72);
        font.setItalic(true);
        pen.setFont(font);
        QVERIFY2(QRawFont::fromFont(font).supportsCharacter(0xb2), "Configure a font with superscripts");
        pen.drawText(150,306,QStringLiteral("y = x² + 1"));
        pen.end();
        WordLayer page;
        page.blocks.append(QVariantMap{{QStringLiteral("type"),QStringLiteral("display_formula")}});
        OcrStructure analysis;
        analysis.extract(paper,{{5,0,.97f,QRectF(.1,.34,.64,.24)}},page,{});
        const auto formula = page.blocks.first().toMap().value(QStringLiteral("latex")).toString();
        QVERIFY2(formula.contains(u'=') && formula.contains(u'+') && formula.contains(u'^'), qPrintable(formula));
        QCOMPARE(page.text, formula);
        QCOMPARE(page.spans.size(), 1);
        QCOMPARE(page.spans.first().end, page.text.size());
        QVERIFY(ocr::structuredPage(page.text,page.blocks,false).contains(formula.toHtmlEscaped()));
    }

    void formulaToLatexAndTableCells() {
        if (!OcrStructure::available(QStringLiteral("formula"))) QSKIP("Optional models absent");
        try {
            OcrEngine ocr(true);
            QImage equation(620,150,QImage::Format_RGB32);
            equation.fill(Qt::white);
            QPainter formula(&equation);
            QFont math(QStringLiteral("Times New Roman"));
            math.setPixelSize(78);
            math.setItalic(true);
            formula.setFont(math);
            formula.drawText(40,107,QStringLiteral("E = mc²"));
            formula.end();
            const auto tex = ocr.analyzeSelection(equation, QStringLiteral("formula"), 1, {});
            qInfo().noquote() << tex;
            QVERIFY2(tex.contains(QLatin1Char('=')) && tex.contains(QLatin1Char('2')) && tex.contains(QLatin1Char('^')), qPrintable(tex));
            QImage grid(820,340,QImage::Format_RGB32);
            grid.fill(Qt::white);
            QPainter pen(&grid);
            math.setPixelSize(36);
            math.setItalic(false);
            pen.setFont(math);
            pen.setPen(QPen(Qt::black,2));
            const QStringList cells{QStringLiteral("Name"), QStringLiteral("Colour"), QStringLiteral("Apple"),
                                    QStringLiteral("Red"), QStringLiteral("Pear"), QStringLiteral("Green")};
            for (int i=0; i<6; ++i) {
                const QRect area(10+(i%2)*400,12+(i/2)*105,400,105);
                pen.drawRect(area);
                pen.drawText(area, Qt::AlignCenter, cells[i]);
            }
            pen.end();
            const auto table = ocr.analyzeSelection(grid, QStringLiteral("table"), 1, {});
            qInfo().noquote() << table;
            QVERIFY2(table.contains(QStringLiteral("Apple\tRed"),Qt::CaseInsensitive) &&
                     table.contains(QStringLiteral("Pear\tGreen"),Qt::CaseInsensitive), qPrintable(table));
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void pageAnalysisAndCorrectionProjection() {
        if (!OcrStructure::available(QStringLiteral("layout"))) QSKIP("Optional models absent");
        try {
            QImage page(1060,1400,QImage::Format_RGB32);
            page.fill(Qt::white);
            QPainter ink(&page);
            QFont font(QStringLiteral("Times New Roman"));
            font.setPixelSize(51);
            ink.setFont(font);
            ink.drawText(110,102,QStringLiteral("Methods for observing wild birds"));
            font.setPixelSize(29);
            ink.setFont(font);
            for (int i=0; i<25; ++i) {
                ink.drawText(45,198+i*42,i%2 ? QStringLiteral("Birds feed in coastal wetlands.") : QStringLiteral("The first column starts here."));
                ink.drawText(550,198+i*42,i%2 ? QStringLiteral("Rain reaches the forest floor.") : QStringLiteral("The second column follows."));
            }
            ink.end();
            OcrEngine ocr(true, false, true, true);
            const auto layer = ocr.read(page.transformed(QTransform().rotate(90)), 1);
            qInfo() << "rotation" << layer.rotation << "regions" << layer.blocks.size() << layer.text.left(124);
            QVERIFY(layer.blocks.size() >= 3);
            QCOMPARE(layer.rotation,90);
            QVERIFY(!layer.spans.isEmpty() && layer.spans.first().vertical);
            QVERIFY(layer.text.lastIndexOf(QStringLiteral("Birds"), -1, Qt::CaseInsensitive) <
                    layer.text.indexOf(QStringLiteral("Rain"),0,Qt::CaseInsensitive));
            const auto &span = layer.spans.first();
            QCOMPARE(layer.caret(span.box.center(),true), span.start + qRound((span.end-span.start)*.5));
            OcrStructure service;
            const auto corrected = service.unwarp(page.scaledToHeight(512));
            QVERIFY(!corrected.isNull() && corrected.width() >= 300);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void rotatedLayoutFormulaPreview() {
#ifdef MOREAD_HAS_MUPDF
        if (!OcrStructure::available(QStringLiteral("formula"))) QSKIP("Optional formula model absent");
        const auto src = root.filePath(QStringLiteral("rotated-paper.pdf"));
        {
            QImage img(1200,900,QImage::Format_RGB32);
            img.fill(Qt::white);
            QPainter paint(&img);
            QFont math(QStringLiteral("Times New Roman"));
            math.setPixelSize(88);
            math.setItalic(true);
            QVERIFY2(QRawFont::fromFont(math).supportsCharacter(0xb2), "A real font with superscripts is required");
            paint.setFont(math);
            paint.drawText(QRect(120,340,960,210),Qt::AlignCenter,QStringLiteral("a² + b² = c²"));
            paint.end();
            QPdfWriter pdf(src);
            pdf.setResolution(72);
            pdf.setPageSize(QPageSize(QSize(450,600),QStringLiteral("Paper")));
            pdf.setPageMargins({},QPageLayout::Point);
            QPainter writer(&pdf);
            writer.drawImage(QRect(0,0,450,600),img.transformed(QTransform().rotate(90)));
        }
        LibraryModel library;
        library.setPreference(QStringLiteral("ocrAuto"),false);
        const auto id=library.importFilesLinked({src}).value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        WordLayer paper;
        paper.rotation = 90;
        paper.text = QStringLiteral("Equation");
        paper.blocks.append(QVariantMap{{QStringLiteral("type"),QStringLiteral("display_formula")},
            {QStringLiteral("x"),.38},{QStringLiteral("y"),.1},{QStringLiteral("w"),.25},{QStringLiteral("h"),.8}});
        QVERIFY(LibraryStore::storeOcr(id,LibraryStore::ocrRevision(src),0,paper));
        ReaderEngine reader(&library);
        reader.setViewSize(840,600);
        QVERIFY(reader.openBook(id));
        QSignalSpy preview(&reader,&ReaderEngine::ocrPreview);
        QVERIFY(!reader.recognizeOcrBlock(1,0,QStringLiteral("formula")));
        QVERIFY(!reader.recognizeOcrBlock(0,2,QStringLiteral("table")));
        QVERIFY(reader.recognizeOcrBlock(0,0,QStringLiteral("formula")));
        QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,30000);
        const auto latex = preview.first().at(0).toString();
        qInfo().noquote() << latex;
        QVERIFY2(latex.contains(QLatin1Char('+')) && latex.contains(QLatin1Char('=')) &&
                 latex.count(QLatin1Char('^')) == 3,qPrintable(latex));
        QCOMPARE(reader.recognizedText(), paper.text);
        reader.closeBook();
        QVERIFY(library.removeBook(id));
#endif
    }

    void photographedPage() {
        if (!OcrStructure::available(QStringLiteral("unwarp"))) QSKIP("Optional UVDoc model absent");
        QImage photo(820,1000,QImage::Format_RGB32);
        photo.fill(QColor(QStringLiteral("#beb9ab")));
        QPainter paint(&photo);
        paint.setRenderHint(QPainter::TextAntialiasing);
        paint.translate(60,42);
        paint.shear(.033,.024);
        paint.fillRect(QRect(0,0,700,896),Qt::white);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(27);
        QVERIFY2(QRawFont::fromFont(font).supportsCharacter(0x41), "A real Latin font is required");
        paint.setFont(font);
        for (int i=0; i<17; ++i)
            paint.drawText(55,65+i*46, i%2 ? QStringLiteral("A river runs through the valley.") :
                                            QStringLiteral("Our library has many books."));
        paint.end();
        try {
            OcrEngine engine(true);
            const auto answer = engine.analyzeSelection(photo,QStringLiteral("unwarp"),1,{});
            QVERIFY2(answer.contains(QStringLiteral("library"), Qt::CaseInsensitive) &&
                     answer.contains(QStringLiteral("valley"),Qt::CaseInsensitive),qPrintable(answer.left(250)));
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void penStrokesAndComplexRecognition() {
        if (!OcrStructure::available(QStringLiteral("handwriting"))) QSKIP("Optional larger model absent");
        QImage paper(520,162,QImage::Format_RGB32);
        paper.fill(QColor(QStringLiteral("#fffdfa")));
        QPainter p(&paper);
        p.setPen(QPen(QColor(QStringLiteral("#223976")),7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.setRenderHint(QPainter::Antialiasing);
        // Hand-drawn strokes, not a text font. Slight slant and baseline drift.
        QPainterPath line;
        line.moveTo(85,31); line.lineTo(73,131);
        line.moveTo(78,36); line.cubicTo(179,9,152,89,88,81);
        line.cubicTo(187,70,143,150,73,128);
        line.moveTo(224,29); line.cubicTo(162,14,140,136,198,131);
        line.cubicTo(256,131,269,32,220,30);
        line.moveTo(330,33); line.cubicTo(277,8,236,133,302,130);
        line.cubicTo(346,139,369,40,323,33);
        line.moveTo(390,28); line.lineTo(374,132);
        line.moveTo(457,26); line.lineTo(383,85); line.lineTo(441,133);
        p.drawPath(line);
        p.end();
        try {
            OcrEngine engine(false, false, false, false, true);
            const auto layer = engine.read(paper, 1);
            qInfo() << layer.text;
            QVERIFY2(layer.text.contains(QStringLiteral("book"),Qt::CaseInsensitive),qPrintable(layer.text));
            QVERIFY(!layer.spans.isEmpty());
            QVERIFY(layer.spans.front().box.contains(QPointF(.5,.5)));
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void boundedPagePipeline() {
        if (!OcrEngine::pipelineAvailable()) QSKIP("Requires eight logical CPUs and 2 GiB free memory");
        const auto raster = [](const QString &word, int y) {
            QImage page(850,570,QImage::Format_RGB32);
            page.fill(Qt::white);
            QPainter ink(&page);
            QFont font(QStringLiteral("Arial"));
            font.setPixelSize(55);
            ink.setFont(font);
            ink.drawText(82,y,word);
            return page;
        };
        const auto north = raster(QStringLiteral("Northern lights"),96);
        const auto south = raster(QStringLiteral("Southern ocean"),475);
        const auto center = raster(QStringLiteral("Mountain valley"),280);
        const auto other = raster(QStringLiteral("Winter garden"),110);
        try {
            OcrEngine engine(true);
            const auto first = engine.read(north,0,{},south);
            QVERIFY2(first.text.contains(QStringLiteral("Northern"),Qt::CaseInsensitive), qPrintable(first.text));
            QVERIFY(engine.hasPreparedPage());
            const auto second = engine.read(south,0,{},center);
            QVERIFY2(second.text.contains(QStringLiteral("Southern"),Qt::CaseInsensitive), qPrintable(second.text));
            QVERIFY(second.spans.size() && second.spans.first().box.top()>.6);
            QVERIFY(engine.hasPreparedPage());
            // A foreground page with the same dimensions must supersede the
            // prediction, including the position of its text.
            const auto superseded = engine.read(other,0,{},center);
            QVERIFY2(superseded.text.contains(QStringLiteral("Winter"),Qt::CaseInsensitive), qPrintable(superseded.text));
            QVERIFY(superseded.spans.size() && superseded.spans.first().box.top()<.2);
            QVERIFY(engine.hasPreparedPage());
            engine.discardPreparedPage();
            QVERIFY(!engine.hasPreparedPage());
            QObject background, foreground;
            auto &scheduler = InferenceQueue::shared();
            std::stop_source ticket(std::nostopstate);
            scheduler.schedule(&background, InferenceQueue::Background, [&]{ ticket = scheduler.beginPrefetch(&background); });
            QTRY_VERIFY(ticket.stop_possible());
            QVERIFY(!ticket.stop_requested());
            scheduler.schedule(&foreground, InferenceQueue::Interactive, [&]{ scheduler.release(&foreground); });
            QVERIFY(ticket.stop_requested());
            const auto interrupted = engine.read(center,0,{},north,ticket.get_token());
            scheduler.release(&background);
            QVERIFY2(interrupted.text.contains(QStringLiteral("valley"),Qt::CaseInsensitive), qPrintable(interrupted.text));
            QVERIFY(!engine.hasPreparedPage());
            std::stop_source stop;
            stop.request_stop();
            QVERIFY(engine.read(north,0,stop.get_token(),south).text.isEmpty());
            QVERIFY(!engine.hasPreparedPage());
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void mixedBookPageBoundaries() {
        const QString file = root.filePath(QStringLiteral("mixed-book.pdf"));
        const QStringList words{QStringLiteral("Coral reef"), QStringLiteral("Marine biology"),
            QStringLiteral("Native text here"), QStringLiteral("Existing correction"), QStringLiteral("Sea turtles"),
            QStringLiteral("Open water")};
        {
            QPdfWriter pdf(file);
            pdf.setResolution(72);
            pdf.setPageSize(QPageSize(QSizeF(560,420),QPageSize::Point));
            pdf.setPageMargins({},QPageLayout::Point);
            QPainter page(&pdf);
            for (int i = 0; i < words.size(); ++i) {
                if (i) QVERIFY(pdf.newPage());
                if (i == 2) {
                    page.drawText(45,100,words[i]);
                    continue;
                }
                QImage bitmap(1120,840,QImage::Format_RGB32);
                bitmap.fill(Qt::white);
                QPainter ink(&bitmap);
                QFont font(QStringLiteral("Arial"));
                font.setPixelSize(58);
                ink.setFont(font);
                ink.drawText(76,100+i*115,words[i]);
                ink.end();
                page.drawImage(QRect(0,0,560,420),bitmap);
            }
        }
        LibraryModel library;
        library.setPreference(QStringLiteral("ocrAuto"),false);
        library.setPreference(QStringLiteral("ocrEnglish"),true);
        library.setPreference(QStringLiteral("ocrGpu"),false);
        library.setPreference(QStringLiteral("ocrDetail"),0);
        const auto id = library.importFilesLinked({file}).value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        const auto stamp = LibraryStore::ocrRevision(file);
        WordLayer correction;
        correction.text = QStringLiteral("Keep this edit");
        QVERIFY(LibraryStore::storeOcr(id,stamp,3,correction));
        auto *service = library.ocrService();
        QSignalSpy saved(service,&OcrService::recognized);
        QVERIFY(service->scan(id));
        QTRY_VERIFY_WITH_TIMEOUT(!service->busy(),45000);
        qInfo().noquote() << service->status();
        QCOMPARE(saved.size(),4);
        QVERIFY(!LibraryStore::hasOcrPage(id,stamp,2,false));
        QCOMPARE(LibraryStore::ocrLayer(id,stamp,3).text,correction.text);
        for (const int i : {0,1,4,5}) {
            const auto layer = LibraryStore::ocrLayer(id,stamp,i);
            QVERIFY2(layer.text.contains(words[i],Qt::CaseInsensitive),qPrintable(layer.text));
            QVERIFY(!layer.spans.isEmpty());
            QVERIFY(qAbs(layer.spans.first().box.center().y()-(80+i*115)/840.)<.05);
        }
        QVERIFY(library.removeBook(id));
    }

    void directMLRecognition() {
        if (!OcrEngine::directMLAvailable()) QSKIP("Optional DirectML runtime absent");
        QImage scan(840,360,QImage::Format_RGB32);
        scan.fill(Qt::white);
        QPainter page(&scan);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(42);
        page.setFont(font);
        page.drawText(46,105,QStringLiteral("Seaside laboratory"));
        page.drawText(46,200,QStringLiteral("Sample group"));
        page.end();
        try {
            OcrEngine ocr(true,true);
            const auto text = ocr.read(scan,0).text;
            qInfo() << (ocr.usingDirectML() ? "DirectML" : "CPU fallback") << text;
            QVERIFY(text.contains(QStringLiteral("Seaside"),Qt::CaseInsensitive));
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void resumeAndCorrectText() {
        const auto path = QStringLiteral(MOREAD_SOURCE_DIR "/examples/Coastal-Field-Guide.pdf");
        QString id;
        {
            LibraryModel library;
            library.setPreference(QStringLiteral("ocrAuto"), false);
            library.setPreference(QStringLiteral("ocrEnglish"), true);
            id = library.importFilesLinked({path}).value(QStringLiteral("firstId")).toString();
            QVERIFY(!id.isEmpty());
            QVERIFY(library.ocrService()->scan(id));
            library.ocrService()->setPaused(true);
            QVERIFY(library.ocrService()->paused());
        }
        LibraryModel restored;
        auto *service = restored.ocrService();
        QCOMPARE(service->queuedBooks(), 1);
        QVERIFY(service->paused());
        ReaderEngine reader(&restored);
        QVERIFY(reader.openBook(id));
        service->setPaused(false);
        QTRY_VERIFY_WITH_TIMEOUT(!service->busy(), 45000);
        const auto text = reader.recognizedText();
        QVERIFY2(text.contains(QStringLiteral("Crabs"), Qt::CaseInsensitive), qPrintable(service->status()));
        auto revised = text;
        revised.replace(QStringLiteral("Crabs"), QStringLiteral("Decapoda"), Qt::CaseInsensitive);
        QVERIFY(!reader.correctOcr(0, text, revised+QLatin1Char('\n')));
        QVERIFY(reader.correctOcr(0, text, revised));
        QCOMPARE(reader.recognizedText(), revised);
        QVERIFY(reader.ocrAnalysis().value(QStringLiteral("corrected")).toBool());
        QVERIFY(!reader.correctOcr(0, text, text));
        QVERIFY(!restored.searchLibrary(QStringLiteral("Decapoda")).isEmpty());
        QVERIFY(LibraryStore::pendingOcr().isEmpty());
        const auto at = revised.indexOf(QStringLiteral("Decapoda"));
        QVERIFY(reader.selectPageRange(0, at, at+8));
        QCOMPARE(reader.selectedText(), QStringLiteral("Decapoda"));
        reader.closeBook();
        QVERIFY(restored.removeBook(id));
    }

    void foregroundPriority() {
        QObject first, translation, book, page;
        auto &scheduler = InferenceQueue::shared();
        QStringList order;
        scheduler.schedule(&first, InferenceQueue::Interactive, [&]{ order << QStringLiteral("first"); });
        QTRY_COMPARE(order.size(), 1);
        scheduler.schedule(&book, InferenceQueue::Background, [&]{ order << QStringLiteral("book"); scheduler.release(&book); });
        scheduler.schedule(&page, InferenceQueue::Visible, [&]{ order << QStringLiteral("page"); scheduler.release(&page); });
        scheduler.schedule(&translation, InferenceQueue::Interactive, [&]{ order << QStringLiteral("translation"); scheduler.release(&translation); });
        scheduler.release(&first);
        QTRY_COMPARE(order.size(),4);
        QCOMPARE(order.join(QLatin1Char(' ')),QStringLiteral("first translation page book"));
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

    void rotatedSearchAndConcurrentEdits() {
#ifdef MOREAD_HAS_MUPDF
        const auto file = root.filePath(QStringLiteral("turned-pages.pdf"));
        const auto dest = root.filePath(QStringLiteral("turned-searchable.pdf"));
        {
            QPdfWriter pdf(file);
            pdf.setResolution(72);
            pdf.setPageSize(QPageSize(QSize(440,300),QStringLiteral("Scan")));
            pdf.setPageMargins(QMarginsF(),QPageLayout::Point);
            QPainter painter(&pdf);
            for (int page = 0; page < 3; ++page) {
                if (page) QVERIFY(pdf.newPage());
                painter.fillRect(QRect(50,42,35,30), Qt::darkGreen);
            }
        }
        LibraryModel library;
        library.setPreference(QStringLiteral("ocrAuto"),false);
        const auto id = library.importFilesLinked({file}).value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        const auto stamp = LibraryStore::ocrRevision(file);
        const QRectF upright(.12,.26,.34,.07);
        for (int page = 0; page < 3; ++page) {
            WordLayer layer;
            layer.rotation = 90*(page+1);
            const auto box = QImage::trueMatrix(QTransform().rotate(layer.rotation),1,1).mapRect(upright);
            layer.text = QStringLiteral("Compare");
            layer.spans.append({0,7,box,page!=1});
            QVERIFY(LibraryStore::storeOcr(id,stamp,page,layer));
            auto revised = layer;
            revised.text = QStringLiteral("Current");
            revised.corrected = true;
            QVERIFY(LibraryStore::storeOcr(id,stamp,page,revised,layer.text));
            QVERIFY(!LibraryStore::storeOcr(id,stamp,page,layer,layer.text));
            QVERIFY(LibraryStore::storeOcr(id,stamp,page,layer,{},true));
            QCOMPARE(LibraryStore::ocrLayer(id,stamp,page).text,revised.text);
        }
        ReaderEngine reader(&library);
        reader.setViewSize(750,550);
        QVERIFY(reader.openBook(id));
        QTRY_COMPARE(reader.pdfInfo().value(QStringLiteral("scanned")).toInt(),3);
        QString reason;
        connect(&reader,&ReaderEngine::notice,this,[&](const QString &s){ reason=s; });
        QVERIFY2(!reader.saveSearchablePdf(dest).isEmpty(),qPrintable(reason));
        QPdfDocument copy;
        QCOMPARE(copy.load(dest),QPdfDocument::Error::None);
        for (int p=0;p<3;++p) {
            const auto selection=copy.getAllText(p);
            QCOMPARE(selection.text().trimmed(),QStringLiteral("Current"));
            const auto center = selection.boundingRectangle().center();
            const auto expected = QImage::trueMatrix(QTransform().rotate(90*(p+1)),1,1).map(upright.center());
            const auto size = copy.pagePointSize(p);
            QVERIFY(qAbs(center.x()/size.width()-expected.x()) < .04);
            QVERIFY(qAbs(center.y()/size.height()-expected.y()) < .04);
        }
        reader.closeBook();
        QVERIFY(library.removeBook(id));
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
