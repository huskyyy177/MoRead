#include <QtTest>
#include <QTextCursor>
#include <QPainter>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

#include "core/BookLoader.h"
#include "core/BackupArchive.h"
#include "core/ZipArchive.h"
#include "core/LibraryModel.h"
#include "core/LibraryStore.h"
#include "core/ReaderEngine.h"
#include "core/TextUtils.h"

using namespace mread;

class RegressionTests : public QObject
{
    Q_OBJECT
    QTemporaryDir root;
    QString dir;

    QString writeBook(const QString &name, const QString &contents)
    {
        const QString path = dir + QLatin1Char('/') + name;
        QFile f(path);
        const auto bytes = contents.toUtf8();
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
            return {};
        return path;
    }

    static QString sample(const QString &name)
    {
        return QStringLiteral(MOREAD_SAMPLES_DIR "/") + name;
    }

    static QPoint firstLink(ReaderEngine &reader)
    {
        for (int y = 16; y < 360; y += 3)
            for (int x = 20; x < 640; x += 4)
                if (reader.hasLinkAt(x, y))
                    return QPoint(x, y);
        return {};
    }

private slots:
    void initTestCase()
    {
        QVERIFY(root.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("MoReadRegression"));
        QCoreApplication::setApplicationName(QStringLiteral("MoReadRegression"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
    }

    void init()
    {
        QSettings().clear();
        dir = root.filePath(QString::fromLatin1(QTest::currentTestFunction()));
        QVERIFY(QDir().mkpath(dir));
        qputenv("MOREAD_DATA_DIR", dir.toUtf8());
    }

    void cleanup()
    {
        QSqlDatabase::removeDatabase(QStringLiteral("moread_library"));
    }

    void removalPersistsAndKeepsOriginals()
    {
        const auto a = writeBook(QStringLiteral("first.txt"), QStringLiteral("This is an original file."));
        const auto b = writeBook(QStringLiteral("second.txt"), QStringLiteral("This is a referenced file."));
        LibraryModel lib;
        QCOMPARE(lib.importFiles({a}).value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(lib.importFilesLinked({b}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("first"));
        const auto other = lib.findBookId(QStringLiteral("second"));
        const auto copy = lib.getBook(id).value(QStringLiteral("filePath")).toString();
        QVERIFY(QFileInfo::exists(copy));
        QVERIFY(lib.setBookCollections(id, {QStringLiteral("收藏夹")}));
        QVERIFY(lib.setBookTags(id, {QStringLiteral("测试")}));
        QVERIFY(lib.saveMarginNote(id, {{QStringLiteral("text"), QStringLiteral("hello")}}));
        QVERIFY(!lib.addBookmark(id, 0, 0, 1, QStringLiteral("note")).isEmpty());
        QVERIFY(!lib.addAnnotation(id, {{QStringLiteral("text"), QStringLiteral("original")}}).isEmpty());
        LibraryModel stale;
        QCOMPARE(lib.removeBooks({id, id, other}), 2);
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(QFileInfo::exists(a));
        QVERIFY(QFileInfo::exists(b));
        stale.updateReadingState(id, 0.4, 0, 0.4);
        LibraryModel reopened;
        QCOMPARE(reopened.totalCount(), 0);
        QVERIFY(LibraryStore::bookCollections(id).isEmpty());
        QVERIFY(LibraryStore::bookTags(id).isEmpty());
        QVERIFY(LibraryStore::loadMarginNote(id).isEmpty());
        QVERIFY(!LibraryStore::hasSearchIndex(id));
        QList<BookRecord> records;
        bool alreadyInitialized = false;
        QVERIFY(LibraryStore::loadRecords(records, alreadyInitialized));
        QVERIFY(alreadyInitialized);
        QCOMPARE(reopened.importFiles({a}).value(QStringLiteral("added")).toInt(), 1);
    }

    void independentWindowsPreserveEdits()
    {
        LibraryModel lib;
        const auto path = writeBook(QStringLiteral("shared.txt"), QStringLiteral("read and edit"));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("shared"));
        LibraryModel other;
        QVERIFY(lib.toggleFavorite(id));
        lib.addBookmark(id, 0, 0, 1, QStringLiteral("bookmark"));
        lib.addAnnotation(id, {{QStringLiteral("text"), QStringLiteral("A")}});
        other.addAnnotation(id, {{QStringLiteral("text"), QStringLiteral("B")}});
        other.updateReadingState(id, 0.25, 0, 0.25);
        QVERIFY(lib.updateBookMeta(id, {{QStringLiteral("title"), QStringLiteral("新书名")}}));
        LibraryModel reopened;
        QCOMPARE(reopened.getBook(id).value(QStringLiteral("title")).toString(), QStringLiteral("新书名"));
        QCOMPARE(reopened.favoritesCount(), 1);
        QCOMPARE(reopened.getBook(id).value(QStringLiteral("progress")).toDouble(), 0.25);
        QCOMPARE(reopened.bookmarks(id).size(), 1);
        QCOMPARE(reopened.annotations(id).size(), 2);
    }

    void equalSizeDifferentContentAndMissingFileRecovery()
    {
        LibraryModel lib;
        const auto path = writeBook(QStringLiteral("same.txt"), QStringLiteral("one distinct edition"));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("same"));
        const auto copy = lib.getBook(id).value(QStringLiteral("filePath")).toString();
        QVERIFY(lib.toggleFavorite(id));
        QVERIFY(QFile::remove(copy));
        QCOMPARE(lib.scanMissing(), 1);
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(lib.missingCount(), 0);
        QCOMPARE(lib.totalCount(), 1);
        QCOMPARE(lib.favoritesCount(), 1);
        QVERIFY(!lib.getBook(id).isEmpty());
        QCOMPARE(writeBook(QStringLiteral("same.txt"), QStringLiteral("two distinct edition")), path);
        QCOMPARE(lib.importFiles({QUrl::fromLocalFile(path)}).value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(lib.totalCount(), 2);
    }

    void longParagraphSearchBookmarkAndRestore()
    {
        LibraryModel lib;
        QString text;
        for (int i = 0; i < 260; ++i)
            text += QStringLiteral("第%1处是同一长段中的内容，有些句子会横跨多页。").arg(i);
        const auto path = writeBook(QStringLiteral("paragraph.html"), QStringLiteral("<html><body><p>") + text
                                    + QStringLiteral("needle9876</p></body></html>"));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.data(lib.index(0), LibraryModel::IdRole).toString();
        int page = -1;
        QVariantMap anchor;
        {
            ReaderEngine reader(&lib);
            reader.setViewSize(650, 400, 1);
            QVERIFY(reader.openBook(id));
            QVERIFY(reader.totalPages() > 5);
            reader.setSearchQuery(QStringLiteral("needle9876"));
            QCOMPARE(reader.searchCount(), 1);
            reader.goToSearchResult(0);
            QVERIFY(reader.currentPage() >= reader.totalPages() - 2);
            page = reader.totalPages() / 2;
            reader.goToPage(page);
            anchor = reader.currentLocatorVariant();
            QVERIFY(anchor.value(QStringLiteral("textOffset")).toInt() > 100);
            QVERIFY(reader.toggleBookmark());
            reader.goToPage(0);
            reader.goToBookmark(0);
            QCOMPARE(reader.currentPage(), page);
            reader.setFontSize(28);
            QVERIFY(reader.isCurrentPageBookmarked());
            reader.goToPage(0);
            reader.goToBookmark(0);
            const int enlarged = reader.currentPage();
            QVERIFY(enlarged > page);
            reader.setFontSize(19);
            QCOMPARE(reader.currentPage(), page);
            reader.closeBook();
        }
        LibraryModel fresh;
        ReaderEngine reopened(&fresh);
        QVERIFY(reopened.openBook(id));
        reopened.setViewSize(650, 400, 1);
        QCOMPARE(reopened.currentPage(), page);
        reopened.goToPage(0);
        QVERIFY(reopened.goToLocator(anchor));
        QCOMPARE(reopened.currentPage(), page);
        anchor.insert(QStringLiteral("bookId"), QStringLiteral("another-book"));
        QVERIFY(!reopened.goToLocator(anchor));
        QVERIFY(!reopened.goToLocator({{QStringLiteral("textOffset"), 9999999}}));
        QCOMPARE(reopened.currentPage(), page);
        QVERIFY(reopened.isCurrentPageBookmarked());
        QVERIFY(!reopened.toggleBookmark());
        QVERIFY(reopened.bookmarks().isEmpty());
    }

    void scrollingBoundariesAndSession()
    {
        LibraryModel lib;
        QCOMPARE(lib.importFiles({sample(QStringLiteral("08_纸上花园·夜与花.cbz"))}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.data(lib.index(0), LibraryModel::IdRole).toString();
        ReaderEngine e(&lib);
        e.setViewSize(1000, 700, 1);
        QVERIFY(e.openBook(id));
        e.scrollBy(2.5 * 700);
        QCOMPARE(e.currentPage(), 2);
        e.scrollBy(7000);
        QCOMPARE(e.currentPage(), e.totalPages() - 1);
        e.scrollBy(300);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.0);
        e.scrollBy(-1.5 * 700);
        QCOMPARE(e.currentPage(), 1);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.5);
        e.closeBook();
        QVERIFY(e.openBook(id));
        QCOMPARE(e.currentPage(), 1);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.5);
        e.goToPage(1);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.0);
        e.setDualPage(true);
        e.scrollBy(700);
        QCOMPARE(e.currentPage(), 2);
        e.scrollBy(280);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.0);
        QTest::qWait(2100);
        e.closeBook();
        QVERIFY(LibraryStore::totalReadingSeconds() >= 2);
        QCOMPARE(LibraryStore::sessionCount(), 1);
    }

