#include "ReaderWindowFixture.h"
#include "core/PdfWorkspace.h"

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
