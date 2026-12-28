#include "core/OcrService.h"
#include "core/PdfSignature.h"
#include "core/PdfTrust.h"
#include "core/PdfTimestampProtocol.h"
#include "ReaderWindowFixture.h"
#include "core/PdfWorkspace.h"
#include "core/PdfStudio.h"
#include "core/PdfOrganizer.h"
#include "core/PdfProtocol.h"
#include "core/PdfSandbox.h"
#include "core/ReadChannel.h"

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
    void recipientProbeDeclinesOrdinaryPaperAndExtraction()
    {
        if (!QFileInfo::exists(QCoreApplication::applicationDirPath()+QStringLiteral("/document/runtime/recipient_reader.py")))
            QSKIP("Requires the page-only Windows document runtime");
        mread::ReadChannel screen;
        const auto metadata=screen.startRecipient(path);
        QVERIFY(metadata.isEmpty());
        QVERIFY(screen.healthy());
        const auto text=screen.call({{QStringLiteral("cmd"),QStringLiteral("text")},{QStringLiteral("page"),0}});
        QVERIFY(text.isEmpty());
        QVERIFY(screen.healthy());
        // An unrelated file cannot be granted as a recipient credential.
        PdfReadSession rejected;
        QVERIFY(!rejected.openRecipient(path,dir.filePath(QStringLiteral("paper.png")),{},{}));
        QVERIFY(!rejected.available() && !rejected.recipientOnly() && !rejected.indexable());
        QCOMPARE(rejected.pageCount(),0);
    }
    void isolatedReportRejectsOrdinaryField()
    {
        if (!mread::PdfSignature::available()) QSKIP("Requires the native Windows PDF reader");
        // Object 7 is an ordinary text field. This must stop before any certificate processing.
        const auto result = mread::PdfSignature::inspect(path, {}, -1, 7);
        QVERIFY(!result.value(QStringLiteral("verified"), true).toBool());
        QCOMPARE(result.value(QStringLiteral("detail")).toString(), QStringLiteral("对象不是签名字段"));
    }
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
        PdfReadSession original, saved;
        QString error;
        const auto source = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/interoperability.pdf");
        QCOMPARE(original.load(source, QStringLiteral("review")), QPdfDocument::Error::None);
#ifdef MOREAD_READER_SANDBOX
        QVERIFY(original.isolated());