    void bookSettingsAndTransientState()
    {
        LibraryModel lib;
        QCOMPARE(lib.importFiles({sample(QStringLiteral("01_山海小记.epub")), sample(QStringLiteral("03_星光下的信.txt"))})
                     .value(QStringLiteral("added")).toInt(), 2);
        const auto a = lib.findBookId(QStringLiteral("山海"));
        const auto b = lib.findBookId(QStringLiteral("星光"));
        ReaderEngine e(&lib);
        e.setViewSize(1050, 650, 1);
        QVERIFY(e.openBook(a));
        e.setFontSize(28);
        e.setTheme(QStringLiteral("night"));
        e.setDualPage(true);
        e.setPenMode(true);
        e.setFocusMode(true);
        e.lookupText(QStringLiteral("山海"));
        e.closeBook();
        QVERIFY(e.openBook(b));
        QCOMPARE(e.fontSize(), 19);
        QCOMPARE(e.theme(), QStringLiteral("paper"));
        QVERIFY(!e.dualPage());
        QVERIFY(!e.penMode() && !e.focusMode() && !e.lookupVisible());
        QVERIFY(e.openBook(a));
        QCOMPARE(e.fontSize(), 28);
        QCOMPARE(e.theme(), QStringLiteral("night"));
        QVERIFY(e.dualPage());
        e.resetTypography();
        e.closeBook();
        QVERIFY(e.openBook(a));
        QCOMPARE(e.fontSize(), 19);
        QCOMPARE(e.theme(), QStringLiteral("paper"));
        QVERIFY(!e.dualPage());
    }

