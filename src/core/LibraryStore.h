#pragma once

#include "Locator.h"

#include <QList>
#include <QJsonObject>
#include <functional>
#include <QPair>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QSet>
#include <stop_token>

namespace mread {
struct WordLayer;
struct BookData;

struct BookmarkRecord {
    qint64 rowId = 0;
    int chapter = 0;
    qreal ratio = 0.0;
    int page = 0;
    QString excerpt;
    qint64 createdAt = 0;
    Locator locator;

    QVariantMap toVariant() const;
    static BookmarkRecord fromVariant(const QVariantMap &m);
};

struct AnnotationRecord {
    QString id;
    QString type = QStringLiteral("highlight"); // highlight | underline | note | ink
    QString color = QStringLiteral("yellow");  // named swatch or opaque #rrggbb
    QString text;
    QString note;
    int chapter = 0;
    int pos = 0;
    int length = 0;
    int page = -1; // fixed-layout page index
    qreal x = 0.0; // normalized area on fixed-layout page (0..1)
    qreal y = 0.0;
    qreal w = 0.0;
    qreal h = 0.0;
    QList<QPointF> points; // freehand ink polyline, normalized (0..1) to page / content rect
    qreal stroke = 0.0;    // ink stroke width as a fraction of the page / content width
    QList<QRectF> rects;   // normalized per-line rects for PDF text-layer annotations
    QList<QPair<int, int>> sourceRanges; // Disjoint, half-open UTF-16 ranges for a selection across table cells.
    qreal progress = 0.0;
    int globalPage = 0;
    qint64 createdAt = 0;
    Locator locator;

    bool isArea() const { return page >= 0 && w > 0.0 && h > 0.0; }
    bool isInk() const { return type == QStringLiteral("ink") && points.size() >= 2; }
    bool hasRects() const { return !rects.isEmpty(); }
    QVariantMap toVariant() const;
    static AnnotationRecord fromVariant(const QVariantMap &m);
};

struct BookRecord {
    QString id;
    QString title;
    QString author;
    QString format; // lowercase format key: epub/pdf/mobi/azw3/txt/fb2/docx/markdown/html/cbz
    QString formatLabel;
    QString fileName; // relative to books dir (or absolute path when linkMode)
    QString coverName; // relative to covers dir
    QString description;
    QString publisher;
    QString isbn;
    QString language;
    QString sha256;
    bool linkMode = false; // reference the original file instead of copying into the library
    bool missing = false;
    qint64 fileSize = 0;
    qint64 addedAt = 0;
    qint64 lastOpenedAt = 0;
    bool favorite = false;
    qreal progress = 0.0;        // 0..1
    int chapter = 0;             // reflow: chapter index; fixed: page index
    qreal chapterProgress = 0.0; // 0..1 progress inside chapter
    int wordCount = 0;
    Locator progressLocator;
    QList<BookmarkRecord> bookmarks;
    QList<AnnotationRecord> annotations;

    QVariantMap toJson() const;
    static BookRecord fromJson(const QVariantMap &m);
};

// SQLite-backed library storage (library.sqlite). The legacy library.json is
// migrated automatically the first time the database is created.
class LibraryStore
{
public:
    static QString dataDir();
    static QString booksDir();
    static QString coversDir();
    static QString fontsDir();
    static QString cacheDir();
    static QString logsDir();
    static QString exportDir();
    static QString libraryFile();  // legacy JSON (read-only after migration)
    static QString databaseFile(); // library.sqlite
    static int dataVersion();

