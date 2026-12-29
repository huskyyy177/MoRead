#pragma once

#include "LibraryStore.h"

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QTimer>
#include <QUrl>
#include "ReadingTasks.h"
#include <QSet>
#include <stop_token>
#include <memory>

namespace mread {

struct BookData;
class OcrService;

// Only the first and last reading positions should display 0% and 100%.
inline int readingPercent(qreal progress)
{
    if (progress <= 0.0)
        return 0;
    return progress >= 1.0 ? 100 : qBound(1, qRound(progress * 100.0), 99);
}

class LibraryModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY preferencesChanged)
    Q_PROPERTY(bool lite READ lite CONSTANT)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(int favoritesCount READ favoritesCount NOTIFY statsChanged)
    Q_PROPERTY(int readingCount READ readingCount NOTIFY statsChanged)
    Q_PROPERTY(int finishedCount READ finishedCount NOTIFY statsChanged)
    Q_PROPERTY(int missingCount READ missingCount NOTIFY statsChanged)
    Q_PROPERTY(QString storageText READ storageText NOTIFY statsChanged)
    Q_PROPERTY(QString readingStatsText READ readingStatsText NOTIFY statsChanged)
    Q_PROPERTY(QStringList customCollections READ customCollections NOTIFY collectionsChanged)
    Q_PROPERTY(QStringList allTags READ allTags NOTIFY collectionsChanged)
    Q_PROPERTY(QString collection READ collection WRITE setCollection NOTIFY filterChanged)
    Q_PROPERTY(QString tagFilter READ tagFilter WRITE setTagFilter NOTIFY filterChanged)
    Q_PROPERTY(QString formatFilter READ formatFilter WRITE setFormatFilter NOTIFY filterChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QString sortMode READ sortMode WRITE setSortMode NOTIFY filterChanged)
    Q_PROPERTY(QVariantMap heroBook READ heroBook NOTIFY heroChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString loadError READ loadError NOTIFY loadErrorChanged)
    Q_PROPERTY(QString importStatus READ importStatus NOTIFY importProgressChanged)
    Q_PROPERTY(int pendingIndexes READ pendingIndexes NOTIFY indexChanged)
    Q_PROPERTY(QObject* ocr READ ocr CONSTANT)
    Q_PROPERTY(QObject* catalog READ catalog CONSTANT)
    Q_PROPERTY(QObject* extensions READ extensions CONSTANT)
    Q_PROPERTY(QObject* citations READ citations CONSTANT)
    Q_PROPERTY(QObject* updates READ updates CONSTANT)

