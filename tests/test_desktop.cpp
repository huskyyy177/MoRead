#include "ReaderWindowFixture.h"
#include "core/CoverFactory.h"
#include "core/AnnotationGeometry.h"
#include "core/LocalExtensions.h"
#include <QClipboard>
#include <QQmlComponent>
#include <QScopeGuard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPdfWriter>
#include <QPainter>
#include <QPdfDocument>

class DesktopTests : public ReaderWindowFixture
{
    Q_OBJECT
    const QString pdfPath = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/reading_text.pdf");
    void drag(const QPointF &start, const QPointF &end, Qt::MouseButton b = Qt::LeftButton)
    {
        QTest::mousePress(window, b, Qt::NoModifier, start.toPoint());
        QTest::mouseMove(window, end.toPoint());
        QTest::mouseRelease(window, b, Qt::NoModifier, end.toPoint());
        QCoreApplication::processEvents();
    }
private slots:
    void initTestCase()
    {
        startWindow(false);
        BookRecord book;
        book.id = QStringLiteral("article");
        book.title = QStringLiteral("PDF 论文");
        book.fileName = pdfPath;
        book.format = QStringLiteral("pdf");
        book.formatLabel = QStringLiteral("PDF");
        book.coverName = QStringLiteral("desktop.png");
        book.linkMode = true;
        QImage cover(48, 64, QImage::Format_RGB32);
        cover.fill(Qt::darkBlue);
        QVERIFY(cover.save(LibraryStore::coversDir() + QLatin1Char('/') + book.coverName));
        BookRecord companion = book;
        companion.id = QStringLiteral("translation");
        companion.title = QStringLiteral("译文");
        companion.fileName = dir.filePath(QStringLiteral("translation.txt"));
        companion.format = QStringLiteral("txt");
        companion.formatLabel = QStringLiteral("TXT");
        QFile text(companion.fileName);
        QVERIFY(text.open(QIODevice::WriteOnly));
        QVERIFY(text.write(QStringLiteral("静谧午后的阅读艺术。把书放在窗前的桌上。\n").repeated(105).toUtf8()) > 0);
        text.close();
        QVERIFY(LibraryStore::saveRecords({book, companion}));
        library->refresh();
    }

    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void importedCoverStripsMetadataAndFlattensTransparency()
    {
        const auto source = dir.filePath(QStringLiteral("封面-图像.png"));
        const auto target = dir.filePath(QStringLiteral("thumbnail.jpg"));
        QImage original(2400, 1200, QImage::Format_ARGB32);
        original.fill(Qt::transparent);
        original.setText(QStringLiteral("Comment"), QStringLiteral("PRIVATE-SHELF-TAG"));
        QPainter brush(&original);
        brush.fillRect(0, 0, 1200, 1200, QColor(24, 134, 169));
        brush.end();
        QVERIFY(original.save(source));
        QVERIFY(CoverFactory::importCover(source, target, 600));
        QImage result(target);
        QCOMPARE(result.size(), QSize(600, 300));
        QVERIFY(!result.hasAlphaChannel());
        const auto colored = result.pixelColor(110, 108);
        QVERIFY(colored.red() < 32 && colored.green() > 125 && colored.blue() > 158);
        QVERIFY(result.pixelColor(485, 96).lightness() > 249);
        QVERIFY(!result.text().contains(QStringLiteral("PRIVATE-SHELF-TAG")));
        const auto rejected = dir.filePath(QStringLiteral("bad-cover.jpg"));
        QVERIFY(!CoverFactory::importCover(dir.filePath(QStringLiteral("translation.txt")), rejected));
        QVERIFY(!QFileInfo::exists(rejected));
        QVERIFY(!CoverFactory::importCover(source, source));
        QCOMPARE(QImage(source).text(QStringLiteral("Comment")), QStringLiteral("PRIVATE-SHELF-TAG"));
    }