    static bool loadRecords(QList<BookRecord> &records, bool &fileExisted, QString *error = nullptr);
    static bool saveRecords(const QList<BookRecord> &records);
    static bool removeBooks(const QStringList &ids);
    static bool saveMetadata(const BookRecord &record, const QVariantMap &fields = {});
    static bool setOrganization(const QString &bookId, const QVariantMap &fields);
    static bool saveFavorite(const QString &bookId, bool favorite);
    static bool saveCover(const QString &bookId, const QString &name);
    static bool saveFileLocation(const BookRecord &record);
    static bool insertBookmark(const QString &bookId, BookmarkRecord &bookmark);
    static bool deleteBookmark(const QString &bookId, qint64 rowId);
    static bool insertAnnotation(const QString &bookId, const AnnotationRecord &annotation);
    static bool loadAnnotations(const QString &bookId, QList<AnnotationRecord> &annotations);
    static QSet<QString> managedPdfIds(const QString &bookId);
    static bool loadNotes(const QString &bookId, QList<BookmarkRecord> &bookmarks,
                          QList<AnnotationRecord> &annotations, QVariantMap &margin);
    static bool editAnnotation(const QString &bookId, const AnnotationRecord &original,
                               const AnnotationRecord &changed, bool &conflict);
    static bool replaceAnnotations(const QString &bookId, const QList<AnnotationRecord> &originals,
                                   const QList<AnnotationRecord> &replacements, bool &conflict);
    static bool saveProgress(const BookRecord &record);
    static QJsonObject readingSnapshot(const QString &bookId);
    static bool applyReadingSnapshot(const QString &bookId, const QJsonObject &before, const QJsonObject &after);

    static QString uniqueFilePath(const QString &dir, const QString &desiredName);
    static QString safeFileName(const QString &name, int maxLength = 80);

    // Per-book typography settings, reading sessions and full-text search.
    static bool saveBookSettings(const QString &bookId, const QString &json);
    static QString loadBookSettings(const QString &bookId);
    static bool saveMarginNote(const QString &bookId, const QVariantMap &payload);
    static QVariantMap saveMarginRevision(const QString &bookId, const QVariantMap &base, const QVariantMap &payload);
    static QVariantMap loadMarginNote(const QString &bookId);
    static void recordSession(const QString &bookId, qint64 seconds);
    static qint64 totalReadingSeconds();
    static qint64 todayReadingSeconds();
    static int sessionCount();
    static QVariantList pendingOcr();
    static bool setPendingOcr(const QString &id, const QVariantMap &job);
    static QString ocrRevision(const QString &path);
    static bool hasOcrPage(const QString &id, const QString &stamp, int page, bool withText = true);
    static QSet<int> ocrPages(const QString &id, const QString &stamp, bool withText = true);
    static WordLayer ocrLayer(const QString &id, const QString &stamp, int page);
    static QVariantList ocrHistory(const QString &id, const QString &stamp, int page);
    static WordLayer previousOcr(const QString &id, const QString &stamp, int page, qint64 version);
    static bool storeOcr(const QString &id, const QString &stamp, int page, const WordLayer &layer,
                         const QString &expected = {}, bool preserveExisting = false, bool protectCorrections = false);
    static bool retagOcrAfterReview(const QString &id, const QString &before, const QString &after);
    static bool clearOcr(const QString &id = {}, const QString &keep = {});
    static QVariantMap ocrStats();
    static QString docxRevision(const QString &path);
    static bool tableCurrent(const QString &id, const QString &revision, int chapter, int block, const QString &body);
    static bool rebuildSearchStream(const QString &bookId, int count,
                                    const std::function<bool(int, int &, QString &)> &read,
                                    const QString &stamp, const QString &workerDbPath, const BookData *book = nullptr);
    static bool rebuildSearchIndex(const QString &bookId, const QList<QPair<int, QString>> &chapterTexts,
                                   const QString &stamp = {}, const QString &workerDbPath = {});
    static bool searchIndexCurrent(const QString &bookId, const QString &stamp);
    static QPair<int, QString> indexedExcerpt(const QString &bookId);
    static void removeSearchIndex(const QString &bookId);
    static bool hasSearchIndex(const QString &bookId);
    static QVariantList searchAllBooks(const QString &query, int limit = 80, const QString &workerDb = {},
                                       const std::stop_token &stop = {});

    // Collections (custom categories) and tags.
    static QStringList collections();
    static bool addCollection(const QString &name);
    static bool removeCollection(const QString &name);
    static QStringList bookCollections(const QString &bookId);
    static bool setBookCollections(const QString &bookId, const QStringList &names);
    static QStringList allTags();
    static QStringList bookTags(const QString &bookId);
    static bool setBookTags(const QString &bookId, const QStringList &tags);
    static QStringList booksInCollection(const QString &name);
    static QStringList booksWithTag(const QString &tag);

    // Backup / restore / JSON export.
    static bool backupTo(const QString &zipPath, QString *error = nullptr);
    static bool restoreFrom(const QString &zipPath, QString *error = nullptr);
    static bool exportJson(const QString &path, QString *error = nullptr);
};

} // namespace mread
