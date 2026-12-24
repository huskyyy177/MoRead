#include "ReaderWindowFixture.h"
#include "core/CatalogClient.h"
#include "core/UpdateChecker.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>

class ExchangeTests : public ReaderWindowFixture
{
    Q_OBJECT
    const QString id = QStringLiteral("isolated-local-book");
    QJsonObject example() const
    {
        auto remote = LibraryStore::readingSnapshot(id);
        auto p = remote[QStringLiteral("position")].toObject();
        p[QStringLiteral("progress")] = 0.72;
        p[QStringLiteral("fraction")] = 0.72;
        p[QStringLiteral("opened")] = 5000;
        remote[QStringLiteral("position")] = p;
        return remote;
    }

private slots:
    void initTestCase()
    {
        startWindow(false);
        BookRecord book;
        book.title = QStringLiteral("自然观察");
        book.id = id;
        book.author = QStringLiteral("林晓");
        book.format = QStringLiteral("txt");
        book.fileSize = 543;
        book.fileName = QStringLiteral("secret-path.txt");
        book.lastOpenedAt = 4000;
        book.progress = 0.28;
        book.progressLocator.bookId = id;
        book.progressLocator.textOffset = 57;
        book.progressLocator.resourceId = QStringLiteral("ch1");
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
    }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void stableReleaseAndWindowsAttachment()
    {
#ifndef Q_MOC_RUN
        const auto *updates = qobject_cast<UpdateChecker *>(library->updates());
        QVERIFY(updates);
        QCOMPARE(updates->state(), QStringLiteral("idle"));
        QVERIFY(!updates->currentVersion().isEmpty());
        const auto published = R"({"tag_name":"v1.10.0","draft":false,"prerelease":false,
            "published_at":"2026-12-24T11:00:00Z","body":"Reading improvements",
            "assets":[{"state":"uploaded","size":70123,"name":"MoRead-1.10.0-win64.zip",
                "browser_download_url":"https://github.com/huskyyy177/MoRead/releases/download/v1.10.0/MoRead-1.10.0-win64.zip"}]})";
        const auto newer = ReleaseInfo::parse(published, QStringLiteral("1.9.9"));
        QVERIFY(newer.newer);
        QCOMPARE(newer.version, QStringLiteral("1.10.0"));
        QCOMPARE(newer.notes, QStringLiteral("Reading improvements"));
        QVERIFY(!newer.published.isEmpty());
        QCOMPARE(newer.windowsPackage.fileName(), QStringLiteral("MoRead-1.10.0-win64.zip"));
        QVERIFY(!ReleaseInfo::parse(published, QStringLiteral("1.10.0")).newer);
        QVERIFY(!ReleaseInfo::parse(published, QStringLiteral("2.0.0")).newer);
#endif
    }

    void releaseFallbackAndUnpublishedVersions()
    {
#ifndef Q_MOC_RUN
        const auto installed = QStringLiteral("1.2.0");
        const auto tag = QStringLiteral("https://github.com/huskyyy177/MoRead/releases/tag/v1.2.1");
        const auto redirected = ReleaseInfo::fromTagUrl(QUrl(tag), installed);
        QVERIFY(redirected.newer);
        QCOMPARE(redirected.page, QUrl(tag));
        QVERIFY(redirected.windowsPackage.isEmpty());
        QVERIFY(ReleaseInfo::fromTagUrl(QUrl(tag + QStringLiteral("-rc.1")), installed).version.isEmpty());
        QVERIFY(ReleaseInfo::fromTagUrl(QUrl(QStringLiteral("https://example.invalid/v9.0.0")), installed).version.isEmpty());
        QVERIFY(ReleaseInfo::parse(R"({"tag_name":"v4.0.0","prerelease":true})", installed).version.isEmpty());
        QVERIFY(ReleaseInfo::parse(R"({"tag_name":"v3.0.0","draft":true})", installed).version.isEmpty());
        const auto noAsset = ReleaseInfo::parse(R"({"tag_name":"2.0.1",
            "assets":[{"name":"MoRead-2.0.1-win64.zip","size":500,"state":"uploaded",
            "browser_download_url":"https://example.invalid/archive.zip"}]})", installed);
        QVERIFY(noAsset.newer);
        QVERIFY(noAsset.windowsPackage.isEmpty());