    void glyphHitTesting()
    {
        WordLayer layer;
        layer.text = QStringLiteral("中文\nAB");
        layer.spans = {{0,1,{.1,.10,.02,.02}}, {1,2,{.12,.10,.02,.02}},
                       {3,4,{.1,.13,.008,.02}}, {4,5,{.108,.13,.014,.02}}};
        const QSizeF page(600, 840);
        QCOMPARE(layer.nearestSpan({.121,.111}, page, false), 1);
        QCOMPARE(layer.nearestSpan({.116,.123}, page, false), 0);
        QCOMPARE(layer.nearestSpan({.116,.127}, page, true), 3);
        QCOMPARE(layer.nearestSpan({.102,.14}, page, true), 2);
        QCOMPARE(layer.nearestSpan({.7,.8}, page, false), -1);
    }

    void directSelectionAndPointerModes()
    {
        open(QStringLiteral("article"));
        click(QStringLiteral("tool_select"));
        auto *stage = visual(QStringLiteral("readingStage"));
        QVERIFY(stage);
        QPdfDocument pdf;
        QCOMPARE(pdf.load(pdfPath), QPdfDocument::Error::None);
        const auto bounds = pdf.getAllText(0).boundingRectangle();
        const auto sheet = pdf.pagePointSize(0);
        const auto area = stage->boundingRect().adjusted(26, 18, -26, -20);
        for (int step = 0; step < 4; ++step) reader->zoomIn();
        QCOMPARE(reader->zoomPercent(), 200);
        QVERIFY(reader->canPan());
        const auto scale = qMin(area.width() / sheet.width(), area.height() / sheet.height()) * 2;
        const auto line = stage->mapToScene(area.center() + QPointF(0, (bounds.center().y() - sheet.height() / 2) * scale));
        drag(line - QPointF(scale * 85, 0), line + QPointF(scale * 40, 0));
        QVERIFY2(reader->selectedText().contains(QStringLiteral("Reading")), qPrintable(reader->selectedText()));
        QVERIFY(!reader->selectedIsPageArea());
        QCOMPARE(reader->panX(), 0.0);
        const auto center = stage->mapToScene(area.center());
        drag(center, center + QPointF(25, 30), Qt::MiddleButton);
        QVERIFY(reader->panY() > 25);
        click(QStringLiteral("tool_hand"));
        drag(center, center - QPointF(80, 60));
        QVERIFY(reader->panX() < -45);
        QVERIFY(!reader->hasSelection());
        key(Qt::Key_A);
        drag(center, center + QPointF(60, 42));
        QVERIFY(reader->selectedIsPageArea());
        key(Qt::Key_V);
        QCOMPARE(evaluate(QStringLiteral("appWindow.readerItem().pointerTool")).toString(), QStringLiteral("select"));
        QVERIFY(!reader->hasSelection());
    }