    void protectedPdfCanBeImportedAndUnlocked()
    {
        LibraryModel lib;
        const QString path = sample(QStringLiteral("../tests/data/locked.pdf"));
        const auto result = lib.importFiles({path});
        QCOMPARE(result.value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("locked"));
        ReaderEngine e(&lib);
        e.setViewSize(1000, 700, 1);
        QVERIFY(e.openBook(id));
        QVERIFY(e.pdfPasswordRequired());
        QVERIFY(!e.toggleBookmark());
        QVERIFY(!e.unlockPdf(QStringLiteral("wrong")));
        QVERIFY(e.pdfPasswordRequired());
        QVERIFY(e.unlockPdf(QStringLiteral("read-42")));
        QCOMPARE(e.totalPages(), 2);
        QVERIFY(!e.pdfPasswordRequired());
        e.nextPage();
        e.closeBook();
        QVERIFY(e.openBook(id));
        QVERIFY(e.pdfPasswordRequired());
        QVERIFY(e.unlockPdf(QStringLiteral("read-42")));
        QCOMPARE(e.currentPage(), 1);
        e.setCropMargins(true);
        QVERIFY(!e.canPan());
        QVERIFY(e.beginSelection(487, 330, true));
        e.updateSelection(513, 368);
        e.finishSelection();
        QVERIFY(e.selectedIsPageArea());
        const auto ann = e.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("blue"), {});
        QVERIFY(!ann.isEmpty());
        const auto box = lib.annotations(id).first().toMap();
        const qreal cx = box.value(QStringLiteral("x")).toDouble() + box.value(QStringLiteral("w")).toDouble() * 0.5;
        const qreal cy = box.value(QStringLiteral("y")).toDouble() + box.value(QStringLiteral("h")).toDouble() * 0.5;
        QVERIFY(qAbs(cx - 0.45) < 0.025);
        QVERIFY(qAbs(cy - 0.38) < 0.025);
        e.rotateClockwise();
        QVERIFY(!e.canPan());
        QVERIFY(e.beginSelection(487, 330, true));
        e.updateSelection(513, 368);
        e.finishSelection();
        QVERIFY(!e.addAnnotationFromSelection(QStringLiteral("note"), QStringLiteral("blue"), QStringLiteral("rotated")).isEmpty());
        const auto rotated = lib.annotations(id).first().toMap();
        const qreal rx = rotated.value(QStringLiteral("x")).toDouble() + rotated.value(QStringLiteral("w")).toDouble() * 0.5;
        const qreal ry = rotated.value(QStringLiteral("y")).toDouble() + rotated.value(QStringLiteral("h")).toDouble() * 0.5;
        QVERIFY(qAbs(cx - rx) < 0.005);
        QVERIFY(qAbs(cy - ry) < 0.005);
    }

    void scrolledFixedPageHitTestingAndRotation()
    {
        LibraryModel lib;
        QCOMPARE(lib.importFiles({sample(QStringLiteral("08_纸上花园·夜与花.cbz"))}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.data(lib.index(0), LibraryModel::IdRole).toString();
        ReaderEngine e(&lib);
        e.setViewSize(1000, 700, 1);
        QVERIFY(e.openBook(id));
        e.scrollBy(560);
        QVERIFY(e.beginSelection(490, 480, true));
        e.updateSelection(510, 500);
        e.finishSelection();
        QVERIFY(e.hasSelection());
        QVERIFY(!e.addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("blue"), {}).isEmpty());
        auto ann = lib.annotations(id).first().toMap();
        QCOMPARE(ann.value(QStringLiteral("page")).toInt(), 1);
        QVERIFY(qAbs(ann.value(QStringLiteral("y")).toDouble() - 0.5) < 0.04);
        e.setPenMode(true);
        QVERIFY(e.beginInk(480, 480));
        e.updateInk(540, 510);
        e.finishInk();
        QCOMPARE(e.inkCountOnPage(), 1);
        QVERIFY(e.undoInk());
        e.zoomIn();
        QVERIFY(e.canPan());
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.0);
        e.setPan(0, -99999);
        e.setViewSize(760, 960, 1);
        QVERIFY(qAbs(e.panY()) <= e.panMaxY() + 0.01);
        e.setFitWidth(true);
        QCOMPARE(e.panY(), e.panMaxY());
    }

    void backupRejectsDamageAndCanUndoRestore()
    {
        LibraryModel lib;
        const QString path = writeBook(QStringLiteral("原稿.txt"), QStringLiteral("反复测试备份和还原。").repeated(20000));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("原稿"));
        const auto copy = lib.getBook(id).value(QStringLiteral("filePath")).toString();
        const auto valid = lib.backupAuto();
        QVERIFY(!valid.isEmpty());
        QVERIFY(lib.toggleFavorite(id));
        QVERIFY(lib.saveMarginNote(id, {{QStringLiteral("text"), QStringLiteral("写在备份之后")}}));
        lib.addBookmark(id, 0, 0, 1, QStringLiteral("勿丢失"));
        auto verifyUnchanged = [&] {
            LibraryModel other;
            QCOMPARE(other.favoritesCount(), 1);
            QCOMPARE(other.bookmarks(id).size(), 1);
            QCOMPARE(LibraryStore::loadMarginNote(id).value(QStringLiteral("text")).toString(), QStringLiteral("写在备份之后"));
            QCOMPARE(QFileInfo(copy).size(), QFileInfo(path).size());
        };
        QFile src(valid);
        QVERIFY(src.open(QIODevice::ReadOnly));
        QByteArray bytes = src.readAll();
        src.close();
        const auto lastHeader = bytes.lastIndexOf(QByteArray::fromHex("504b0102"));
        QVERIFY(lastHeader > 0);
        // Keep every path and the database intact, corrupt the CRC of the last file.
        bytes[lastHeader + 16] = char(bytes.at(lastHeader + 16) ^ 1);
        const auto broken = dir + QStringLiteral("/broken.zip");
        QFile f(broken);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(bytes), bytes.size());
        f.close();
        QVERIFY(!lib.restoreBackup(broken).value(QStringLiteral("ok")).toBool());
        verifyUnchanged();

        QString err;
        QVERIFY(backup::write(broken, {{QStringLiteral("library.sqlite"), path}}, &err));
        QVERIFY(!LibraryStore::restoreFrom(broken, &err));
        verifyUnchanged();
        ZipArchive zip;
        QVERIFY(zip.open(valid));
        const auto snapshot = dir + QStringLiteral("/snapshot.sqlite");
        QFile sqlite(snapshot);
        QVERIFY(sqlite.open(QIODevice::WriteOnly));
        QVERIFY(zip.extractTo(QStringLiteral("library.sqlite"), sqlite, 8 * 1024 * 1024));
        sqlite.close();
        QVERIFY(backup::write(broken, {{QStringLiteral("library.sqlite"), snapshot}}, &err));
        QVERIFY(!LibraryStore::restoreFrom(broken, &err)); // missing a book that was present in the snapshot
        verifyUnchanged();
        const auto before = QFileInfo(valid).size();
        QVERIFY(!backup::write(valid, {{QStringLiteral("library.sqlite"), dir + QStringLiteral("/not-there")}}, &err));
        QCOMPARE(QFileInfo(valid).size(), before);
        const auto result = lib.restoreBackup(valid);
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("message")).toString()));
        QCOMPARE(lib.favoritesCount(), 0);
        QCOMPARE(lib.bookmarks(id).size(), 0);
        QVERIFY(LibraryStore::loadMarginNote(id).isEmpty());
        const QDir backups(dir + QStringLiteral("/backups"));
        const auto undo = backups.entryList({QStringLiteral("before-restore-*.zip")}, QDir::Files, QDir::Time);
        QVERIFY(!undo.isEmpty());
        QVERIFY(lib.restoreBackup(backups.filePath(undo.constFirst())).value(QStringLiteral("ok")).toBool());
        verifyUnchanged();

        QVERIFY(QFile::remove(copy));
        QCOMPARE(lib.scanMissing(), 1);
        const auto incomplete = lib.backupAuto();
        QVERIFY(!incomplete.isEmpty());
        QVERIFY(lib.removeBook(id));
        QVERIFY(lib.restoreBackup(incomplete).value(QStringLiteral("ok")).toBool());
        QCOMPARE(lib.missingCount(), 1);
        QCOMPARE(lib.bookmarks(id).size(), 1);
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(lib.missingCount(), 0);
        verifyUnchanged();
    }

    void backupRefusesInUseDatabaseAndOrganizationIsAtomic()
    {
        LibraryModel lib;
        const QString path = writeBook(QStringLiteral("categories.txt"), QStringLiteral("An organized library."));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.findBookId(QStringLiteral("categories"));
        const auto zip = lib.backupAuto();
        QVERIFY(lib.organizeBook(id, {QStringLiteral("散文")}, {QStringLiteral("假期")}));
        QVERIFY(!lib.organizeBook(id, {QStringLiteral("新分类"), QStringLiteral("favorites")}, {QStringLiteral("短篇")}));
        QCOMPARE(LibraryStore::bookCollections(id), QStringList{QStringLiteral("散文")});
        QCOMPARE(LibraryStore::bookTags(id), QStringList{QStringLiteral("假期")});
        QVERIFY(!lib.customCollections().contains(QStringLiteral("新分类")));
        lib.setTagFilter(QStringLiteral("假期"));
        QVERIFY(lib.setBookTags(id, {QStringLiteral("短篇")}));
        QVERIFY(lib.tagFilter().isEmpty());
        QVERIFY(!lib.allTags().contains(QStringLiteral("假期")));
        {
            auto other = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("second-window"));
            other.setDatabaseName(LibraryStore::databaseFile());
            QVERIFY(other.open());
            QSqlQuery query(other);
            QVERIFY(query.exec(QStringLiteral("SELECT id FROM books")));
            QVERIFY(query.next());
            auto current = QSqlDatabase::database(QStringLiteral("moread_library"));
            QVERIFY(QSqlQuery(current).exec(QStringLiteral("PRAGMA busy_timeout=100")));
            QVERIFY(!lib.restoreBackup(zip).value(QStringLiteral("ok")).toBool());
            QCOMPARE(LibraryStore::bookTags(id), QStringList{QStringLiteral("短篇")});
        }
        QSqlDatabase::removeDatabase(QStringLiteral("second-window"));
        QVERIFY(lib.restoreBackup(zip).value(QStringLiteral("ok")).toBool());
        QVERIFY(lib.bookTags(id).isEmpty());
    }

    void htmlOutlineLinksAndScopedStyles()
    {
        const auto html = writeBook(QStringLiteral("outline.html"), QStringLiteral(
            "<html><head><meta charset='utf-8'><style>"
            "blockquote p {font-style: italic} .hide > p.secret.flag {display:none} "
            "div.unused p {display:none} .mark{ font-weight:bold } p.mark{font-weight:normal}"
            "</style></head><body>"
            "<h1>正文一</h1><p><a href='#destination'>跳往第二节</a></p>"
            "<p class='secret flag'>正常正文</p><p class='mark'>没有加粗</p>"
            "<div class='hide'><p class='secret'>留下的文字</p><p class='secret flag'>应当隐藏</p></div>"
            "<blockquote><p>仅引用斜体</p></blockquote>"
            "<p><a href='https://example.org/a?x=1&amp;y=2'>外链标签</a>"
            "<a href='file:///tmp/other'>普通文本</a></p>")
            + QStringLiteral("<p>这是正常的正文。</p>").repeated(55)
            + QStringLiteral("<h2 id='destination'>第二节</h2><p>正文结尾</p></body></html>"));
        const auto book = BookLoader::load(html);
        const auto raw = book.chapters.first().html;
        QVERIFY(raw.contains(QStringLiteral("<i>仅引用斜体</i>")));
        QTextDocument article;
        article.setHtml(raw);
        const auto body = article.find(QStringLiteral("正常正文"));
        QVERIFY(!body.isNull());
        QVERIFY(!body.charFormat().fontItalic() && body.charFormat().fontWeight() < QFont::DemiBold);
        QVERIFY(raw.contains(QStringLiteral("留下的文字")));
        QVERIFY(!raw.contains(QStringLiteral("应当隐藏")));
        QVERIFY(!raw.contains(QStringLiteral("<b>没有加粗")));
        QVERIFY(raw.contains(QStringLiteral("https://example.org/a?x=1&amp;y=2")));
        QVERIFY(!raw.contains(QStringLiteral("file:///")));
        QCOMPARE(book.toc.size(), 2);
        QCOMPARE(book.toc.at(1).level, 1);
        LibraryModel lib;
        QCOMPARE(lib.importFiles({html}).value(QStringLiteral("added")).toInt(), 1);
        ReaderEngine e(&lib);
        e.setViewSize(650, 400, 1);
        QVERIFY(e.openBook(lib.findBookId(QStringLiteral("outline"))));
        QVERIFY(e.totalPages() > 2);
        QVERIFY(e.toc().at(1).toMap().value(QStringLiteral("pageIndex")).toInt() > 0);
        const QPoint link = firstLink(e);
        QVERIFY(!link.isNull());
        QVERIFY(!e.hasLinkAt(585, link.y()));
        QVERIFY(e.activateLinkAt(link.x(), link.y()));
        QVERIFY(!e.footnoteVisible());
        const int end = e.currentPage();
        QCOMPARE(end, e.toc().at(1).toMap().value(QStringLiteral("pageIndex")).toInt());
        e.goBack();
        QCOMPARE(e.currentPage(), 0);
        e.goForward();
        QCOMPARE(e.currentPage(), end);
        e.goToToc(0);
        QCOMPARE(e.currentPage(), 0);
        e.goToToc(1);
        QCOMPARE(e.currentPage(), end);
    }

    void markdownHeadingLinkAndEpubChapterPaths()
    {
        const auto md = writeBook(QStringLiteral("test.md"), QStringLiteral(
            "# 起点\n\n[跳转](#中文-target)\n\n# 第二章\n\n## 中文 Target\n\n结尾\n\n## 中文 Target\n\n重复标题"));
        const auto book = BookLoader::load(md);
        QCOMPARE(book.toc.size(), 4);
        QCOMPARE(book.toc.at(2).anchor, QStringLiteral("中文-target"));
        QCOMPARE(book.toc.at(3).anchor, QStringLiteral("中文-target-1"));
        LibraryModel lib;
        QCOMPARE(lib.importFiles({md}).value(QStringLiteral("added")).toInt(), 1);
        ReaderEngine e(&lib);
        e.setViewSize(650, 400, 1);
        QVERIFY(e.openBook(lib.findBookId(QStringLiteral("起点"))));
        const auto first = firstLink(e);
        QVERIFY(!first.isNull());
        QVERIFY(e.activateLinkAt(first.x(), first.y()));
        QCOMPARE(e.currentChapter(), 1);
        e.goBack();
        QCOMPARE(e.currentChapter(), 0);
        e.closeBook();

        const auto opf = writeBook(QStringLiteral("content.opf"), QStringLiteral(
            "<package><metadata><title>链接小册</title><meta property='date'>2026</meta></metadata>"
            "<manifest><item id='one' href='a/start.xhtml' media-type='application/xhtml+xml'/>"
            "<item id='two' href='b/next.xhtml' media-type='application/xhtml+xml'/></manifest>"
            "<spine><itemref idref='one'/><itemref idref='two'/></spine></package>"));
        const auto a = writeBook(QStringLiteral("start.xhtml"), QStringLiteral(
            "<html><body><p><a href='../b/next.xhtml#shared'>下一章</a></p><p id='shared'>这里是第一个同名锚点</p></body></html>"));
        const auto b = writeBook(QStringLiteral("next.xhtml"), QStringLiteral(
            "<html><body><p id='shared'><a href='#fn1'>看脚注</a></p><aside id='fn1' role='doc-footnote'>只读这条脚注。</aside>"
            "<p>后面是完全无关的正文。</p></body></html>"));
        const QString epub = dir + QStringLiteral("/link.epub");
        QString err;
        QVERIFY(backup::write(epub, {{QStringLiteral("content.opf"), opf}, {QStringLiteral("a/start.xhtml"), a},
                                     {QStringLiteral("b/next.xhtml"), b}}, &err));
        const auto imported = lib.importFiles({epub});
        QCOMPARE(imported.value(QStringLiteral("added")).toInt(), 1);
        QVERIFY(e.openBook(lib.findBookId(QStringLiteral("链接小册"))));
        const auto jump = firstLink(e);
        QVERIFY(!jump.isNull());
        QVERIFY(e.activateLinkAt(jump.x(), jump.y()));
        QCOMPARE(e.currentChapter(), 1);
        QVERIFY(!e.footnoteVisible());
        const auto note = firstLink(e);
        QVERIFY(!note.isNull());
        QVERIFY(e.activateLinkAt(note.x(), note.y()));
        QVERIFY(e.footnoteVisible());
        QCOMPARE(e.footnoteText(), QStringLiteral("只读这条脚注。"));
        e.closeFootnote();
        QVERIFY(!e.footnoteVisible());
        e.goBack();
        QCOMPARE(e.currentChapter(), 0);
    }

    void copiedDocumentsKeepLocalImagesAndStyles()
    {
        const auto imgPath = dir + QStringLiteral("/assets/插 图.png");
        QVERIFY(QDir().mkpath(dir + QStringLiteral("/assets")));
        QImage img(100, 40, QImage::Format_RGB32);
        img.fill(Qt::green);
        QVERIFY(img.save(imgPath));
        const auto css = writeBook(QStringLiteral("assets/style.css"), QStringLiteral("p { font-style: italic; }"));
        const auto html = writeBook(QStringLiteral("assets-page.html"), QStringLiteral(
            "<html><head><link rel='stylesheet' href='assets/style.css'></head>"
            "<body><p>正文样式</p><img src='assets/插%20图.png'></body></html>"));
        const auto md = writeBook(QStringLiteral("assets-markdown.md"), QStringLiteral("# 插图示例\n\n![图](assets/插%20图.png)\n\n说明。"));
        LibraryModel lib;
        QCOMPARE(lib.importFiles({md, html}).value(QStringLiteral("added")).toInt(), 2);
        const auto htmlId = lib.findBookId(QStringLiteral("assets-page"));
        const auto mdId = lib.findBookId(QStringLiteral("插图示例"));
        const auto copiedHtml = lib.getBook(htmlId).value(QStringLiteral("filePath")).toString();
        const auto copiedMd = lib.getBook(mdId).value(QStringLiteral("filePath")).toString();
        QVERIFY(QFile::remove(imgPath));
        QVERIFY(QFile::remove(css));
        auto verifyCopies = [&] {
            auto h = BookLoader::load(copiedHtml);
            QCOMPARE(h.resources.size(), 1);
            QVERIFY(h.chapters.first().html.contains(QStringLiteral("<i>正文样式</i>")));
            QCOMPARE(BookLoader::load(copiedMd).resources.size(), 1);
        };
        verifyCopies();
        const auto backup = lib.backupAuto();
        QVERIFY(!backup.isEmpty());
        QCOMPARE(lib.removeBooks({htmlId, mdId}), 2);
        QVERIFY(QDir(LibraryStore::booksDir()).entryList(QDir::Files).isEmpty());
        QVERIFY(QFile::exists(html));
        QVERIFY(QFile::exists(md));
        QVERIFY(lib.restoreBackup(backup).value(QStringLiteral("ok")).toBool());
        verifyCopies();
    }

    void sessionsCrossingMidnight()
    {
        LibraryModel lib;
        QSqlQuery q(QSqlDatabase::database(QStringLiteral("moread_library")));
        const qint64 midnight = QDate::currentDate().startOfDay().toMSecsSinceEpoch();
        auto insert = [&](int start, int end) {
            q.prepare(QStringLiteral("INSERT INTO reading_sessions(book_id,started_at,ended_at,seconds) VALUES('test',?,?,?)"));
            q.addBindValue(midnight + start * 1000LL);
            q.addBindValue(midnight + end * 1000LL);
            q.addBindValue(end - start);
            return q.exec();
        };
        QVERIFY(insert(-400, -300));
        QVERIFY(insert(-90, 12));
        QVERIFY(insert(20, 45));
        QCOMPARE(LibraryStore::totalReadingSeconds(), 227);
        QCOMPARE(LibraryStore::todayReadingSeconds(), 37);
    }

    void fullLibrarySearchLongChaptersAndPdf()
    {
        LibraryModel lib;
        const auto longPath = writeBook(QStringLiteral("long.html"), QStringLiteral("<html><body><p>")
            + QStringLiteral("平常的一句话，").repeated(20000) + QStringLiteral("终点文字XYZ</p></body></html>"));
        const QString pdf = sample(QStringLiteral("06_阅读的艺术.pdf"));
        QCOMPARE(lib.importFiles({longPath, pdf, QStringLiteral(MOREAD_SAMPLES_DIR "/../tests/data/locked.pdf")})
                     .value(QStringLiteral("added")).toInt(), 3);
        QTRY_COMPARE_WITH_TIMEOUT(lib.pendingIndexes(), 0, 10000);
        const auto hits = lib.searchLibrary(QStringLiteral("终点文字XYZ"));
        QCOMPARE(hits.size(), 1);
        const auto pdfHits = lib.searchLibrary(QStringLiteral("把一本书读旧"));
        QVERIFY(!pdfHits.isEmpty());
        QCOMPARE(pdfHits.first().toMap().value(QStringLiteral("bookId")).toString(), lib.findBookId(QStringLiteral("阅读的艺术")));
        QSet<int> pages;
        for (const auto &hit : pdfHits)
            pages.insert(hit.toMap().value(QStringLiteral("chapter")).toInt());
        QCOMPARE(pages, (QSet<int>{1, 2}));
        QVERIFY(lib.searchLibrary(QStringLiteral("MoRead page")).isEmpty());
        QVERIFY(lib.rebuildSearchIndexAll() >= 3);
        QTRY_COMPARE_WITH_TIMEOUT(lib.pendingIndexes(), 0, 10000);
        QCOMPARE(lib.searchLibrary(QStringLiteral("终点文字XYZ")).size(), 1);
        LibraryModel reopened;
        QCOMPARE(reopened.pendingIndexes(), 0);
        QVERIFY(!reopened.searchLibrary(QStringLiteral("把一本书读旧")).isEmpty());
    }

    void readerMoreThanTwoHundredMatches()
    {
        LibraryModel lib;
        const auto md = writeBook(QStringLiteral("matches.md"), QStringLiteral("# 开始\n\n")
            + QStringLiteral("落日。").repeated(410) + QStringLiteral("\n\n# 第二章\n\n最后的落日。"));
        QCOMPARE(lib.importFiles({md}).value(QStringLiteral("added")).toInt(), 1);
        ReaderEngine e(&lib);
        e.setViewSize(650, 400, 1);
        QVERIFY(e.openBook(lib.findBookId(QStringLiteral("开始"))));
        e.setSearchQuery(QStringLiteral("落日"));
        QCOMPARE(e.searchCount(), 200);
        QVERIFY(e.moreSearchResults());
        e.goToSearchResult(199);
        e.nextSearchResult();
        QCOMPARE(e.currentSearchIndex(), 200);
        QCOMPARE(e.searchCount(), 400);
        e.loadMoreSearchResults();
        QCOMPARE(e.searchCount(), 411);
        QVERIFY(!e.moreSearchResults());
        QCOMPARE(e.currentSearchIndex(), 200);
        e.searchFromChapter(QStringLiteral("落日"), 1);
        QCOMPARE(e.searchResults().last().toMap().value(QStringLiteral("chapter")).toInt(), 1);
        e.goToSearchResult(e.searchCount() - 1);
        QCOMPARE(e.currentChapter(), 1);
    }

    void longNotesExportAndSaveFailure()
    {
        LibraryModel lib;
        const QString path = writeBook(QStringLiteral("notebook.txt"), QStringLiteral("A notebook page. ").repeated(500));
        QCOMPARE(lib.importFiles({path}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.data(lib.index(0), LibraryModel::IdRole).toString();
        const auto note = QStringLiteral("测试笔记 · 正文 · ").repeated(780) + QStringLiteral("完整末尾");
        const auto ann = lib.addAnnotation(id, {{QStringLiteral("type"), QStringLiteral("note")},
                                                {QStringLiteral("note"), note}, {QStringLiteral("pos"), 3800}});
        QVERIFY(!ann.isEmpty());
        QCOMPARE(lib.annotations(id).first().toMap().value(QStringLiteral("note")).toString(), note);
        ReaderEngine e(&lib);
        e.setViewSize(650, 400, 1);
        QVERIFY(e.openBook(id));
        const auto edited = note + QStringLiteral("更新");
        QVERIFY(e.updateAnnotationNote(ann, edited));
        QVERIFY(!e.updateAnnotationNote(QStringLiteral("already-removed"), note));
        const auto marginText = QStringLiteral("书页边栏上的笔记");
        QVERIFY(lib.saveMarginNote(id, {{QStringLiteral("text"), marginText}}));
        const auto md = e.exportAnnotations(QStringLiteral("md"));
        QVERIFY(!md.isEmpty());
        QVERIFY(md != e.exportAnnotations(QStringLiteral("md")));
        QFile f(md);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const auto content = QString::fromUtf8(f.readAll());
        QVERIFY(content.contains(edited));
        QVERIFY(content.contains(marginText));
        const auto position = e.annotationsVariant().first().toMap().value(QStringLiteral("location")).toString();
        QVERIFY(!position.contains(QStringLiteral("第 1 页")));
        QVERIFY(content.contains(position));
        QFile json(e.exportAnnotations(QStringLiteral("json")));
        QVERIFY(json.open(QIODevice::ReadOnly));
        const auto saved = QJsonDocument::fromJson(json.readAll()).object();
        QCOMPARE(saved[QStringLiteral("marginNote")].toObject()[QStringLiteral("text")].toString(), marginText);
        QCOMPARE(saved[QStringLiteral("annotations")].toArray().first().toObject()[QStringLiteral("note")].toString(), edited);
        e.closeBook();
        LibraryModel reopened;
        QCOMPARE(reopened.annotations(id).first().toMap().value(QStringLiteral("note")).toString(), edited);
    }

    void erasingSparseInkIsAtomic()
    {
        LibraryModel lib;
        QCOMPARE(lib.importFiles({sample(QStringLiteral("08_纸上花园·夜与花.cbz"))}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = lib.data(lib.index(0), LibraryModel::IdRole).toString();
        ReaderEngine e(&lib);
        e.setViewSize(1000, 700, 1);
        QVERIFY(e.openBook(id));
        e.setPenMode(true);
        QVERIFY(e.beginInk(380, 350));
        e.updateInk(620, 350);
        e.finishInk();
        QCOMPARE(e.inkCountOnPage(), 1);
        const auto original = lib.annotationRecords(id).first();
        QCOMPARE(original.points.size(), 2);
        // Reject the insert of the second fragment. The original must still exist.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Library write failed: .*UNIQUE constraint failed: annotations.id.*")));
        QVERIFY(!lib.replaceAnnotations(id, {original.id}, {original, original}));
        QCOMPARE(lib.annotationRecords(id).size(), 1);
        LibraryModel afterFailure;
        QCOMPARE(afterFailure.annotationRecords(id).first().points, original.points);
        e.eraseInkAt(500, 380, 500, 320);
        QCOMPARE(e.inkCountOnPage(), 2);
        LibraryModel afterCut;
        QCOMPARE(afterCut.annotationRecords(id).size(), 2);
        for (const auto &part : afterCut.annotationRecords(id)) {
            QVERIFY(part.points.size() >= 2);
            QVERIFY(part.points.last().x() < 0.5 || part.points.first().x() > 0.5);
        }
        QCOMPARE(e.clearInkOnCurrentPage(), 2);
        QVERIFY(lib.annotations(id).isEmpty());
    }

    void backgroundImportReportsResultsAndCancels()
    {
        LibraryModel lib;
        QSignalSpy finished(&lib, &LibraryModel::importFinished);
        QSignalSpy progress(&lib, &LibraryModel::importProgressChanged);
        const auto text = writeBook(QStringLiteral("import - 中文.txt"), QStringLiteral("后台导入内容"));
        const auto empty = writeBook(QStringLiteral("blank.txt"), {});
        QVERIFY(lib.startImport({QUrl::fromLocalFile(text), text, empty}, false, true));
        QVERIFY(lib.busy());
        QVERIFY(!lib.startImport({text}));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        const auto result = finished.takeFirst().first().toMap();
        QVERIFY(!lib.busy());
        QVERIFY(progress.count() >= 4);
        QCOMPARE(result.value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("duplicates")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("failed")).toInt(), 1);
        QVERIFY(result.value(QStringLiteral("firstError")).toString().contains(QStringLiteral("blank.txt")));
        const auto id = result.value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        QVERIFY(lib.startImport({text}, false, true));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.takeFirst().first().toMap().value(QStringLiteral("firstId")).toString(), id);
        const auto second = writeBook(QStringLiteral("cancel.txt"), QStringLiteral("should not be added"));
        QVERIFY(lib.startImport({second}));
        lib.cancelImport();
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(finished.takeFirst().first().toMap().value(QStringLiteral("canceled")).toBool());
        QCOMPARE(lib.totalCount(), 1);
        QVERIFY(lib.startImport({QStringLiteral(MOREAD_SAMPLES_DIR)}, true));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
        QCOMPARE(finished.takeFirst().first().toMap().value(QStringLiteral("added")).toInt(), 8);
        QCOMPARE(lib.totalCount(), 9);
        QTRY_COMPARE_WITH_TIMEOUT(lib.pendingIndexes(), 0, 10000);
        QVERIFY(!lib.searchLibrary(QStringLiteral("后台导入内容")).isEmpty());
    }

    void movedReferenceRejectsWrongFileAndRetainsNotes()
    {
        LibraryModel lib;
        const auto path = writeBook(QStringLiteral("oldname.txt"), QStringLiteral("书架引用文件原文。"));
        const auto imported = lib.importFilesLinked({path});
        const auto id = imported.value(QStringLiteral("firstId")).toString();
        QVERIFY(!id.isEmpty());
        const auto noteId = lib.addAnnotation(id, {{QStringLiteral("note"), QStringLiteral("保留笔记")}});
        QVERIFY(!noteId.isEmpty());
        const auto moved = dir + QStringLiteral("/newname.txt");
        QVERIFY(QFile::rename(path, moved));
        QVERIFY(lib.getBook(id).value(QStringLiteral("missing")).toBool());
        const auto wrong = writeBook(QStringLiteral("wrong.txt"), QStringLiteral("完全不同的一本书。"));
        QVERIFY(!lib.restoreMissingBook(id, wrong).value(QStringLiteral("ok")).toBool());
        QVERIFY(lib.getBook(id).value(QStringLiteral("missing")).toBool());
        QVERIFY(lib.restoreMissingBook(id, moved).value(QStringLiteral("ok")).toBool());
        LibraryModel reopened;
        QCOMPARE(reopened.getBook(id).value(QStringLiteral("filePath")).toString(), moved);
        QVERIFY(reopened.getBook(id).value(QStringLiteral("linkMode")).toBool());
        QVERIFY(!reopened.getBook(id).value(QStringLiteral("missing")).toBool());
        QCOMPARE(reopened.annotationRecords(id).first().note, QStringLiteral("保留笔记"));
        QVERIFY(reopened.removeBook(id));
        QVERIFY(QFileInfo::exists(moved));
    }

    void comicBadPageKeepsPageNumbers()
    {
        const auto bad = writeBook(QStringLiteral("bad.jpg"), QStringLiteral("unreadable image"));
        const auto good = dir + QStringLiteral("/good.png");
        QImage img(100, 160, QImage::Format_RGB32);
        img.fill(Qt::blue);
        QVERIFY(img.save(good));
        const auto cbz = dir + QStringLiteral("/pages.cbz");
        QString err;
        QVERIFY(backup::write(cbz, {{QStringLiteral("1.png"), good}, {QStringLiteral("10.png"), good},
                                    {QStringLiteral("2.jpg"), bad}, {QStringLiteral("._1.png"), bad}}, &err));
        const auto book = BookLoader::load(cbz);
#ifdef MOREAD_READER_SANDBOX
        QVERIFY(book.isolated && !book.comicArchive && book.imagePage && book.previewPage);
#else
        QVERIFY(book.comicArchive);
#endif
        QVERIFY(book.resources.isEmpty());
        QCOMPARE(book.comicPages, QStringList({QStringLiteral("1.png"), QStringLiteral("2.jpg"), QStringLiteral("10.png")}));
        LibraryModel lib;
        const auto id = lib.importFiles({cbz}).value(QStringLiteral("firstId")).toString();
        ReaderEngine e(&lib);
        e.setViewSize(720, 600, 1);
        QVERIFY(e.openBook(id));
        QCOMPARE(e.totalPages(), 3);
        e.goToPage(1);
        QImage screen(720, 600, QImage::Format_RGB32);
        screen.fill(Qt::white);
        QPainter painter(&screen);
        e.paintSpread(&painter, screen.rect(), 1, 1.0);
        QVERIFY(screen.pixelColor(360, 300) != QColor(Qt::blue));
        e.nextPage();
        QCOMPARE(e.currentPage(), 2);
        e.paintSpread(&painter, screen.rect(), 2, 1.0);
        QCOMPARE(screen.pixelColor(360, 300), QColor(Qt::blue));
    }

    void interruptedLegacyMigrationCanRecover()
    {
        const auto first = QStringLiteral(R"({"id":"first","title":"故乡","fileName":"故乡.txt","format":"txt",
            "bookmarks":[{"excerpt":"村口"}],"tags":["文学"],"collections":["散文"],
            "settings":{"fontSize":25},"marginNote":{"text":"重读"}})");
        const auto legacy = QStringLiteral("library.json");
        const auto broken = QStringLiteral("{\"books\":[%1,%1]}").arg(first);
        QVERIFY(!writeBook(legacy, broken).isEmpty());
        LibraryModel lib;
        QVERIFY(lib.loadError().contains(QStringLiteral("第 2 条")));
        QCOMPARE(lib.totalCount(), 0);
        QSqlQuery query(QSqlDatabase::database(QStringLiteral("moread_library")));
        QVERIFY(query.exec(QStringLiteral("SELECT (SELECT COUNT(*) FROM books),"
            "(SELECT COUNT(*) FROM meta WHERE key='initialized'),(SELECT COUNT(*) FROM bookmarks),"
            "(SELECT COUNT(*) FROM margin_notes)")));
        QVERIFY(query.next());
        for (int i = 0; i < 4; ++i)
            QCOMPARE(query.value(i).toInt(), 0);
        query.finish();
        QFile source(LibraryStore::libraryFile());
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(source.readAll(), broken.toUtf8());
        source.close();
        QVERIFY(!writeBook(legacy, QStringLiteral("{\"books\":[%1]}").arg(first)).isEmpty());
        lib.refresh();
        QVERIFY(lib.loadError().isEmpty());
        QCOMPARE(lib.totalCount(), 1);
        const auto id = QStringLiteral("first");
        QCOMPARE(lib.bookmarks(id).first().toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("村口"));
        QCOMPARE(lib.bookTags(id), QStringList{QStringLiteral("文学")});
        QCOMPARE(lib.bookCollections(id), QStringList{QStringLiteral("散文")});
        QCOMPARE(lib.marginNote(id).value(QStringLiteral("text")).toString(), QStringLiteral("重读"));
        QVERIFY(LibraryStore::loadBookSettings(id).contains(QStringLiteral("25")));
    }

    void passiveResizePreservesOtherWindowProgress()
    {
        BookRecord book;
        book.id = QStringLiteral("shared-resume");
        book.format = QStringLiteral("txt");
        book.fileName = writeBook(QStringLiteral("resume.txt"),
                                   QStringLiteral("一段正文，足够分成好几页。\n").repeated(260));
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        QTRY_COMPARE(lib.pendingIndexes(), 0);
        ReaderEngine e(&lib);
        e.setViewSize(750, 570, 1);
        QVERIFY(e.openBook(book.id));
        QVERIFY(e.totalPages() > 5);
        e.goToPage(4);
        const auto anchor = e.currentLocatorVariant();
        e.goToPage(1);
        e.scrollBy(40);
        e.setReadingActive(false);
        const auto name = QStringLiteral("other_progress");
        {
            auto other = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            other.setDatabaseName(LibraryStore::databaseFile());
            QVERIFY(other.open());
            QSqlQuery q(other);
            QVERIFY(q.prepare(QStringLiteral("UPDATE books SET title='已改名', favorite=1, progress_locator=? WHERE id=?")));
            q.addBindValue(QString::fromUtf8(QJsonDocument::fromVariant(anchor).toJson()));
            q.addBindValue(book.id);
            QVERIFY(q.exec());
            other.close();
        }
        QSqlDatabase::removeDatabase(name);
        e.setViewSize(1000, 620, 1);
        QTest::qWait(320);
        e.closeBook();
        lib.refreshIfChanged();
        QCOMPARE(lib.favoritesCount(), 1);
        QCOMPARE(lib.findBookId(QStringLiteral("已改名")), book.id);
        e.setViewSize(750, 570, 1);
        QVERIFY(e.openBook(book.id));
        QCOMPARE(e.currentPage(), 4);
    }

    void txtCompactHeadingsAndUntouchedDialogue()
    {
        BookRecord book;
        book.id = QStringLiteral("chapters-text");
        book.format = QStringLiteral("txt");
        book.fileName = writeBook(QStringLiteral("titles.txt"),
            QStringLiteral("\n书名：《来信》 作者：林晓\r\n\r\n第１章初见\r\n来信写道。\r\n作者：这句话留在正文里。\r\n"
                           "第二章 再会\n三天后，他们再度\ufeff见面。\nchapter iii - Goodbye\nThe end.\n"));
        book.linkMode = true;
        const auto data = BookLoader::load(book.fileName);
        QCOMPARE(data.title, QStringLiteral("来信"));
        QCOMPARE(data.author, QStringLiteral("林晓"));
        QCOMPARE(data.chapters.size(), 3);
        QVERIFY(data.chapters.first().html.contains(QStringLiteral("作者：这句话留在正文里。")));
        QVERIFY(data.chapters.at(1).html.contains(QStringLiteral("再度见面")));
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        ReaderEngine e(&lib);
        e.setViewSize(650, 400, 1);
        QVERIFY(e.openBook(book.id));
        e.setSearchQuery(QStringLiteral("再会"));
        QCOMPARE(e.searchCount(), 1);
        e.goToSearchResult(0);
        QCOMPARE(e.currentChapter(), 1);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("textOffset")).toInt(), 0);
        QImage canvas(650, 400, QImage::Format_RGB32);
        QPainter painter(&canvas);
        e.paintSpread(&painter, canvas.rect(), e.currentPage(), 1.0);
        painter.end();
        int markedPixels = 0;
        for (int y = 2; y < 26; ++y)
            for (int x = 170; x < 480; ++x)
                markedPixels += qGray(canvas.pixel(x, y)) < 185;
        QVERIFY(markedPixels > 10);
        QTRY_COMPARE(lib.pendingIndexes(), 0);
        const auto results = lib.searchLibrary(QStringLiteral("第１章初见"));
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.first().toMap().value(QStringLiteral("chapter")).toInt(), 0);
        const QByteArray shortText("a\0b\0c\0d\0", 8);
        QCOMPARE(decodeText(shortText), QStringLiteral("abcd"));
    }

    void pdfWhitespaceAndNonBmpQueries()
    {
        BookRecord book;
        book.id = QStringLiteral("pdf-query");
        book.format = QStringLiteral("pdf");
        book.fileName = QFINDTESTDATA("data/reading_text.pdf");
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        ReaderEngine e(&lib);
        e.setViewSize(920, 600, 1);
        QVERIFY(e.openBook(book.id));
        e.setSearchQuery(QStringLiteral("📖"));
        QCOMPARE(e.searchCount(), 0);
        e.setSearchQuery(QStringLiteral("artof r eadingaQUIET"));
        QCOMPARE(e.searchCount(), 1);
        e.zoomIn();
        e.goToSearchResult(0);
        QCOMPARE(e.currentSearchIndex(), 0);
        QVERIFY(e.panX() != 0 || e.panY() != 0);
        e.setSearchQuery(QStringLiteral("A"));
        QCOMPARE(e.searchCount(), 4);
    }

    void rotatedDarkThumbnailsAndLandscapeCover()
    {
        BookRecord book;
        book.id = QStringLiteral("pdf-thumbnail");
        book.format = QStringLiteral("pdf");
        book.fileName = QFINDTESTDATA("data/reading_text.pdf");
        book.linkMode = true;
        const QImage cover = QImage::fromData(BookLoader::renderPdfCoverData(book.fileName, 280));
        QCOMPARE(cover.size(), QSize(280, 200));
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        ReaderEngine reader(&lib);
        reader.setViewSize(920, 600, 1);
        QVERIFY(reader.openBook(book.id));
        const auto thumbnail = [&]() {
            const auto payload = reader.pdfThumbnail(0, 100).section(QLatin1Char(','), 1);
            return QImage::fromData(QByteArray::fromBase64(payload.toLatin1()));
        };
        const QImage light = thumbnail();
        QCOMPARE(light.size(), QSize(100, 71));
        QCOMPARE(light.pixelColor(1, 1), QColor(Qt::white));
        reader.rotateClockwise();
        const QImage rotated = thumbnail();
        QCOMPARE(rotated.size(), QSize(100, 140));
        reader.setPdfDark(true);
        const QImage dark = thumbnail();
        QCOMPARE(dark.size(), rotated.size());
        QCOMPARE(dark.pixelColor(1, 1), QColor(Qt::black));
    }

    void replaceSharedTransparentCover()
    {
        BookRecord first;
        first.id = QStringLiteral("shared-cover-a");
        first.fileName = QStringLiteral("a.txt");
        first.coverName = QStringLiteral("shared.png");
        BookRecord second = first;
        second.id = QStringLiteral("shared-cover-b");
        second.fileName = QStringLiteral("b.txt");
        const auto original = QDir(LibraryStore::coversDir()).filePath(first.coverName);
        QImage image(120, 150, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(original));
        const auto replacement = QDir(dir).filePath(QStringLiteral("replacement.png"));
        image.fill(Qt::transparent);
        QVERIFY(image.save(replacement));
        QVERIFY(LibraryStore::saveRecords({first, second}));
        LibraryModel lib;
        QVERIFY(lib.setBookCoverFromFile(first.id, replacement));
        LibraryModel reopened;
        const auto path = reopened.getBook(first.id).value(QStringLiteral("coverUrl")).toUrl().toLocalFile();
        QVERIFY(!path.isEmpty() && path != original);
        QCOMPARE(QImage(path).pixelColor(30, 30), QColor(Qt::white));
        QCOMPARE(QImage(original).pixelColor(30, 30), QColor(Qt::blue));
    }

    void resumeZoomedPageAcrossSizesAndHistory()
    {
        BookRecord book;
        book.id = QStringLiteral("pdf-position");
        book.format = QStringLiteral("pdf");
        book.fileName = sample(QStringLiteral("06_阅读的艺术.pdf"));
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        {
            ReaderEngine reader(&lib);
            reader.setViewSize(920, 600, 1);
            QVERIFY(reader.openBook(book.id));
            reader.setFitWidth(true);
            reader.zoomIn();
            QVERIFY(reader.panMaxX() > 0 && reader.panMaxY() > 0);
            reader.setPan(reader.panMaxX() / 4, -reader.panMaxY() * 0.6);
            QVERIFY(reader.toggleBookmark());
            reader.jumpToPage(2);
            reader.setPan(-reader.panMaxX(), reader.panMaxY() / 2);
            reader.goToBookmark(0);
            QCOMPARE(reader.currentPage(), 0);
            QCOMPARE(reader.panX(), reader.panMaxX() / 4);
            QCOMPARE(reader.panY(), -reader.panMaxY() * 0.6);
            reader.setViewSize(1120, 660, 1);
            reader.goBack();
            QCOMPARE(reader.currentPage(), 2);
            QCOMPARE(reader.panX(), -reader.panMaxX());
            QCOMPARE(reader.panY(), reader.panMaxY() / 2);
            reader.setPan(0, -reader.panMaxY());
            reader.closeBook(); // before the delayed position write fires
        }
        LibraryModel reopened;
        ReaderEngine fresh(&reopened);
        QVERIFY(fresh.openBook(book.id)); // initial window geometry isn't known yet
        fresh.setViewSize(750, 520, 1);
        QCOMPARE(fresh.currentPage(), 2);
        QCOMPARE(fresh.zoomPercent(), 125);
        QVERIFY(fresh.fitWidth());
        QCOMPARE(fresh.panY(), -fresh.panMaxY());
        QCOMPARE(fresh.panX(), 0.0);
        fresh.fitPage();
        fresh.closeBook();
        const auto info = reopened.getBook(book.id);
        QVERIFY(!info.value(QStringLiteral("progressLocator")).toMap().contains(QStringLiteral("pan")));
    }

    void rightPageAnchorAndImmediateReopen()
    {
        BookRecord book;
        book.id = QStringLiteral("dual-right");
        book.format = QStringLiteral("txt");
        book.fileName = writeBook(QStringLiteral("dual-right.txt"),
                                   QStringLiteral("这是书中按页寻找的文字，记录右边一页的开头。\n").repeated(380));
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        LibraryModel lib;
        ReaderEngine e(&lib);
        e.setViewSize(1140, 600, 1);
        QVERIFY(e.openBook(book.id));
        e.setDualPage(true);
        QVERIFY(e.activeDual());
        QVERIFY(e.totalPages() > 7);
        e.jumpToPage(5);
        QCOMPARE(e.currentPage(), 4);
        const auto right = e.currentLocatorVariant();
        e.goToPage(4);
        QVERIFY(e.currentLocatorVariant().value(QStringLiteral("textOffset")).toInt()
                < right.value(QStringLiteral("textOffset")).toInt());
        e.jumpToPage(5);
        e.setDualPage(false);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("textOffset")), right.value(QStringLiteral("textOffset")));
        e.scrollBy(180);
        const int page = e.currentPage();
        QVERIFY(e.openBook(book.id));
        QCOMPARE(e.currentPage(), page);
        QCOMPARE(e.currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.3);
    }

    void concurrentMarginsRetainBothDrafts()
    {
        LibraryModel lib;
        const auto path = writeBook(QStringLiteral("margin.txt"), QStringLiteral("边注同时修改"));
        const auto id = lib.importFiles({path}).value(QStringLiteral("firstId")).toString();
        const QVariantMap a{{QStringLiteral("text"), QStringLiteral("第一份")}};
        const QVariantMap b{{QStringLiteral("text"), QStringLiteral("另一份")}};
        const auto base = lib.marginNote(id);
        const auto name = QStringLiteral("margin_other");
        {
            auto other = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            other.setDatabaseName(LibraryStore::databaseFile());
            QVERIFY(other.open());
            QSqlQuery q(other);
            QVERIFY(q.prepare(QStringLiteral("INSERT INTO margin_notes(book_id,json,updated_at) VALUES(?,?,?)")));
            q.addBindValue(id);
            q.addBindValue(QString::fromUtf8(QJsonDocument::fromVariant(a).toJson()));
            q.addBindValue(QDateTime::currentMSecsSinceEpoch());
            QVERIFY(q.exec());
            other.close();
        }
        QSqlDatabase::removeDatabase(name);
        const auto conflict = lib.saveMarginRevision(id, base, b);
        QVERIFY(!conflict.value(QStringLiteral("ok")).toBool());
        QVERIFY(conflict.value(QStringLiteral("conflict")).toBool());
        QCOMPARE(conflict.value(QStringLiteral("current")).toMap(), a);
        QCOMPARE(lib.marginNote(id), a);
        const auto draft = lib.exportMarginDraft(id, b);
        QFile f(draft);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("text")).toString(), b.value(QStringLiteral("text")).toString());
        QVERIFY(lib.saveMarginRevision(id, a, b).value(QStringLiteral("ok")).toBool());
        QCOMPARE(lib.marginNote(id), b);
        const auto json = lib.exportJson();
        QFile exportFile(json);
        QVERIFY(exportFile.open(QIODevice::ReadOnly));
        const auto record = QJsonDocument::fromJson(exportFile.readAll()).object().value(QStringLiteral("books")).toArray().first().toObject();
        QCOMPARE(record.value(QStringLiteral("marginNote")).toObject().toVariantMap(), b);
        QVERIFY(lib.removeBook(id));
        QVERIFY(!LibraryStore::saveMarginNote(id, a));
        QVERIFY(!LibraryStore::saveBookSettings(id, QStringLiteral("{}")));
        QVERIFY(LibraryStore::loadMarginNote(id).isEmpty());
    }
};

QTEST_MAIN(RegressionTests)
#include "test_regressions.moc"
