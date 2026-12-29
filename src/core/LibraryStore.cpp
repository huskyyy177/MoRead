#include "core/UiText.h"
#include "LibraryStore.h"
#include "BookData.h"
#include <QDataStream>
#include "TextUtils.h"
#include "BackupArchive.h"
#include "LocalAssets.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QStandardPaths>
#include <QUuid>
#include <QVariant>
#include <QTemporaryDir>
#include <QLockFile>
#include <set>

namespace mread {

namespace {

const char *kConn = "moread_library";
const int kSchemaVersion = 2;

QString jsonString(const QVariantMap &m)
{
    return QString::fromUtf8(QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact));
}

QVariantMap jsonMap(const QString &s)
{
    if (s.isEmpty())
        return QVariantMap();
    const QJsonDocument d = QJsonDocument::fromJson(s.toUtf8());
    return d.isObject() ? d.object().toVariantMap() : QVariantMap();
}

QString sqlEscape(const QString &s)
{
    QString out = s;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return out;
}

void ensureSchema(QSqlDatabase &db)
{
    QSqlQuery q(db);
    q.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
    q.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
    q.exec(QStringLiteral("PRAGMA foreign_keys=ON"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS books ("
                          "id TEXT PRIMARY KEY, title TEXT, author TEXT, format TEXT, format_label TEXT, "
                          "file_name TEXT, cover_name TEXT, description TEXT, publisher TEXT, isbn TEXT, language TEXT, "
                          "sha256 TEXT, link_mode INTEGER DEFAULT 0, file_size INTEGER DEFAULT 0, added_at INTEGER DEFAULT 0, "
                          "last_opened_at INTEGER DEFAULT 0, favorite INTEGER DEFAULT 0, progress REAL DEFAULT 0, "
                          "chapter INTEGER DEFAULT 0, chapter_progress REAL DEFAULT 0, progress_locator TEXT, word_count INTEGER DEFAULT 0)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS authors (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT UNIQUE)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS book_authors (book_id TEXT, author_id INTEGER, PRIMARY KEY(book_id, author_id))"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS collections (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT UNIQUE)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS book_collections (book_id TEXT, collection_id INTEGER, PRIMARY KEY(book_id, collection_id))"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS tags (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT UNIQUE)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS book_tags (book_id TEXT, tag_id INTEGER, PRIMARY KEY(book_id, tag_id))"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS bookmarks (id INTEGER PRIMARY KEY AUTOINCREMENT, book_id TEXT, chapter INTEGER, "
                          "ratio REAL, page INTEGER, excerpt TEXT, locator TEXT, created_at INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS annotations (id TEXT PRIMARY KEY, book_id TEXT, type TEXT, color TEXT, "
                          "chapter INTEGER, page INTEGER, pos INTEGER, length INTEGER, locator TEXT, payload TEXT, created_at INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS removed_pdf_notes (book_id TEXT,id TEXT,PRIMARY KEY(book_id,id))"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS reading_progress (book_id TEXT PRIMARY KEY, progress REAL, chapter INTEGER, "
                          "chapter_progress REAL, locator TEXT, updated_at INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS reading_sessions (id INTEGER PRIMARY KEY AUTOINCREMENT, book_id TEXT, "
                          "started_at INTEGER, ended_at INTEGER, seconds INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS book_settings (book_id TEXT PRIMARY KEY, json TEXT, updated_at INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS margin_notes (book_id TEXT PRIMARY KEY, json TEXT, updated_at INTEGER)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS ocr_pages (book_id TEXT NOT NULL,page INTEGER NOT NULL,"
                          "stamp TEXT NOT NULL,body TEXT,geometry BLOB,search_row INTEGER, PRIMARY KEY(book_id,page)) WITHOUT ROWID"));
    if (!db.record(QStringLiteral("ocr_pages")).contains(QStringLiteral("analysis")))
        q.exec(QStringLiteral("ALTER TABLE ocr_pages ADD COLUMN analysis TEXT"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS ocr_history (version INTEGER PRIMARY KEY AUTOINCREMENT,"
        "book_id TEXT NOT NULL,page INTEGER NOT NULL,stamp TEXT NOT NULL,created INTEGER NOT NULL,"
        "kind TEXT NOT NULL,body TEXT NOT NULL,geometry BLOB,analysis TEXT)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS ocr_versions ON ocr_history(book_id,stamp,page,version)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS ocr_queue (book_id TEXT PRIMARY KEY, job TEXT NOT NULL)"));
    if (!q.exec(QStringLiteral("CREATE VIRTUAL TABLE IF NOT EXISTS search_index USING fts5(book_id UNINDEXED, chapter UNINDEXED, "
                               "page UNINDEXED, text, tokenize='trigram')"))) {
        // SQLite packages without FTS5 can still use the literal LIKE search.
        q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS search_index(book_id TEXT,chapter INTEGER,page INTEGER,text TEXT)"));
    }
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS dictionaries (name TEXT NOT NULL, term TEXT NOT NULL, definition TEXT NOT NULL, "
                          "PRIMARY KEY(name,term)) WITHOUT ROWID"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS dict_words ON dictionaries(term)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS citation_meta (book_id TEXT PRIMARY KEY, json TEXT)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS search_state (book_id TEXT PRIMARY KEY,stamp TEXT)"));
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS search_tables (book_id TEXT NOT NULL,chapter INTEGER NOT NULL,"
                          "block INTEGER NOT NULL,tsv TEXT NOT NULL,PRIMARY KEY(book_id,chapter,block)) WITHOUT ROWID"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_bookmarks_book ON bookmarks(book_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_annotations_book ON annotations(book_id)"));
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_sessions_started ON reading_sessions(started_at)"));
    q.exec(QStringLiteral("INSERT OR IGNORE INTO meta(key, value) VALUES('schema_version', '%1')").arg(kSchemaVersion));
}

QSqlDatabase openDb()
{
    const QString path = LibraryStore::databaseFile();
    if (QSqlDatabase::contains(QLatin1String(kConn))) {
        QSqlDatabase existing = QSqlDatabase::database(QLatin1String(kConn));
        if (existing.databaseName() == path && existing.isOpen())
            return existing;
        existing.close();
        existing = QSqlDatabase();
        QSqlDatabase::removeDatabase(QLatin1String(kConn));
    }
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QLatin1String(kConn));
    db.setDatabaseName(path);
    db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=3000"));
    if (db.open())
        ensureSchema(db);
    return db;
}

// Commit all related rows together. In particular, a failed statement must
// never leave an open transaction or a partially replaced set of notes.
template <typename Write>
bool transaction(QSqlDatabase &db, Write write)
{
    if (!db.isOpen() || !db.transaction())
        return false;
    if (write() && db.commit())
        return true;
    db.rollback();
    return false;
}

bool execute(QSqlDatabase &db, const QString &sql, const QVariantList &args, bool expectRow = false)
{
    QSqlQuery q(db);
    if (!q.prepare(sql))
        return false;
    for (const auto &arg : args)
        q.addBindValue(arg);
    if (!q.exec()) {
        qWarning() << "Library write failed:" << q.lastError().text();
        return false;
    }
    return !expectRow || q.numRowsAffected() == 1;
}

bool updateOrganization(QSqlDatabase &db, const QString &bookId, const QVariantMap &fields)
{
    if (!fields.contains(QStringLiteral("collections")) && !fields.contains(QStringLiteral("tags")))
        return true;
    QSqlQuery check(db);
    check.prepare(QStringLiteral("SELECT 1 FROM books WHERE id=?"));
    check.addBindValue(bookId);
    if (!check.exec() || !check.next())
        return false;
    check.finish();

    for (const QString &field : {QStringLiteral("collections"), QStringLiteral("tags")}) {
        if (!fields.contains(field))
            continue;
        const QString key = field == QStringLiteral("tags") ? QStringLiteral("tag_id") : QStringLiteral("collection_id");
        if (!execute(db, QStringLiteral("DELETE FROM book_%1 WHERE book_id=?").arg(field), {bookId}))
            return false;
        const auto names = fields.value(field).toStringList();
        for (const auto &raw : names) {
            const QString name = raw.trimmed();
            if (name.isEmpty())
                continue;
            if (field == QStringLiteral("collections") && (name == QStringLiteral("all") || name == QStringLiteral("favorites")
                                                           || name == QStringLiteral("recent")))
                return false;
            if (!execute(db, QStringLiteral("INSERT OR IGNORE INTO %1(name) VALUES(?)").arg(field), {name})
                || !execute(db, QStringLiteral("INSERT OR IGNORE INTO book_%1(book_id,%2) SELECT ?,id FROM %1 WHERE name=?")
                                .arg(field, key), {bookId, name}))
                return false;
        }
    }
    return execute(db, QStringLiteral("DELETE FROM tags WHERE NOT EXISTS (SELECT 1 FROM book_tags WHERE tag_id=tags.id)"), {});
}

bool saveAuthor(QSqlDatabase &db, const BookRecord &r)
{
    return execute(db, QStringLiteral("DELETE FROM book_authors WHERE book_id=?"), {r.id})
        && execute(db, QStringLiteral("INSERT OR IGNORE INTO authors(name) VALUES(?)"), {r.author})
        && execute(db, QStringLiteral("INSERT INTO book_authors(book_id,author_id) SELECT ?,id FROM authors WHERE name=?"),
                   {r.id, r.author});
}

bool upsertBook(QSqlDatabase &db, const BookRecord &r)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO books(id, title, author, format, format_label, file_name, cover_name, description, publisher, isbn, "
        "language, sha256, link_mode, file_size, added_at, last_opened_at, favorite, progress, chapter, chapter_progress, "
        "progress_locator, word_count) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(id) DO UPDATE SET title=excluded.title, author=excluded.author, format=excluded.format, "
        "format_label=excluded.format_label, file_name=excluded.file_name, cover_name=excluded.cover_name, "
        "description=excluded.description, publisher=excluded.publisher, isbn=excluded.isbn, language=excluded.language, "
        "sha256=excluded.sha256, link_mode=excluded.link_mode, file_size=excluded.file_size, added_at=excluded.added_at, "
        "last_opened_at=excluded.last_opened_at, favorite=excluded.favorite, progress=excluded.progress, "
        "chapter=excluded.chapter, chapter_progress=excluded.chapter_progress, progress_locator=excluded.progress_locator, "
        "word_count=excluded.word_count"));
    const QString locator = r.progressLocator.isValid() ? jsonString(r.progressLocator.toVariant()) : QString();
    q.addBindValue(r.id);
    q.addBindValue(r.title);
    q.addBindValue(r.author);
    q.addBindValue(r.format);
    q.addBindValue(r.formatLabel);
    q.addBindValue(r.fileName);
    q.addBindValue(r.coverName);
    q.addBindValue(r.description);
    q.addBindValue(r.publisher);
    q.addBindValue(r.isbn);
    q.addBindValue(r.language);
    q.addBindValue(r.sha256);
    q.addBindValue(r.linkMode ? 1 : 0);
    q.addBindValue(r.fileSize);
    q.addBindValue(r.addedAt);
    q.addBindValue(r.lastOpenedAt);
    q.addBindValue(r.favorite ? 1 : 0);
    q.addBindValue(r.progress);
    q.addBindValue(r.chapter);
    q.addBindValue(r.chapterProgress);
    q.addBindValue(locator);
    q.addBindValue(r.wordCount);
    return q.exec();
}

bool upsertProgress(QSqlDatabase &db, const BookRecord &r)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO reading_progress(book_id, progress, chapter, chapter_progress, locator, updated_at) "
                             "VALUES(?,?,?,?,?,?) ON CONFLICT(book_id) DO UPDATE SET progress=excluded.progress, "
                             "chapter=excluded.chapter, chapter_progress=excluded.chapter_progress, locator=excluded.locator, "
                             "updated_at=excluded.updated_at"));
    q.addBindValue(r.id);
    q.addBindValue(r.progress);
    q.addBindValue(r.chapter);
    q.addBindValue(r.chapterProgress);
    q.addBindValue(r.progressLocator.isValid() ? jsonString(r.progressLocator.toVariant()) : QString());
    q.addBindValue(QDateTime::currentMSecsSinceEpoch());
    return q.exec();
}

bool writeFullRecord(QSqlDatabase &db, const BookRecord &r)
{
    if (!upsertBook(db, r) || !upsertProgress(db, r) || !saveAuthor(db, r)
        || !execute(db, QStringLiteral("DELETE FROM bookmarks WHERE book_id=?"), {r.id})
        || !execute(db, QStringLiteral("DELETE FROM annotations WHERE book_id=?"), {r.id}))
        return false;
    for (auto it = r.bookmarks.crbegin(); it != r.bookmarks.crend(); ++it) {
        BookmarkRecord b = *it;
        if (!LibraryStore::insertBookmark(r.id, b))
            return false;
    }
    for (auto it = r.annotations.crbegin(); it != r.annotations.crend(); ++it) {
        AnnotationRecord a = *it;
        if (a.id.isEmpty())
            a.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!LibraryStore::insertAnnotation(r.id, a))
            return false;
    }
    return true;
}

bool migrateLegacyBooks(QSqlDatabase &db, QString *error)
{
    auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    QFile f(LibraryStore::libraryFile());
    if (!f.open(QIODevice::ReadOnly))
        return fail(uiTr("无法打开旧书库 library.json，请检查文件权限后按 F5 重试。"));
    const auto doc = QJsonDocument::fromJson(f.readAll());
    const auto books = doc.object().value(QStringLiteral("books"));
    if (!books.isArray())
        return fail(uiTr("旧书库 library.json 缺少有效的图书列表。请修复文件后按 F5 重试。"));
    std::set<QString> ids;
    int number = 0;
    const auto entries = books.toArray();
    for (const auto &entry : entries) {
        ++number;
        const auto object = entry.toObject();
        const auto fields = object.toVariantMap();
        const auto book = BookRecord::fromJson(fields);
        const auto invalid = uiTr("旧书库 library.json 第 %1 条记录不完整或重复。请修复文件后按 F5 重试。").arg(number);
        if (book.id.trimmed().isEmpty() || book.fileName.trimmed().isEmpty() || !ids.insert(book.id).second)
            return fail(invalid);
        for (const auto &key : {QStringLiteral("bookmarks"), QStringLiteral("annotations")}) {
            const auto children = object.value(key);
            if (children.isUndefined() || children.isNull())
                continue;
            if (!children.isArray())
                return fail(invalid);
            for (const auto &child : children.toArray())
                if (!child.isObject())
                    return fail(invalid);
        }
        const auto margin = fields.value(QStringLiteral("marginNote")).toMap();
        const auto settings = fields.value(QStringLiteral("settings")).toMap();
        if (!writeFullRecord(db, book) || !updateOrganization(db, book.id, fields)
            || (!margin.isEmpty() && !LibraryStore::saveMarginNote(book.id, margin))
            || (!settings.isEmpty() && !LibraryStore::saveBookSettings(book.id, jsonString(settings))))
            return fail(uiTr("旧书库第 %1 条记录写入失败，迁移已撤销。请检查文件和可用空间后按 F5 重试。").arg(number));
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Record serialization
// ---------------------------------------------------------------------------

QVariantMap BookmarkRecord::toVariant() const
{
    QVariantMap m;
    m.insert(QStringLiteral("chapter"), chapter);
    m.insert(QStringLiteral("ratio"), ratio);
    m.insert(QStringLiteral("page"), page);
    m.insert(QStringLiteral("excerpt"), excerpt);
    m.insert(QStringLiteral("createdAt"), createdAt);
    if (locator.isValid())
        m.insert(QStringLiteral("locator"), locator.toVariant());
    return m;
}

BookmarkRecord BookmarkRecord::fromVariant(const QVariantMap &m)
{
    BookmarkRecord b;
    b.chapter = m.value(QStringLiteral("chapter")).toInt();
    b.ratio = m.value(QStringLiteral("ratio")).toDouble();
    b.page = m.value(QStringLiteral("page")).toInt();
    b.excerpt = m.value(QStringLiteral("excerpt")).toString();
    b.createdAt = m.value(QStringLiteral("createdAt")).toLongLong();
    b.locator = Locator::fromVariant(m.value(QStringLiteral("locator")).toMap());
    return b;
}

QVariantMap AnnotationRecord::toVariant() const
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), id);
    m.insert(QStringLiteral("type"), type);
    m.insert(QStringLiteral("color"), color);
    m.insert(QStringLiteral("text"), text);
    m.insert(QStringLiteral("note"), note);
    m.insert(QStringLiteral("chapter"), chapter);
    m.insert(QStringLiteral("pos"), pos);
    m.insert(QStringLiteral("length"), length);
    m.insert(QStringLiteral("page"), page);
    m.insert(QStringLiteral("x"), x);
    m.insert(QStringLiteral("y"), y);
    m.insert(QStringLiteral("w"), w);
    m.insert(QStringLiteral("h"), h);
    if (!points.isEmpty()) {
        QVariantList flat;
        flat.reserve(points.size() * 2);
        for (const QPointF &pt : points) {
            flat.append(pt.x());
            flat.append(pt.y());
        }
        m.insert(QStringLiteral("points"), flat);
        m.insert(QStringLiteral("stroke"), stroke);
    }
    if (!rects.isEmpty()) {
        QVariantList list;
        list.reserve(rects.size());
        for (const QRectF &r : rects) {
            QVariantList item;
            item << r.x() << r.y() << r.width() << r.height();
            list.append(QVariant(item));
        }
        m.insert(QStringLiteral("rects"), list);
    }
    if (!sourceRanges.isEmpty()) {
        QVariantList pairs;
        pairs.reserve(sourceRanges.size());
        for (const auto &[from, to] : sourceRanges)
            pairs.append(QVariant(QVariantList{from, to}));
        m.insert(QStringLiteral("sourceRanges"), pairs);
    }
    m.insert(QStringLiteral("progress"), progress);
    m.insert(QStringLiteral("globalPage"), globalPage);
    m.insert(QStringLiteral("createdAt"), createdAt);
    if (locator.isValid())
        m.insert(QStringLiteral("locator"), locator.toVariant());
    return m;
}