    void singleUnderlinePaintsAndCanBeRecoloured()
    {
        using namespace Qt::StringLiterals;
        window->resize(1010, 720);
        open(u"article"_s);
        reader->fitPage();
        const auto start = reader->textForReading(0).indexOf(u"Reading");
        QVERIFY(start >= 0);
        QVERIFY(reader->selectPageRange(0, int(start), int(start + 7)));
        click(u"selectionColor"_s);
        click(u"colorHexInput"_s);
        key(Qt::Key_A, Qt::ControlModifier);
        type(u"#DC176A"_s);
        QTRY_COMPARE(visual(u"colorBlue"_s)->property("text").toString(), u"106"_s);
        click(u"applyColor"_s);
        QCOMPARE(library->preferences().value(u"annotationColor"_s).toString(), u"#dc176a"_s);
        QVERIFY(reader->hasSelection());
        click(u"underlineSelection"_s);
        QVERIFY(!reader->hasSelection());
        const auto mark = library->annotationRecords(u"article"_s).first();
        QCOMPARE(mark.type, u"underline"_s);
        QCOMPARE(mark.color, u"#dc176a"_s);
        QCOMPARE(mark.rects.size(), 1);

        // Assert on the composited window, not just the database or paintSpread.
        // A QPicture with an empty bounding rect used to lose an isolated line.
        const auto pixels = [&](const QColor &ink) {
            auto *stage = visual(u"readingStage"_s);
            const auto bounds = stage->mapRectToScene(stage->boundingRect());
            const auto shot = window->grabWindow();
            const auto image = shot.copy(QTransform::fromScale(shot.devicePixelRatio(), shot.devicePixelRatio())
                                           .mapRect(bounds).toAlignedRect()).convertToFormat(QImage::Format_RGB32);
            int hits = 0;
            for (int y = 0; y < image.height(); ++y) {
                const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
                for (int x = 0; x < image.width(); ++x)
                    if (qAbs(qRed(row[x]) - ink.red()) + qAbs(qGreen(row[x]) - ink.green())
                        + qAbs(qBlue(row[x]) - ink.blue()) < 24) ++hits;
            }
            return hits;
        };
        QTRY_VERIFY(pixels(QColor(220, 23, 106)) > 12);
        click(u"annotationsToggle"_s);
        click(u"editAnnotation_"_s + mark.id);
        click(u"noteColor"_s);
        click(u"colorGreen"_s);
        key(Qt::Key_A, Qt::ControlModifier);
        type(u"91"_s);
        click(u"applyColor"_s);
        click(u"saveAnnotation"_s);
        QCOMPARE(library->annotationRecords(u"article"_s).first().color, u"#dc5b6a"_s);
        QCOMPARE(library->preferences().value(u"annotationColor"_s).toString(), u"#dc176a"_s);
        backToShelf();
        open(u"article"_s);
        reader->rotateClockwise();
        QTRY_VERIFY(pixels(QColor(220, 91, 106)) > 12);
        QCOMPARE(pixels(QColor(220, 23, 106)), 0);
        reader->rotateClockwise(); reader->rotateClockwise(); reader->rotateClockwise();
        reader->removeAnnotation(mark.id);
        QVERIFY(library->setPreference(u"annotationColor"_s, u"yellow"_s));
        window->resize(1380,880);
    }

