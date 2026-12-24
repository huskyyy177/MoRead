#include "BackupArchive.h"
#include "ZipArchive.h"

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QSet>
#include <QStorageInfo>
#include <QUuid>
#include <zlib.h>

namespace mread::backup {
namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

struct Entry
{
    QByteArray name;
    quint32 crc = 0;
    quint64 size = 0;
    quint64 packed = 0;
    quint64 offset = 0;
    quint16 method = 8;
    bool large = false;
};

constexpr quint32 max32 = 0xffffffffu;
constexpr quint16 max16 = 0xffffu;

// ZIP64 fields appear only for the corresponding sentinel fields in the header.
void writeHeader(QDataStream &stream, const Entry &e, quint16 time, quint16 date, bool central)
{
    const bool wideOffset = central && e.offset >= max32;
    const quint16 extraBytes = (e.large ? 16 : 0) + (wideOffset ? 8 : 0);
    const quint16 version = extraBytes ? 45 : 20;
    if (central)
        stream << quint32(0x02014b50) << version;
    else
        stream << quint32(0x04034b50);
    stream << version << quint16(0x0800) << e.method << time << date << e.crc
           << (e.large ? max32 : quint32(e.packed)) << (e.large ? max32 : quint32(e.size))
           << quint16(e.name.size()) << quint16(extraBytes ? extraBytes + 4 : 0);
    if (central)
        stream << quint16(0) << quint16(0) << quint16(0) << quint32(0)
               << (wideOffset ? max32 : quint32(e.offset));
    stream.writeRawData(e.name.constData(), e.name.size());
    if (extraBytes) {
        stream << quint16(1) << extraBytes;
        if (e.large)
            stream << e.size << e.packed;
        if (wideOffset)
            stream << e.offset;
    }
}

bool writeContents(QFile &source, QSaveFile &out, Entry &entry)
{
    constexpr uInt blockSize = 128 * 1024;
    QByteArray input(blockSize, Qt::Uninitialized);
    QByteArray output(blockSize, Qt::Uninitialized);
    z_stream zs{};
    if (deflateInit2(&zs, Z_BEST_SPEED, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return false;
    bool ok = true;
    qint64 count = 0;
    do {
        count = source.read(input.data(), input.size());
        if (count < 0) {
            ok = false;
            break;
        }
        entry.size += count;
        zs.next_in = reinterpret_cast<Bytef *>(input.data());
        zs.avail_in = uInt(count);
        entry.crc = ::crc32(entry.crc, zs.next_in, zs.avail_in);
        for (;;) {
            zs.next_out = reinterpret_cast<Bytef *>(output.data());
            zs.avail_out = blockSize;
            const int rc = deflate(&zs, count ? Z_NO_FLUSH : Z_FINISH);
            const qint64 n = blockSize - zs.avail_out;
            if ((rc != Z_OK && rc != Z_STREAM_END) || (n && out.write(output.constData(), n) != n)) {
                ok = false;
                break;
            }
            entry.packed += n;
            if (rc == Z_STREAM_END || (count && !zs.avail_in))
                break;
        }
    } while (ok && count);
    return deflateEnd(&zs) == Z_OK && ok && source.error() == QFileDevice::NoError
        && entry.size == quint64(source.size()) && (entry.large || (entry.size < max32 && entry.packed < max32));
}

bool validPath(const QString &path)
{
    static const QRegularExpression reserved(
        QStringLiteral(R"(^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$))"), QRegularExpression::CaseInsensitiveOption);
    for (const QString &part : path.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' '))
            || part.contains(QLatin1Char(':')) || part.contains(QLatin1Char('\\')) || part.contains(QChar::Null)
            || reserved.match(part).hasMatch())
            return false;
    }
    return true;
}