public:
    bool lite() const {
#ifdef MOREAD_LITE
        return true;
#else
        return false;
#endif
    }
    enum Roles {
        IdRole = Qt::UserRole + 1,
        TitleRole,
        AuthorRole,
        FormatRole,
        FormatLabelRole,
        CoverUrlRole,
        ProgressRole,
        LastOpenedRole,
        FavoriteRole,
        BookmarkCountRole,
        WordCountRole,
        FilePathRole,
        DescriptionRole,
        AddedAtRole,
        LastReadTextRole,
        MissingRole,
        LinkModeRole,
        PublisherRole,
        CollectionsRole,
        TagsRole,
        ProgressPercentRole,
    };

    explicit LibraryModel(QObject *parent = nullptr);
    ~LibraryModel() override;
    QVariantMap preferences() const { return m_preferences; }
    Q_INVOKABLE bool setPreference(const QString &key, const QVariant &value);
    Q_INVOKABLE void resetPreferences();
    Q_INVOKABLE void clearPageCaches();
    int pendingIndexes() const { return int(m_pendingIndexes.size()); }
    QObject *catalog() const { return m_catalog; }
    QObject *extensions() const { return m_extensions; }
    QObject *citations() const { return m_citations; }
    QObject *updates() const { return m_updates; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_visible.size()); }
    int totalCount() const { return static_cast<int>(m_records.size()); }
    int favoritesCount() const;
    int readingCount() const;
    int finishedCount() const;
    int missingCount() const;
    QString storageText() const;
    QString readingStatsText() const;
    QStringList customCollections() const;
    QStringList allTags() const;
    QString collection() const { return m_collection; }
    QString tagFilter() const { return m_tagFilter; }
    QString formatFilter() const { return m_formatFilter; }
    QString searchQuery() const { return m_searchQuery; }
    QString sortMode() const { return m_sortMode; }
    QVariantMap heroBook() const;
    bool busy() const { return m_busy; }
    QString loadError() const { return m_loadError; }
    QString importStatus() const { return m_importStatus; }
    Q_INVOKABLE bool startImport(const QVariantList &sources, bool linkOnly = false, bool openFirst = false);
    Q_INVOKABLE void cancelImport();

    Q_INVOKABLE void setCollection(const QString &value);
    Q_INVOKABLE void setTagFilter(const QString &value);
    Q_INVOKABLE void setFormatFilter(const QString &value);
    Q_INVOKABLE void setSearchQuery(const QString &value);
    Q_INVOKABLE void setSortMode(const QString &value);

    Q_INVOKABLE QVariantMap importFiles(const QVariantList &sources);
    Q_INVOKABLE QVariantMap importFilesLinked(const QVariantList &sources);
    Q_INVOKABLE QVariantMap importFolder(const QString &path, bool linkOnly = false);
    bool updatePdfFile(const QString &id, const QString &path);
    Q_INVOKABLE QVariantMap getBook(const QString &id) const;
    Q_INVOKABLE QString findBookId(const QString &titlePart) const;
    Q_INVOKABLE bool removeBook(const QString &id);
    Q_INVOKABLE QStringList visibleBookIds() const;
    Q_INVOKABLE QVariantMap restoreMissingBook(const QString &id, const QString &path);
    Q_INVOKABLE QVariantMap reconnectAssets(const QString &id, const QUrl &folder);
    Q_INVOKABLE int removeBooks(const QVariantList &ids);
    Q_INVOKABLE bool toggleFavorite(const QString &id);
    Q_INVOKABLE void revealBook(const QString &id);
    Q_INVOKABLE bool openInNewWindow(const QString &id);
    Q_INVOKABLE bool updateBookMeta(const QString &id, const QVariantMap &fields);
    Q_INVOKABLE bool setBookCoverFromFile(const QString &id, const QString &imagePath);
    Q_INVOKABLE QStringList bookCollections(const QString &id) const;
    Q_INVOKABLE bool organizeBook(const QString &id, const QStringList &collections, const QStringList &tags);
    Q_INVOKABLE bool setBookCollections(const QString &id, const QStringList &names);
    Q_INVOKABLE QStringList bookTags(const QString &id) const;
    Q_INVOKABLE bool setBookTags(const QString &id, const QStringList &names);
    Q_INVOKABLE bool addCollection(const QString &name);
    Q_INVOKABLE bool removeCollection(const QString &name);
    Q_INVOKABLE QVariantList searchLibrary(const QString &query);
    Q_INVOKABLE void requestSearch(const QString &query);
    Q_INVOKABLE void requestStructures(const QString &query, const QString &kind);
    Q_INVOKABLE void cancelStructures() { m_stopStructures.request_stop(); }
    Q_INVOKABLE bool structureCurrent(const QVariantMap &entry) const;
    ReadingTasks &tasks() { return m_tasks; }
    Q_INVOKABLE int rebuildSearchIndexAll();
    Q_INVOKABLE int scanLibraryOcr();
    QObject *ocr() const;
    OcrService *ocrService() const { return m_ocr; }
    Q_INVOKABLE int scanMissing();
    Q_INVOKABLE QString backupAuto();
    Q_INVOKABLE QVariantMap restoreBackup(const QString &path);
    Q_INVOKABLE QString exportJson();
    Q_INVOKABLE QVariantList researchEntries(const QString &query, const QString &type, int limit = 100) const;
    Q_INVOKABLE QVariantList citationBooks(const QString &query) const;
    Q_INVOKABLE QString suggestDoi(const QString &id) const;
    Q_INVOKABLE bool saveCitation(const QString &id, const QVariantMap &fields);
    Q_INVOKABLE QString exportCitations(const QStringList &ids, const QString &format);
    Q_INVOKABLE QString exportResearch(const QString &query, const QString &type, const QString &format);
    Q_INVOKABLE QString localDefinition(const QString &word) const;
    Q_INVOKABLE QVariantMap lexiconInfo() const;
    Q_INVOKABLE QVariantList localDictionaries() const;
    Q_INVOKABLE bool loadDictionary(const QString &filePath);
    Q_INVOKABLE bool removeDictionary(const QString &name);
    Q_INVOKABLE bool openOutputFolder(const QString &filePath) const;
    Q_INVOKABLE bool openDataFolder() const;
    bool refreshNotes(const QString &id, QVariantMap &margin);
    Q_INVOKABLE QVariantMap marginNote(const QString &id) const;
    Q_INVOKABLE bool saveMarginNote(const QString &id, const QVariantMap &payload);
    Q_INVOKABLE QVariantMap saveMarginRevision(const QString &id, const QVariantMap &base, const QVariantMap &payload);
    Q_INVOKABLE QString exportMarginDraft(const QString &id, const QVariantMap &payload);
    Q_INVOKABLE QVariantList bookmarks(const QString &id) const;
    Q_INVOKABLE QVariantList addBookmark(const QString &id, int chapter, double ratio, int page, const QString &excerpt,
                                         const QVariantMap &locator = QVariantMap());
    Q_INVOKABLE QVariantList removeBookmark(const QString &id, int index);
    Q_INVOKABLE QVariantList annotations(const QString &id) const;
    Q_INVOKABLE QString addAnnotation(const QString &id, const QVariantMap &annotation);
    QList<AnnotationRecord> annotationRecords(const QString &id) const;
    bool replaceAnnotations(const QString &id, const QStringList &removeIds,
                            const QList<AnnotationRecord> &replacements = {});
    Q_INVOKABLE bool updateAnnotationNote(const QString &id, const QString &annotationId, const QString &note,
                                          const QString &color = {});
    Q_INVOKABLE bool removeAnnotation(const QString &id, const QString &annotationId);
    Q_INVOKABLE void updateReadingState(const QString &id, double progress, int chapter, double chapterProgress,
                                        const QVariantMap &locator = {});
    Q_INVOKABLE void updateReadingLocator(const QString &id, const QVariantMap &locator);
    Q_INVOKABLE QString fileDialogFilter() const;
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshIfChanged();