AnnotationRecord AnnotationRecord::fromVariant(const QVariantMap &m)
{
    AnnotationRecord a;
    a.id = m.value(QStringLiteral("id")).toString();
    a.type = m.value(QStringLiteral("type"), QStringLiteral("highlight")).toString();
    a.color = m.value(QStringLiteral("color"), QStringLiteral("yellow")).toString();
    a.text = m.value(QStringLiteral("text")).toString();
    a.note = m.value(QStringLiteral("note")).toString();
    a.chapter = m.value(QStringLiteral("chapter")).toInt();
    a.pos = m.value(QStringLiteral("pos")).toInt();
    a.length = m.value(QStringLiteral("length")).toInt();
    a.page = m.value(QStringLiteral("page"), -1).toInt();
    a.x = m.value(QStringLiteral("x")).toDouble();
    a.y = m.value(QStringLiteral("y")).toDouble();
    a.w = m.value(QStringLiteral("w")).toDouble();
    a.h = m.value(QStringLiteral("h")).toDouble();
    const QVariantList flat = m.value(QStringLiteral("points")).toList();
    if (flat.size() >= 2) {
        if (flat.first().typeId() == QMetaType::QVariantList) {
            for (const QVariant &v : flat) {
                const QVariantList pair = v.toList();
                if (pair.size() >= 2)
                    a.points.append(QPointF(pair.at(0).toDouble(), pair.at(1).toDouble()));
            }
        } else {
            for (qsizetype i = 0; i + 1 < flat.size(); i += 2)
                a.points.append(QPointF(flat.at(i).toDouble(), flat.at(i + 1).toDouble()));
        }
    }
    a.stroke = m.value(QStringLiteral("stroke")).toDouble();
    const QVariantList rectList = m.value(QStringLiteral("rects")).toList();
    for (const QVariant &v : rectList) {
        const QVariantList r = v.toList();
        if (r.size() >= 4)
            a.rects.append(QRectF(r.at(0).toDouble(), r.at(1).toDouble(), r.at(2).toDouble(), r.at(3).toDouble()));
    }
    const auto ranges = m.value(QStringLiteral("sourceRanges")).toList();
    int last = 0;
    for (const auto &v : ranges) {
        const auto pair = v.toList();
        if (pair.size() != 2) continue;
        bool ok1, ok2;
        const int from = pair.first().toInt(&ok1), to = pair.last().toInt(&ok2);
        if (!ok1 || !ok2 || from < last || to <= from) continue;
        a.sourceRanges.append({from, to});
        last = to;
    }
    a.progress = m.value(QStringLiteral("progress")).toDouble();
    a.globalPage = m.value(QStringLiteral("globalPage")).toInt();
    a.createdAt = m.value(QStringLiteral("createdAt")).toLongLong();
    a.locator = Locator::fromVariant(m.value(QStringLiteral("locator")).toMap());
    return a;
}

