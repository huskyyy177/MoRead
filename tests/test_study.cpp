#include "ReaderWindowFixture.h"
#include "core/CitationLookup.h"
#include "core/TranslationClient.h"
#include "core/BookData.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <zlib.h>

class StudyTests : public ReaderWindowFixture
{
    Q_OBJECT
    static QByteArray readFile(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return {};
        return f.readAll();
    }

private slots:
    void initTestCase()
    {
        startWindow(false);
        BookRecord first;
        first.id = QStringLiteral("jour");
        first.title = QStringLiteral("Plant & Light");
        first.author = QStringLiteral("叶青；江岚");
        first.publisher = QStringLiteral("纸上");
        first.format = QStringLiteral("txt");
        first.formatLabel = QStringLiteral("TXT");
        first.linkMode = true;
        first.fileName = dir.filePath(QStringLiteral("journal.txt"));
        BookRecord second = first;
        second.id = QStringLiteral("book");
        second.title = QStringLiteral("植物图鉴");
        second.fileName = dir.filePath(QStringLiteral("plants.txt"));
        for (auto *b : {&first, &second}) {
            QFile f(b->fileName);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.write((b->title + QStringLiteral("  叶片如何适应昼夜的变化？\n")).repeated(260).toUtf8()) > 0);
        }
        QVERIFY(LibraryStore::saveRecords({first, second}));
        library->refresh();
    }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void structuredBookSearchAndRevision()
    {
        using namespace Qt::StringLiterals;
        WordLayer sheet;
        sheet.text=u"Height"_s;
        sheet.blocks={QVariantMap{{u"type"_s,u"table"_s},{u"tsv"_s,u"Plot\tHeight\nA\t12.5\nB\t-2.5\nC\tno data"_s}}};
        const auto stamp=LibraryStore::ocrRevision(dir.filePath(u"journal.txt"_s));
        QVERIFY(LibraryStore::storeOcr(u"jour"_s,stamp,0,sheet));
        WordLayer formula;
        formula.text=u"Area"_s;
        formula.blocks={QVariantMap{{u"type"_s,u"display_formula"_s},{u"latex"_s,u"A = \\pi r^2"_s}}};
        const auto other=LibraryStore::ocrRevision(dir.filePath(u"plants.txt"_s));
        QVERIFY(LibraryStore::storeOcr(u"book"_s,other,0,formula));
        QSignalSpy ready(library.get(),&LibraryModel::structuresReady);
        key(Qt::Key_K,Qt::ControlModifier);
        QTRY_VERIFY(visual(u"toolFilter"_s) && visual(u"toolFilter"_s)->hasActiveFocus());
        type(u"表格与公式"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(!ready.isEmpty());
        QCOMPARE(ready.takeFirst().first().toMap().value(u"entries"_s).toList().size(),2);
        click(u"structureQuery"_s);
        type(u"height"_s);
        QTRY_VERIFY(!ready.isEmpty());
        const auto tables=ready.takeLast().first().toMap().value(u"entries"_s).toList();
        QCOMPARE(tables.size(),1);
        const auto hit=tables.first().toMap();
        const auto columns=hit.value(u"stats"_s).toList();
        QCOMPARE(columns.size(),1);
        QCOMPARE(columns.first().toMap().value(u"count"_s).toInt(),2);
        QCOMPARE(columns.first().toMap().value(u"mean"_s).toDouble(),5.);
        QVERIFY(library->structureCurrent(hit));
        click(u"pinStructure"_s);
        click(u"structureQuery"_s);
        key(Qt::Key_A,Qt::ControlModifier);
        type(u"\\pir^2"_s);
        QTRY_VERIFY(!ready.isEmpty());
        const auto formulas=ready.takeLast().first().toMap().value(u"entries"_s).toList();
        QCOMPARE(formulas.size(),1);
        QCOMPARE(formulas.first().toMap().value(u"bookId"_s).toString(),u"book"_s);
        QTRY_VERIFY(visual(u"pinnedStructure"_s));
        click(u"closeStructures"_s);
        QVERIFY(LibraryStore::clearOcr(u"jour"_s));
        QVERIFY(!library->structureCurrent(hit));
        QVERIFY(LibraryStore::clearOcr(u"book"_s));
    }

    void tableCellsAndRaggedRows()
    {
        using namespace Qt::StringLiterals;
        TablePreview preview;
        preview.setBody(u"time\tlevel\tunit\nA\t12.5\tm\nB\t3\nC\t\tkg"_s);
        preview.setCompare(u"time\tlevel\tunit\nA\t11.5\tm\nB\t3\t\nC\t\tkg\nD\t4"_s);
        QCOMPARE(preview.columnCount(),3);
        QCOMPARE(preview.rowCount(),4);
        QCOMPARE(preview.changedCells(),3);
        QVERIFY(preview.data(preview.index(1,1),Qt::UserRole).toBool());
        QCOMPARE(preview.data(preview.index(1,1),Qt::UserRole+1).toString(),u"11.5"_s);
        QVERIFY(!preview.data(preview.index(2,2),Qt::UserRole).toBool());
        preview.setCompare({});
        QCOMPARE(preview.changedCells(),0);
    }

    void offlineLookupAndReplacement()
    {
        QSignalSpy finished(library.get(), &LibraryModel::dictionaryLoaded);
        QFile terms(dir.filePath(QStringLiteral("植物学.csv")));
        QVERIFY(terms.open(QIODevice::WriteOnly));
        terms.write(QStringLiteral("word,definition\r\nflora,\"植物群, 植物区系\"\r\n根,roots\r\n").toUtf8());
        terms.close();
        QVERIFY(library->loadDictionary(QUrl::fromLocalFile(terms.fileName()).toString()));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.at(0).at(1).toInt(), 2);
        QVERIFY(!reader->allowNetwork());
        reader->lookupText(QStringLiteral("‘FLORA’"));
        QVERIFY2(reader->lookupResult().contains(QStringLiteral("植物群, 植物区系")), qPrintable(reader->lookupResult()));
        reader->closeLookup();
        QVERIFY(terms.open(QIODevice::WriteOnly));
        terms.write("invalid");
        terms.close();
        QVERIFY(library->loadDictionary(terms.fileName()));
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(!finished.last().last().toString().isEmpty());
        QVERIFY(library->localDefinition(QStringLiteral("根")).contains(QStringLiteral("roots")));
        QVERIFY(library->removeDictionary(QStringLiteral("植物学")));
        QVERIFY(!library->localDefinition(QStringLiteral("根")).contains(QStringLiteral("植物学")));
        QVERIFY(library->localDefinition(QStringLiteral("peer review")).contains(QStringLiteral("同行")));
    }

    void compressedLexiconAndAliases()
    {
        QVERIFY(library->localDefinition(QStringLiteral("“book”")).contains(QStringLiteral("书")));
        QVERIFY(library->localDefinition(QStringLiteral("dictionaries")).contains(QStringLiteral("词典")));
        const auto base = dir.filePath(QStringLiteral("水域"));
        const auto put = [&](const QString &suffix, const QByteArray &bytes) {
            QFile file(base + suffix);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto gzip = [](QByteArray data) -> QByteArray {
            z_stream stream{};
            if (deflateInit2(&stream, 5, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
            QByteArray bytes(512, Qt::Uninitialized);
            stream.next_in = reinterpret_cast<Bytef *>(data.data());
            stream.avail_in = uInt(data.size());
            stream.next_out = reinterpret_cast<Bytef *>(bytes.data());
            stream.avail_out = uInt(bytes.size());
            const auto code = deflate(&stream, Z_FINISH);
            bytes.resize(stream.total_out);
            deflateEnd(&stream);
            return code == Z_STREAM_END ? bytes : QByteArray();
        };
        const auto definition = QByteArray("leIk") + char(0) + QStringLiteral("<b>湖泊</b>，被陆地包围的水域").toUtf8();
        auto entry = QByteArray("lake") + QByteArray(13, 0);
        qToBigEndian<quint32>(quint32(definition.size()), entry.data() + 13);
        QVERIFY(put(QStringLiteral(".ifo"), "StarDict's dict ifo file\nversion=3.0.0\nwordcount=1\nidxoffsetbits=64\nsametypesequence=th\n"));
        QVERIFY(put(QStringLiteral(".idx.gz"), gzip(entry)));
        QVERIFY(put(QStringLiteral(".dict.dz"), gzip(definition)));
        QVERIFY(put(QStringLiteral(".syn"), QByteArray("inland water") + QByteArray(5, 0)));
        QSignalSpy finished(library.get(), &LibraryModel::dictionaryLoaded);
        QVERIFY(library->loadDictionary(base + QStringLiteral(".ifo")));
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY2(finished.first().value(1).toInt() == 2, qPrintable(finished.first().last().toString()));
        reader->lookupText(QStringLiteral("INLAND WATER"));
        QVERIFY(reader->lookupResult().contains(QStringLiteral("/leIk/")));
        QVERIFY(reader->lookupResult().contains(QStringLiteral("湖泊")));
        QVERIFY(!reader->lookupResult().contains(QStringLiteral("<b>")));
        QCOMPARE(library->localDefinition(QStringLiteral("lake")), reader->lookupResult());
        reader->closeLookup();
    }

    void lexiconAndPreferencesAcrossReaders()
    {
        const auto stats = library->lexiconInfo();
        QVERIFY(stats.value(QStringLiteral("heads")).toInt() > 700000);
        QVERIFY(stats.value(QStringLiteral("reverse")).toInt() > 500000);
        for (const auto &term : {QStringLiteral("…ＬＩＢＲＡＲＹ！"), QStringLiteral("h\u00ade\u200bllo"),
                                 QStringLiteral("d i c t i o n a r y"), QStringLiteral("“atmo-\nsphere”"),
                                 QStringLiteral("图书馆"), QStringLiteral("太阳系")}) {
            reader->lookupOffline(term);
            QVERIFY2(reader->lookupSuccess(), qPrintable(term + reader->lookupResult()));
            QVERIFY(!reader->lookupLoading());
        }
        reader->closeLookup();
        ReaderEngine second(library.get());
        QVERIFY(library->setPreference(QStringLiteral("pageCacheMiB"), 88));
        QCOMPARE(second.pageCacheLimitMiB(), 88);
        QCOMPARE(reader->pageCacheLimitMiB(), 88);
        QVERIFY(library->setPreference(QStringLiteral("prefetch"), false));
        QVERIFY(library->setPreference(QStringLiteral("ocrDetail"), 2));
        QVERIFY(library->setPreference(QStringLiteral("pdfAuthor"), QStringLiteral("   Study   group   ")));
        QVERIFY(!library->setPreference(QStringLiteral("translationUrl"), QStringLiteral("http://example.org/translate")));
        QVERIFY(!library->setPreference(QStringLiteral("translationService"), QStringLiteral("bad")));
        second.setAllowNetwork(true);
        QVERIFY(reader->allowNetwork());
        QSignalSpy cleared(library.get(), &LibraryModel::clearCachesRequested);
        library->clearPageCaches();
        QCOMPARE(cleared.size(), 1);
        {
            LibraryModel reopened;
            const auto prefs = reopened.preferences();
            QCOMPARE(prefs.value(QStringLiteral("ocrDetail")).toInt(), 2);
            QCOMPARE(prefs.value(QStringLiteral("pdfAuthor")).toString(), QStringLiteral("Study group"));
            QCOMPARE(prefs.value(QStringLiteral("pageCacheMiB")).toInt(), 88);
            QVERIFY(!prefs.value(QStringLiteral("prefetch")).toBool());
        }
        library->resetPreferences();
        QVERIFY(!reader->allowNetwork() && !second.allowNetwork());
        QVERIFY(library->preferences().value(QStringLiteral("prefetch")).toBool());
    }

    void localTranslationBatches()
    {
        if (!TranslationClient::localAvailable()) QSKIP("Optional local models absent");
        const auto source = QStringLiteral(
            "We walked along the beach early this morning. The children found small shells on the sand. "
            "A flock of birds was flying over the water. At noon we returned to the hotel for lunch. "
            "We took a long walk through a garden, then we went to the station. "
            "The train was late because of a storm in the mountains. We bought books in the station. "
            "In the afternoon we visited a museum and studied the history of this city. "
            "In the evening we took a bus to the university.\n"
            "Our friends at the university are studying mathematics. They have many books about geometry. "
            "We borrowed a book about the history of science. It was a wonderful day.");
        TranslationClient client;
        QSignalSpy translated(&client, &TranslationClient::finished);
        QSignalSpy progress(&client, &TranslationClient::progress);
        const QVariantMap prefs{{QStringLiteral("translationService"),QStringLiteral("local")}};
        client.start(QStringLiteral("Do not translate this cancelled request."), prefs);
        client.cancel();
        client.start(source, prefs);
        QTRY_COMPARE_WITH_TIMEOUT(translated.size(), 1, 40000);
        const auto result = translated.takeFirst();
        const auto text = result.at(0).toString();
        QVERIFY2(result.at(2).toBool(), qPrintable(text));
        const auto position = text.indexOf(QStringLiteral("大学"));
        QVERIFY2(position > 0 && text.indexOf(QStringLiteral("科学")) > position, qPrintable(text));
        QVERIFY(progress.size() >= 4);
        client.start(QStringLiteral("今天天气很好，我们一起去图书馆看书。"),prefs);
        QTRY_COMPARE_WITH_TIMEOUT(translated.size(), 1, 30000);
        const auto answer = translated.takeFirst();
        QVERIFY2(answer.at(2).toBool() && answer.at(0).toString().contains(QStringLiteral("library"),Qt::CaseInsensitive),
                 qPrintable(answer.at(0).toString()));
    }

    void servicePayloadsAndLocalEndpoint()
    {
        QString problem;
        const auto google = TranslationClient::parse(QStringLiteral("google"),
            R"([[["One.","First"],[" Two.","Second"]],null,"en"])", &problem);
        QCOMPARE(google, QStringLiteral("One. Two."));
        const auto unavailable = TranslationClient::parse(QStringLiteral("memory"),
            R"({"responseStatus":"429","quotaFinished":true,"responseData":{"translatedText":"quota"}})", &problem);
        QVERIFY(unavailable.isEmpty() && !problem.isEmpty());
        const auto memory = TranslationClient::parse(QStringLiteral("memory"),
            R"({"responseStatus":"200","responseData":{"translatedText":"A &amp; B"}})", &problem);
        QCOMPARE(memory, QStringLiteral("A & B"));
        const auto original = QStringLiteral("月光下的图书馆。 Reading in the evening! 🌙 ").repeated(45);
        const auto chunks = TranslationClient::segments(original);
        QVERIFY(chunks.size() > 2);
        QCOMPARE(chunks.join(QString()), original);
        for (const auto &s : chunks) QVERIFY(s.toUtf8().size() <= 480 && !s.back().isHighSurrogate());

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const auto endpoint = QStringLiteral("http://127.0.0.1:%1/translate").arg(server.serverPort());
        QVERIFY(library->setPreference(QStringLiteral("translationUrl"), endpoint));
        QVERIFY(library->setPreference(QStringLiteral("translationService"), QStringLiteral("libre")));
        const auto text = QStringLiteral("离开公园。");
        const auto translated = QStringLiteral("Leave the park.");
        QByteArray bytes;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *peer = server.nextPendingConnection();
            connect(peer, &QTcpSocket::readyRead, &server, [&, peer] {
                bytes += peer->readAll();
                const auto mark = bytes.indexOf("\r\n\r\n");
                if (mark < 0) return;
                auto payload = QJsonDocument::fromJson(bytes.sliced(mark + 4));
                if (payload.isNull()) return;
                QVERIFY(bytes.startsWith("POST /translate HTTP/"));
                QCOMPARE(payload.object().value(u"q").toString(), text);
                QCOMPARE(payload.object().value(u"target").toString(), QStringLiteral("en"));
                const auto reply = QJsonDocument(QJsonObject{{QStringLiteral("translatedText"), translated}}).toJson();
                peer->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                           + QByteArray::number(reply.size()) + "\r\n\r\n" + reply);
                peer->disconnectFromHost();
            });
        });
        reader->translateText(text, true);
        QTRY_VERIFY_WITH_TIMEOUT(!reader->lookupLoading(), 6000);
        QVERIFY2(reader->lookupSuccess(), qPrintable(reader->lookupResult()));
        QCOMPARE(reader->lookupResult(), translated);
        QVERIFY(!reader->allowNetwork());
        reader->closeLookup();
        library->resetPreferences();
    }

    void explicitAutoDoiConsent()
    {
        const auto key = QStringLiteral("autoDoi");
        QVERIFY(library->preferences().contains(key));
        QVERIFY(!library->preferences().value(key).toBool());
        QVERIFY(library->setPreference(key, true));
        QVERIFY(library->preferences().value(key).toBool());
        QVERIFY(!library->preferences().value(QStringLiteral("allowLookup")).toBool());
        library->resetPreferences();
        QVERIFY(!library->preferences().value(key).toBool());
    }

    void previewCrossrefAndExport()
    {
        const auto doi = QStringLiteral("10.1234/abc(2)");
        QCOMPARE(CitationLookup::findDoi(QStringLiteral("See (https://doi.org/10.1234/abc(2)).")), doi);
        QVERIFY(CitationLookup::findDoi(QStringLiteral("10.1/xx")).isEmpty());
        const auto body = QByteArray(R"data({"status":"ok","message":{"DOI":"10.1234/abc(2)","title":["<i>A</i> &amp; B"],
            "author":[{"given":"J.","family":"Smith"},{"name":"Study Group"}],"published-online":{"date-parts":[[2025]]},
            "container-title":["Journal"],"type":"journal-article","page":"4-10","volume":"9","issue":"1"}})data");
        auto results = CitationLookup::parse(body,doi);
        QCOMPARE(results.size(),1);
        const auto row = results.front().toMap();
        QCOMPARE(row.value(QStringLiteral("title")).toString(),QStringLiteral("A & B"));
        QCOMPARE(row.value(QStringLiteral("year")).toString(),QStringLiteral("2025"));
        QCOMPARE(row.value(QStringLiteral("author")).toString(),QStringLiteral("J. Smith; Study Group"));
        QVERIFY(CitationLookup::parse(body,QStringLiteral("10.1234/other")).isEmpty());
        const auto article = QJsonDocument::fromJson(body).object().value(QStringLiteral("message"));
        QJsonArray items;
        for (int i=0; i<8; ++i) {
            auto work = article.toObject();
            work.insert(QStringLiteral("DOI"),QStringLiteral("10.1234/test-%1").arg(i));
            items.append(work);
        }
        const QJsonObject list{{QStringLiteral("status"),QStringLiteral("ok")},
            {QStringLiteral("message"),QJsonObject{{QStringLiteral("items"),items}}}};
        QCOMPARE(CitationLookup::parse(QJsonDocument(list).toJson()).size(),5);
        const auto id = QStringLiteral("book");
        QVERIFY(library->saveCitation(id,row));
        QCOMPARE(library->getBook(id).value(QStringLiteral("title")).toString(),QStringLiteral("植物图鉴"));
        const auto csl = QJsonDocument::fromJson(readFile(library->exportCitations({id},QStringLiteral("csl")))).array().at(0).toObject();
        QCOMPARE(csl.value(QStringLiteral("title")).toString(),QStringLiteral("A & B"));
        QCOMPARE(csl.value(QStringLiteral("author")).toArray().size(),2);
        QVERIFY(library->saveCitation(id,{}));
    }

    void citationsAndFiltering()
    {
        QVERIFY(library->saveCitation(QStringLiteral("jour"), {{QStringLiteral("year"),QStringLiteral("2025")},
            {QStringLiteral("journal"),QStringLiteral("Ecology")}, {QStringLiteral("pages"),QStringLiteral("74–83")},
            {QStringLiteral("doi"),QStringLiteral("https://doi.org/10.0000/plant")}}));
        QCOMPARE(library->citationBooks(QStringLiteral("10.0000")).size(), 1);
        QStringList selected{QStringLiteral("jour")};
        auto bib = readFile(library->exportCitations(selected, QStringLiteral("bib")));
        QVERIFY(bib.contains("@article") && bib.contains("Plant \\& Light") && !bib.contains("@book"));
        auto ris = readFile(library->exportCitations(selected, QStringLiteral("ris")));
        QVERIFY(ris.contains("EP  - 83\r\n") && ris.contains("DO  - 10.0000/plant\r\n"));
        selected.append(QStringLiteral("book"));
        auto arr = QJsonDocument::fromJson(readFile(library->exportCitations(selected, QStringLiteral("csl")))).array();
        QCOMPARE(arr.size(), 2);
        QCOMPARE(arr.at(0).toObject().value(QStringLiteral("author")).toArray().size(), 2);
        click(QStringLiteral("openStudy"));
        click(QStringLiteral("studyTab1"));
        click(QStringLiteral("citeCheck0"));
        click(QStringLiteral("citeEdit0"));
        key(Qt::Key_Escape);
        click(QStringLiteral("studyTab2"));
        click(QStringLiteral("studySearch"));
        type(QStringLiteral("citation"));
        key(Qt::Key_Return);
        key(Qt::Key_Escape);
    }

    void notesAndJump()
    {
        QVERIFY(library->saveMarginNote(QStringLiteral("book"), {{QStringLiteral("text"), QStringLiteral("春日观察")}}));
        AnnotationRecord mark;
        mark.note = QStringLiteral("昼夜节律");
        mark.text = QStringLiteral("叶片");
        mark.length = 2;
        mark.pos = 3600;
        mark.type = QStringLiteral("highlight");
        const auto id = library->addAnnotation(QStringLiteral("jour"), mark.toVariant());
        QVERIFY(!id.isEmpty());
        QCOMPARE(library->researchEntries({}, {}).size(), 2);
        QCOMPARE(library->researchEntries(QStringLiteral("春"), QStringLiteral("margin")).size(), 1);
        const auto file = library->exportResearch(QStringLiteral("节律"), QStringLiteral("note"), QStringLiteral("json"));
        const auto arr = QJsonDocument::fromJson(readFile(file)).array();
        QCOMPARE(arr.size(), 1);
        QCOMPARE(arr.at(0).toObject().value(QStringLiteral("id")).toString(), id);
        click(QStringLiteral("openStudy"));
        click(QStringLiteral("studySearch"));
        type(QStringLiteral("节律"));
        key(Qt::Key_Return);
        click(QStringLiteral("studyNote0"));
        QTRY_COMPARE(reader->bookId(), QStringLiteral("jour"));
        QTRY_VERIFY(reader->currentPage() > 0);
    }
};
QTEST_MAIN(StudyTests)
#include "test_study.moc"