signals:
    void preferenceChanged(const QString &key);
    void preferencesChanged();
    void clearCachesRequested();
    void countChanged();
    void statsChanged();
    void filterChanged();
    void heroChanged();
    void busyChanged();
    void loadErrorChanged();
    void importProgressChanged();
    void importFinished(const QVariantMap &result);
    void favoriteSaved(bool favorite);
    void indexChanged();
    void studyChanged();
    void dictionaryLoaded(const QString &name, int count, const QString &error);
    void libraryChanged();
    void readerShortcutsChanged();
    void libraryRestored();
    void annotationsRefreshed(const QString &bookId);
    void fileCreated(const QString &label, const QString &path);
    void collectionsChanged();
    void errorOccurred(const QString &message);
    void searchCompleted(const QString &query, const QVariantList &entries);
    void structuresReady(const QVariantMap &result);

private:
    OcrService *m_ocr = nullptr;
    void loadPreferences();
    QVariantMap m_preferences;
    int recordIndexById(const QString &id) const;
    int visibleRowOfRecord(int recordIndex) const;
    void rebuildVisible();
    bool checkWrite(bool success);
    bool checkAnnotationWrite(int index, bool saved, bool conflict);
    void initialize();
    void reloadOrganization(const QString &id);
    void seedSamples();
    bool importOne(const QString &sourcePath, const QString &displayName, qint64 timestamp, bool copyFromResource,
                   QString *errorOut, bool checkDuplicate = true, bool linkOnly = false, int recoveryIndex = -1);
    struct PendingImport;
    struct ImportBatch;
    static bool prepareImport(PendingImport &pending, const QList<BookRecord> &records, const QString &sourcePath,
                              const QString &displayName, qint64 timestamp, bool copyFromResource, bool checkDuplicate,
                              bool linkOnly, int recoveryIndex = -1);
    bool commitImport(PendingImport &pending);
    static QStringList expandSources(const QStringList &paths, const std::stop_token &stop = {});
    QVariantMap importNow(const QVariantList &sources, bool linkOnly);
    void importNext(const std::shared_ptr<ImportBatch> &batch);
    QVariantMap finishBatch(const ImportBatch &batch, bool canceled);
    ReadingTasks m_tasks;
    std::stop_source m_stopQuery;
    std::stop_source m_stopStructures;
    QVariantList describeHits(const QVariantList &hits) const;
    std::stop_source m_stopImport;
    QString m_importStatus;
    static bool makeCover(BookRecord &rec, const QByteArray &rawCover, const QString &pdfPath, bool fromGenerated);
    void setBusy(bool b);
    static QString localPathFromVariant(const QVariant &v);
    static QString bookFilePath(const BookRecord &r);
    bool indexBookText(const BookRecord &record, const BookData *imported = nullptr, bool force = false);
    void stopIndexing();
    QSet<QString> m_pendingIndexes;
    std::stop_source m_stopIndex;
    void refreshMissing();

    QList<BookRecord> m_records;
    QList<int> m_visible;
    QHash<QString, QStringList> m_bookCollections;
    QHash<QString, QStringList> m_bookTags;
    QString m_collection = QStringLiteral("all");
    QString m_tagFilter;
    QString m_formatFilter = QStringLiteral("all");
    QString m_searchQuery;
    QString m_sortMode = QStringLiteral("recent");
    bool m_busy = false;
    QString m_loadError;
    int m_dataVersion = -1;
    QObject *m_catalog = nullptr;
    QObject *m_extensions = nullptr;
    QObject *m_updates = nullptr;
    QObject *m_citations = nullptr;
};

} // namespace mread