QVariantMap BookRecord::toJson() const
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), id);
    m.insert(QStringLiteral("title"), title);
    m.insert(QStringLiteral("author"), author);
    m.insert(QStringLiteral("format"), format);
    m.insert(QStringLiteral("formatLabel"), formatLabel);
    m.insert(QStringLiteral("fileName"), fileName);
    m.insert(QStringLiteral("coverName"), coverName);
    m.insert(QStringLiteral("description"), description);
    m.insert(QStringLiteral("publisher"), publisher);
    m.insert(QStringLiteral("isbn"), isbn);
    m.insert(QStringLiteral("language"), language);
    m.insert(QStringLiteral("sha256"), sha256);
    m.insert(QStringLiteral("linkMode"), linkMode);
    m.insert(QStringLiteral("fileSize"), fileSize);
    m.insert(QStringLiteral("addedAt"), addedAt);
    m.insert(QStringLiteral("lastOpenedAt"), lastOpenedAt);
    m.insert(QStringLiteral("favorite"), favorite);
    m.insert(QStringLiteral("progress"), progress);
    m.insert(QStringLiteral("chapter"), chapter);
    m.insert(QStringLiteral("chapterProgress"), chapterProgress);
    m.insert(QStringLiteral("wordCount"), wordCount);
    if (progressLocator.isValid())
        m.insert(QStringLiteral("progressLocator"), progressLocator.toVariant());
    QVariantList bm;
    for (const BookmarkRecord &b : bookmarks)
        bm.append(b.toVariant());
    m.insert(QStringLiteral("bookmarks"), bm);
    QVariantList anns;
    for (const AnnotationRecord &a : annotations)
        anns.append(a.toVariant());
    m.insert(QStringLiteral("annotations"), anns);
    return m;
}

BookRecord BookRecord::fromJson(const QVariantMap &m)
{
    BookRecord r;
    r.id = m.value(QStringLiteral("id")).toString();
    r.title = m.value(QStringLiteral("title")).toString();
    r.author = m.value(QStringLiteral("author")).toString();
    r.format = m.value(QStringLiteral("format")).toString();
    r.formatLabel = m.value(QStringLiteral("formatLabel")).toString();
    r.fileName = m.value(QStringLiteral("fileName")).toString();
    r.coverName = m.value(QStringLiteral("coverName")).toString();
    r.description = m.value(QStringLiteral("description")).toString();
    r.publisher = m.value(QStringLiteral("publisher")).toString();
    r.isbn = m.value(QStringLiteral("isbn")).toString();
    r.language = m.value(QStringLiteral("language")).toString();
    r.sha256 = m.value(QStringLiteral("sha256")).toString();
    r.linkMode = m.value(QStringLiteral("linkMode")).toBool();
    r.fileSize = m.value(QStringLiteral("fileSize")).toLongLong();
    r.addedAt = m.value(QStringLiteral("addedAt")).toLongLong();
    r.lastOpenedAt = m.value(QStringLiteral("lastOpenedAt")).toLongLong();
    r.favorite = m.value(QStringLiteral("favorite")).toBool();
    r.progress = m.value(QStringLiteral("progress")).toDouble();
    r.chapter = m.value(QStringLiteral("chapter")).toInt();
    r.chapterProgress = m.value(QStringLiteral("chapterProgress")).toDouble();
    r.wordCount = m.value(QStringLiteral("wordCount")).toInt();
    r.progressLocator = Locator::fromVariant(m.value(QStringLiteral("progressLocator")).toMap());
    const QVariantList bm = m.value(QStringLiteral("bookmarks")).toList();
    for (const QVariant &v : bm)
        r.bookmarks.append(BookmarkRecord::fromVariant(v.toMap()));
    const QVariantList anns = m.value(QStringLiteral("annotations")).toList();
    for (const QVariant &v : anns)
        r.annotations.append(AnnotationRecord::fromVariant(v.toMap()));
    return r;
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------

QString LibraryStore::dataDir()
{
    const QString overrideDir = qEnvironmentVariable("MOREAD_DATA_DIR");
    QString dir = overrideDir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : overrideDir;
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.moread");
    QDir().mkpath(dir);
    return dir;
}

QString LibraryStore::booksDir()
{
    const QString d = dataDir() + QStringLiteral("/books");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::coversDir()
{
    const QString d = dataDir() + QStringLiteral("/covers");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::fontsDir()
{
    const QString d = dataDir() + QStringLiteral("/fonts");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::cacheDir()
{
    const QString d = dataDir() + QStringLiteral("/cache");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::logsDir()
{
    const QString d = dataDir() + QStringLiteral("/logs");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::exportDir()
{
    const QString d = dataDir() + QStringLiteral("/exports");
    QDir().mkpath(d);
    return d;
}

QString LibraryStore::libraryFile()
{
    return dataDir() + QStringLiteral("/library.json");
}

QString LibraryStore::databaseFile()
{
    return dataDir() + QStringLiteral("/library.sqlite");
}

// ---------------------------------------------------------------------------
// SQLite core
// ---------------------------------------------------------------------------

static bool loadBookmarks(QSqlDatabase &db, const QString &bookId, QList<BookmarkRecord> &bookmarks)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT chapter, ratio, page, excerpt, locator, created_at, id FROM bookmarks WHERE book_id=? ORDER BY id DESC"));
    q.addBindValue(bookId);
    if (!q.exec())
        return false;
    while (q.next()) {
        BookmarkRecord b;
        b.chapter = q.value(0).toInt();
        b.ratio = q.value(1).toDouble();
        b.page = q.value(2).toInt();
        b.excerpt = q.value(3).toString();
        b.locator = Locator::fromVariant(jsonMap(q.value(4).toString()));
        b.createdAt = q.value(5).toLongLong();
        b.rowId = q.value(6).toLongLong();
        bookmarks.append(b);
    }
    return !q.lastError().isValid();
}

bool LibraryStore::loadNotes(const QString &bookId, QList<BookmarkRecord> &bookmarks,
                             QList<AnnotationRecord> &annotations, QVariantMap &margin)
{
    QSqlDatabase db = openDb();
    return transaction(db, [&] {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT n.json FROM books b LEFT JOIN margin_notes n ON n.book_id=b.id WHERE b.id=?"));
        q.addBindValue(bookId);
        if (!q.exec() || !q.next())
            return false;
        margin = jsonMap(q.value(0).toString());
        q.finish();
        bookmarks.clear();
        return loadBookmarks(db, bookId, bookmarks) && loadAnnotations(bookId, annotations);
    });
}

int LibraryStore::dataVersion()
{
    QSqlQuery query(openDb());
    if (query.exec(QStringLiteral("PRAGMA data_version")) && query.next())
        return query.value(0).toInt();
    return -1;
}

bool LibraryStore::loadRecords(QList<BookRecord> &records, bool &fileExisted, QString *error)
{
    if (error)
        error->clear();
    records.clear();
    QSqlDatabase db = openDb();
    if (!db.isOpen()) {
        fileExisted = false;
        return false;
    }
    QSqlQuery countQ(db);
    if (!countQ.exec(QStringLiteral("SELECT COUNT(*) FROM books")) || !countQ.next())
        return false;
    const bool hasBooks = countQ.value(0).toInt() > 0;
    countQ.finish();
    QSqlQuery meta(db);
    if (!meta.exec(QStringLiteral("SELECT key FROM meta WHERE key IN ('initialized','json_migrated')")))
        return false;
    const bool initialized = meta.next();
    fileExisted = hasBooks || initialized;
    meta.finish();

    // The marker and all imported rows must either commit together or be
    // retried together. Only the first window can claim a new library.
    if (!initialized) {
        if (!transaction(db, [&] {
                QSqlQuery claim(db);
                if (!claim.exec(QStringLiteral("INSERT OR IGNORE INTO meta(key,value) VALUES('initialized','1')")))
                    return false;
                if (claim.numRowsAffected() == 0) {
                    fileExisted = true;
                    return true;
                }
                if (hasBooks || !QFileInfo::exists(libraryFile()))
                    return true;
                fileExisted = true;
                return migrateLegacyBooks(db, error);
            }))
            return false;
    }

    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT id, title, author, format, format_label, file_name, cover_name, description, publisher, "
                               "isbn, language, sha256, link_mode, file_size, added_at, last_opened_at, favorite, progress, "
                               "chapter, chapter_progress, progress_locator, word_count FROM books ORDER BY added_at DESC"))) {
        return false;
    }
    while (q.next()) {
        BookRecord r;
        r.id = q.value(0).toString();
        r.title = q.value(1).toString();
        r.author = q.value(2).toString();
        r.format = q.value(3).toString();
        r.formatLabel = q.value(4).toString();
        r.fileName = q.value(5).toString();
        r.coverName = q.value(6).toString();
        r.description = q.value(7).toString();
        r.publisher = q.value(8).toString();
        r.isbn = q.value(9).toString();
        r.language = q.value(10).toString();
        r.sha256.clear();
        r.linkMode = q.value(12).toInt() != 0;
        r.fileSize = q.value(13).toLongLong();
        r.addedAt = q.value(14).toLongLong();
        r.lastOpenedAt = q.value(15).toLongLong();
        r.favorite = q.value(16).toInt() != 0;
        r.progress = q.value(17).toDouble();
        r.chapter = q.value(18).toInt();
        r.chapterProgress = q.value(19).toDouble();
        r.progressLocator = Locator::fromVariant(jsonMap(q.value(20).toString()));
        r.wordCount = q.value(21).toInt();
        records.append(r);
    }
    if (q.lastError().isValid())
        return false;
    for (BookRecord &r : records) {
        if (!loadBookmarks(db, r.id, r.bookmarks) || !loadAnnotations(r.id, r.annotations))
            return false;
    }
    return true;
}

bool LibraryStore::saveRecords(const QList<BookRecord> &records)
{
    // Only imports and legacy migration supply whole records. Ordinary edits
    // use targeted statements so another window's newer data stays intact.
    QSqlDatabase db = openDb();
    return transaction(db, [&] {
        for (const auto &r : records) {
            if (!writeFullRecord(db, r))
                return false;
        }
        return true;
    });
}

bool LibraryStore::removeBooks(const QStringList &ids)
{
    QSqlDatabase db = openDb();
    // The existing v2 schema has no cascading foreign keys.
    const QStringList tables = {QStringLiteral("book_authors"), QStringLiteral("book_collections"),
        QStringLiteral("book_tags"), QStringLiteral("bookmarks"), QStringLiteral("annotations"), QStringLiteral("removed_pdf_notes"),
        QStringLiteral("reading_progress"), QStringLiteral("reading_sessions"), QStringLiteral("book_settings"),
        QStringLiteral("margin_notes"), QStringLiteral("citation_meta"), QStringLiteral("ocr_pages"), QStringLiteral("ocr_history"), QStringLiteral("ocr_queue"),
        QStringLiteral("search_index"), QStringLiteral("search_state"), QStringLiteral("search_tables")};
    return transaction(db, [&] {
        for (const auto &id : ids) {
            if (!execute(db, QStringLiteral("DELETE FROM books WHERE id=?"), {id}, true))
                return false;
            for (const auto &table : tables)
                if (!execute(db, QStringLiteral("DELETE FROM %1 WHERE book_id=?").arg(table), {id}))
                    return false;
        }
        return execute(db, QStringLiteral("DELETE FROM tags WHERE NOT EXISTS (SELECT 1 FROM book_tags WHERE tag_id=tags.id)"), {})
            && execute(db, QStringLiteral("DELETE FROM authors WHERE NOT EXISTS (SELECT 1 FROM book_authors WHERE author_id=authors.id)"), {});
    });
}

bool LibraryStore::saveMetadata(const BookRecord &r, const QVariantMap &fields)
{
    QSqlDatabase db = openDb();
    return transaction(db, [&] {
        return execute(db, QStringLiteral("UPDATE books SET title=?,author=?,description=?,publisher=?,isbn=?,language=? WHERE id=?"),
                       {r.title, r.author, r.description, r.publisher, r.isbn, r.language, r.id}, true)
            && saveAuthor(db, r) && updateOrganization(db, r.id, fields);
    });
}

bool LibraryStore::setOrganization(const QString &bookId, const QVariantMap &fields)
{
    QSqlDatabase db = openDb();
    return transaction(db, [&] { return updateOrganization(db, bookId, fields); });
}

bool LibraryStore::saveFavorite(const QString &id, bool favorite)
{
    QSqlDatabase db = openDb();
    return execute(db, QStringLiteral("UPDATE books SET favorite=? WHERE id=?"), {favorite, id}, true);
}

bool LibraryStore::saveCover(const QString &id, const QString &name)
{
    QSqlDatabase db = openDb();
    return execute(db, QStringLiteral("UPDATE books SET cover_name=? WHERE id=?"), {name, id}, true);
}

bool LibraryStore::saveFileLocation(const BookRecord &r)
{
    QSqlDatabase db = openDb();
    return execute(db, QStringLiteral("UPDATE books SET file_name=?,link_mode=?,file_size=?,sha256=? WHERE id=?"),
                   {r.fileName, r.linkMode, r.fileSize, r.sha256, r.id}, true);
}

bool LibraryStore::saveProgress(const BookRecord &r)
{
    QSqlDatabase db = openDb();
    return transaction(db, [&] {
        const QString locator = r.progressLocator.isValid() ? jsonString(r.progressLocator.toVariant()) : QString();
        return execute(db, QStringLiteral("UPDATE books SET last_opened_at=?,progress=?,chapter=?,chapter_progress=?,"
                                          "progress_locator=? WHERE id=?"),
                       {r.lastOpenedAt, r.progress, r.chapter, r.chapterProgress, locator, r.id}, true)
            && upsertProgress(db, r);
    });
}

namespace {
QJsonObject readStudyData(QSqlDatabase &db, const QString &id)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT b.title,b.author,b.format,b.file_size,b.progress,b.chapter,b.chapter_progress,"
                             "b.progress_locator,b.last_opened_at,n.json,c.json FROM books b "
                             "LEFT JOIN margin_notes n ON n.book_id=b.id LEFT JOIN citation_meta c ON c.book_id=b.id WHERE b.id=?"));
    q.addBindValue(id);
    if (!q.exec() || !q.next()) return {};
    QJsonObject output;
    output.insert(QStringLiteral("schema"), QStringLiteral("moread/reading-1"));
    output.insert(QStringLiteral("title"), q.value(0).toString());
    output.insert(QStringLiteral("author"), q.value(1).toString());
    output.insert(QStringLiteral("format"), q.value(2).toString());
    output.insert(QStringLiteral("bytes"), q.value(3).toLongLong());
    QJsonObject position;
    position.insert(QStringLiteral("progress"), q.value(4).toDouble());
    position.insert(QStringLiteral("chapter"), q.value(5).toInt());
    position.insert(QStringLiteral("fraction"), q.value(6).toDouble());
    auto anchor = jsonMap(q.value(7).toString());
    anchor.remove(QStringLiteral("bookId"));
    position.insert(QStringLiteral("locator"), QJsonObject::fromVariantMap(anchor));
    position.insert(QStringLiteral("opened"), q.value(8).toLongLong());
    output.insert(QStringLiteral("position"), position);
    output.insert(QStringLiteral("margin"), QJsonObject::fromVariantMap(jsonMap(q.value(9).toString())));
    output.insert(QStringLiteral("citation"), QJsonObject::fromVariantMap(jsonMap(q.value(10).toString())));
    q.finish();
    QList<BookmarkRecord> bookmarks;
    QList<AnnotationRecord> annotations;
    if (!loadBookmarks(db, id, bookmarks) || !LibraryStore::loadAnnotations(id, annotations)) return {};
    const auto serialize = [](const auto &list) {
        QJsonArray rows;
        for (const auto &item : list) {
            auto row = QJsonObject::fromVariantMap(item.toVariant());
            if (row.contains(QStringLiteral("locator"))) {
                auto loc = row.value(QStringLiteral("locator")).toObject();
                loc.remove(QStringLiteral("bookId"));
                row.insert(QStringLiteral("locator"), loc);
            }
            rows.append(row);
        }
        return rows;
    };
    output.insert(QStringLiteral("bookmarks"), serialize(bookmarks));
    output.insert(QStringLiteral("annotations"), serialize(annotations));
    return output;
}
}