bool checkDatabase(const QDir &dir, QSqlDatabase &db)
{
    db.setDatabaseName(dir.filePath(QStringLiteral("library.sqlite")));
    if (!db.open())
        return false;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("PRAGMA quick_check")) || !q.next() || q.value(0).toString() != QStringLiteral("ok")
        || !q.exec(QStringLiteral("SELECT value FROM meta WHERE key='schema_version'")) || !q.next()
        || q.value(0).toInt() != 2)
        return false;
    // Restoring an empty shelf must never trigger the legacy JSON migration.
    if (!q.exec(QStringLiteral("INSERT OR IGNORE INTO meta(key,value) VALUES('initialized','1')")))
        return false;
    const QStringList queries = {
        QStringLiteral("SELECT id,book_id,chapter,ratio,page,excerpt,locator,created_at FROM bookmarks LIMIT 0"),
        QStringLiteral("SELECT id,book_id,type,color,chapter,page,pos,length,locator,payload,created_at FROM annotations LIMIT 0"),
        QStringLiteral("SELECT book_id,progress,chapter,chapter_progress,locator,updated_at FROM reading_progress LIMIT 0"),
        QStringLiteral("SELECT book_id,started_at,ended_at,seconds FROM reading_sessions LIMIT 0"),
        QStringLiteral("SELECT book_id,json,updated_at FROM book_settings LIMIT 0"),
        QStringLiteral("SELECT id,name FROM collections LIMIT 0"),
        QStringLiteral("SELECT id,name FROM tags LIMIT 0"),
        QStringLiteral("SELECT book_id,collection_id FROM book_collections LIMIT 0"),
        QStringLiteral("SELECT book_id,tag_id FROM book_tags LIMIT 0"),
        QStringLiteral("SELECT id,name FROM authors LIMIT 0"),
        QStringLiteral("SELECT book_id,author_id FROM book_authors LIMIT 0")
    };
    for (const QString &query : queries)
        if (!q.exec(query))
            return false;
    QSet<QString> missing;
    if (!q.exec(QStringLiteral("SELECT value FROM meta WHERE key='backup_missing_files'")))
        return false;
    if (q.next()) {
        const auto array = QJsonDocument::fromJson(q.value(0).toByteArray()).array();
        for (const auto &name : array)
            missing.insert(name.toString());
    }
    if (!q.exec(QStringLiteral("SELECT id,file_name,cover_name,link_mode,title,author,format,format_label,description,"
                               "publisher,isbn,language,sha256,file_size,added_at,last_opened_at,favorite,progress,"
                               "chapter,chapter_progress,progress_locator,word_count FROM books")))
        return false;
    while (q.next()) {
        const QString file = q.value(1).toString();
        const QString cover = q.value(2).toString();
        if (q.value(0).toString().isEmpty() || file.isEmpty()
            || (!q.value(3).toBool() && (!validPath(file) || file.contains(QLatin1Char('/'))))
            || (!cover.isEmpty() && (!validPath(cover) || cover.contains(QLatin1Char('/')))))
            return false;
        if (!q.value(3).toBool() && !missing.contains(file)) {
            const QFileInfo copy(dir.filePath(QStringLiteral("books/") + file));
            if (!copy.isFile() || (q.value(13).toLongLong() > 0 && copy.size() != q.value(13).toLongLong()))
                return false;
        }
    }
    return !q.lastError().isValid()
        && q.exec(QStringLiteral("DELETE FROM meta WHERE key='backup_missing_files'"));
}

} // namespace

bool recordMissingFiles(const QString &snapshot, const QString &bookDirectory, QString *error)
{
    const QString connection = QUuid::createUuid().toString();
    const bool success = [&] {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(snapshot);
        if (!db.open())
            return false;
        QSqlQuery q(db);
        if (!q.exec(QStringLiteral("SELECT file_name,file_size FROM books WHERE COALESCE(link_mode,0)=0")))
            return false;
        QJsonArray missing;
        while (q.next()) {
            const QString name = q.value(0).toString();
            const QFileInfo file(QDir(bookDirectory).filePath(name));
            if (!file.isFile())
                missing.append(name);
            else if (file.isSymLink() || (q.value(1).toLongLong() > 0 && file.size() != q.value(1).toLongLong()))
                return false;
        }
        if (q.lastError().isValid())
            return false;
        if (!q.prepare(QStringLiteral("INSERT OR REPLACE INTO meta(key,value) VALUES('backup_missing_files',?)")))
            return false;
        q.addBindValue(QString::fromUtf8(QJsonDocument(missing).toJson(QJsonDocument::Compact)));
        return q.exec();
    }();
    QSqlDatabase::removeDatabase(connection);
    return success || fail(error, QStringLiteral("书库副本已更改或无法读取快照，请检查原文件"));
}