#endif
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
        QCOMPARE(saved.load(path, QStringLiteral("review"), {note.id}), QPdfDocument::Error::None);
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
    void sandboxWallClockLimit()
    {
        PdfSandbox sandbox;
        QProcess process;
        QString error;
        QVERIFY2(sandbox.start(process, &error, PdfSandbox::Studio, 1), qPrintable(error));
        // Keep stdin open. A worker waiting for its first command uses
        // essentially no CPU, but must still hit its wall clock deadline.
        QVERIFY(process.waitForFinished(4000));
        QCOMPARE(process.exitCode(), PdfSandbox::deadlineExit);
    }

    void pdfSandboxHandshake()
    {
        PdfSandbox sandbox;
        QProcess process;
        QString error;
        QVERIFY2(sandbox.start(process, &error), qPrintable(error));
        // A path instead of a broker-issued handle must end the channel
        // before a document is opened. No application environment is passed.
        QVERIFY(!process.processEnvironment().contains(QStringLiteral("MOREAD_DATA_DIR")));
        process.write("{\"id\":1,\"cmd\":\"open\",\"source\":\"test.pdf\"}\n");
        process.closeWriteChannel();
        QVERIFY(process.waitForFinished(5000));
        QVERIFY2(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
                 qPrintable(QString::number(quint32(process.exitCode()), 16) + QString::fromLocal8Bit(process.readAllStandardError())));
        QVERIFY(process.readAllStandardOutput().isEmpty());
    }

    void restrictedPdfSession()
    {
        using namespace mread::pdfipc;
        using namespace Qt::StringLiterals;
        QVERIFY(plane({{u"w"_s,2},{u"h"_s,1},{u"data"_s,u"AAAAAAAAAAA="_s}}));
        QVERIFY(!plane({{u"w"_s,1801},{u"h"_s,1},{u"data"_s,u"AAAA"_s}}));
        QVERIFY(!plane({{u"w"_s,2},{u"h"_s,1},{u"data"_s,u"AAAA"_s}}));
        QVERIFY(!plane({{u"w"_s,1},{u"h"_s,1},{u"data"_s,u"AAAAAAAA"_s},{u"url"_s,path}}));
        QJsonObject start{{QStringLiteral("cmd"), QStringLiteral("open")}, {QStringLiteral("id"), 1},
                          {QStringLiteral("input"), 1234}, {QStringLiteral("page"), 0},
                          {QStringLiteral("password"), QString()}, {QStringLiteral("trusted"), false}};
        QVERIFY(request(start));
        start.insert(QStringLiteral("source"), path);
        QVERIFY(!request(start));
        QVERIFY(!request({{QStringLiteral("cmd"), QStringLiteral("save")}, {QStringLiteral("id"), 2},
                          {QStringLiteral("path"), path}}));
        QVERIFY(!request({{QStringLiteral("cmd"), QStringLiteral("click")}, {QStringLiteral("id"), 2},
                          {QStringLiteral("x"), 9.0}, {QStringLiteral("y"), 0}}));
        PdfStudio editor;
        editor.start(path, {}, 1, 0, false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(editor.active() && !editor.state().isEmpty(), qPrintable(editor.message()));
        const auto image = dir.filePath(QStringLiteral("素材.png"));
        QImage picture(40, 30, QImage::Format_RGB32);
        picture.fill(Qt::darkGreen);
        QVERIFY(picture.save(image));
        const auto before = editor.state().value(QStringLiteral("objects")).toList().size();
        editor.send({{QStringLiteral("cmd"), QStringLiteral("edit")}, {QStringLiteral("action"), QStringLiteral("addImage")},
                     {QStringLiteral("file"), image}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.state().value(QStringLiteral("objects")).toList().size() == before + 1,
                 qPrintable(editor.message()));
        QVERIFY(QFile::remove(image));
        editor.send({{QStringLiteral("cmd"), QStringLiteral("undo")}});
        QTRY_VERIFY(!editor.busy());
        editor.send({{QStringLiteral("cmd"), QStringLiteral("redo")}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(editor.state().value(QStringLiteral("objects")).toList().size(), before + 1);
    }

    void styledWordGapsAndIndependentFooter()
    {
        using namespace Qt::StringLiterals;
        const auto source=dir.filePath(u"ledger.pdf"_s);
        const QByteArray column="BT /A 12 Tf 18 114 Td (East) Tj ET\n"
                                "0 0.3 0.4 rg BT /B 13 Tf 55 114 Td (pier) Tj ET\n"
                                "0 0 0 rg BT /A 12 Tf 18 22 Td (Log) Tj ET\n";
        const QByteArray footer="BT /A 9 Tf 25 5 Td (Page footer) Tj ET\n";
        const auto stream=[](const QByteArray &body) {
            return "<< /Length "+QByteArray::number(body.size())+" >>\nstream\n"+body+"endstream";
        };
        const QByteArray page="<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 144] "
           "/Resources << /Font << /A 6 0 R /B 7 0 R >> >> /Contents ";
        const QList<QByteArray> objects{
            "<< /Type /Catalog /Pages 2 0 R >>","<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
            page+"8 0 R >>",page+"9 0 R >>",page+"10 0 R >>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Courier-Bold >>",
            stream(column),stream(footer),stream("0.7 g 219 56 14 35 re f\n")};
        QByteArray data("%PDF-1.6\n"),xref("xref\n0 11\n0000000000 65535 f \n");
        int i=0;
        for (const auto &item:objects) {
            xref+=QByteArray::number(data.size()).rightJustified(10,'0')+" 00000 n \n";
            data+=QByteArray::number(++i)+" 0 obj\n"+item+"\nendobj\n";
        }
        data+=xref+"trailer\n<< /Size 11 /Root 1 0 R >>\nstartxref\n"+QByteArray::number(data.size())+"\n%%EOF\n";
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data),data.size());
        file.close();
        PdfStudio editor;
        editor.start(source,{},3,0,false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        const auto rows=[&]{return editor.state()[u"objects"_s].toList();};
        QVERIFY2(rows().size()==3,qPrintable(editor.message()));
        editor.send({{u"cmd"_s,u"edit"_s},{u"action"_s,u"paragraph"_s},{u"index"_s,0},
                     {u"lines"_s,2},{u"width"_s,175},{u"leading"_s,125},{u"preserveRuns"_s,true},
                     {u"align"_s,2},{u"text"_s,u"North\nbreakwater"_s}});
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        QVERIFY2(editor.message().isEmpty(),qPrintable(editor.message()));
        QCOMPARE(rows().first().toMap().value(u"text"_s).toString(),u"North"_s);
        QCOMPARE(rows().at(1).toMap().value(u"text"_s).toString(),u"breakwater"_s);
        QVERIFY(rows().at(1).toMap().value(u"font"_s).toString().contains(u"Courier"));
        QVERIFY(rows().at(1).toMap().value(u"color"_s)!=rows().first().toMap().value(u"color"_s));
        editor.send({{u"cmd"_s,u"edit"_s},{u"action"_s,u"paragraph"_s},{u"index"_s,2},
                     {u"lines"_s,1},{u"width"_s,151},{u"leading"_s,175},{u"extraPages"_s,2},
                     {u"pageMargin"_s,18},{u"continueNext"_s,true},
                     {u"text"_s,u"Log\nMon\nTue\nWed\nThu\nFri\nSat\nSun\nSummary"_s}});
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        QVERIFY2(editor.message().isEmpty(),qPrintable(editor.message()));
        const auto copy=dir.filePath(u"weekly-log.pdf"_s);
        QSignalSpy saved(&editor,&PdfStudio::saved);
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),15000);
        QVERIFY2(saved.size()==1,qPrintable(editor.message()));
        QPdfDocument result;
        QCOMPARE(result.load(copy),QPdfDocument::Error::None);
        QVERIFY(result.getAllText(1).text().contains(u"Page footer"));
        QVERIFY(result.getAllText(1).text().contains(u"Wed"));
        QVERIFY(result.getAllText(2).text().contains(u"Summary"));
        const auto drawing=result.render(2,{240,144});
        QVERIFY(drawing.pixelColor(225,68).red()<210);
    }

    void fourPageStyledContinuation()
    {
        using namespace Qt::StringLiterals;
        const auto source=dir.filePath(u"tide-sheets.pdf"_s);
        const QByteArray stream="BT /F1 14 Tf 20 18 Td (Bay) Tj ET\n"
                                "0.8 0.2 0 rg BT /F2 16 Tf 50 18 Td (charts) Tj ET\n";
        const QByteArray page="<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 178] "
            "/Resources << /Font << /F1 7 0 R /F2 8 0 R >> >> ";
        const QList<QByteArray> objects{
            "<< /Type /Catalog /Pages 2 0 R >>","<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R] /Count 4 >>",
            page+"/Contents 9 0 R >>",page+">>",page+">>",page+">>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >>",
            "<< /Length "+QByteArray::number(stream.size())+" >>\nstream\n"+stream+"endstream"};
        QByteArray data("%PDF-1.7\n"),xref("xref\n0 10\n0000000000 65535 f \n");
        int i=0;
        for (const auto &item:objects) {
            xref+=QByteArray::number(data.size()).rightJustified(10,'0')+" 00000 n \n";
            data+=QByteArray::number(++i)+" 0 obj\n"+item+"\nendobj\n";
        }
        data+=xref+"trailer\n<< /Size 10 /Root 1 0 R >>\nstartxref\n"+QByteArray::number(data.size())+"\n%%EOF\n";
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data),data.size());
        file.close();
        PdfStudio editor;
        editor.start(source,{},4,0,false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        const auto rows=[&]{return editor.state()[u"objects"_s].toList();};
        QVERIFY2(rows().size()==2,qPrintable(editor.message()));
        const auto blue=rows().first().toMap(), amber=rows().last().toMap();
        QVERIFY(blue.value(u"color"_s)!=amber.value(u"color"_s));
        QStringList labels;
        for (int index=1;index<=14;++index) labels<<u"WindAtlas%1"_s.arg(index,4,10,QChar(u'0'));
        const QVariantMap args{{u"cmd"_s,u"edit"_s},{u"action"_s,u"paragraph"_s},{u"index"_s,0},
                            {u"lines"_s,2},{u"width"_s,160},{u"leading"_s,130},{u"preserveRuns"_s,true},
                            {u"extraPages"_s,3},{u"pageMargin"_s,24},{u"continueNext"_s,true},
                            {u"text"_s,u"TIDE\n"_s+labels.join(u' ')}};
        editor.send(args);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),15000);
        QVERIFY2(editor.message().isEmpty(),qPrintable(editor.message()));
        QCOMPARE(rows().first().toMap().value(u"text"_s).toString(),u"TIDE"_s);
        QCOMPARE(rows().first().toMap().value(u"font"_s),blue.value(u"font"_s));
        editor.send({{u"cmd"_s,u"page"_s},{u"page"_s,3}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(!rows().isEmpty(),qPrintable(editor.message()));
        const auto end=rows().last().toMap();
        QCOMPARE(end.value(u"text"_s).toString(),labels.last());
        for (const auto &k:{u"font"_s,u"size"_s,u"color"_s}) QCOMPARE(end.value(k),amber.value(k));
        const auto copy=dir.filePath(u"tides-edited.pdf"_s);
        QSignalSpy saved(&editor,&PdfStudio::saved);
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),15000);
        QVERIFY2(saved.size()==1,qPrintable(editor.message()));
        QPdfDocument result;
        QCOMPARE(result.load(copy),QPdfDocument::Error::None);
        QCOMPARE(result.pageCount(),4);
        QString text;
        for (int j=0;j<4;++j) text+=result.getAllText(j).text();
        for (const auto &label:labels) QCOMPARE(text.count(label),1);
        QVERIFY(!text.contains(u"charts"));
    }

    void mixedFontAndPageContinuation()
    {
        using namespace Qt::StringLiterals;
        const auto faces=QDir(qEnvironmentVariable("WINDIR")).filePath(u"Fonts/arial.ttf"_s);
        if (!QFileInfo::exists(faces)) QSKIP("Needs an editable TrueType font");
        const auto source=dir.filePath(u"two-pages.pdf"_s);
        const QByteArray body="BT /F1 14 Tf 24 26 Td (West) Tj ET\nBT /F2 14 Tf 58 26 Td (shore) Tj ET\n";
        const QByteArray other="BT /F1 12 Tf 30 82 Td (Do not overwrite.) Tj ET\n";
        const auto page=[](int n) {
            return "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Resources << /Font << /F1 5 0 R /F2 6 0 R >> >> /Contents "
                   +QByteArray::number(n)+" 0 R >>";
        };
        const auto stream=[](const QByteArray &v) {
            return "<< /Length "+QByteArray::number(v.size())+" >>\nstream\n"+v+"endstream";
        };
        const QList<QByteArray> objects{
            "<< /Type /Catalog /Pages 2 0 R >>","<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
            page(7),page(8),"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >>",stream(body),stream(other)};
        QByteArray data("%PDF-1.6\n"),xref("xref\n0 9\n0000000000 65535 f \n");
        int i=0;
        for (const auto &item:objects) {
            xref+=QByteArray::number(data.size()).rightJustified(10,'0')+" 00000 n \n";
            data+=QByteArray::number(++i)+" 0 obj\n"+item+"\nendobj\n";
        }
        data+=xref+"trailer\n<< /Size 9 /Root 1 0 R >>\nstartxref\n"+QByteArray::number(data.size())+"\n%%EOF\n";
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data),data.size());
        file.close();
        PdfStudio editor;
        editor.start(source,{},2,0,false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        const auto rows=[&]{return editor.state()[u"objects"_s].toList();};
        QVERIFY2(rows().size()==2,qPrintable(editor.message()));
        QVariantMap args{{u"cmd"_s,u"edit"_s},{u"action"_s,u"paragraph"_s},{u"index"_s,0},
                         {u"lines"_s,2},{u"width"_s,238},{u"leading"_s,140},{u"size"_s,15},
                         {u"indent"_s,12},{u"align"_s,1},{u"continueNext"_s,true},
                         {u"text"_s,u"Estuary Δ\nSecond line\nThird line"_s}};
        editor.send(args);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.message().contains(u"多种字体"),qPrintable(editor.message()));
        QVERIFY(!editor.state()[u"changed"_s].toBool());
        args[u"fontFile"_s]=faces;
        args[u"align"_s]=0;
        args[u"text"_s]=u"First\nSecond\nThird\nFourth\nFifth\nSixth line"_s;
        editor.send(args);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.message().contains(u"占用接排区域"),qPrintable(editor.message()));
        QCOMPARE(rows().size(),2);
        args[u"text"_s]=u"Estuary Δ\nSecond line\nThird line"_s;
        args[u"align"_s]=1;
        editor.send(args);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.message().isEmpty(),qPrintable(editor.message()));
        QVERIFY(rows().size()>=1);
        const auto r=rows().first().toMap();
        QCOMPARE(r[u"text"_s].toString().replace(QChar(0xa0),u' '),u"Estuary Δ"_s);
        QVERIFY(std::abs((r[u"x"_s].toDouble()+r[u"w"_s].toDouble()*.5)*300-149)<2);
        editor.send({{u"cmd"_s,u"page"_s},{u"page"_s,1}});
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(rows().last().toMap()[u"text"_s].toString().replace(QChar(0xa0),u' ')==u"Third line",qPrintable(editor.message()));
        editor.send({{u"cmd"_s,u"undo"_s}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(rows().first().toMap()[u"text"_s].toString(),u"West"_s);
        editor.send({{u"cmd"_s,u"redo"_s}});
        QTRY_VERIFY(!editor.busy());
        const auto copy=dir.filePath(u"continued.pdf"_s);
        QSignalSpy saved(&editor,&PdfStudio::saved);
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(),10000);
        QVERIFY2(saved.size()==1,qPrintable(editor.message()));
        QPdfDocument result;
        QCOMPARE(result.load(copy),QPdfDocument::Error::None);
        QCOMPARE(result.pageCount(),2);
        QVERIFY(result.getAllText(0).text().replace(QChar(0xa0),u' ').contains(u"Estuary Δ"));
        const auto p2=result.getAllText(1).text().replace(QChar(0xa0),u' ');
        QVERIFY(p2.contains(u"Third line") && p2.contains(u"Do not overwrite."));
    }

    void paragraphReflowAndRollback()
    {
        PdfStudio editor;
        editor.start(path, {}, 1, 0, false);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        auto rows = [&] { return editor.state()[QStringLiteral("objects")].toList(); };
        const int count = int(rows().size());
        QVERIFY2(count >= 2, qPrintable(editor.message()));
        QVariantMap request{{QStringLiteral("cmd"),QStringLiteral("edit")},
                            {QStringLiteral("action"),QStringLiteral("paragraph")},
                            {QStringLiteral("index"),0},{QStringLiteral("lines"),1},
                            {QStringLiteral("width"),250},{QStringLiteral("leading"),120},
                            {QStringLiteral("text"),QStringLiteral("First line\nSecond line\nThird line")}};
        editor.send(request);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(editor.message().contains(QStringLiteral("重叠")), qPrintable(editor.message()));
        QVERIFY(!editor.state()[QStringLiteral("canUndo")].toBool());
        request[QStringLiteral("width")] = 95;
        request[QStringLiteral("text")] = QStringLiteral("Coastal birds and trees");
        editor.send(request);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(rows().size() == count + 1, qPrintable(editor.message()));
        QCOMPARE(rows().at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Coastal birds"));
        QCOMPARE(rows().at(1).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("and trees"));
        request[QStringLiteral("lines")] = 2;
        request[QStringLiteral("width")] = 210;
        request[QStringLiteral("text")] = QStringLiteral("Wetland survey");
        editor.send(request);
        QTRY_VERIFY(!editor.busy());
        QVERIFY2(rows().size() == count, qPrintable(editor.message()));
        editor.send({{QStringLiteral("cmd"), QStringLiteral("undo")}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(rows().size(), count + 1);
        editor.send({{QStringLiteral("cmd"), QStringLiteral("redo")}});
        QTRY_VERIFY(!editor.busy());
        QCOMPARE(rows().size(), count);
        QSignalSpy saved(&editor, &PdfStudio::saved);
        const auto copy = dir.filePath(QStringLiteral("reflowed.pdf"));
        editor.save(copy);
        QTRY_VERIFY_WITH_TIMEOUT(!editor.busy(), 10000);
        QVERIFY2(saved.size() == 1, qPrintable(editor.message()));
        QPdfDocument doc;
        QCOMPARE(doc.load(copy), QPdfDocument::Error::None);
        const auto text = doc.getAllText(0).text();
        QVERIFY(text.contains(QStringLiteral("Wetland survey")));
        QVERIFY(!text.contains(QStringLiteral("Coastal")) && !text.contains(QStringLiteral("Open PDF")));
    }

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

    void structuredOcrFromReader()
    {
        if (!library->ocrService()->available()) QSKIP("OCR not installed");
        WordLayer page;
        page.text = QStringLiteral("Reviewed sample");
        page.spans = {{0,15,QRectF(.1,.1,.6,.2)}};
        page.corrected = true;
        const auto id = QStringLiteral("paper");
        QVERIFY(LibraryStore::storeOcr(id,LibraryStore::ocrRevision(path),0,page));
        window->resize(1260,760);
        open(id);
        QTRY_COMPARE(reader->ocrCount(),1);
        click(QStringLiteral("ocrButton"));
        QTRY_VERIFY(visual(QStringLiteral("ocrStructuredCopy")));
        const auto target = dir.filePath(QStringLiteral("论文 导出.html"));
        QSignalSpy created(library.get(), &LibraryModel::fileCreated);
        QVERIFY(reader->exportStructuredOcr(QUrl::fromLocalFile(target).toString()));
        QVERIFY(reader->exportingOcr());
        QVERIFY(!reader->exportStructuredOcr(target));
        QTRY_VERIFY(!reader->exportingOcr());
        QCOMPARE(created.size(),1);
        QCOMPARE(created.first().last().toString(),target);
        QFile output(target);
        QVERIFY(output.open(QFile::ReadOnly));
        QVERIFY(output.readAll().contains("Reviewed sample"));
        key(Qt::Key_Escape);
        QVERIFY(LibraryStore::clearOcr(id));
    }

    void archiveTrustFromReader()
    {
        auto *trust = qobject_cast<PdfTrust *>(reader->pdfTrust());
        QVERIFY(trust);
        if (!trust->available()) QSKIP("Optional document runtime unavailable");
        window->resize(1160, 770);
        open(QStringLiteral("paper"));
        QTRY_VERIFY(reader->pdfInfo().value(QStringLiteral("available")).toBool());
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_4"));
        click(QStringLiteral("openPdfTrust"));
        click(QStringLiteral("runPdfTrust"));
        QVERIFY(!trust->verify({})); // Only one pending command.
        QTRY_VERIFY_WITH_TIMEOUT(!trust->busy(), 25000);
        const auto report = trust->report();
        QVERIFY2(!report.isEmpty(), qPrintable(trust->message()));
        QCOMPARE(report.value(QStringLiteral("outcome")).toString(), QStringLiteral("UNSIGNED"));
        QCOMPARE(report.value(QStringLiteral("revisions")).toInt(), 1);
        QVERIFY(!report.value(QStringLiteral("lta")).toBool());
        QVERIFY(visual(QStringLiteral("trustConclusion")));
        const auto output = dir.filePath(QStringLiteral("归档检查.json"));
        QVERIFY(trust->saveReport(QUrl::fromLocalFile(output).toString()));
        QFile json(output);
        QVERIFY(json.open(QFile::ReadOnly));
        const auto data = QJsonDocument::fromJson(json.readAll()).object();
        QCOMPARE(data.value(QStringLiteral("file")).toString(), QFileInfo(path).fileName());
        QVERIFY(data.value(QStringLiteral("offline")).toBool());
        QVERIFY(!data.contains(QStringLiteral("signRoots")));
        QVERIFY(!data.contains(QStringLiteral("timeRoots")));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("runPdfTrust")));
        click(QStringLiteral("openPdfTrust"));
        click(QStringLiteral("trustRenewal"));
        QTRY_VERIFY(visual(QStringLiteral("trustEndpoint")));
        const auto tsa = QStringLiteral("https://tsa.invalid/");
        QVERIFY(visual(QStringLiteral("trustEndpoint"))->setProperty("text", tsa));
        QVERIFY(!trust->renew(path, tsa, {}, {})); // Original must never be the target.
        QVERIFY(!trust->busy());
        QVERIFY(!trust->message().isEmpty());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("trustEndpoint")));
    }

    void offlineOcspRefusalFromPanel()
    {
        auto *trust = qobject_cast<PdfTrust *>(reader->pdfTrust());
        if (!trust || !trust->available()) QSKIP("Optional document runtime unavailable");
        // A protocol status alone cannot supply evidence. The worker must
        // reject this before attempting to validate any signed content.
        QFile response(dir.filePath(QStringLiteral("try-later.ocsp")));
        QVERIFY(response.open(QIODevice::WriteOnly));
        QCOMPARE(response.write(QByteArray::fromHex("30030a0103")), 5);
        response.close();
        open(QStringLiteral("paper"));
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_4"));
        click(QStringLiteral("openPdfTrust"));
        auto *popup = window->findChild<QObject *>(QStringLiteral("pdfTrustPanel"));
        QVERIFY(popup && !popup->property("renewal").toBool());
        QVERIFY(!visual(QStringLiteral("trustEndpoint")));
        auto files = qml->newArray(1);
        files.setProperty(0, QUrl::fromLocalFile(response.fileName()).toString());
        QVERIFY(popup->setProperty("ocsps", QVariant::fromValue(files)));
        QQmlExpression hint(qml->rootContext(),popup,QStringLiteral("reason('REVOCATION_OUT_OF_BOUNDS_NO_POE')"));
        QVERIFY(hint.evaluate().toString().contains(QStringLiteral("OCSP")));
        QQmlExpression result(qml->rootContext(),popup,QStringLiteral("describe('SUPPLEMENTED')"));
        QVERIFY(result.evaluate().toString().contains(QStringLiteral("外部材料")));
        click(QStringLiteral("runPdfTrust"));
        QTRY_VERIFY_WITH_TIMEOUT(!trust->busy(), 25000);
        QVERIFY2(trust->message().contains(QStringLiteral("OCSP")), qPrintable(trust->message()));
        QVERIFY(trust->report().isEmpty());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("runPdfTrust")));
    }

    void archiveMaterialAndCancellation()
    {
        auto *trust = qobject_cast<PdfTrust *>(reader->pdfTrust());
        QVERIFY(trust);
        if (!trust->available()) QSKIP("Optional document runtime unavailable");
        open(QStringLiteral("paper"));
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_4"));
        click(QStringLiteral("openPdfTrust"));
        click(QStringLiteral("trustRenewal"));
        QTRY_VERIFY(visual(QStringLiteral("trustEndpoint")));
        const auto target = dir.filePath(QStringLiteral("unchanged.pdf"));
        QFile old(target);
        QVERIFY(old.open(QFile::WriteOnly));
        old.write("Existing output");
        old.close();
        QFile invalid(dir.filePath(QStringLiteral("not-a-ca.pem")));
        QVERIFY(invalid.open(QFile::WriteOnly));
        invalid.write("-----BEGIN OTHER-----\nAQID\n-----END OTHER-----\n");
        invalid.close();
        // An unrecognised PEM label is rejected before the certificate
        // loader or network can be used, even on a renewal request.
        QVERIFY(trust->renew(target, QStringLiteral("https://tsa.invalid/"), invalid.fileName(), {}));
        QTRY_VERIFY_WITH_TIMEOUT(!trust->busy(), 20000);
        QVERIFY2(trust->message().contains(QStringLiteral("Unexpected PEM type")), qPrintable(trust->message()));
        QVERIFY(trust->report().isEmpty());
        QVERIFY(trust->verify({}));
        trust->cancel();
        QTRY_VERIFY_WITH_TIMEOUT(!trust->busy(), 10000);
        QVERIFY(trust->report().isEmpty());
        QVERIFY(old.open(QFile::ReadOnly));
        QCOMPARE(old.readAll(), "Existing output");
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("trustEndpoint")));
        QVERIFY(trust->message().isEmpty());
    }

    void timestampWireStructures()
    {
        // Inert ASN.1 fixtures only. No signing or validation of a document.
        QByteArray arbitrary(48, 'A'), nonce(16, 'N');
        const auto query = pades::request(arbitrary + nonce);
        const auto issuer = QByteArray::fromHex("300e310c300a06035504030c03434131");
        const auto ess = pades::certReference(arbitrary, issuer, QByteArray::fromHex("0180"));
        QVERIFY(!query.isEmpty() && !ess.isEmpty());
        QVERIFY(pades::request(arbitrary).isEmpty());
        QVERIFY(pades::request(arbitrary + QByteArray(16, char(255))).isEmpty());
        const auto runtime = QCoreApplication::applicationDirPath() + QStringLiteral("/document/runtime/python.exe");
        if (!QFileInfo::exists(runtime)) QSKIP("Optional document runtime unavailable");
        QProcess decoder;
        decoder.start(runtime, {QStringLiteral("-I"),QStringLiteral("-B"),QStringLiteral("-c"),
            QStringLiteral("import sys; from asn1crypto import tsp\n"
                "req = tsp.TimeStampReq.load(bytes.fromhex(sys.argv[1]), strict=True)\n"
                "assert req['version'].native == 'v1' and req['cert_req'].native\n"
                "assert req['nonce'].native == int.from_bytes(b'N'*16, 'big')\n"
                "assert req['message_imprint']['hash_algorithm']['algorithm'].native == 'sha384'\n"
                "ref = tsp.SigningCertificateV2.load(bytes.fromhex(sys.argv[2]), strict=True)['certs'][0]\n"
                "assert ref['hash_algorithm']['algorithm'].native == 'sha384'\n"
                "assert ref['issuer_serial']['issuer'][0].chosen.native['common_name'] == 'CA1'\n"
                "assert ref['issuer_serial']['serial_number'].native == 32769\n"),
            QString::fromLatin1(query.toHex()),QString::fromLatin1(ess.toHex())});
        QVERIFY(decoder.waitForFinished(7000));
        QVERIFY2(decoder.exitCode()==0, decoder.readAllStandardError().constData());
    }

    void signingDialogForgetsEndpoint()
    {
        if (!mread::PdfSignature::available()) QSKIP("Windows signing unavailable");
        open(QStringLiteral("paper"));
        click(QStringLiteral("pdfToolsButton"));
        click(QStringLiteral("pdfSection_4"));
        click(QStringLiteral("newPdfSignature"));
        click(QStringLiteral("timestampEndpoint"));
        auto *input = visual(QStringLiteral("timestampEndpoint"));
        QVERIFY(input);
        QVERIFY(input->setProperty("text",QStringLiteral("https://tsa.example/")));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("timestampEndpoint")));
        click(QStringLiteral("newPdfSignature"));
        QTRY_VERIFY(visual(QStringLiteral("timestampEndpoint")));
        QVERIFY(visual(QStringLiteral("timestampEndpoint"))->property("text").toString().isEmpty());
    }

    void timestampEndpointPolicy()
    {
        using mread::PdfSignature;
        QVERIFY(PdfSignature::validTsa({}));
        QVERIFY(PdfSignature::validTsa(QStringLiteral("https://tsa.example:8443/rfc3161")));
        for (auto url : {"http://tsa.example", "file:///C:/tmp", "https://user:pass@tsa.example",
                         "https://tsa.example/#fragment", "https:///missing", "https://tsa.example:0",
                         " https://tsa.example", "https://tsa.example:99999"})
            QVERIFY2(!PdfSignature::validTsa(QString::fromLatin1(url)), url);
        QVERIFY(!PdfSignature::validTsa(QStringLiteral("https://tsa.example/") + QString(2030, u'a')));
    }

    void approvalFieldsAndRevisionLimits()
    {
        // Inert structural fixtures. No signing, cryptographic checks or
        // certificate-store operations occur while opening and listing fields.
        struct Example { QByteArray ref; bool allowed, timestamp, later; };
        const QList<Example> cases{
            {"/Reference [<< /TransformMethod /FieldMDP /TransformParams << /Action /Include /Fields [] >> >>]",true,false,false},
            {"/Reference [<< /TransformMethod /FieldMDP /TransformParams << /Action /All >> >>]",false,false,false},
            {"/Reference [<< /TransformMethod /DocMDP >>]",false,false,false},
            {{},false,true,false}, {{},false,false,true}
        };
        for (int i = 0; i < cases.size(); ++i) {
            const auto sample = cases.at(i);
            const auto source = dir.filePath(QStringLiteral("approval-structure-%1.pdf").arg(i));
            const QByteArray kind = sample.timestamp ? "/Type /DocTimeStamp /SubFilter /ETSI.RFC3161" :
                                                       "/Type /Sig /SubFilter /adbe.pkcs7.detached";
            const QList<QByteArray> objects{
                "<< /Type /Catalog /Pages 2 0 R /DSS << /Certs [] >> /AcroForm << /Fields [4 0 R 6 0 R] >> >>",
                "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /Annots [4 0 R 6 0 R] >>",
                "<< /Type /Annot /Subtype /Widget /FT /Sig /T (Previous) /Rect [20 20 110 70] /V 5 0 R /P 3 0 R >>",
                "<< " + kind + " /ByteRange [0 AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC] /Contents <3006020101020101> " + sample.ref + " >>",
                "<< /Type /Annot /Subtype /Widget /FT /Sig /T (Next) /Rect [180 20 270 70] /P 3 0 R >>"
            };
            QByteArray bytes("%PDF-1.7\n");
            QByteArray xref("xref\n0 7\n0000000000 65535 f \n");
            int n = 0;
            for (const auto &obj : objects) {
                xref += QByteArray::number(bytes.size()).rightJustified(10,'0') + " 00000 n \n";
                bytes += QByteArray::number(++n) + " 0 obj\n" + obj + "\nendobj\n";
            }
            bytes += xref + "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n" + QByteArray::number(bytes.size()) + "\n%%EOF\n";
            const auto start = bytes.indexOf("<3006"), end = start+18;
            bytes.replace("AAAAAAAAAA",QByteArray::number(start).rightJustified(10,'0'));
            bytes.replace("BBBBBBBBBB",QByteArray::number(end).rightJustified(10,'0'));
            bytes.replace("CCCCCCCCCC",QByteArray::number(bytes.size()-end).rightJustified(10,'0'));
            if (sample.later) bytes += "% later revision\n";
            QFile output(source);
            QVERIFY(output.open(QFile::WriteOnly) && output.write(bytes) == bytes.size());
            output.close();
            PdfWorkspace workspace;
            QString error;
            QVERIFY2(workspace.open(source,{},QString(),&error),qPrintable(error));
            QVERIFY(workspace.scan(0));
            const auto info = workspace.properties();
            QVERIFY(info.value(QStringLiteral("signed")).toBool());
            QVERIFY(info.value(QStringLiteral("hasDss")).toBool());
            QCOMPARE(info.value(QStringLiteral("canAppendSignature")).toBool(),sample.allowed);
            const auto fields = workspace.fields();
            QCOMPARE(fields.size(),2);
            QCOMPARE(fields.front().toMap().value(QStringLiteral("timestamp")).toBool(),sample.timestamp);
            QVERIFY(fields.back().toMap().value(QStringLiteral("canSign")).toBool());
        }
    }

    void pageRangesMergeSplitAndOptimize()
    {
        using P = PdfOrganizer;
        QCOMPARE(P::pageOrder(QStringLiteral("4-2, 1, 2"),4), QList<int>({3,2,1,0,1}));
        QVERIFY(P::pageOrder(QStringLiteral("2,,1"),2).isEmpty());
        QVERIFY(P::pageOrder(QStringLiteral("1-3"),2).isEmpty());
        P::Request task;
        task.source = path;
        task.operation = QStringLiteral("merge");
        task.files = {QStringLiteral(MOREAD_SOURCE_DIR "/examples/Coastal-Field-Guide.pdf")};
        task.target = dir.filePath(QStringLiteral("merged.pdf"));
        try {
            auto merged = P::produce(task);
            QPdfDocument doc;
            QCOMPARE(doc.load(merged),QPdfDocument::Error::None);
            QVERIFY(doc.pageCount() >= 2);
            QVERIFY(doc.getAllText(0).text().contains(QStringLiteral("Open PDF annotations")));
            task.source = merged;
            task.operation = QStringLiteral("pages");
            task.pages = QStringLiteral("2,1,1");
            task.turn = 90;
            task.target = dir.filePath(QStringLiteral("reordered.pdf"));
            QPdfDocument pages;
            const auto copy = P::produce(task);
            QCOMPARE(pages.load(copy),QPdfDocument::Error::None);
            QCOMPARE(pages.pageCount(),3);
            QCOMPARE(pages.pagePointSize(1),QSizeF(200,300));
            QVERIFY(pages.getAllText(1).text().contains(QStringLiteral("Open PDF annotations")));
            QCOMPARE(pages.getAllText(1).text(),pages.getAllText(2).text());
            task.source = copy;
            task.operation = QStringLiteral("split");
            task.pages.clear();
            task.target = dir.path();
            task.group = 2;
            const auto folder = P::produce(task);
            QCOMPARE(QDir(folder).entryList(QDir::Files).size(),2);
            task.operation = QStringLiteral("optimize");
            task.target = dir.filePath(QStringLiteral("compressed.pdf"));
            const auto output = P::produce(task);
            QVERIFY(QFileInfo(output).size() > 100);
            task.target = copy;
            QVERIFY_THROWS_EXCEPTION(QString, P::produce(task));
            std::stop_source cancellation;
            cancellation.request_stop();
            task.target = dir.filePath(QStringLiteral("cancelled.pdf"));
            QVERIFY_THROWS_EXCEPTION(QString, P::produce(task, cancellation.get_token()));
            QVERIFY(!QFileInfo::exists(task.target));
        } catch (const QString &error) { QFAIL(qPrintable(error)); }
    }

    void destroyedPixelsAndMetadata()
    {
        PdfOrganizer::Request task;
        task.source = path;
        task.operation = QStringLiteral("redact");
        task.target = dir.filePath(QStringLiteral("public.pdf"));
        const auto rect = QRectF(.05,.04,.88,.22);
        task.redactions.append(QVariantMap{{QStringLiteral("page"),0},{QStringLiteral("rect"),rect}});
        try {
            const auto copy = PdfOrganizer::produce(task);
            QPdfDocument publicDoc;
            QCOMPARE(publicDoc.load(copy),QPdfDocument::Error::None);
            QVERIFY(publicDoc.getAllText(0).text().isEmpty());
            const auto image = publicDoc.render(0, {600,400});
            QCOMPARE(image.pixelColor(210,70), QColor(Qt::black));
            QVERIFY(image.pixelColor(450,275).lightness()>240);
            QFile file(copy);
            QVERIFY(file.open(QFile::ReadOnly));
            auto bytes = file.readAll();
            QVERIFY(!bytes.contains("Open PDF annotations") && !bytes.contains("Peer note") &&
                    !bytes.contains("Independent Author") && !bytes.contains("/AcroForm") && !bytes.contains("/Prev "));
        } catch (const QString &error) { QFAIL(qPrintable(error)); }
    }

    void nonArchivalInput()
    {
        if (!PdfOrganizer::validationAvailable()) QSKIP("Optional veraPDF runtime absent");
        PdfOrganizer::Request task;
        task.source = path;
        task.operation = QStringLiteral("validate");
        try { PdfOrganizer::produce(task); QFAIL("Ordinary PDF incorrectly accepted as PDF/A"); }
        catch (const QString &error) { QVERIFY2(error.contains(QStringLiteral("19005")),qPrintable(error)); }
    }
    void archiveFromPages()
    {
        if (!PdfOrganizer::validationAvailable()) QSKIP("Optional veraPDF runtime absent");
        PdfOrganizer::Request task;
        task.source = path;
        task.operation = QStringLiteral("archive");
        task.target = dir.filePath(QStringLiteral("archival.pdf"));
        try {
            const auto dest = PdfOrganizer::produce(task);
            QPdfDocument check;
            QCOMPARE(check.load(dest),QPdfDocument::Error::None);
            QCOMPARE(check.pagePointSize(0),QSizeF(300,200));
        } catch (const QString &error) { QFAIL(qPrintable(error)); }
    }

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
        click(QStringLiteral("reflowParagraph"));
        QTRY_VERIFY(visual(QStringLiteral("paragraphText")));
        auto *align=visual(QStringLiteral("paragraphAlignment"));
        QVERIFY(align && align->setProperty("currentIndex",2));
        window->resize(880,505);
        QTest::qWait(120);
        auto *apply=visual(QStringLiteral("paragraphApply"));
        QVERIFY(apply && apply->isEnabled());
        QVERIFY(window->contentItem()->boundingRect().contains(apply->mapToScene(apply->boundingRect().bottomRight())));
        const auto sheetShot=qEnvironmentVariable("MOREAD_REFLOW_DEMO");
        if (!sheetShot.isEmpty()) QVERIFY(window->grabWindow().save(sheetShot));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("paragraphText")));
        QVERIFY(session->active());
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