QJsonObject LibraryStore::readingSnapshot(const QString &id)
{
    auto db = openDb();
    QJsonObject result;
    const auto ok = transaction(db, [&] {
        result = readStudyData(db, id);
        return !result.isEmpty();
    });
    return ok ? result : QJsonObject{};
}

bool LibraryStore::applyReadingSnapshot(const QString &id, const QJsonObject &before, const QJsonObject &after)
{
    auto db = openDb();
    return transaction(db, [&] {
        if (before.isEmpty() || readStudyData(db, id) != before) return false;
        // Only append genuinely new rows. Another window may hold row ids or
        // still be editing an existing annotation.
        const auto append = [&](const QString &field, bool bookmark) {
            const auto prior = before.value(field).toArray(), rows = after.value(field).toArray();
            if (prior.size() > rows.size()) return false;
            for (qsizetype i = 0; i < prior.size(); ++i)
                if (prior.at(i) != rows.at(i)) return false;
            for (qsizetype i = prior.size(); i < rows.size(); ++i) {
                const auto row = rows.at(i).toObject().toVariantMap();
                if (bookmark) {
                    auto b = BookmarkRecord::fromVariant(row);
                    b.locator.bookId = id;
                    if (!insertBookmark(id, b)) return false;
                } else {
                    auto a = AnnotationRecord::fromVariant(row);
                    a.locator.bookId = id;
                    if (a.id.isEmpty() || !insertAnnotation(id, a)) return false;
                }
            }
            return true;
        };
        if (!append(QStringLiteral("bookmarks"), true) || !append(QStringLiteral("annotations"), false)) return false;
        if (after.value(QStringLiteral("margin")) != before.value(QStringLiteral("margin"))
            && !saveMarginNote(id, after.value(QStringLiteral("margin")).toObject().toVariantMap())) return false;
        if (after.value(QStringLiteral("citation")) != before.value(QStringLiteral("citation"))
            && !execute(db, QStringLiteral("INSERT OR REPLACE INTO citation_meta(book_id,json) VALUES(?,?)"),
                        {id, jsonString(after.value(QStringLiteral("citation")).toObject().toVariantMap())})) return false;
        if (before.value(QStringLiteral("position")) != after.value(QStringLiteral("position"))) {
            const auto pos = after.value(QStringLiteral("position")).toObject();
            BookRecord r;
            r.id = id;
            r.progress = qBound(0.0, pos.value(QStringLiteral("progress")).toDouble(), 1.0);
            r.chapter = qBound(0, pos.value(QStringLiteral("chapter")).toInt(), 10000000);
            r.chapterProgress = qBound(0.0, pos.value(QStringLiteral("fraction")).toDouble(), 1.0);
            r.lastOpenedAt = pos.value(QStringLiteral("opened")).toInteger();
            r.progressLocator = Locator::fromVariant(pos.value(QStringLiteral("locator")).toObject().toVariantMap());
            r.progressLocator.bookId = id;
            const auto locator = r.progressLocator.isValid() ? jsonString(r.progressLocator.toVariant()) : QString();
            if (!execute(db, QStringLiteral("UPDATE books SET last_opened_at=?,progress=?,chapter=?,chapter_progress=?,"
                                            "progress_locator=? WHERE id=?"),
                          {r.lastOpenedAt, r.progress, r.chapter, r.chapterProgress, locator, id}, true) || !upsertProgress(db, r))
                return false;
        }
        return true;
    });
}