#endif
    }

    void catalogsAndPaths()
    {
#ifndef Q_MOC_RUN
        const QUrl base(QStringLiteral("https://example.invalid/books/"));
        QString error;
        const auto one = CatalogClient::parseCatalog(R"(<feed xmlns="http://www.w3.org/2005/Atom">
          <entry><title>Winter</title><link href="../read/19" rel="http://opds-spec.org/acquisition" type="application/epub+zip"/></entry>
          <link rel="next" href="?page=2"/></feed>)", base, false, &error);
        QCOMPARE(one.size(), 2);
        QCOMPARE(one[0].toMap()[QStringLiteral("href")], QStringLiteral("https://example.invalid/read/19"));
        QCOMPARE(one[0].toMap()[QStringLiteral("format")], QStringLiteral("epub"));
        const auto two = CatalogClient::parseCatalog(R"({"navigation":[{"title":"History","href":"past"}],
          "publications":[{"metadata":{"title":"First","author":[{"name":"Peng"}]},
          "links":[{"href":"two.pdf","rel":["http://opds-spec.org/acquisition/open-access"]}]}],
          "links":[{"href":"find{?query}","rel":"search"}]})",base,false,&error);
        QCOMPARE(two.size(), 3);
        QCOMPARE(two[1].toMap()[QStringLiteral("detail")], QStringLiteral("Peng"));
        QCOMPARE(two[2].toMap()[QStringLiteral("href")], QStringLiteral("https://example.invalid/books/find?query=MOREAD_SEARCH"));
        const auto dav = CatalogClient::parseCatalog(R"(<D:multistatus xmlns:D="DAV:">
          <D:response><D:href>/books/</D:href></D:response>
          <D:response><D:href>/books/file.docx</D:href></D:response>
          <D:response><D:href>/books/file.docx.moread.json</D:href></D:response>
          <D:response><D:href>/books/kids/</D:href><D:propstat><D:prop><D:resourcetype><D:collection/></D:resourcetype>
          </D:prop></D:propstat></D:response></D:multistatus>)",base,true,&error);
        QCOMPARE(dav.size(), 2);
        QCOMPARE(dav.last().toMap()[QStringLiteral("action")],QStringLiteral("browse"));