    void paletteKeyboardAndAreaUnderline()
    {
        using namespace Qt::StringLiterals;
        window->resize(820,480);
        open(u"article"_s);
        key(Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(visual(u"toolFilter"_s) && visual(u"toolFilter"_s)->hasActiveFocus());
        type(u"书签列表"_s);
        QTRY_COMPARE(visual(u"toolResults"_s)->property("count").toInt(), 1);
        key(Qt::Key_Return);
        QTRY_COMPARE(evaluate(u"appWindow.readerItem().activePanel"_s).toString(), u"bookmarks"_s);
        key(Qt::Key_Escape);
        click(u"tool_area"_s);
        auto *stage = visual(u"readingStage"_s);
        const auto center = stage->mapToScene(stage->boundingRect().center());
        drag(center, center + QPointF(61,16));
        QVERIFY(reader->selectedIsPageArea());
        click(u"selectionColor"_s);
        click(u"preset_pink"_s);
        key(Qt::Key_Escape);
        QVERIFY(reader->hasSelection());
        QCOMPARE(library->preferences().value(u"annotationColor"_s).toString(), u"yellow"_s);
        key(Qt::Key_U, Qt::ControlModifier);
        QTRY_VERIFY(!reader->hasSelection());
        const auto mark = library->annotationRecords(u"article"_s).first();
        QCOMPARE(mark.type, u"underline"_s);
        QCOMPARE(mark.rects.size(), 1);
        reader->removeAnnotation(mark.id);
        click(u"tool_pen"_s);
        click(u"penColor"_s);
        click(u"preset_#8047d9"_s);
        click(u"applyColor"_s);
        QCOMPARE(reader->penColor(), u"#8047d9"_s);
        drag(center - QPointF(30,14),center + QPointF(44,27));
        const auto ink = library->annotationRecords(u"article"_s).first();
        QVERIFY(ink.isInk());
        QCOMPARE(ink.color, reader->penColor());
        QVERIFY(reader->undoInk());
        reader->setPenColor(u"blue"_s);
        reader->setPenMode(false);
        window->resize(1380,880);
    }

    void thinGlyphsStayOnOneBaseline()
    {
        const QSizeF paper(600, 840);
        const auto box = [&](int x, int y, int w, int h) {
            return QRectF(x / paper.width(), y / paper.height(), w / paper.width(), h / paper.height());
        };
        const QList<QRectF> boxes{
            box(20, 75, 39, 8), box(60, 80, 2, 2), box(68, 75, 39, 8),
            box(108, 78, 8, 1), box(117, 75, 22, 8),
            box(173, 75, 39, 8), // a separate column
            box(21, 91, 2, 2), box(29, 86, 39, 8), // a new line starts with punctuation
            box(72, 85, 4, 1) // superscript outside the line
        };
        const auto lines = annotationLines(boxes, paper);
        QCOMPARE(lines.size(), 4);
        QCOMPARE(lines[0], boxes[0].united(boxes[4]));
        QCOMPARE(lines[1], boxes[5]);
        QCOMPARE(lines[2], boxes[6].united(boxes[7]));
        QCOMPARE(lines[3], boxes[8]);
        QCOMPARE(annotationLines(lines, paper), lines);
    }

    void retainedPunctuationSpacing()
    {
        // Full-width punctuation can leave six points of side bearing for
        // a line whose glyphs are only seven points tall.
        const QSizeF paper(595, 842);
        const auto box = [&](int x, int y, int w, int h) {
            return QRectF(x / paper.width(), y / paper.height(), w / paper.width(), h / paper.height());
        };
        const auto sentence = annotationLines({box(92,335,49,7), box(147,335,89,7)}, paper);
        QCOMPARE(sentence.size(), 1);
        QCOMPARE(sentence.first(), box(92,335,144,7));
    }

    void imageOnlyAtHighZoom()
    {
        BookRecord scan;
        scan.id = QStringLiteral("map");
        scan.title = QStringLiteral("图解");
        scan.format = QStringLiteral("pdf");
        scan.formatLabel = QStringLiteral("PDF");
        scan.fileName = dir.filePath(QStringLiteral("map.pdf"));
        scan.linkMode = true;
        scan.coverName = QStringLiteral("desktop.png");
        {
            QPdfWriter pdf(scan.fileName);
            pdf.setResolution(72);
            QPainter p(&pdf);
            p.fillRect(p.viewport(), QColor(221, 88, 55));
        }
        QVERIFY(LibraryStore::saveRecords({scan}));
        library->refresh();
        open(scan.id);
        for (int step = 0; step < 12; ++step) reader->zoomIn();
        QCOMPARE(reader->zoomPercent(), 1200);
        auto *stage = visual(QStringLiteral("readingStage"));
        QVERIFY(stage);
        const auto center = stage->mapToScene(stage->boundingRect().center());
        QSignalSpy notices(reader.get(), &ReaderEngine::notice);
        drag(center, center + QPointF(58, 24));
        QVERIFY(!reader->hasSelection());
        QCOMPARE(notices.size(), 1);
        QVERIFY(notices.at(0).at(0).toString().contains(QStringLiteral("框选")));
        key(Qt::Key_H);
        const auto end = center + QPointF(11, 12);
        QTest::mousePress(window, Qt::LeftButton, Qt::ShiftModifier, center.toPoint());
        QTest::mouseMove(window, end.toPoint());
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, end.toPoint());
        QVERIFY(reader->selectedIsPageArea());
        QVERIFY(reader->copySelection());
        const auto image = QGuiApplication::clipboard()->image();
        QVERIFY(!image.isNull());
#ifdef MOREAD_HAS_MUPDF
        QVERIFY(image.width() >= 10 && image.height() >= 11);
#endif
        const auto color = image.pixelColor(image.rect().center());
        QVERIFY(color.red() > 200 && color.blue() < 80);
        QCOMPARE(evaluate(QStringLiteral("appWindow.readerItem().pointerTool")).toString(), QStringLiteral("hand"));
    }