bool LibraryStore::insertBookmark(const QString &id, BookmarkRecord &b)
{
    QSqlQuery q(openDb());
    q.prepare(QStringLiteral("INSERT INTO bookmarks(book_id,chapter,ratio,page,excerpt,locator,created_at) "
                             "SELECT id,?,?,?,?,?,? FROM books WHERE id=?"));
    q.addBindValue(b.chapter);
    q.addBindValue(b.ratio);
    q.addBindValue(b.page);
    q.addBindValue(b.excerpt);
    q.addBindValue(b.locator.isValid() ? jsonString(b.locator.toVariant()) : QString());
    q.addBindValue(b.createdAt);
    q.addBindValue(id);
    if (!q.exec() || q.numRowsAffected() != 1)
        return false;
    b.rowId = q.lastInsertId().toLongLong();
    return true;
}

bool LibraryStore::deleteBookmark(const QString &id, qint64 rowId)
{
    QSqlDatabase db = openDb();
    return execute(db, QStringLiteral("DELETE FROM bookmarks WHERE book_id=? AND id=?"), {id, rowId}, true);
}

bool LibraryStore::insertAnnotation(const QString &id, const AnnotationRecord &a)
{
    QSqlDatabase db = openDb();
    return execute(db, QStringLiteral("INSERT INTO annotations(id,book_id,type,color,chapter,page,pos,length,locator,payload,created_at) "
                                      "SELECT ?,id,?,?,?,?,?,?,?,?,? FROM books WHERE id=?"),
                   {a.id, a.type, a.color, a.chapter, a.page, a.pos, a.length,
                    a.locator.isValid() ? jsonString(a.locator.toVariant()) : QString(), jsonString(a.toVariant()), a.createdAt, id}, true);
}

QSet<QString> LibraryStore::managedPdfIds(const QString &bookId)
{
    QSet<QString> ids;
    QSqlQuery query(openDb());
    query.prepare(QStringLiteral("SELECT id FROM annotations WHERE book_id=? AND page>=0 "
                                 "UNION ALL SELECT id FROM removed_pdf_notes WHERE book_id=?"));
    query.addBindValue(bookId);
    query.addBindValue(bookId);
    if (query.exec()) while (query.next()) ids.insert(query.value(0).toString());
    return ids;
}

bool LibraryStore::loadAnnotations(const QString &bookId, QList<AnnotationRecord> &annotations)
{
    QSqlQuery q(openDb());
    q.prepare(QStringLiteral("SELECT payload FROM annotations WHERE book_id=? ORDER BY rowid DESC"));
    q.addBindValue(bookId);
    if (!q.exec())
        return false;
    QList<AnnotationRecord> records;
    while (q.next())
        records.append(AnnotationRecord::fromVariant(jsonMap(q.value(0).toString())));
    if (q.lastError().isValid())
        return false;
    annotations = std::move(records);
    return true;
}

// A note may have been changed or removed while another window was editing
// it. Check the original inside the write transaction, including for erasing
// an ink stroke that has since acquired a text note.
static bool annotationUnchanged(QSqlDatabase &db, const QString &bookId, const AnnotationRecord &original,
                                bool &conflict)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT payload FROM annotations WHERE book_id=? AND id=?"));
    q.addBindValue(bookId);
    q.addBindValue(original.id);
    if (!q.exec())
        return false;
    if (!q.next()) {
        conflict = !q.lastError().isValid();
        return false;
    }
    const auto stored = jsonMap(q.value(0).toString());
    if (stored.isEmpty())
        return false;
    // Text and type are the only mutable fields. A split stroke receives new IDs.
    conflict = stored.value(QStringLiteral("note")).toString() != original.note
        || stored.value(QStringLiteral("type"), QStringLiteral("highlight")).toString() != original.type;
    return !conflict;
}

bool LibraryStore::editAnnotation(const QString &id, const AnnotationRecord &original,
                                  const AnnotationRecord &changed, bool &conflict)
{
    QSqlDatabase db = openDb();
    conflict = false;
    return transaction(db, [&] {
        return original.id == changed.id && annotationUnchanged(db, id, original, conflict)
            && execute(db, QStringLiteral("UPDATE annotations SET type=?,payload=? WHERE book_id=? AND id=?"),
                       {changed.type, jsonString(changed.toVariant()), id, original.id}, true);
    });
}

bool LibraryStore::replaceAnnotations(const QString &id, const QList<AnnotationRecord> &originals,
                                      const QList<AnnotationRecord> &replacements, bool &conflict)
{
    QSqlDatabase db = openDb();
    conflict = false;
    return transaction(db, [&] {
        for (const auto &old : originals) {
            if (!annotationUnchanged(db, id, old, conflict)
                || (old.page >= 0 && !execute(db, QStringLiteral("INSERT OR IGNORE INTO removed_pdf_notes(book_id,id) "
                           "SELECT id,? FROM books WHERE id=? AND format='pdf'"), {old.id, id}))
                || !execute(db, QStringLiteral("DELETE FROM annotations WHERE book_id=? AND id=?"), {id, old.id}, true))
                return false;
        }
        for (const auto &a : replacements) {
            if (!insertAnnotation(id, a))
                return false;
        }
        return true;
    });
}

QString LibraryStore::safeFileName(const QString &name, int maxLength)
{
    QString out;
    const QString invalid = QStringLiteral("<>:\"/\\|?*");
    const QString clean = name.simplified();
    for (const QChar c : clean) {
        if (c.unicode() < 0x20 || invalid.contains(c))
            out.append(QLatin1Char('_'));
        else
            out.append(c);
    }
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' ')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("book");
    if (out.size() > maxLength)
        out = out.left(maxLength);
    return out;
}

QString LibraryStore::uniqueFilePath(const QString &dir, const QString &desiredName)
{
    const QFileInfo fi(desiredName);
    const QString stem = safeFileName(fi.completeBaseName(), 90);
    const QString suffix = fi.suffix().isEmpty() ? QString() : safeFileName(fi.suffix(), 16);
    const QString safe = suffix.isEmpty() ? stem : stem + QLatin1Char('.') + suffix;
    QString candidate = dir + QLatin1Char('/') + safe;
    int n = 2;
    while (QFileInfo::exists(candidate) || QFileInfo::exists(LocalAssets::bundlePath(candidate))) {
        candidate = dir + QLatin1Char('/') + QStringLiteral("%1 (%2)").arg(stem).arg(n);
        if (!suffix.isEmpty())
            candidate += QLatin1Char('.') + suffix;
        ++n;
    }
    return candidate;
}

// ---------------------------------------------------------------------------
// Book settings / sessions / full-text search
// ---------------------------------------------------------------------------

bool LibraryStore::saveBookSettings(const QString &bookId, const QString &json)
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return false;
    return execute(db, QStringLiteral("INSERT INTO book_settings(book_id,json,updated_at) SELECT id,?,? FROM books WHERE id=? "
                                      "ON CONFLICT(book_id) DO UPDATE SET json=excluded.json,updated_at=excluded.updated_at"),
                   {json, QDateTime::currentMSecsSinceEpoch(), bookId}, true);
}

QString LibraryStore::loadBookSettings(const QString &bookId)
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return QString();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT json FROM book_settings WHERE book_id=?"));
    q.addBindValue(bookId);
    if (q.exec() && q.next())
        return q.value(0).toString();
    return QString();
}

bool LibraryStore::saveMarginNote(const QString &bookId, const QVariantMap &payload)
{
    QSqlDatabase db = openDb();
    if (!db.isOpen() || bookId.isEmpty())
        return false;
    return execute(db, QStringLiteral("INSERT INTO margin_notes(book_id,json,updated_at) SELECT id,?,? FROM books WHERE id=? "
                                      "ON CONFLICT(book_id) DO UPDATE SET json=excluded.json,updated_at=excluded.updated_at"),
                   {jsonString(payload), QDateTime::currentMSecsSinceEpoch(), bookId}, true);
}

QVariantMap LibraryStore::saveMarginRevision(const QString &bookId, const QVariantMap &base, const QVariantMap &payload)
{
    QSqlDatabase db = openDb();
    QVariantMap result;
    const bool saved = transaction(db, [&] {
        QSqlQuery row(db);
        row.prepare(QStringLiteral("SELECT n.json FROM books b LEFT JOIN margin_notes n ON n.book_id=b.id WHERE b.id=?"));
        row.addBindValue(bookId);
        if (!row.exec() || !row.next())
            return false;
        const auto current = jsonMap(row.value(0).toString());
        row.finish();
        // Compare JSON values, since QML can pass integer coordinates as doubles.
        const auto stored = QJsonDocument::fromVariant(current);
        if (stored == QJsonDocument::fromVariant(payload))
            return true;
        if (stored != QJsonDocument::fromVariant(base)) {
            result.insert(QStringLiteral("conflict"), true);
            result.insert(QStringLiteral("current"), current);
            return false;
        }
        return saveMarginNote(bookId, payload);
    });
    result.insert(QStringLiteral("ok"), saved);
    return result;
}

QVariantMap LibraryStore::loadMarginNote(const QString &bookId)
{
    QSqlDatabase db = openDb();
    if (!db.isOpen() || bookId.isEmpty())
        return QVariantMap();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT json FROM margin_notes WHERE book_id=?"));
    q.addBindValue(bookId);
    if (q.exec() && q.next())
        return jsonMap(q.value(0).toString());
    return QVariantMap();
}

void LibraryStore::recordSession(const QString &bookId, qint64 seconds)
{
    if (bookId.isEmpty() || seconds < 2)
        return;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    execute(db, QStringLiteral("INSERT INTO reading_sessions(book_id,started_at,ended_at,seconds) SELECT id,?,?,? FROM books WHERE id=?"),
            {now - seconds * 1000, now, seconds, bookId}, true);
}

qint64 LibraryStore::totalReadingSeconds()
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return 0;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT COALESCE(SUM(seconds), 0) FROM reading_sessions")) && q.next())
        return q.value(0).toLongLong();
    return 0;
}