#endif
    }

    void mergeNoteVersions()
    {
        AnnotationRecord mark;
        mark.id = QStringLiteral("shared-note");
        mark.type = QStringLiteral("note");
        mark.text = QStringLiteral("午后");
        mark.note = QStringLiteral("本地补充");
        mark.locator.textOffset = 18;
        mark.locator.resourceId = QStringLiteral("ch1");
        mark.locator.bookId = id;
        QVERIFY(LibraryStore::insertAnnotation(id, mark));
        const auto original = LibraryStore::readingSnapshot(id);
        const auto bytes = QJsonDocument(original).toJson();
        QVERIFY(!bytes.contains(id.toUtf8()) && !bytes.contains("secret-path"));
        auto remote = example();
        auto note = original[QStringLiteral("annotations")].toArray().at(0).toObject();
        note[QStringLiteral("note")] = QStringLiteral("另一份记录");
        remote[QStringLiteral("annotations")] = QJsonArray{note};
        BookmarkRecord bm;
        bm.ratio = 0.12;
        bm.excerpt = QStringLiteral("书签");
        remote[QStringLiteral("bookmarks")] = QJsonArray{QJsonObject::fromVariantMap(bm.toVariant())};
        remote[QStringLiteral("margin")] = QJsonObject{{QStringLiteral("text"), QStringLiteral("观察日记")}};
        QString error;
        const auto combined = CatalogClient::combine(original, remote, QStringLiteral("local"), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(combined[QStringLiteral("annotations")].toArray().size(), 2);
        QCOMPARE(combined[QStringLiteral("position")], original[QStringLiteral("position")]);
        const auto back = CatalogClient::combine(remote, combined, QStringLiteral("remote"), &error);
        QCOMPARE(back[QStringLiteral("annotations")].toArray().size(), 2);
        QCOMPARE(back[QStringLiteral("bookmarks")].toArray().size(), 1);
        QVERIFY(LibraryStore::applyReadingSnapshot(id, original, combined));
        QVERIFY(!LibraryStore::applyReadingSnapshot(id, original, original));
        QList<AnnotationRecord> rows;
        QVERIFY(LibraryStore::loadAnnotations(id, rows));
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].locator.bookId, id);
        auto mismatch = remote;
        mismatch[QStringLiteral("bytes")] = 556;
        QVERIFY(CatalogClient::combine(original, mismatch, {}, &error).isEmpty());
    }

    void indexStagingAndLatestQuery()
    {
        const auto db = LibraryStore::databaseFile();
        const auto stamp = QStringLiteral("library-v1");
        QVERIFY(LibraryStore::rebuildSearchStream(id, 3, [&](int i, int &chapter, QString &body) {
            chapter = i;
            body = i == 1 ? QStringLiteral("傍晚留意树叶的颜色") : QStringLiteral("窗外阳光");
            if (i == 2) return LibraryStore::saveMarginNote(id, {{QStringLiteral("text"), QStringLiteral("并行保存")}});
            return true;
        }, stamp, db));
        QVERIFY(!LibraryStore::rebuildSearchStream(id, 2, [&](int i, int &, QString &body) {
            body = QStringLiteral("未完成的文字");
            return i == 0;
        }, QStringLiteral("library-v2"), db));
        QVERIFY(LibraryStore::searchIndexCurrent(id, stamp));
        QSignalSpy finished(library.get(), &LibraryModel::searchCompleted);
        library->requestSearch(QStringLiteral("窗外"));
        library->requestSearch(QStringLiteral("树叶的颜色"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 2000);
        QCOMPARE(finished[0][0].toString(), QStringLiteral("树叶的颜色"));
        const auto hits = finished[0][1].toList();
        QCOMPARE(hits.size(), 1);
        QCOMPARE(hits.first().toMap().value(QStringLiteral("chapter")).toInt(), 1);
        QCOMPARE(library->marginNote(id).value(QStringLiteral("text")).toString(), QStringLiteral("并行保存"));
    }

    void redirectedCatalogAndWriteConflict()
    {
#ifndef Q_MOC_RUN
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const auto address = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        const auto before = LibraryStore::readingSnapshot(id);
        const auto remote = QJsonDocument(example()).toJson(QJsonDocument::Compact);
        QByteArray put;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket, data = QByteArray()]() mutable {
                data += socket->readAll();
                const auto header = data.indexOf("\r\n\r\n");
                if (header < 0) return;
                int size = 0;
                for (const auto &line : data.left(header).split('\n')) {
                    if (line.toLower().startsWith("content-length:")) size = line.mid(15).trimmed().toInt();
                }
                if (data.size() < header + 4 + size) return;
                QByteArray status = "200 OK", extra, body;
                if (data.startsWith("GET /catalog ")) {
                    status = "302 Found";
                    extra = "Location: /shelf/feed.json\r\n";
                } else if (data.startsWith("GET /shelf/feed.json ")) {
                    body = R"({"navigation":[{"title":"History","href":"past"}]})";
                } else if (data.startsWith("GET /records/")) {
                    extra = "ETag: \"edition-one\"\r\n";
                    body = remote;
                } else if (data.startsWith("PUT /records/")) {
                    status = "412 Precondition Failed";
                    put = data;
                } else status = "404 Not Found";
                socket->write("HTTP/1.1 " + status + "\r\n" + extra + "Content-Length: " + QByteArray::number(body.size())
                              + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        auto *client = qobject_cast<CatalogClient *>(library->catalog());
        QVERIFY(client);
        client->browse(address + QStringLiteral("/catalog"), {}, {}, false);
        QTRY_VERIFY_WITH_TIMEOUT(!client->busy(), 1800);
        QCOMPARE(client->items().size(), 1);
        QCOMPARE(client->items().first().toMap().value(QStringLiteral("href")).toString(), address + QStringLiteral("/shelf/past"));
        client->inspect(id, address + QStringLiteral("/records/"), {}, {});
        QTRY_VERIFY_WITH_TIMEOUT(client->review().contains(QStringLiteral("withRemotePosition")), 1800);
        client->merge(true, QStringLiteral("local"));
        QTRY_VERIFY_WITH_TIMEOUT(!client->busy(), 1800);
        QVERIFY(put.toLower().contains("if-match: \"edition-one\""));
        QVERIFY(!put.contains("secret-path.txt"));
        QVERIFY(client->status().contains(QStringLiteral("未覆盖")));
        QVERIFY(client->review().isEmpty());
        QCOMPARE(LibraryStore::readingSnapshot(id), before);
        client->reset();
#endif
    }

    void previewAndLocalPull()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const auto body = QJsonDocument(example()).toJson();
        int reads = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                const auto request = socket->readAll();
                QVERIFY(request.startsWith("GET /s/"));
                ++reads;
                socket->write("HTTP/1.1 200 OK\r\nETag: \"version1\"\r\nContent-Length: " + QByteArray::number(body.size())
                              + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        window->resize(820,480);
        click(QStringLiteral("shelfMore"));
        click(QStringLiteral("shelfAction_OPDS 与 WebDAV…"));
        click(QStringLiteral("catalogTab2"));
        click(QStringLiteral("catalogAddress"));
        type(QStringLiteral("http://127.0.0.1:%1/s/").arg(server.serverPort()));
        click(QStringLiteral("catalogConnect"));
        auto *client = qobject_cast<CatalogClient *>(library->catalog());
        QTRY_VERIFY2_WITH_TIMEOUT(!client->review().isEmpty(), qPrintable(client->status()), 2500);
        QVERIFY(visual(QStringLiteral("catalogMerge"))->isEnabled());
        QCOMPARE(LibraryStore::readingSnapshot(id)[QStringLiteral("position")].toObject()[QStringLiteral("progress")].toDouble(), 0.28);
        click(QStringLiteral("catalogPull"));
        QCOMPARE(LibraryStore::readingSnapshot(id)[QStringLiteral("position")].toObject()[QStringLiteral("progress")].toDouble(), 0.72);
        QCOMPARE(reads, 1);
        key(Qt::Key_Escape);
        QVERIFY(client->review().isEmpty());
    }
};
QTEST_MAIN(ExchangeTests)
#include "test_exchange.moc"