    void accessibleReadingWithCopyRestricted()
    {
        open(QStringLiteral("article"));
        auto *panel = window->findChild<QObject *>(QStringLiteral("accessibleReader"));
        QVERIFY(panel);
        // Model an accessibility-only permission without creating credentials.
        QQmlComponent component(qml.get());
        component.setData(R"(
            import QtQuick
            QtObject {
                property bool isPdf: true
                property var pdfInfo: ({ canCopy: false, canAccess: true })
                property string title: "Inlet"
                property int currentPage: 0
                property int totalPages: 2
                property bool activeDual: false
                property bool paginating: false
                signal bookChanged()
                signal ocrChanged()
                function textForReading(side) { return currentPage === 0 ? "Estuary" : "Low tide" }
                function nextPage() { currentPage = 1 }
                function prevPage() { currentPage = 0 }
            }
        )", QUrl());
        QScopedPointer<QObject> simulated(component.create());
        QVERIFY2(simulated, qPrintable(component.errorString()));
        const auto previous = panel->property("engine");
        auto restore = qScopeGuard([&] {
            QMetaObject::invokeMethod(panel, "close");
            panel->setProperty("engine", previous);
        });
        QVERIFY(panel->setProperty("engine", QVariant::fromValue(simulated.data())));
        QVERIFY(QMetaObject::invokeMethod(panel, "open"));
        QTRY_VERIFY(visual(QStringLiteral("accessibleBody")) && visual(QStringLiteral("accessibleBody"))->hasActiveFocus());
        auto *body = visual(QStringLiteral("accessibleBody"));
        QCOMPARE(body->property("text").toString(), QStringLiteral("Estuary"));
        QVERIFY(!body->property("selectByMouse").toBool());
        QVERIFY(!body->property("selectByKeyboard").toBool());
        key(Qt::Key_A, Qt::ControlModifier);
        QVERIFY(body->property("selectedText").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(body, "selectAll"));
        QVERIFY(!body->property("selectedText").toString().isEmpty());
        QSignalSpy changed(QGuiApplication::clipboard(), &QClipboard::dataChanged);
        key(Qt::Key_C, Qt::ControlModifier);
        key(Qt::Key_Insert, Qt::ControlModifier);
        QCOMPARE(changed.count(), 0);
        key(Qt::Key_Right, Qt::AltModifier);
        QTRY_COMPARE(body->property("text").toString(), QStringLiteral("Low tide"));
    }