qint64 LibraryStore::todayReadingSeconds()
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return 0;
    const QDateTime start(QDate::currentDate().startOfDay());
    QSqlQuery q(db);
    const qint64 from = start.toMSecsSinceEpoch();
    const qint64 until = start.date().addDays(1).startOfDay().toMSecsSinceEpoch();
    q.prepare(QStringLiteral("SELECT COALESCE(SUM(MIN(seconds, MAX(0, MIN(ended_at,?) - MAX(started_at,?)) / 1000)), 0) "
                             "FROM reading_sessions WHERE ended_at > ? AND started_at < ?"));
    q.addBindValue(until);
    q.addBindValue(from);
    q.addBindValue(from);
    q.addBindValue(until);
    if (q.exec() && q.next())
        return q.value(0).toLongLong();
    return 0;
}

int LibraryStore::sessionCount()
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return 0;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM reading_sessions")) && q.next())
        return q.value(0).toInt();
    return 0;
}

bool LibraryStore::rebuildSearchIndex(const QString &bookId, const QList<QPair<int, QString>> &chapterTexts,
                                      const QString &stamp, const QString &workerDbPath)
{
    return rebuildSearchStream(bookId, int(chapterTexts.size()), [&](int i, int &chapter, QString &body) {
        chapter = chapterTexts.at(i).first;
        body = chapterTexts.at(i).second;
        return true;
    }, stamp, workerDbPath);
}


QString LibraryStore::ocrRevision(const QString &path)
{
    const QFileInfo file(path);
    if (!file.isFile()) return {};
    // This key only identifies a local file revision. A new source or a
    // changed model/coordinate format never reuses earlier page geometry.
    return QStringLiteral("ocr5.1:%1:%2:%3").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch()).arg(file.absoluteFilePath());
}

bool LibraryStore::hasOcrPage(const QString &id, const QString &stamp, int page, bool withText)
{
    if (id.isEmpty() || stamp.isEmpty() || page < 0) return false;
    QSqlQuery query(openDb());
    query.prepare(QStringLiteral("SELECT 1 FROM ocr_pages WHERE book_id=? AND page=? AND stamp=?")
                  + (withText ? QStringLiteral(" AND length(trim(body,char(9)||char(10)||char(13)||char(32)))>0") : QString()));
    query.addBindValue(id);
    query.addBindValue(page);
    query.addBindValue(stamp);
    return query.exec() && query.next();
}

QSet<int> LibraryStore::ocrPages(const QString &id, const QString &stamp, bool withText)
{
    QSet<int> pages;
    if (stamp.isEmpty() || id.isEmpty()) return pages;
    QSqlQuery query(openDb());
    query.prepare(QStringLiteral("SELECT page FROM ocr_pages WHERE book_id=? AND stamp=?")
                  + (withText ? QStringLiteral(" AND length(trim(body,char(9)||char(10)||char(13)||char(32)))>0") : QString()));
    query.addBindValue(id);
    query.addBindValue(stamp);
    if (query.exec()) while (query.next()) pages.insert(query.value(0).toInt());
    return pages;
}

static WordLayer readSnapshot(const QSqlQuery &query)
{
    WordLayer layer;
    layer.text = query.value(0).toString();
    const auto metadata = query.value(2).toString();
    if (metadata.size() <= 512*1024) {
        const auto map = jsonMap(metadata);
        layer.rotation = map.value(QStringLiteral("rotation")).toInt();
        layer.corrected = map.value(QStringLiteral("corrected")).toBool();
        layer.uncertain = map.value(QStringLiteral("uncertain")).toList();
        layer.blocks = map.value(QStringLiteral("blocks")).toList();
    }
    const auto bytes = query.value(1).toByteArray();
    if (bytes.size() > (16 << 20) || layer.text.size() > 4000000) return {};
    QDataStream data(bytes);
    data.setVersion(QDataStream::Qt_6_8);
    data.setFloatingPointPrecision(QDataStream::SinglePrecision);
    while (!data.atEnd()) {
        qint32 start, end;
        float x, y, w, h;
        bool vertical;
        data >> start >> end >> x >> y >> w >> h >> vertical;
        if (data.status() != QDataStream::Ok || start < 0 || start >= end || end > layer.text.size()
            || !(x >= 0 && y >= 0 && w > 0 && h > 0 && x+w <= 1.001f && y+h <= 1.001f)) return {};
        layer.spans.append({start, end, QRectF(x, y, w, h), vertical});
    }
    return layer;
}

WordLayer LibraryStore::ocrLayer(const QString &id, const QString &stamp, int page)
{
    QSqlQuery query(openDb());
    query.prepare(QStringLiteral("SELECT body,geometry,analysis FROM ocr_pages WHERE book_id=? AND page=? AND stamp=?"));
    query.addBindValue(id); query.addBindValue(page); query.addBindValue(stamp);
    if (!query.exec() || !query.next()) return {};
    return readSnapshot(query);
}

QVariantList LibraryStore::ocrHistory(const QString &id, const QString &stamp, int page)
{
    QSqlQuery q(openDb());
    q.prepare(QStringLiteral("SELECT version,kind,created,length(body) FROM ocr_history "
                             "WHERE book_id=? AND stamp=? AND page=? ORDER BY version DESC LIMIT 100"));
    q.addBindValue(id); q.addBindValue(stamp); q.addBindValue(page);
    QVariantList rows;
    if (q.exec()) while (q.next()) {
        rows.append(QVariantMap{{QStringLiteral("version"), q.value(0)}, {QStringLiteral("kind"), q.value(1)},
            {QStringLiteral("time"), QDateTime::fromMSecsSinceEpoch(q.value(2).toLongLong()).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("size"),q.value(3)}});
    }
    return rows;
}

WordLayer LibraryStore::previousOcr(const QString &id,const QString &stamp,int page,qint64 version)
{
    QSqlQuery q(openDb());
    q.prepare(QStringLiteral("SELECT body,geometry,analysis FROM ocr_history WHERE book_id=? AND stamp=? "
        "AND page=? AND version=?"));
    q.addBindValue(id); q.addBindValue(stamp); q.addBindValue(page); q.addBindValue(version);
    if (!q.exec() || !q.next()) return {};
    return readSnapshot(q);
}

bool LibraryStore::storeOcr(const QString &id, const QString &stamp, int page, const WordLayer &layer,
                            const QString &expected, bool preserveExisting, bool protectCorrections)
{
    if (id.isEmpty() || stamp.isEmpty() || page < 0 || layer.text.size() > 4000000 || layer.spans.size() > 400000)
        return false;
    QByteArray geometry;
    QDataStream data(&geometry, QIODevice::WriteOnly);
    data.setVersion(QDataStream::Qt_6_8);
    data.setFloatingPointPrecision(QDataStream::SinglePrecision);
    if (layer.rotation != 0 && layer.rotation != 90 && layer.rotation != 180 && layer.rotation != 270) return false;
    int lastEnd = 0;
    for (const auto &span : layer.spans) {
        if (span.start < lastEnd || span.end <= span.start || span.end > layer.text.size() ||
            !(span.box.left() >= 0 && span.box.top() >= 0 && span.box.width() > 0 && span.box.height() > 0 &&
              span.box.right() <= 1.001 && span.box.bottom() <= 1.001)) return false;
        lastEnd = span.end;
        data << qint32(span.start) << qint32(span.end) << float(span.box.x()) << float(span.box.y())
             << float(span.box.width()) << float(span.box.height()) << span.vertical;
    }
    auto db = openDb();
    return transaction(db, [&] {
        const auto metadata = jsonString({{QStringLiteral("blocks"), layer.blocks},
            {QStringLiteral("rotation"), layer.rotation}, {QStringLiteral("corrected"), layer.corrected},
            {QStringLiteral("uncertain"),layer.uncertain}});
        QSqlQuery current(db);
        current.prepare(QStringLiteral("SELECT body,geometry,analysis FROM ocr_pages WHERE book_id=? AND page=? AND stamp=?"));
        current.addBindValue(id); current.addBindValue(page); current.addBindValue(stamp);
        if (!current.exec()) return false;
        const bool present = current.next();
        const auto old = present ? current.value(0).toString() : QString();
        if (preserveExisting && !old.trimmed().isEmpty()) return true;
        const bool edited = present && jsonMap(current.value(2).toString()).value(QStringLiteral("corrected")).toBool();
        const auto archive = [&](const QString &kind,const QString &body,const QVariant &geo,const QVariant &info) {
            return execute(db,QStringLiteral("INSERT INTO ocr_history(book_id,page,stamp,created,kind,body,geometry,analysis)"
                " VALUES(?,?,?,?,?,?,?,?)"),{id,page,stamp,QDateTime::currentMSecsSinceEpoch(),kind,body,geo,info});
        };
        // A successful rescan is a candidate, never an implicit rejection of an edit.
        if (protectCorrections && edited) {
            if (layer.text.trimmed().isEmpty()) return true;
            return archive(QStringLiteral("candidate"),layer.text,geometry,metadata);
        }
        if (!expected.isNull() && (!present || old != expected)) return false;
        if (!old.trimmed().isEmpty() && (old != layer.text || edited != layer.corrected) &&
            !archive(edited ? QStringLiteral("edit") : QStringLiteral("model"), old, current.value(1),current.value(2)))
            return false;
        current.finish();
        if (!execute(db, QStringLiteral("DELETE FROM search_index WHERE rowid IN "
                                  "(SELECT search_row FROM ocr_pages WHERE book_id=? AND page=? AND search_row IS NOT NULL)"
                                  " AND book_id=? AND page=-1"), {id, page, id})) return false;
        QVariant row;
        if (!layer.text.trimmed().isEmpty()) {
            QSqlQuery insert(db);
            insert.prepare(QStringLiteral("INSERT INTO search_index(book_id,chapter,page,text) VALUES(?,?,-1,?)"));
            insert.addBindValue(id);
            insert.addBindValue(page);
            insert.addBindValue(collapseWhitespace(layer.text));
            if (!insert.exec()) return false;
            row = insert.lastInsertId();
        }
        return execute(db, QStringLiteral("INSERT OR REPLACE INTO ocr_pages(book_id,page,stamp,body,geometry,search_row,analysis) "
                                         "SELECT id,?,?,?,?,?,? FROM books WHERE id=?"), {page, stamp, layer.text, geometry, row, metadata, id}, true);
    });
}