bool write(const QString &path, const QList<QPair<QString, QString>> &files, QString *error)
{
    QSaveFile out(path);
    if (files.size() > 200000 || !out.open(QIODevice::WriteOnly))
        return fail(error, QStringLiteral("无法创建备份，请检查目录权限和文件数量"));
    const auto now = QDateTime::currentDateTime();
    const quint16 time = quint16((now.time().hour() << 11) | (now.time().minute() << 5) | (now.time().second() / 2));
    const quint16 date = quint16(((qMax(1980, now.date().year()) - 1980) << 9) | (now.date().month() << 5) | now.date().day());
    QDataStream stream(&out);
    stream.setByteOrder(QDataStream::LittleEndian);
    QList<Entry> entries;
    QSet<QString> names;
    for (const auto &[name, source] : files) {
        QFile file(source);
        Entry e;
        e.name = name.toUtf8();
        if (!validPath(name) || e.name.size() > max16 || names.contains(name.toLower()) || !file.open(QIODevice::ReadOnly))
            return fail(error, QStringLiteral("无法备份文件：%1").arg(name));
        names.insert(name.toLower());
        e.large = file.size() >= 0xf0000000LL;
        e.offset = out.pos();
        writeHeader(stream, e, time, date, false);
        if (!writeContents(file, out, e))
            return fail(error, QStringLiteral("备份读写失败：%1").arg(name));
        const auto end = out.pos();
        if (!out.seek(e.offset))
            return fail(error, QStringLiteral("无法写入备份目录"));
        writeHeader(stream, e, time, date, false);
        if (stream.status() != QDataStream::Ok || !out.seek(end))
            return fail(error, QStringLiteral("无法完成备份文件"));
        entries.append(e);
    }
    const quint64 start = out.pos();
    for (const Entry &e : std::as_const(entries))
        writeHeader(stream, e, time, date, true);
    const quint64 end = out.pos();
    const quint64 count = entries.size();
    if (count >= max16 || start >= max32 || end - start >= max32) {
        stream << quint32(0x06064b50) << quint64(44) << quint16(45) << quint16(45)
               << quint32(0) << quint32(0) << count << count << (end - start) << start;
        stream << quint32(0x07064b50) << quint32(0) << end << quint32(1);
    }
    const quint16 n = quint16(qMin<quint64>(max16, count));
    stream << quint32(0x06054b50) << quint16(0) << quint16(0) << n << n
           << quint32(qMin<quint64>(max32, end - start)) << quint32(qMin<quint64>(max32, start)) << quint16(0);
    if (stream.status() != QDataStream::Ok || !out.commit())
        return fail(error, QStringLiteral("备份写入失败，请检查剩余磁盘空间"));
    return true;
}

bool extractAndValidate(const QString &path, const QString &destination, QString *error)
{
    ZipArchive zip;
    if (!zip.open(path, error))
        return false;
    QString dbName;
    const auto names = zip.names();
    for (const auto &name : names) {
        if (zip.hasNonCanonicalNames() || !validPath(name))
            return fail(error, QStringLiteral("备份中的文件路径无效"));
        if (name == QStringLiteral("library.sqlite") || name.endsWith(QStringLiteral("/library.sqlite"))) {
            if (!dbName.isEmpty())
                return fail(error, QStringLiteral("备份中存在多份数据库"));
            dbName = name;
        }
    }
    if (dbName.isEmpty())
        return fail(error, QStringLiteral("备份包中没有 library.sqlite"));
    const QDir dir(destination);
    const QString prefix = dbName.left(dbName.size() - QStringLiteral("library.sqlite").size());
    const QStorageInfo disk(destination);
    qint64 available = disk.isValid() && disk.bytesAvailable() >= 0 ? disk.bytesAvailable() : std::numeric_limits<qint64>::max();
    for (const auto &sub : {QStringLiteral("books"), QStringLiteral("covers"), QStringLiteral("fonts")})
        if (!dir.mkpath(sub))
            return fail(error, QStringLiteral("无法创建恢复目录"));
    for (const auto &name : names) {
        if (!name.startsWith(prefix))
            continue;
        const QString rel = name.mid(prefix.size());
        if (name != dbName && !rel.startsWith(QStringLiteral("books/")) && !rel.startsWith(QStringLiteral("covers/"))
            && !rel.startsWith(QStringLiteral("fonts/")))
            continue;
        const qint64 size = zip.entrySize(name);
        if (size < 0 || size > available)
            return fail(error, QStringLiteral("备份文件大小异常或磁盘空间不足"));
        available -= size;
        QSaveFile staged(dir.filePath(rel));
        if (!QDir().mkpath(QFileInfo(staged.fileName()).absolutePath()) || !staged.open(QIODevice::WriteOnly)
            || !zip.extractTo(name, staged, size) || !staged.commit())
            return fail(error, QStringLiteral("无法解压或校验备份文件：%1").arg(rel));
    }
    const QString connection = QUuid::createUuid().toString();
    bool valid = false;
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        valid = checkDatabase(dir, db);
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    if (!valid)
        return fail(error, QStringLiteral("书库数据库损坏、版本不兼容或书籍副本不完整，未替换当前书库"));
    return true;
}

} // namespace mread::backup