    void keyboardTextAndAnnotation()
    {
        open(QStringLiteral("translation"));
        key(Qt::Key_F6);
        QTRY_VERIFY(visual(QStringLiteral("accessibleBody")) && visual(QStringLiteral("accessibleBody"))->hasActiveFocus());
        auto *body = visual(QStringLiteral("accessibleBody"));
        const auto text = body->property("text").toString();
        const auto start = text.indexOf(QStringLiteral("窗前"));
        QVERIFY2(start >= 0, qPrintable(text.left(60)));
        body->setProperty("cursorPosition", int(start));
        key(Qt::Key_Right, Qt::ShiftModifier);
        key(Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(body->property("selectedText").toString(), QStringLiteral("窗前"));
        key(Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(reader->selectedText(), QStringLiteral("窗前"));
        click(QStringLiteral("highlightSelection"));
        QCOMPARE(library->annotationRecords(QStringLiteral("translation")).first().text, QStringLiteral("窗前"));
    }

    void pdfRangeFromPlainText()
    {
        window->resize(820, 480);
        open(QStringLiteral("article"));
        const auto text = reader->textForReading(0);
        const auto start = text.indexOf(QStringLiteral("Reading"));
        QVERIFY(start >= 0);
        reader->rotateClockwise();
        reader->setFitWidth(true);
        QVERIFY(reader->selectPageRange(0, int(start), int(start + 7)));
        QCOMPARE(reader->selectedText(), QStringLiteral("Reading"));
        QVERIFY(!reader->selectedIsPageArea());
        const auto id = reader->addAnnotationFromSelection(QStringLiteral("underline"), QStringLiteral("blue"), {});
        QVERIFY(!id.isEmpty());
        QVERIFY(library->annotationRecords(QStringLiteral("article")).first().hasRects());
        QVERIFY(visual(QStringLiteral("readingMore")));
        auto *more = visual(QStringLiteral("readingMore"));
        QTRY_VERIFY_WITH_TIMEOUT(more->mapToScene(QPointF(more->width(),12)).x() <= window->width(), 800);
    }

    void stableCommandsAndPermissionReview()
    {
        using namespace Qt::StringLiterals;
        auto *extensions = qobject_cast<LocalExtensions *>(library->extensions());
        QVERIFY(extensions);
        QFile sample(QStringLiteral(MOREAD_SOURCE_DIR "/examples/field-notes.moread.json"));
        QVERIFY(sample.open(QIODevice::ReadOnly));
        auto manifest = QJsonDocument::fromJson(sample.readAll()).object();
        auto actions = manifest.value(u"actions").toArray();
        QCOMPARE(actions.size(), 6);
        auto excess = manifest;
        auto permissions = excess.value(u"permissions").toArray();
        permissions.append(u"clipboard.write"_s);
        excess.insert(u"permissions"_s, permissions);
        QVERIFY(!LocalExtensions::validate(excess).isEmpty());
        auto missing = manifest;
        auto duplicate = actions;
        duplicate.append(actions.first());
        missing.insert(u"actions"_s, duplicate);
        QVERIFY(!LocalExtensions::validate(missing).isEmpty());
        QVERIFY(extensions->inspect(sample.fileName()));
        QCOMPARE(extensions->preview().value(u"permissions"_s).toStringList().size(), 7);
        QVERIFY(extensions->install());
        const auto bookmarkKey = u"reader.field-notes/mark"_s;
        const auto available = extensions->commands();
        QVERIFY(std::any_of(available.begin(), available.end(), [&](const QVariant &v){
            return v.toMap().value(u"key"_s) == bookmarkKey;
        }));
        auto inspect = actions.takeAt(5).toObject();
        inspect.insert(u"formats"_s, QJsonArray{u"EPUB"_s});
        actions.prepend(inspect);
        manifest.insert(u"actions"_s, actions);
        manifest.insert(u"version"_s, u"1.1.0"_s);
        QFile update(dir.filePath(u"update.moread.json"_s));
        QVERIFY(update.open(QIODevice::WriteOnly));
        QVERIFY(update.write(QJsonDocument(manifest).toJson()) > 0);
        update.close();
        QVERIFY(extensions->inspect(update.fileName()));
        QVERIFY(extensions->preview().value(u"replaces"_s).toBool());
        QVERIFY(extensions->install());
        open(u"translation"_s);
        QVERIFY(!extensions->execute(reader.get(), u"reader.field-notes/inspect"_s).value(u"done"_s).toBool());
        const auto pos = int(reader->textForReading(0).indexOf(u"静谧"));
        QVERIFY(pos >= 0 && reader->selectPageRange(0, pos, pos + 2));
        const auto search = extensions->execute(reader.get(), u"reader.field-notes/occurrences"_s);
        QCOMPARE(search.value(u"intent"_s).toString(), u"search"_s);
        QCOMPARE(search.value(u"query"_s).toString(), u"静谧"_s);
        QVERIFY(!reader->isCurrentPageBookmarked());
        QVERIFY(extensions->execute(reader.get(), bookmarkKey).value(u"done"_s).toBool());
        QVERIFY(reader->isCurrentPageBookmarked());
        reader->toggleBookmark();
        QVERIFY(!reader->isCurrentPageBookmarked());
        QVERIFY(extensions->remove(u"reader.field-notes"_s));
    }

    void localCommandsAndTemplates()
    {
        auto *extensions = qobject_cast<LocalExtensions *>(library->extensions());
        QVERIFY(extensions);
        const auto example = QStringLiteral(MOREAD_SOURCE_DIR "/examples/reading.moread.json");
        QVERIFY2(extensions->inspect(example), qPrintable(extensions->error()));
        QCOMPARE(extensions->preview().value(QStringLiteral("items")).toStringList().size(), 5);
        QCOMPARE(extensions->installed().size(), 1);
        QVERIFY(extensions->install());
        open(QStringLiteral("translation"));
        const QString command = QStringLiteral("local.fieldnotes/3");
        QVERIFY(extensions->execute(reader.get(), command).value(QStringLiteral("done")).toBool());
        QCOMPARE(reader->extensionStyle(), command);
        QVERIFY(reader->customCss().isEmpty());
        QVERIFY(extensions->setEnabled(QStringLiteral("local.fieldnotes"), false));
        QVERIFY(reader->extensionStyle().isEmpty());
        QVERIFY(!extensions->execute(reader.get(), command).value(QStringLiteral("done")).toBool());
        QVERIFY(extensions->remove(QStringLiteral("local.fieldnotes")));
        QVERIFY(QFileInfo::exists(example));
        const auto text = reader->textForReading(0);
        const auto start = int(text.indexOf(QStringLiteral("午后")));
        QVERIFY(reader->selectPageRange(0, start, start + 2));
        key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        click(QStringLiteral("extensionFilter"));
        type(QStringLiteral("带出处复制"));
        key(Qt::Key_Return);
        const auto copy = QGuiApplication::clipboard()->text();
        QVERIFY2(copy.contains(QStringLiteral("“午后”")) && copy.contains(QStringLiteral("《译文》")) && copy.contains(QStringLiteral("第 1 页")), qPrintable(copy));
    }

    void tileCompositionAndInk()
    {
        BookRecord book;
        book.id = QStringLiteral("layers");
        book.title = QStringLiteral("彩色图谱");
        book.format = QStringLiteral("pdf");
        book.formatLabel = QStringLiteral("PDF");
        book.linkMode = true;
        book.fileName = dir.filePath(QStringLiteral("layers.pdf"));
        {
            QPdfWriter writer(book.fileName);
            writer.setResolution(72);
            writer.setPageSize(QPageSize(QSize(600,600), QStringLiteral("Square")));
            writer.setPageMargins(QMarginsF(), QPageLayout::Point);
            QPainter p(&writer);
            p.fillRect(0,0,300,600, QColor(172, 20, 32));
            p.fillRect(300,0,300,600, QColor(30, 55, 180));
            p.setPen(Qt::white);
            p.drawText(260, 260, QStringLiteral("Tiled page"));
            writer.newPage();
            p.fillRect(0,0,600,600, QColor(28, 165, 55));
        }
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        window->resize(918, 658);
        open(book.id);
        const auto stage = visual(QStringLiteral("readingStage"));
        QVERIFY(stage);
        auto *page = stage->parentItem()->findChild<PageItem *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(page && page->engine() == reader.get());
        QTRY_COMPARE(page->width(), qreal(window->width() - 52));
        for (int i = 0; i < 6; ++i) reader->zoomIn();
        reader->setPan(70, 0);
        QTRY_COMPARE(reader->panX(), 70.);
        const auto middle = page->mapToScene(page->boundingRect().center()).toPoint();
        QImage frame;
        const auto pixel = [&](const QImage &image, int dx, int dy) {
            return image.pixelColor((middle + QPoint(dx,dy)) * image.devicePixelRatio());
        };
        // A first software frame can be a preview while native tiles are queued.
        QTRY_VERIFY_WITH_TIMEOUT(!(frame = window->grabWindow()).isNull()
                                 && pixel(frame, 115, 0).red() < 60, 3200);
        auto left = pixel(frame, 20, 0), right = pixel(frame, 115, 0);
        QVERIFY2(left.red() > 135 && left.blue() < 65, qPrintable(left.name()));
        QVERIFY2(right.blue() > 140 && right.red() < 60, qPrintable(right.name()));
        reader->setPenMode(true);
        const auto center = page->boundingRect().center();
        QVERIFY(reader->beginInk(center.x() - 65, center.y()));
        reader->updateInk(center.x() + 40, center.y());
        QTest::qWait(45);
        const auto ink = window->grabWindow();
        QVERIFY(pixel(ink,0,0) != pixel(frame,0,0));
        reader->cancelInk();
        reader->setPenMode(false);
        reader->nextPage();
        QTest::qWait(360);
        const auto next = pixel(window->grabWindow(), 0, 0);
        QVERIFY2(next.green() > 135 && next.blue() < 85, qPrintable(next.name()));
    }

    void bilingualPositionsAndScroll()
    {
        BookRecord book;
        book.id = QStringLiteral("english");
        book.title = QStringLiteral("A quiet afternoon");
        book.fileName = dir.filePath(QStringLiteral("english.txt"));
        book.format = QStringLiteral("txt");
        book.formatLabel = QStringLiteral("TXT");
        book.coverName = QStringLiteral("desktop.png");
        book.linkMode = true;
        QFile text(book.fileName);
        QVERIFY(text.open(QIODevice::WriteOnly));
        QVERIFY(text.write(QByteArray("On a quiet afternoon, I placed my book by the window.\n").repeated(135)) > 0);
        text.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        open(book.id);
        click(QStringLiteral("splitView"));
        evaluate(QStringLiteral("appWindow.openBook('translation')"));
        QTRY_VERIFY(window->property("split").toBool());
        auto *other = qobject_cast<ReaderEngine *>(evaluate(QStringLiteral("appWindow.rightTab.engine")).value<QObject *>());
        QVERIFY(other);
        QTRY_VERIFY(reader->totalPages() > 5 && other->totalPages() > 2);
        reader->followParallel(.3, true);
        other->followParallel(.18, true);
        click(QStringLiteral("parallelOptions"));
        click(QStringLiteral("pinParallel"));
        click(QStringLiteral("beginParallel"));
        QVERIFY(window->property("paired").toBool());
        const auto start = reader->parallelPosition(true);
        QVERIFY(qAbs(start - .3) < .02);
        other->scrollBy(70);
        QVERIFY(reader->parallelPosition(true) > start);
        key(Qt::Key_Tab, Qt::ControlModifier);
        reader->followParallel(.68, true);
        QVERIFY(qAbs(other->parallelPosition(true) - (.18 + .38 * .82 / .7)) < .035);
        click(QStringLiteral("splitView"));
        click(QStringLiteral("splitView"));
        QTRY_VERIFY(window->property("split").toBool());
        click(QStringLiteral("parallelOptions"));
        const auto *panel = window->findChild<QObject *>(QStringLiteral("parallelReading"));
        QVERIFY(panel && panel->property("byContent").toBool());
        const auto value = panel->property("markers");
        QCOMPARE(value.value<QJSValue>().toVariant().toList().size(), 1);
        key(Qt::Key_Escape);
        key(Qt::Key_Tab, Qt::ControlModifier);
        key(Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!window->property("split").toBool());
    }

    void tabSessionsAndSplitActivation()
    {
        open(QStringLiteral("article"));
        reader->resetZoom();
        reader->zoomIn();
        click(QStringLiteral("splitView"));
        QCOMPARE(window->property("view").toString(), QStringLiteral("library"));
        evaluate(QStringLiteral("appWindow.openBook('translation')"));
        QTRY_VERIFY(window->property("split").toBool());
        QCOMPARE(evaluate(QStringLiteral("appWindow.tabs.length")).toInt(), 2);
        QCOMPARE(window->property("currentBookId").toString(), QStringLiteral("translation"));
        QVERIFY(evaluate(QStringLiteral("appWindow.readerItem().reader.totalPages")).toInt() > 1);
        click(QStringLiteral("tool_hand"));
        QTRY_COMPARE(window->property("currentBookId").toString(), QStringLiteral("article"));
        QCOMPARE(reader->zoomPercent(), 125);
        key(Qt::Key_Tab, Qt::ControlModifier);
        QTRY_COMPARE(window->property("currentBookId").toString(), QStringLiteral("translation"));
        QCOMPARE(evaluate(QStringLiteral("appWindow.readerItem().pointerTool")).toString(), QStringLiteral("select"));
        // The companion can resume from its saved parallel reading position.
        evaluate(QStringLiteral("appWindow.readerItem().reader.goToPage(0)"));
        QTRY_COMPARE(evaluate(QStringLiteral("appWindow.readerItem().reader.currentPage")).toInt(), 0);
        key(Qt::Key_Right);
        QTRY_COMPARE(evaluate(QStringLiteral("appWindow.readerItem().reader.currentPage")).toInt(), 1);
        QCOMPARE(reader->currentPage(), 0);
        key(Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!window->property("split").toBool());
        QCOMPARE(window->property("currentBookId").toString(), QStringLiteral("article"));
        QCOMPARE(evaluate(QStringLiteral("appWindow.readerItem().pointerTool")).toString(), QStringLiteral("hand"));
    }
};
QTEST_MAIN(DesktopTests)
#include "test_desktop.moc"