QVariantList LibraryStore::pendingOcr()
{
    QSqlQuery q(openDb());
    QVariantList jobs;
    if (q.exec(QStringLiteral("SELECT book_id,job FROM ocr_queue ORDER BY rowid"))) {
        while (q.next()) {
            auto data = jsonMap(q.value(1).toString());
            data.insert(QStringLiteral("id"), q.value(0).toString());
            jobs.append(data);
        }
    }
    return jobs;
}

bool LibraryStore::setPendingOcr(const QString &id, const QVariantMap &job)
{
    auto db = openDb();
    if (id.isEmpty()) return false;
    if (job.isEmpty()) return execute(db, QStringLiteral("DELETE FROM ocr_queue WHERE book_id=?"), {id});
    return execute(db, QStringLiteral("INSERT INTO ocr_queue(book_id,job) VALUES(?,?) "
        "ON CONFLICT(book_id) DO UPDATE SET job=excluded.job"), {id, jsonString(job)});
}

bool LibraryStore::retagOcrAfterReview(const QString &id, const QString &before, const QString &after)
{
    if (before.isEmpty() || after.isEmpty() || id.isEmpty()) return false;
    auto db = openDb();
    return transaction(db,[&] {
        return execute(db,QStringLiteral("UPDATE ocr_history SET stamp=? WHERE book_id=? AND stamp=?"),{after,id,before})
            && execute(db,QStringLiteral("UPDATE ocr_pages SET stamp=? WHERE book_id=? AND stamp=?"),{after,id,before});
    });
}

bool LibraryStore::clearOcr(const QString &id, const QString &keep)
{
    auto db = openDb();
    return transaction(db, [&] {
        if (id.isEmpty()) return execute(db, QStringLiteral("DELETE FROM ocr_history"), {})
            && execute(db, QStringLiteral("DELETE FROM search_index WHERE page=-1"), {})
            && execute(db, QStringLiteral("DELETE FROM ocr_pages"), {});
        if (keep.isEmpty()) return execute(db,QStringLiteral("DELETE FROM ocr_history WHERE book_id=?"),{id})
            && execute(db, QStringLiteral("DELETE FROM search_index WHERE page=-1 AND book_id=?"), {id})
            && execute(db, QStringLiteral("DELETE FROM ocr_pages WHERE book_id=?"), {id});
        return execute(db, QStringLiteral("DELETE FROM search_index WHERE rowid IN "
                                         "(SELECT search_row FROM ocr_pages WHERE book_id=? AND stamp<>? AND search_row IS NOT NULL)"
                                         " AND page=-1 AND book_id=?"), {id, keep, id})
            && execute(db, QStringLiteral("DELETE FROM ocr_pages WHERE book_id=? AND stamp<>?"), {id, keep});
    });
}

QVariantMap LibraryStore::ocrStats()
{
    QSqlQuery q(openDb());
    if (!q.exec(QStringLiteral("SELECT COUNT(*),SUM(length(geometry)+length(CAST(body as blob))+ifnull(length(analysis),0)) "
                               "FROM ocr_pages WHERE length(body)>0")) || !q.next()) return {};
    return {{QStringLiteral("pages"), q.value(0).toInt()}, {QStringLiteral("bytes"), q.value(1).toLongLong()}};
}

QString LibraryStore::docxRevision(const QString &path)
{
    const QFileInfo file(path);
    if (!file.isFile()) return {};
    return QStringLiteral("docx3:%1:%2:%3").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch()).arg(file.absoluteFilePath());
}

bool LibraryStore::tableCurrent(const QString &id, const QString &revision, int chapter, int block, const QString &body)
{
    if (revision.isEmpty() || body.isEmpty()) return false;
    QSqlQuery query(openDb());
    query.prepare(QStringLiteral("SELECT t.tsv FROM search_tables t JOIN search_state s USING(book_id) "
                                 "WHERE t.book_id=? AND s.stamp=? AND t.chapter=? AND t.block=?"));
    query.addBindValue(id);
    query.addBindValue(revision);
    query.addBindValue(chapter);
    query.addBindValue(block);
    return query.exec() && query.next() && query.value(0).toString() == body;
}

bool LibraryStore::rebuildSearchStream(const QString &bookId, int count,
                                       const std::function<bool(int, int &, QString &)> &read, const QString &stamp,
                                       const QString &workerDbPath, const BookData *book)
{
    auto update = [&](QSqlDatabase db) {
        // Stage into this connection's temporary database first. Reading the
        // book, running PDF text extraction and whitespace normalization do not
        // hold a write lock on the library or expose an incomplete index.
        if (count < 0 || !execute(db, QStringLiteral("CREATE TEMP TABLE moread_pending_index(chapter INTEGER,body TEXT)"), {}))
            return false;
        const auto cleanup = qScopeGuard([&] { execute(db, QStringLiteral("DROP TABLE IF EXISTS temp.moread_pending_index"), {}); });
        if (!transaction(db, [&] {
            QSqlQuery ins(db);
            if (!ins.prepare(QStringLiteral("INSERT INTO temp.moread_pending_index(chapter,body) VALUES(?,?)")))
                return false;
            for (int i = 0; i < count; ++i) {
                int chapter = i;
                QString body;
                if (!read(i, chapter, body)) return false;
                const QString text = collapseWhitespace(body);
                if (text.isEmpty())
                    continue;
                ins.bindValue(0, chapter);
                ins.bindValue(1, text);
                if (!ins.exec())
                    return false;
            }
            return true;
        })) return false;
        return transaction(db, [&] {
            if (!execute(db, QStringLiteral("DELETE FROM search_tables WHERE book_id=?"), {bookId})) return false;
            if (book && book->format == BookFormat::Docx) {
                for (int i = 0; i < book->chapters.size(); ++i) {
                    const auto &tables = book->chapters.at(i).tables;
                    for (int j = 0; j < tables.size(); ++j)
                        if (!execute(db, QStringLiteral("INSERT INTO search_tables(book_id,chapter,block,tsv) VALUES(?,?,?,?)"),
                                     {bookId, i, j, tables.at(j)})) return false;
                }
            }
            return execute(db, QStringLiteral("INSERT OR REPLACE INTO search_state(book_id,stamp) SELECT id,? FROM books WHERE id=?"),
                           {stamp, bookId}, true)
                && execute(db, QStringLiteral("DELETE FROM search_index WHERE book_id=? AND (page IS NULL OR page<>-1)"), {bookId})
                && execute(db, QStringLiteral("INSERT INTO search_index(book_id,chapter,page,text) "
                                              "SELECT ?,chapter,chapter,body FROM temp.moread_pending_index ORDER BY rowid"), {bookId});
        });
    };
    if (workerDbPath.isEmpty())
        return update(openDb());

    // A worker never borrows the GUI thread's database connection.
    const QString name = QUuid::createUuid().toString();
    bool success = false;
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(workerDbPath);
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=3000"));
        success = db.open() && update(db);
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return success;
}

QPair<int, QString> LibraryStore::indexedExcerpt(const QString &bookId)
{
    QSqlQuery q(openDb());
    q.prepare(QStringLiteral("SELECT chapter,substr(text,1,4096) FROM search_index WHERE book_id=? AND page<>-1 LIMIT 1"));
    q.addBindValue(bookId);
    if (q.exec() && q.next()) return {q.value(0).toInt(), q.value(1).toString()};
    return {-1, {}};
}

bool LibraryStore::searchIndexCurrent(const QString &bookId, const QString &stamp)
{
    QSqlDatabase db = openDb();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT 1 FROM search_state WHERE book_id=? AND stamp=?"));
    q.addBindValue(bookId);
    q.addBindValue(stamp);
    return q.exec() && q.next();
}

void LibraryStore::removeSearchIndex(const QString &bookId)
{
    QSqlDatabase db = openDb();
    transaction(db, [&] {
        return execute(db, QStringLiteral("DELETE FROM search_index WHERE book_id=? AND (page IS NULL OR page<>-1)"), {bookId})
            && execute(db, QStringLiteral("DELETE FROM search_tables WHERE book_id=?"), {bookId})
            && execute(db, QStringLiteral("DELETE FROM search_state WHERE book_id=?"), {bookId});
    });
}

bool LibraryStore::hasSearchIndex(const QString &bookId)
{
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT 1 FROM search_index WHERE book_id=? LIMIT 1"));
    q.addBindValue(bookId);
    return q.exec() && q.next();
}

QVariantList LibraryStore::searchAllBooks(const QString &query, int limit, const QString &workerDb, const std::stop_token &stop)
{
    QVariantList out;
    const QString qtext = collapseWhitespace(query);
    if (qtext.isEmpty() || stop.stop_requested())
        return out;
    const auto connection = workerDb.isEmpty() ? QString() : QUuid::createUuid().toString();
    QSqlDatabase db = workerDb.isEmpty() ? openDb() : QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    const auto close = qScopeGuard([&] {
        if (!workerDb.isEmpty()) {
            db.close();
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(connection);
        }
    });
    if (!workerDb.isEmpty()) {
        db.setDatabaseName(workerDb);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1500"));
        db.open();
    }
    if (!db.isOpen())
        return out;
    auto runLike = [&]() {
        QSqlQuery q(db);
        q.setForwardOnly(true);
        QString like = qtext;
        like.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        like.replace(QLatin1Char('%'), QStringLiteral("\\%"));
        like.replace(QLatin1Char('_'), QStringLiteral("\\_"));
        q.prepare(QStringLiteral("SELECT book_id, chapter, text, page FROM search_index WHERE text LIKE ? ESCAPE '\\' LIMIT ?"));
        q.addBindValue(QStringLiteral("%") + like + QStringLiteral("%"));
        q.addBindValue(limit);
        if (!q.exec())
            return;
        while (!stop.stop_requested() && q.next()) {
            const QString text = q.value(2).toString();
            const qsizetype idx = text.indexOf(qtext, 0, Qt::CaseInsensitive);
            if (idx < 0)
                continue;
            const qsizetype from = qMax<qsizetype>(0, idx - 36);
            const qsizetype to = qMin<qsizetype>(text.size(), idx + qsizetype(qtext.size()) + 52);
            QVariantMap m;
            m.insert(QStringLiteral("bookId"), q.value(0).toString());
            m.insert(QStringLiteral("chapter"), q.value(1).toInt());
            if (q.value(3).toInt() == -1) m.insert(QStringLiteral("ocr"), true);
            m.insert(QStringLiteral("snippet"), collapseWhitespace(text.mid(from, to - from)));
            out.append(m);
        }
    };
    if (qtext.size() < 3) {
        runLike();
        return out;
    }
    QString escaped = qtext;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT book_id, chapter, snippet(search_index, 3, '【', '】', '…', 14), page FROM search_index "
                             "WHERE search_index MATCH ? ORDER BY bm25(search_index) LIMIT ?"));
    q.addBindValue(QStringLiteral("\"") + escaped + QStringLiteral("\""));
    q.addBindValue(limit);
    if (q.exec()) {
        while (!stop.stop_requested() && q.next()) {
            QVariantMap m;
            m.insert(QStringLiteral("bookId"), q.value(0).toString());
            m.insert(QStringLiteral("chapter"), q.value(1).toInt());
            if (q.value(3).toInt() == -1) m.insert(QStringLiteral("ocr"), true);
            m.insert(QStringLiteral("snippet"), collapseWhitespace(q.value(2).toString()));
            out.append(m);
        }
    }
    if (out.isEmpty() && !stop.stop_requested())
        runLike();
    return out;
}

