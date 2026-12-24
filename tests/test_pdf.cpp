#include "ReaderWindowFixture.h"
#include "core/PdfWorkspace.h"
#include "core/PdfStudio.h"

#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>

// A one-page, unencrypted, editable PDF, created inside the disposable
// library. Includes an independent reviewer's comment, AcroForm and an OCG.
static bool writePaper(const QString &path, const QByteArray &tag = "external", bool highlighted = false)
{
    const QByteArray stream("BT /F1 14 Tf 26 163 Td (Open PDF annotations) Tj ET\n"
                            "/OC /OC1 BDC 1 0 0 rg 40 30 55 42 re f EMC\n");
    const QList<QByteArray> objects = {
        "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [7 0 R] /DR << /Font << /Helv 4 0 R >> >> /DA (/Helv 12 Tf 0 g) >>"
        " /OCProperties << /OCGs [8 0 R] /D << /Order [8 0 R] /ON [8 0 R] >> >> >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Resources << /Font << /F1 4 0 R >> /Properties << /OC1 8 0 R >> >>"
        " /Contents 5 0 R /Annots [6 0 R 7 0 R] >>",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        "<< /Length " + QByteArray::number(stream.size()) + " >>\nstream\n" + stream + "endstream",
        highlighted ? QByteArray("<< /Type /Annot /Subtype /Highlight /NM (reading) /T (Ada) /C [1 1 0]"
                    " /QuadPoints [26 176 172 176 26 160 172 160] /Rect [23 159 175 177] /F 4 >>")
                    : "<< /Type /Annot /Subtype /Text /NM (" + tag + ") /T (Ada) /Contents (Peer note) /Rect [230 32 248 50] /F 4 >>",
        "<< /Type /Annot /Subtype /Widget /FT /Tx /T (Course) /DA (/Helv 12 Tf 0 g) /V (Draft) /Rect [36 102 192 137] /P 3 0 R /F 4 >>",
        "<< /Type /OCG /Name (Red sample) >>",
        "<< /Title (A local paper) /Author (Independent Author) >>"};
    QByteArray data("%PDF-1.6\n");
    QByteArray xref("xref\n0 10\n0000000000 65535 f \n");
    int n = 0;
    for (const auto &obj : objects) {
        xref += QByteArray::number(data.size()).rightJustified(10, '0') + " 00000 n \n";
        data += QByteArray::number(++n) + " 0 obj\n" + obj + "\nendobj\n";
    }
    const auto at = QByteArray::number(data.size());
    data += xref + "trailer\n<< /Size 10 /Root 1 0 R /Info 9 0 R >>\nstartxref\n" + at + "\n%%EOF\n";
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

class PdfTests : public ReaderWindowFixture
{
    Q_OBJECT
    QString path;
    QList<AnnotationRecord> marks()
    {
        QList<AnnotationRecord> result;
        for (auto type : {"highlight", "underline", "note", "ink", "area"}) {
            AnnotationRecord a;
            a.id = QString::fromLatin1(type);
            a.type = a.id;
            a.page = 0;
            a.x = 0.1;
            a.y = 0.1;
            a.w = 0.45;
            a.h = 0.1;
            a.text = QStringLiteral("Open PDF annotations");
            if (a.id == QStringLiteral("ink")) {
                a.points = {{0.5, 0.70}, {0.6, 0.73}, {0.52, 0.8}};
                a.stroke = 0.012;
            } else if (a.id == QStringLiteral("area")) {
                a.type = QStringLiteral("highlight");
                a.y = 0.78;
            } else if (a.id == QStringLiteral("note")) {
                a.note = QStringLiteral("本地笔记 · αβ");
                a.x = 0.7;
                a.y = 0.2;
            } else {
                a.rects = {{a.x, a.y, a.w, a.h}};
            }
            result.append(a);
        }
        return result;
    }
private slots:
    void initTestCase()
    {
        startWindow(false);
        path = dir.filePath(QStringLiteral("阅读样本.pdf"));
        QVERIFY(writePaper(path));
        BookRecord book;
        book.id = QStringLiteral("paper");
        book.title = QStringLiteral("阅读样本");
        book.fileName = path;
        book.format = QStringLiteral("pdf");
        book.formatLabel = QStringLiteral("PDF");
        book.linkMode = true;
        book.coverName = QStringLiteral("paper.png");
        QImage cover(48, 64, QImage::Format_RGB32);
        cover.fill(Qt::gray);
        QVERIFY(cover.save(LibraryStore::coversDir() + QLatin1Char('/') + book.coverName));
        book.annotations = marks();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
    }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void interopStampThreadAndForms()
    {
        PdfWorkspace original, saved;
        QString error;
        const auto source = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/interoperability.pdf");
        QVERIFY2(original.open(source, {}, QStringLiteral("review"), &error), qPrintable(error));
        QVERIFY(original.scan(0));
        QCOMPARE(original.properties().value(QStringLiteral("unreadable")).toInt(), 0);
        QCOMPARE(original.annotations().size(), 6);
        QCOMPARE(original.associatedObjects().size(), 2);
        const auto entries = original.annotations();
        const auto stamp = entries.first().toMap();
        QCOMPARE(stamp.value(QStringLiteral("id")).toString(), QStringLiteral("check-17"));
        QVERIFY(stamp.value(QStringLiteral("hasAppearance")).toBool());
        QVERIFY(stamp.value(QStringLiteral("popup")).toInt() > 0);
        QCOMPARE(entries.at(1).toMap().value(QStringLiteral("replyTo")), stamp.value(QStringLiteral("number")));
        QCOMPARE(entries.at(2).toMap().value(QStringLiteral("replyId")).toString(), QStringLiteral("reply-17"));
        QCOMPARE(entries.at(4).toMap().value(QStringLiteral("attachment")).toString(), QStringLiteral("notes.txt"));
        QCOMPARE(entries.last().toMap().value(QStringLiteral("ink")).toList().size(), 2);
        const auto fields = original.fields();
        QCOMPARE(fields.size(), 4);
        for (const auto &field : fields) {
            const auto f = field.toMap();
            const auto kind = f.value(QStringLiteral("kind")).toString();
            const auto num = f.value(QStringLiteral("number")).toInt();
            const auto val = kind == u"multi" ? QStringLiteral("[\"Fiction\",\"History\"]")
                         : kind == u"choice" ? QStringLiteral("Research")
                         : kind == u"check" ? f.value(QStringLiteral("on")).toString() : QStringLiteral("Science Club");
            QVERIFY2(original.setField(0, num, val, &error), qPrintable(error));
        }
        AnnotationRecord note;
        note.id = QStringLiteral("new");
        note.type = QStringLiteral("note");
        note.page = 0;
        note.x = .94; note.y = .07; note.w = .03; note.h = .04;
        note.note = QStringLiteral("旁注");
        const auto path = qEnvironmentVariable("MOREAD_REVIEW_OUT", dir.filePath(QStringLiteral("peer.pdf")));
        QVERIFY2(original.writeCopy(path, {note}, &error), qPrintable(error));
        QVERIFY2(saved.open(path, {}, QStringLiteral("review"), &error, {note.id}), qPrintable(error));
        QVERIFY(saved.scan(0));
        QCOMPARE(saved.annotations(), entries);
        QCOMPARE(saved.associatedObjects(), original.associatedObjects());
        for (const auto &field : saved.fields()) {
            const auto f = field.toMap();
            const auto kind = f.value(QStringLiteral("kind")).toString();
            if (kind == u"multi") QCOMPARE(f.value(QStringLiteral("selected")).toStringList(),
                QStringList({QStringLiteral("Fiction"), QStringLiteral("History")}));
            if (kind == u"choice") QCOMPARE(f.value(QStringLiteral("value")).toString(), QStringLiteral("Research"));
        }
        const QRect area(15, 57, 452, 208);
        QCOMPARE(original.render(0, {500, 560}, 0, area), saved.render(0, {500, 560}, 0, area));
    }

#ifdef MOREAD_HAS_PDF_STUDIO
    void editorHistoryAndOriginalAppearances()
    {
        const auto file = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/interoperability.pdf");
        PdfStudio editor;
        QVERIFY(editor.available());
        editor.start(file, {}, 1, 0, false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(editor.active(), qPrintable(editor.message()));
        const auto initial = editor.state()[QStringLiteral("objects")].toList().size();
        editor.send({{QStringLiteral("cmd"), QStringLiteral("edit")}, {QStringLiteral("action"), QStringLiteral("addRect")},
                     {QStringLiteral("stroke"), QStringLiteral("#808088")}, {QStringLiteral("weight"), 3}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(editor.state()[QStringLiteral("objects")].toList().size(), initial + 1);
        editor.send({{QStringLiteral("cmd"), QStringLiteral("undo")}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(editor.state()[QStringLiteral("objects")].toList().size(), initial);
        editor.send({{QStringLiteral("cmd"), QStringLiteral("redo")}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY(editor.state()[QStringLiteral("changed")].toBool());
        QSignalSpy saved(&editor, &PdfStudio::saved);
        editor.save(file);
        QVERIFY(!editor.busy() && !editor.message().isEmpty());
    }
    void restoreAndFillEditedPdf()
    {
        PdfStudio editor;
        editor.start(QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/interoperability.pdf"), {}, 1, 0, false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        const auto initial = editor.state()[QStringLiteral("objects")].toList().size();
        QSignalSpy saved(&editor, &PdfStudio::saved);
        editor.send({{QStringLiteral("cmd"), QStringLiteral("edit")}, {QStringLiteral("action"), QStringLiteral("addText")},
                     {QStringLiteral("text"), QStringLiteral("Revised 2026")}, {QStringLiteral("size"), 13}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.state()[QStringLiteral("objects")].toList().size() == initial + 1, qPrintable(editor.message()));
        const auto copy = dir.filePath(QStringLiteral("对象副本.pdf"));
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(saved.size() == 1, qPrintable(editor.message()));
        PdfWorkspace check;
        QString error;
        QVERIFY2(check.open(copy, {}, QStringLiteral("new"), &error), qPrintable(error));
        QVERIFY(check.scan(0));
        QCOMPARE(check.annotations().size(), 6);
        for (auto entry : check.fields()) {
            const auto field = entry.toMap();
            const auto kind = field.value(QStringLiteral("kind")).toString();
            if (kind != u"check" && kind != u"multi") continue;
            const auto value = kind == u"multi" ? QStringLiteral("[\"Science\",\"Art\"]") : field.value(QStringLiteral("on")).toString();
            QVERIFY2(check.setField(0, field.value(QStringLiteral("number")).toInt(), value, &error), qPrintable(error));
        }
        const auto filled = qEnvironmentVariable("MOREAD_FIELDS_OUT", dir.filePath(QStringLiteral("filled-objects.pdf")));
        QVERIFY2(check.writeCopy(filled, {}, &error), qPrintable(error));
    }
    void interactiveXfaAndDocumentActions()
    {
        PdfStudio editor;
        const auto path = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/membership-xfa.pdf");
        editor.start(path, {}, 1, 0, true);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 12000);
        QVERIFY2(editor.state()[QStringLiteral("xfa")].toBool(), qPrintable(editor.message()));
        editor.send({{QStringLiteral("cmd"), QStringLiteral("click")}, {QStringLiteral("x"), .25}, {QStringLiteral("y"), .34}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY(editor.state()[QStringLiteral("textField")].toBool());
        editor.send({{QStringLiteral("cmd"), QStringLiteral("fill")}, {QStringLiteral("text"), QStringLiteral("Library member")}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.message().isEmpty(), qPrintable(editor.message()));
        const auto copy = qEnvironmentVariable("MOREAD_XFA_OUT", dir.filePath(QStringLiteral("xfa.pdf")));
        QSignalSpy saved(&editor, &PdfStudio::saved);
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(saved.size() == 1, qPrintable(editor.message()));
        editor.start(QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/checkout-js.pdf"), {}, 1, 0, true);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(editor.message().contains(QStringLiteral("Count: 87")), qPrintable(editor.message()));
        editor.send({{QStringLiteral("cmd"), QStringLiteral("click")}, {QStringLiteral("x"), .2}, {QStringLiteral("y"), .6}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY(editor.state()[QStringLiteral("textField")].toBool());
        editor.send({{QStringLiteral("cmd"), QStringLiteral("fill")}, {QStringLiteral("text"), QStringLiteral("42")}});
        QTRY_VERIFY(!editor.busy());
        const auto form = dir.filePath(QStringLiteral("calculation.pdf"));
        editor.save(form);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(saved.size() == 2, qPrintable(editor.message()));
        PdfWorkspace result;
        QString error;
        QVERIFY2(result.open(form, {}, {}, &error), qPrintable(error));
        QVERIFY(result.scan(0));
        QCOMPARE(result.fields().last().toMap().value(QStringLiteral("value")).toString(), QStringLiteral("42"));
    }
#endif

    void objectEditorFromReaderPane()
    {
#ifdef MOREAD_HAS_PDF_STUDIO
        const auto input = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/interoperability.pdf");
        const auto id = library->importFiles({input}).value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        window->resize(1370, 880);
        open(id);
        QTRY_VERIFY(reader->pdfInfo().value(QStringLiteral("scanned")).toInt() > 0);
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_3"));
        click(QStringLiteral("openPdfStudio"));
        auto *popup = window->findChild<QObject *>(QStringLiteral("pdfStudio"));
        QVERIFY(popup);
        QTRY_VERIFY_WITH_TIMEOUT(popup->property("ready").toBool(), 10000);
        QTRY_VERIFY(visual(QStringLiteral("studioPageImage")));
        auto *sheet = visual(QStringLiteral("studioPageImage"));
        QTRY_VERIFY(sheet->property("status").toInt() == 1);
        auto *session = qobject_cast<PdfStudio *>(reader->pdfStudio());
        QVERIFY(session && session->active());
        auto items = session->state().value(QStringLiteral("objects")).toList();
        QVERIFY(!items.isEmpty());
        for (const auto &object : items) {
            const auto map = object.toMap();
            if (map.value(QStringLiteral("text")).toString().size() < 5) continue;
            const auto point = sheet->mapToScene(QPointF(sheet->width() * (map.value(QStringLiteral("x")).toDouble() + .5 * map.value(QStringLiteral("w")).toDouble()),
                                                          sheet->height() * (map.value(QStringLiteral("y")).toDouble() + .5 * map.value(QStringLiteral("h")).toDouble())));
            QTest::mouseClick(window, Qt::LeftButton, {}, point.toPoint());
            break;
        }
        QTRY_VERIFY(popup->property("picked").toInt() >= 0);
        const auto output = qEnvironmentVariable("MOREAD_STUDIO_DEMO");
        if (!output.isEmpty()) {
            QTest::qWait(120);
            QVERIFY(window->grabWindow().save(output));
        }
        key(Qt::Key_Escape);
        QTRY_VERIFY(!session->active());
        key(Qt::Key_Escape);
        QVERIFY(reader->hasBook());
#else
        QSKIP("Optional PDF editor unavailable");
#endif
    }

    void layersAndRotatedTile()
    {
        PdfWorkspace pdf;
        QString error;
        QVERIFY2(pdf.open(path, {}, QStringLiteral("paper"), &error), qPrintable(error));
        QCOMPARE(pdf.layers().size(), 1);
        QCOMPARE(pdf.properties().value(QStringLiteral("Author")).toString(), QStringLiteral("Independent Author"));
        QVERIFY(pdf.objects(0).size() > 1);
        const auto tile = pdf.render(0, {1600, 2400}, 90, {300, 410, 200, 200});
        QCOMPARE(tile.size(), QSize(200, 200));
        QVERIFY(tile.pixelColor(70, 90).green() < 45);
        QVERIFY(pdf.setLayer(0, false));
        const auto hidden = pdf.render(0, {300, 200}, 0, {40, 130, 45, 37});
        QCOMPARE(hidden.pixelColor(13, 14), QColor(Qt::white));
    }

    void portableReviewAndForm()
    {
        open(QStringLiteral("paper"));
        QCOMPARE(reader->embeddedNotes().size(), 1);
        QCOMPARE(reader->embeddedNotes().first().toMap().value(QStringLiteral("author")).toString(), QStringLiteral("Ada"));
        QCOMPARE(reader->pdfFields().size(), 1);
        QVERIFY(reader->setPdfField(0, 7, QStringLiteral("Typesetting")));
        const auto dest = dir.filePath(QStringLiteral("导出.pdf"));
        QSignalSpy notices(reader.get(), &ReaderEngine::notice);
        const auto saved = reader->savePdf(dest, false);
        QVERIFY2(!saved.isEmpty(), notices.isEmpty() ? "save failed" : qPrintable(notices.last().at(0).toString()));
        PdfWorkspace other;
        QString error;
        QVERIFY2(other.open(saved, {}, QStringLiteral("new-book"), &error), qPrintable(error));
        QCOMPARE(other.annotations().size(), 6);
        QCOMPARE(other.fields().first().toMap().value(QStringLiteral("value")).toString(), QStringLiteral("Typesetting"));
        QStringList types, notes;
        for (const auto &v : other.annotations()) {
            types.append(v.toMap().value(QStringLiteral("type")).toString());
            notes.append(v.toMap().value(QStringLiteral("note")).toString());
        }
        for (auto kind : {"Ink", "Highlight", "Text", "Underline", "Square"})
            QVERIFY2(types.contains(QString::fromLatin1(kind)), kind);
        QVERIFY(notes.contains(QStringLiteral("本地笔记 · αβ")));
        QVERIFY(notes.contains(QStringLiteral("Peer note")));
        QPdfDocument pdf;
        QCOMPARE(pdf.load(saved), QPdfDocument::Error::None);
        QVERIFY(pdf.getAllText(0).text().contains(QStringLiteral("Open PDF")));
        QPdfDocumentRenderOptions opts;
        opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
        const auto image = pdf.render(0, {600, 400}, opts);
        bool hasYellow = false;
        for (int x = 70; x < 280; ++x) {
            const auto c = image.pixelColor(x, 47);
            if (c.alpha() > 0 && c.red() > c.blue() + 26) hasYellow = true;
        }
        QVERIFY(hasYellow);
    }

    void formPanelAndCloseGuard()
    {
        open(QStringLiteral("paper"));
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_1"));
        click(QStringLiteral("editPdfField_0"));
        key(Qt::Key_A, Qt::ControlModifier);
        type(QStringLiteral("Seminar"));
        click(QStringLiteral("applyPdfForm"));
        QVERIFY(reader->pdfInfo().value(QStringLiteral("changed")).toBool());
        QCOMPARE(reader->pdfFields().first().toMap().value(QStringLiteral("value")).toString(), QStringLiteral("Seminar"));
        key(Qt::Key_Escape);
        QTest::qWait(80);
        key(Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(visual(QStringLiteral("discardFormEdits")), 1300);
        QVERIFY(reader->hasBook());
        click(QStringLiteral("discardFormEdits"));
        QTRY_VERIFY(!reader->hasBook());
    }

    void directFieldAndEmbeddedExcerpt()
    {
        BookRecord book;
        book.id = book.title = QStringLiteral("markup");
        book.format = QStringLiteral("pdf");
        book.formatLabel = QStringLiteral("PDF");
        book.fileName = dir.filePath(QStringLiteral("markup.pdf"));
        book.linkMode = true;
        book.coverName = QStringLiteral("paper.png");
        QVERIFY(writePaper(book.fileName, "reading", true));
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        open(book.id);
        auto *stage = visual(QStringLiteral("readingStage"));
        QVERIFY(stage);
        QTRY_COMPARE(reader->embeddedNotes().size(), 1);
        const auto area = stage->boundingRect().adjusted(26, 18, -26, -20);
        const auto scale = qMin(area.width() / 300, area.height() / 200);
        auto tap = [&](QPointF p) {
            const auto pt = stage->mapToScene(area.center() + (p - QPointF(150, 100)) * scale);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, pt.toPoint());
        };
        tap(QPointF(90, 32));
        QTRY_VERIFY_WITH_TIMEOUT(visual(QStringLiteral("pdfItemDetailsText")), 1000);
        const auto body = visual(QStringLiteral("pdfItemDetailsText"))->property("text").toString();
        QVERIFY2(body.contains(QStringLiteral("Open PDF")), qPrintable(body));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("pdfItemDetailsText")));
        tap(QPointF(89, 84));
        QTRY_VERIFY_WITH_TIMEOUT(visual(QStringLiteral("pdfFormInput")), 1000);
        QCOMPARE(visual(QStringLiteral("pdfFormInput"))->property("text").toString(), QStringLiteral("Draft"));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("pdfFormInput")));
        QFile report(reader->exportAnnotations(QStringLiteral("pdf-json")));
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(report.readAll()).object().value(QStringLiteral("annotations")).toArray();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value(QStringLiteral("author")).toString(), QStringLiteral("Ada"));
        QCOMPARE(rows.first().toObject().value(QStringLiteral("rects")).toArray().size(), 1);
        QVERIFY(rows.first().toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("Open PDF")));
    }

    void orphanReviewAndQueuedRaster()
    {
        BookRecord orphan;
        orphan.id = QStringLiteral("previous-library");
        orphan.title = QStringLiteral("带外部批注的图书");
        orphan.format = QStringLiteral("pdf");
        orphan.formatLabel = QStringLiteral("PDF");
        orphan.fileName = dir.filePath(QStringLiteral("legacy.pdf"));
        orphan.linkMode = true;
        QVERIFY(writePaper(orphan.fileName, "MoRead/previous-library/older"));
        QVERIFY(LibraryStore::saveRecords({orphan}));
        library->refresh();
        window->resize(866, 578);
        open(orphan.id);
        QCOMPARE(reader->embeddedNotes().size(), 1);
        for (int i = 0; i < 9; ++i) reader->zoomIn();
        QSignalSpy updates(reader.get(), &ReaderEngine::presentationChanged);
        QTRY_VERIFY_WITH_TIMEOUT(updates.size() >= 1, 2000);
        // Change the visible region while high resolution tiles are in flight
        // and commit immediately. No worker should keep the old PDF open.
        reader->panBy(-135, 85);
        QVERIFY(reader->selectPageRange(0, 0, 4));
        const auto id = reader->addAnnotationFromSelection(QStringLiteral("note"), QStringLiteral("green"), QStringLiteral("本地补充"));
        QVERIFY(!id.isEmpty());
        QSignalSpy notices(reader.get(), &ReaderEngine::notice);
        const auto result = reader->savePdf({}, true);
        QVERIFY2(!result.isEmpty(), notices.isEmpty() ? "save failed" : qPrintable(notices.last().at(0).toString()));
        QCOMPARE(reader->embeddedNotes().size(), 1);
        QCOMPARE(reader->embeddedNotes().first().toMap().value(QStringLiteral("note")).toString(), QStringLiteral("Peer note"));
        reader->removeAnnotation(id);
        QVERIFY(LibraryStore::managedPdfIds(orphan.id).contains(id));
        QVERIFY(!LibraryStore::managedPdfIds(orphan.id).contains(QStringLiteral("older")));
    }

    void atomicSaveEditAndRemove()
    {
        open(QStringLiteral("paper"));
        QSignalSpy notices(reader.get(), &ReaderEngine::notice);
        QVERIFY(reader->savePdf(path, false).isEmpty());
        const auto result = reader->savePdf({}, true);
        QVERIFY2(!result.isEmpty(), notices.isEmpty() ? "write failed" : qPrintable(notices.last().at(0).toString()));
        QCOMPARE(reader->embeddedNotes().size(), 1);
        QVERIFY(reader->updateAnnotationNote(QStringLiteral("note"), QStringLiteral("改写后的批注")));
        reader->removeAnnotation(QStringLiteral("underline"));
        const auto revised = reader->savePdf({}, true);
        QVERIFY(!revised.isEmpty());
        PdfWorkspace other;
        QString error;
        QVERIFY2(other.open(revised, {}, QStringLiteral("other-reader"), &error), qPrintable(error));
        QCOMPARE(other.annotations().size(), 5);
        QStringList notes;
        for (const auto &item : other.annotations()) notes.append(item.toMap().value(QStringLiteral("note")).toString());
        QVERIFY(notes.contains(QStringLiteral("改写后的批注")));
        QVERIFY(notes.contains(QStringLiteral("Peer note")));
        QCOMPARE(reader->totalPages(), 1);
    }
};
QTEST_MAIN(PdfTests)
#include "test_pdf.moc"