// ---------------------------------------------------------------------------
// Collections and tags
// ---------------------------------------------------------------------------

QStringList LibraryStore::collections()
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.exec(QStringLiteral("SELECT name FROM collections ORDER BY name COLLATE NOCASE"));
    while (q.next())
        out.append(q.value(0).toString());
    return out;
}

bool LibraryStore::addCollection(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty() || n == QStringLiteral("all") || n == QStringLiteral("recent") || n == QStringLiteral("favorites"))
        return false;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO collections(name) VALUES(?)"));
    q.addBindValue(n);
    return q.exec();
}

bool LibraryStore::removeCollection(const QString &name)
{
    QSqlDatabase db = openDb();
    return transaction(db, [&] {
        return execute(db, QStringLiteral("DELETE FROM book_collections WHERE collection_id IN (SELECT id FROM collections WHERE name=?)"), {name})
            && execute(db, QStringLiteral("DELETE FROM collections WHERE name=?"), {name}, true);
    });
}

QStringList LibraryStore::bookCollections(const QString &bookId)
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT c.name FROM collections c JOIN book_collections bc ON bc.collection_id=c.id WHERE bc.book_id=? ORDER BY c.name"));
    q.addBindValue(bookId);
    if (q.exec()) {
        while (q.next())
            out.append(q.value(0).toString());
    }
    return out;
}

bool LibraryStore::setBookCollections(const QString &bookId, const QStringList &names)
{
    return setOrganization(bookId, {{QStringLiteral("collections"), names}});
}

QStringList LibraryStore::allTags()
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.exec(QStringLiteral("SELECT name FROM tags ORDER BY name COLLATE NOCASE"));
    while (q.next())
        out.append(q.value(0).toString());
    return out;
}

QStringList LibraryStore::bookTags(const QString &bookId)
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT t.name FROM tags t JOIN book_tags bt ON bt.tag_id=t.id WHERE bt.book_id=? ORDER BY t.name"));
    q.addBindValue(bookId);
    if (q.exec()) {
        while (q.next())
            out.append(q.value(0).toString());
    }
    return out;
}

bool LibraryStore::setBookTags(const QString &bookId, const QStringList &tags)
{
    return setOrganization(bookId, {{QStringLiteral("tags"), tags}});
}

QStringList LibraryStore::booksInCollection(const QString &name)
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT bc.book_id FROM book_collections bc JOIN collections c ON c.id=bc.collection_id WHERE c.name=?"));
    q.addBindValue(name);
    if (q.exec()) {
        while (q.next())
            out.append(q.value(0).toString());
    }
    return out;
}

QStringList LibraryStore::booksWithTag(const QString &tag)
{
    QStringList out;
    QSqlDatabase db = openDb();
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT bt.book_id FROM book_tags bt JOIN tags t ON t.id=bt.tag_id WHERE t.name=?"));
    q.addBindValue(tag);
    if (q.exec()) {
        while (q.next())
            out.append(q.value(0).toString());
    }
    return out;
}

// ---------------------------------------------------------------------------
// Backup / restore / export
// ---------------------------------------------------------------------------

bool LibraryStore::backupTo(const QString &zipPath, QString *error)
{
    QSqlDatabase db = openDb();
    QTemporaryDir tmp(cacheDir() + QStringLiteral("/snapshot-XXXXXX"));
    if (!db.isOpen() || !tmp.isValid()) {
        if (error)
            *error = uiTr("数据库未打开或无法创建快照目录");
        return false;
    }
    const QString snapshot = tmp.filePath(QStringLiteral("library.sqlite"));
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("VACUUM INTO '%1'").arg(sqlEscape(snapshot)))) {
        if (error)
            *error = uiTr("数据库快照失败：") + q.lastError().text();
        return false;
    }
    if (!backup::recordMissingFiles(snapshot, booksDir(), error))
        return false;
    QList<QPair<QString, QString>> entries = {{QStringLiteral("library.sqlite"), snapshot}};
    const QDir base(dataDir());
    for (const QString &dir : {coversDir(), booksDir(), fontsDir()}) {
        if (QFileInfo(dir).isSymLink() || !QFileInfo(dir).isReadable()) {
            if (error)
                *error = uiTr("不能备份链接目录或不可读的目录：%1").arg(dir);
            return false;
        }
        QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            entries.append({base.relativeFilePath(QFileInfo(file).absoluteFilePath()), file});
        }
    }
    return backup::write(zipPath, entries, error);
}

bool LibraryStore::restoreFrom(const QString &zipPath, QString *error)
{
    auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    const QDir base(dataDir());
    QLockFile lock(base.filePath(QStringLiteral(".restore.lock")));
    if (!lock.tryLock())
        return fail(uiTr("其他窗口正在恢复书库，请稍后重试"));
    QTemporaryDir incoming(base.filePath(QStringLiteral(".restore-XXXXXX")));
    QTemporaryDir previous(base.filePath(QStringLiteral(".previous-XXXXXX")));
    if (!incoming.isValid() || !previous.isValid())
        return fail(uiTr("无法创建恢复所需的临时目录"));
    if (!backup::extractAndValidate(zipPath, incoming.path(), error))
        return false;

    // SQLite refuses to leave WAL mode while another window holds the database.
    // Close our connection only once the staging area has passed all checks.
    auto disconnect = [] {
        if (QSqlDatabase::contains(QLatin1String(kConn))) {
            QSqlDatabase::database(QLatin1String(kConn), false).close();
            QSqlDatabase::removeDatabase(QLatin1String(kConn));
        }
    };
    if (QFileInfo::exists(databaseFile())) {
        const QString safetyCopy = base.filePath(QStringLiteral("backups/before-restore-%1.zip")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"))));
        if (!base.mkpath(QStringLiteral("backups")) || !backupTo(safetyCopy, error))
            return false;
        QSqlDatabase db = openDb();
        QSqlQuery q(db);
        if (!q.exec(QStringLiteral("PRAGMA journal_mode=DELETE")) || !q.next()
            || q.value(0).toString().compare(QStringLiteral("delete"), Qt::CaseInsensitive) != 0)
            return fail(uiTr("书库正在使用，请关闭其他阅读窗口后再恢复"));
    }
    disconnect();
    QStringList movedOut;
    QStringList installed;
    auto rollback = [&] {
        disconnect();
        bool complete = true;
        for (auto it = installed.crbegin(); it != installed.crend(); ++it)
            complete &= QDir().rename(base.filePath(*it), incoming.filePath(*it));
        for (auto it = movedOut.crbegin(); it != movedOut.crend(); ++it)
            complete &= QDir().rename(previous.filePath(*it), base.filePath(*it));
        if (!complete) {
            previous.setAutoRemove(false);
            return fail(uiTr("恢复中断，原始文件保留在 %1，恢复前备份保留在 backups 目录").arg(previous.path()));
        }
        openDb();
        return fail(uiTr("无法替换书库，已回退到恢复前的状态。请检查文件占用和目录权限"));
    };
    const QStringList items = {QStringLiteral("books"), QStringLiteral("covers"), QStringLiteral("fonts"),
        QStringLiteral("library.sqlite-wal"), QStringLiteral("library.sqlite-shm"), QStringLiteral("library.sqlite-journal"),
        QStringLiteral("library.sqlite")};
    for (const QString &name : items) {
        if (base.exists(name)) {
            if (!QDir().rename(base.filePath(name), previous.filePath(name)))
                return rollback();
            movedOut.append(name);
        }
        if (QFileInfo::exists(incoming.filePath(name))) {
            if (!QDir().rename(incoming.filePath(name), base.filePath(name)))
                return rollback();
            installed.append(name);
        }
    }
    QList<BookRecord> verified;
    bool existed = false;
    if (!loadRecords(verified, existed))
        return rollback();
    return true;
}

bool LibraryStore::exportJson(const QString &path, QString *error)
{
    QList<BookRecord> records;
    bool existed = false;
    if (!loadRecords(records, existed)) {
        if (error)
            *error = uiTr("读取书库失败");
        return false;
    }
    QVariantList books;
    for (const BookRecord &r : records) {
        auto book = r.toJson();
        book.insert(QStringLiteral("marginNote"), loadMarginNote(r.id));
        book.insert(QStringLiteral("collections"), bookCollections(r.id));
        book.insert(QStringLiteral("tags"), bookTags(r.id));
        book.insert(QStringLiteral("settings"), jsonMap(loadBookSettings(r.id)));
        books.append(book);
    }
    QVariantMap root;
    root.insert(QStringLiteral("version"), 2);
    root.insert(QStringLiteral("exportedAt"), QDateTime::currentMSecsSinceEpoch());
    root.insert(QStringLiteral("books"), books);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = uiTr("无法写入导出文件");
        return false;
    }
    const QByteArray bytes = QJsonDocument::fromVariant(root).toJson(QJsonDocument::Indented);
    const bool saved = f.write(bytes) == bytes.size() && f.commit();
    if (!saved && error)
        *error = uiTr("写入导出文件失败");
    return saved;
}

} // namespace mread
