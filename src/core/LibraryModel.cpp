#include "core/UiText.h"
#include "LibraryModel.h"
#include "AnnotationColors.h"
#include "CitationLookup.h"
#include "OcrService.h"
#include "CatalogClient.h"
#include "LocalExtensions.h"
#include "UpdateChecker.h"
#include "BookData.h"
#include "BookLoader.h"
#include "LocalAssets.h"
#include "CoverFactory.h"
#include "TextUtils.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QPdfDocument>
#include "PdfReadSession.h"
#include "ReadChannel.h"
#include <QRegularExpression>
#include <QSettings>
#include <QSaveFile>
#include <QUrl>
#include <QUuid>
#include <algorithm>

namespace mread {

namespace {

bool isKindleFormat(const QString &fmt)
{
    return fmt == QStringLiteral("mobi") || fmt == QStringLiteral("azw") || fmt == QStringLiteral("azw3")
           || fmt == QStringLiteral("prc") || fmt == QStringLiteral("kfx");
}

QString kindFormatGroup(const QString &fmt)
{
    if (fmt == QStringLiteral("epub"))
        return QStringLiteral("epub");
    if (fmt == QStringLiteral("pdf"))
        return QStringLiteral("pdf");
    if (fmt == QStringLiteral("txt"))
        return QStringLiteral("txt");
    if (isKindleFormat(fmt))
        return QStringLiteral("kindle");
    return QStringLiteral("other");
}

bool isSupportedFileName(const QString &name)
{
    return formatFromExtension(QFileInfo(name).suffix()) != BookFormat::Unknown;
}

QString formatReadingDuration(qint64 seconds)
{
    if (seconds < 60)
        return uiTr("%1 秒").arg(seconds);
    const qint64 minutes = seconds / 60;
    if (minutes < 60)
        return uiTr("%1 分钟").arg(minutes);
    return uiTr("%1 小时 %2 分").arg(minutes / 60).arg(minutes % 60);
}

QString coverUrlFor(const BookRecord &record)
{
    if (record.coverName.isEmpty())
        return {};
    const auto path = QDir(LibraryStore::coversDir()).filePath(record.coverName);
    return QFileInfo(path).isFile() ? QUrl::fromLocalFile(path).toString() : QString();
}

bool filesHaveSameContents(const QString &left, const QString &right)
{
    const QFileInfo a(left), b(right);
    if (!a.isFile() || !b.isFile() || a.size() != b.size())
        return false;
    if (!a.canonicalFilePath().isEmpty() && a.canonicalFilePath() == b.canonicalFilePath())
        return true;
    QFile first(left), second(right);
    if (!first.open(QIODevice::ReadOnly) || !second.open(QIODevice::ReadOnly))
        return false;
    qint64 remaining = a.size();
    while (remaining > 0) {
        const QByteArray part = first.read(qMin<qint64>(remaining, 1024 * 1024));
        if (part.isEmpty() || part != second.read(part.size()))
            return false;
        remaining -= part.size();
    }
    return first.atEnd() && second.atEnd();
}

} // namespace

LibraryModel::LibraryModel(QObject *parent)
    : QAbstractListModel(parent)
{
    loadPreferences();
    m_ocr = new OcrService(this);
    m_catalog = new CatalogClient(this);
    m_extensions = new LocalExtensions(this);
    m_updates = new UpdateChecker(this);
    m_citations = new CitationLookup(this);
    QSettings settings;
    m_sortMode = settings.value(QStringLiteral("library/sort"), QStringLiteral("recent")).toString();
    initialize();
    if (m_loadError.isEmpty()) m_ocr->restoreQueue();
}

LibraryModel::~LibraryModel()
{
    delete m_ocr;
    m_ocr = nullptr;
    m_stopImport.request_stop();
    stopIndexing();
}

void LibraryModel::stopIndexing()
{
    m_stopIndex.request_stop();
    m_stopStructures.request_stop();
    m_stopQuery.request_stop();
    m_tasks.drain();
    m_pendingIndexes.clear();
    m_stopIndex = std::stop_source{};
}

void LibraryModel::initialize()
{
    m_dataVersion = LibraryStore::dataVersion();
    bool existed = false;
    const bool ok = LibraryStore::loadRecords(m_records, existed, &m_loadError);
    if (!ok) {
        m_records.clear();
        if (m_loadError.isEmpty())
            m_loadError = uiTr("无法读取书库。请检查数据目录权限和数据库后按 F5 重试。");
        return;
    }
    // Build the book-wide FTS index for books that do not have one yet.
    for (BookRecord &r : m_records) {
        indexBookText(r);
        m_bookCollections.insert(r.id, LibraryStore::bookCollections(r.id));
        m_bookTags.insert(r.id, LibraryStore::bookTags(r.id));
    }
    refreshMissing();
    if (!existed)
        seedSamples();
    rebuildVisible();
}

bool LibraryModel::indexBookText(const BookRecord &record, const BookData *imported, bool force)
{
    const QString id = record.id;
    if (record.format == QStringLiteral("cbz") || record.format == QStringLiteral("cbr")
        || record.format == QStringLiteral("cb7") || m_pendingIndexes.contains(id))
        return false;
    const QString path = bookFilePath(record);
    const QFileInfo file(path);
    if (!file.isFile())
        return false;
    const int version = record.format == QStringLiteral("txt") ? 3 : record.format == QStringLiteral("pdf") ? 4 : 2;
    const QString stamp = record.format == u"docx" ? LibraryStore::docxRevision(path)
        : QStringLiteral("%1:%2:%3").arg(version).arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
    if (!imported && !force && LibraryStore::searchIndexCurrent(id, stamp))
        return false;

    const bool pdf = record.format == QStringLiteral("pdf");
    const auto token = m_stopIndex.get_token();
    const auto process = [id, path, stamp, pdf, token](const BookData *book, const QString &workerDb) {
        try {
            BookData loaded;
            if (!pdf && !book) {
                loaded = BookLoader::load(path);
                book = &loaded;
            }
            if (pdf) {
                PdfReadSession doc;
                const auto result = doc.load(path);
                if (result != QPdfDocument::Error::None && result != QPdfDocument::Error::IncorrectPassword &&
                    result != QPdfDocument::Error::UnsupportedSecurityScheme && result != QPdfDocument::Error::InvalidFileFormat)
                    return false;
                // Do not persist the text of password-protected documents.
                const int count = result == QPdfDocument::Error::None && doc.indexable() ? doc.pageCount() : 0;
                return !token.stop_requested() && LibraryStore::rebuildSearchStream(id, count,
                    [&](int page, int &, QString &body) {
                        if (token.stop_requested()) return false;
                        body = doc.getAllText(page).text();
                        return !token.stop_requested();
                    }, stamp, workerDb);
            }
            if (!book || token.stop_requested()) return false;
            if (book->wordPage) {
                return LibraryStore::rebuildSearchStream(id, int(book->comicPages.size()),
                    [&](int page, int &, QString &body) {
                        if (token.stop_requested()) return false;
                        body = book->wordPage(page).text;
                        return !token.stop_requested();
                    }, stamp, workerDb);
            }
            return LibraryStore::rebuildSearchStream(id, int(book->chapters.size()),
                [&](int i, int &, QString &body) {
                    if (token.stop_requested()) return false;
                    const auto &chapter = book->chapters.at(i);
                    const auto html = chapterHtml(*book, i);
                    if (chapter.fileOffset >= 0 && html.isEmpty()) return false;
                    body = htmlToPlainText(html);
                    if (chapter.separateTitle) body.prepend(chapter.title + QLatin1Char('\n'));
                    return !token.stop_requested();
                }, stamp, workerDb, book);
        } catch (const std::exception &e) {
            qWarning() << "Could not index book" << id << e.what();
            return false;
        }
    };
    if (imported && m_importStatus.isEmpty() && file.size() < 4 * 1024 * 1024 && imported->pdfPageCount <= 12 && imported->wordCount < 100000)
        return process(imported, {});

    const QString database = LibraryStore::databaseFile();
    m_pendingIndexes.insert(id);
    emit indexChanged();
    m_tasks.submit(ReadingTasks::Index, [this, id, process, database, token] {
        const bool ok = !token.stop_requested() && process(nullptr, database);
        QMetaObject::invokeMethod(this, [this, id, token, ok] {
            if (token.stop_requested())
                return;
            m_pendingIndexes.remove(id);
            if (!ok && recordIndexById(id) >= 0)
                qWarning() << "Incomplete search index for" << id;
            emit indexChanged();
        }, Qt::QueuedConnection);
    });
    return true;
}

void LibraryModel::refreshMissing()
{
    bool changed = false;
    for (BookRecord &r : m_records) {
        const bool missing = !QFileInfo(bookFilePath(r)).isFile();
        if (r.missing != missing) {
            r.missing = missing;
            changed = true;
        }
    }
    if (changed) {
        emit statsChanged();
    }
}

void LibraryModel::seedSamples()
{
    QDir sampleDir(QStringLiteral(":/samples"));
    const QStringList files = sampleDir.entryList(QDir::Files, QDir::Name);
    qint64 baseTime = QDateTime::currentMSecsSinceEpoch();
    int index = 0;
    static const QRegularExpression prefixRe(QStringLiteral("^\\d+[_\\-\\s]+"));
    for (const QString &name : files) {
        QString displayName = name;
        displayName.remove(prefixRe);
        QString err;
        importOne(sampleDir.filePath(name), displayName, baseTime - index * 60000, true, &err, false, false);
        ++index;
    }
}

int LibraryModel::recordIndexById(const QString &id) const
{
    for (int i = 0; i < m_records.size(); ++i) {
        if (m_records.at(i).id == id)
            return i;
    }
    return -1;
}

int LibraryModel::visibleRowOfRecord(int recordIndex) const
{
    for (int row = 0; row < m_visible.size(); ++row) {
        if (m_visible.at(row) == recordIndex)
            return row;
    }
    return -1;
}

QString LibraryModel::bookFilePath(const BookRecord &r)
{
    if (r.linkMode)
        return r.fileName;
    return LibraryStore::booksDir() + QLatin1Char('/') + r.fileName;
}

void LibraryModel::rebuildVisible()
{
    beginResetModel();
    m_visible.clear();
    const QStringList tokens = m_searchQuery.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int i = 0; i < m_records.size(); ++i) {
        const BookRecord &r = m_records.at(i);
        if (m_collection == QStringLiteral("recent") && r.lastOpenedAt <= 0)
            continue;
        if (m_collection == u"reading" && (r.lastOpenedAt <= 0 || r.progress >= 1.0)) continue;
        if (m_collection == u"finished" && r.progress < 1.0) continue;
        if (m_collection == QStringLiteral("favorites") && !r.favorite)
            continue;
        if (m_collection != QStringLiteral("all") && m_collection != QStringLiteral("recent")
            && m_collection != QStringLiteral("favorites") && m_collection != u"reading" && m_collection != u"finished"
            && !m_bookCollections.value(r.id).contains(m_collection))
            continue;
        if (!m_tagFilter.isEmpty() && !m_bookTags.value(r.id).contains(m_tagFilter))
            continue;
        if (m_formatFilter != QStringLiteral("all") && kindFormatGroup(r.format) != m_formatFilter)
            continue;
        if (!tokens.isEmpty()) {
            const QString hay = (r.title + QLatin1Char(' ') + r.author + QLatin1Char(' ') + r.formatLabel
                                 + QLatin1Char(' ') + r.publisher + QLatin1Char(' ') + r.isbn
                                 + QLatin1Char(' ') + m_bookCollections.value(r.id).join(QLatin1Char(' '))
                                 + QLatin1Char(' ') + m_bookTags.value(r.id).join(QLatin1Char(' '))).toLower();
            bool all = true;
            for (const QString &t : tokens) {
                if (!hay.contains(t.toLower())) {
                    all = false;
                    break;
                }
            }
            if (!all)
                continue;
        }
        m_visible.append(i);
    }

    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(m_visible.begin(), m_visible.end(), [&](int a, int b) {
        const BookRecord &ra = m_records.at(a);
        const BookRecord &rb = m_records.at(b);
        if (m_sortMode == QStringLiteral("title"))
            return collator.compare(ra.title, rb.title) < 0;
        if (m_sortMode == QStringLiteral("added"))
            return ra.addedAt > rb.addedAt;
        // recent: opened books first by lastOpenedAt, then unread by addedAt.
        if ((ra.lastOpenedAt > 0) != (rb.lastOpenedAt > 0))
            return ra.lastOpenedAt > 0;
        if (ra.lastOpenedAt != rb.lastOpenedAt)
            return ra.lastOpenedAt > rb.lastOpenedAt;
        return ra.addedAt > rb.addedAt;
    });
    endResetModel();
    emit countChanged();
    emit statsChanged();
    emit heroChanged();
}

int LibraryModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_visible.size());
}

QHash<int, QByteArray> LibraryModel::roleNames() const
{
    return {
        {IdRole, "bookId"},
        {TitleRole, "title"},
        {AuthorRole, "author"},
        {FormatRole, "format"},
        {FormatLabelRole, "formatLabel"},
        {CoverUrlRole, "coverUrl"},
        {ProgressRole, "progress"},
        {ProgressPercentRole, "progressPercent"},
        {LastOpenedRole, "lastOpenedAt"},
        {FavoriteRole, "favorite"},
        {BookmarkCountRole, "bookmarkCount"},
        {WordCountRole, "wordCount"},
        {FilePathRole, "filePath"},
        {DescriptionRole, "description"},
        {AddedAtRole, "addedAt"},
        {LastReadTextRole, "lastReadText"},
        {MissingRole, "missing"},
        {LinkModeRole, "linkMode"},
        {PublisherRole, "publisher"},
        {CollectionsRole, "bookCollections"},
        {TagsRole, "bookTags"},
    };
}

QVariant LibraryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return QVariant();
    const int record = m_visible.at(index.row());
    if (record < 0 || record >= m_records.size())
        return {};
    const BookRecord &r = m_records.at(record);
    switch (role) {
    case IdRole:
        return r.id;
    case TitleRole:
        return r.title;
    case AuthorRole:
        return (r.author == u"佚名" || r.author == u"未知作者") ? translatedLabel(r.author) : r.author;
    case FormatRole:
        return r.format;
    case FormatLabelRole:
        return r.formatLabel;
    case CoverUrlRole:
        return coverUrlFor(r);
    case ProgressRole:
        return r.progress;
    case ProgressPercentRole:
        return readingPercent(r.progress);
    case LastOpenedRole:
        return r.lastOpenedAt;
    case FavoriteRole:
        return r.favorite;
    case BookmarkCountRole:
        return static_cast<int>(r.bookmarks.size());
    case WordCountRole:
        return r.wordCount;
    case FilePathRole:
        return bookFilePath(r);
    case DescriptionRole:
        return r.description;
    case AddedAtRole:
        return r.addedAt;
    case LastReadTextRole: {
        if (r.progress >= 1.0)
            return uiTr("已读完");
        if (r.lastOpenedAt > 0)
            return uiTr("阅读中");
        return uiTr("尚未阅读");
    }
    case MissingRole:
        return r.missing;
    case LinkModeRole:
        return r.linkMode;
    case PublisherRole:
        return r.publisher;
    case CollectionsRole:
        return m_bookCollections.value(r.id);
    case TagsRole:
        return m_bookTags.value(r.id);
    default:
        return QVariant();
    }
}

int LibraryModel::favoritesCount() const
{
    int n = 0;
    for (const BookRecord &r : m_records)
        if (r.favorite)
            ++n;
    return n;
}

int LibraryModel::readingCount() const
{
    int n = 0;
    for (const BookRecord &r : m_records)
        if (r.lastOpenedAt > 0 && r.progress < 1.0)
            ++n;
    return n;
}

int LibraryModel::finishedCount() const
{
    int n = 0;
    for (const BookRecord &r : m_records)
        if (r.progress >= 1.0)
            ++n;
    return n;
}

int LibraryModel::missingCount() const
{
    int n = 0;
    for (const BookRecord &r : m_records)
        if (r.missing || !QFileInfo::exists(bookFilePath(r)))
            ++n;
    return n;
}

QString LibraryModel::storageText() const
{
    qint64 total = 0;
    for (const BookRecord &r : m_records)
        total += r.fileSize;
    if (m_records.size() == 1) return uiTr("共 1 本 · %1").arg(formatBytes(total));
    return uiTr("共 %1 本 · %2").arg(m_records.size()).arg(formatBytes(total));
}

QString LibraryModel::readingStatsText() const
{
    const qint64 total = LibraryStore::totalReadingSeconds();
    const qint64 today = LibraryStore::todayReadingSeconds();
    if (total <= 0)
        return {};
    return uiTr("累计阅读 %1 · 今日 %2").arg(formatReadingDuration(total), formatReadingDuration(today));
}

QStringList LibraryModel::customCollections() const
{
    return LibraryStore::collections();
}

QStringList LibraryModel::allTags() const
{
    return LibraryStore::allTags();
}

QVariantMap LibraryModel::heroBook() const
{
    if (m_records.isEmpty())
        return QVariantMap();
    int best = -1;
    qint64 bestOpened = 0;
    for (int i = 0; i < m_records.size(); ++i) {
        if (!m_records.at(i).missing && m_records.at(i).lastOpenedAt > bestOpened) {
            bestOpened = m_records.at(i).lastOpenedAt;
            best = i;
        }
    }
    bool started = best >= 0;
    if (best < 0) {
        qint64 bestAdded = -1;
        for (int i = 0; i < m_records.size(); ++i) {
            if (!m_records.at(i).missing && m_records.at(i).addedAt > bestAdded) {
                bestAdded = m_records.at(i).addedAt;
                best = i;
            }
        }
    }
    if (best < 0)
        return QVariantMap();
    const BookRecord &r = m_records.at(best);
    QVariantMap m;
    m.insert(QStringLiteral("id"), r.id);
    m.insert(QStringLiteral("title"), r.title);
    m.insert(QStringLiteral("author"), (r.author == u"佚名" || r.author == u"未知作者") ? translatedLabel(r.author) : r.author);
    m.insert(QStringLiteral("formatLabel"), r.formatLabel);
    m.insert(QStringLiteral("description"), r.description);
    m.insert(QStringLiteral("coverUrl"), coverUrlFor(r));
    m.insert(QStringLiteral("progress"), r.progress);
    m.insert(QStringLiteral("progressPercent"), readingPercent(r.progress));
    m.insert(QStringLiteral("wordCount"), r.wordCount);
    m.insert(QStringLiteral("hasStarted"), started);
    if (started && r.lastOpenedAt > 0) {
        const QDateTime dt = QDateTime::fromMSecsSinceEpoch(r.lastOpenedAt);
        const QDateTime now = QDateTime::currentDateTime();
        const qint64 secs = dt.secsTo(now);
        QString when;
        if (secs < 60)
            when = uiTr("刚刚");
        else if (secs < 3600)
            when = uiTr("%1 分钟前").arg(secs / 60);
        else if (dt.date() == now.date())
            when = uiTr("今天 %1").arg(dt.toString(QStringLiteral("HH:mm")));
        else if (dt.date() == now.date().addDays(-1))
            when = uiTr("昨天 %1").arg(dt.toString(QStringLiteral("HH:mm")));
        else
            when = dt.toString(uiTr("M 月 d 日"));
        const QString tail = r.progress >= 1.0 ? uiTr("已读完")
                           : r.progress <= 0.0 ? uiTr("从首页继续")
                                               : uiTr("读至 %1%").arg(readingPercent(r.progress));
        m.insert(QStringLiteral("statusLine"), QStringLiteral("%1 · %2").arg(tail, when));
    } else {
        m.insert(QStringLiteral("statusLine"), uiTr("新书 · 尚未开始阅读"));
    }
    QString summary = r.description;
    if (summary.isEmpty())
        summary = uiTr("在安静的午后翻开一本书，把时间交给文字。");
    m.insert(QStringLiteral("summary"), summary);
    return m;
}

void LibraryModel::setCollection(const QString &value)
{
    if (m_collection == value)
        return;
    m_collection = value;
    rebuildVisible();
    emit filterChanged();
}

void LibraryModel::setTagFilter(const QString &value)
{
    if (m_tagFilter == value)
        return;
    m_tagFilter = value;
    rebuildVisible();
    emit filterChanged();
}

void LibraryModel::setFormatFilter(const QString &value)
{
    if (m_formatFilter == value)
        return;
    m_formatFilter = value;
    rebuildVisible();
    emit filterChanged();
}

void LibraryModel::setSearchQuery(const QString &value)
{
    if (m_searchQuery == value)
        return;
    m_searchQuery = value;
    rebuildVisible();
    emit filterChanged();
}

void LibraryModel::setSortMode(const QString &value)
{
    if (m_sortMode == value)
        return;
    m_sortMode = value;
    QSettings settings;
    settings.setValue(QStringLiteral("library/sort"), value);
    rebuildVisible();
    emit filterChanged();
}

bool LibraryModel::checkWrite(bool success)
{
    if (!success)
        emit errorOccurred(uiTr("书库写入失败，请检查可用空间、文件权限或刷新书架后重试"));
    return success;
}

void LibraryModel::refreshIfChanged()
{
    if (!m_busy && m_dataVersion != LibraryStore::dataVersion())
        refresh();
}

void LibraryModel::refresh()
{
    const int version = LibraryStore::dataVersion();
    QList<BookRecord> records;
    bool existed = false;
    QString error;
    if (!LibraryStore::loadRecords(records, existed, &error)) {
        if (error.isEmpty())
            error = uiTr("刷新书库失败，已保留当前书架。请检查数据目录权限后按 F5 重试。");
        if (m_records.isEmpty() && m_loadError != error) {
            m_loadError = error;
            emit loadErrorChanged();
        }
        emit errorOccurred(error);
        return;
    }
    const bool recovered = !m_loadError.isEmpty();
    if (recovered) {
        m_loadError.clear();
        emit loadErrorChanged();
    }
    m_records = std::move(records);
    m_dataVersion = version;
    for (const auto &record : std::as_const(m_records))
        if (recovered || record.linkMode)
            indexBookText(record);
    m_bookCollections.clear();
    m_bookTags.clear();
    for (const auto &r : std::as_const(m_records)) {
        m_bookCollections.insert(r.id, LibraryStore::bookCollections(r.id));
        m_bookTags.insert(r.id, LibraryStore::bookTags(r.id));
    }
    refreshMissing();
    bool resetFilter = false;
    if (m_collection != QStringLiteral("all") && m_collection != QStringLiteral("favorites")
        && m_collection != u"reading" && m_collection != u"finished"
        && m_collection != QStringLiteral("recent") && !customCollections().contains(m_collection)) {
        m_collection = QStringLiteral("all");
        resetFilter = true;
    }
    if (!m_tagFilter.isEmpty() && !allTags().contains(m_tagFilter)) {
        m_tagFilter.clear();
        resetFilter = true;
    }
    if (resetFilter)
        emit filterChanged();
    rebuildVisible();
    emit collectionsChanged();
    emit libraryChanged();
}

void LibraryModel::setBusy(bool b)
{
    if (m_busy == b)
        return;
    m_busy = b;
    emit busyChanged();
}

QString LibraryModel::localPathFromVariant(const QVariant &v)
{
    if (v.canConvert<QUrl>()) {
        const QUrl u = v.toUrl();
        if (u.isLocalFile())
            return u.toLocalFile();
    }
    const QString s = v.toString();
    if (s.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
        return QUrl(s).toLocalFile();
    return QDir::fromNativeSeparators(s);
}

bool LibraryModel::makeCover(BookRecord &rec, const QByteArray &rawCover, const QString &pdfPath, bool fromGenerated)
{
    const QString outPath = LibraryStore::coversDir() + QLatin1Char('/') + rec.coverName;
    QByteArray bytes = rawCover;
    if (bytes.isEmpty() && !pdfPath.isEmpty())
        bytes = BookLoader::renderPdfCoverData(pdfPath, 700);
    if (!bytes.isEmpty() && CoverFactory::writeCoverFile(bytes, outPath))
        return true;
    QImage img = CoverFactory::generateCover(rec.title, rec.author, rec.formatLabel, rec.id);
    const QByteArray jpg = CoverFactory::encodeJpeg(img, 92);
    QSaveFile f(outPath);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(jpg) == jpg.size() && f.commit();
}

// A worker owns every new file until the database transaction has committed.
// Cancellation and failed imports cannot leave half-imported books on disk.
struct LibraryModel::PendingImport {
    BookRecord record;
    BookData book;
    QString error;
    QString existing;
    QString ownedFile;
    QString ownedCover;
    bool recovery = false;

    ~PendingImport()
    {
        if (!ownedFile.isEmpty()) {
            QFile::remove(LocalAssets::bundlePath(ownedFile));
            QFile::remove(ownedFile);
        }
        if (!ownedCover.isEmpty())
            QFile::remove(ownedCover);
    }
};

struct LibraryModel::ImportBatch {
    QStringList paths;
    QStringList errors;
    QStringList duplicates;
    QString firstId;
    int index = 0;
    int added = 0;
    bool linked = false;
    bool openFirst = false;

    void record(const PendingImport &pending, bool success)
    {
        if (success) {
            ++added;
            if (firstId.isEmpty())
                firstId = pending.record.id;
        } else if (!pending.existing.isEmpty()) {
            duplicates.append(pending.error);
            if (firstId.isEmpty())
                firstId = pending.existing;
        } else {
            errors.append(QStringLiteral("%1 · %2").arg(QFileInfo(paths.at(index)).fileName(), pending.error));
        }
        ++index;
    }
};

bool LibraryModel::importOne(const QString &sourcePath, const QString &displayName, qint64 timestamp, bool copyFromResource,
                             QString *errorOut, bool checkDuplicate, bool linkOnly, int recoveryIndex)
{
    PendingImport pending;
    const bool success = prepareImport(pending, m_records, sourcePath, displayName, timestamp,
                                       copyFromResource, checkDuplicate, linkOnly, recoveryIndex)
                      && commitImport(pending);
    if (errorOut)
        *errorOut = pending.error;
    return success;
}

bool LibraryModel::prepareImport(PendingImport &pending, const QList<BookRecord> &records, const QString &sourcePath,
                                 const QString &displayName, qint64 timestamp, bool copyFromResource, bool checkDuplicate,
                                 bool linkOnly, int recoveryIndex)
{
    QString targetPath;
    auto &book = pending.book;
    const QFileInfo source(sourcePath);
    if (!source.isFile() || source.size() <= 0 || source.size() > 2LL * 1024 * 1024 * 1024) {
        pending.error = uiTr("文件不存在、为空或超过 2 GB：%1").arg(displayName);
        return false;
    }
    int recover = recoveryIndex;
    if (recover >= 0) {
        const auto &r = records.at(recover);
        if (r.fileSize > 0 && r.fileSize != source.size()) {
            pending.error = uiTr("所选文件与原书不一致，已保留原来的阅读记录");
            return false;
        }
    } else if (checkDuplicate) {
        for (int i = 0; i < records.size(); ++i) {
            const BookRecord &r = records.at(i);
            if (!r.linkMode && source.size() != r.fileSize)
                continue;
            if (!QFileInfo::exists(bookFilePath(r))) {
                if (recover < 0 && source.size() == r.fileSize && QFileInfo(r.fileName).fileName() == source.fileName())
                    recover = i;
                continue;
            }
            if (!filesHaveSameContents(sourcePath, bookFilePath(r)))
                continue;
            pending.existing = r.id;
            pending.error = uiTr("《%1》已在书架中").arg(r.title);
            return false;
        }
    }
    // A missing managed file name is still reserved by its record.
    auto copyPath = [&] {
        QString candidate = LibraryStore::uniqueFilePath(LibraryStore::booksDir(), displayName);
        for (const auto &r : std::as_const(records)) {
            if (r.id != (recover >= 0 ? records.at(recover).id : QString()) && !r.linkMode
                && r.fileName.compare(QFileInfo(candidate).fileName(), Qt::CaseInsensitive) == 0) {
                candidate = LibraryStore::uniqueFilePath(LibraryStore::booksDir(), QUuid::createUuid().toString(QUuid::Id128).left(10) + QLatin1Char('-') + displayName);
                break;
            }
        }
        return candidate;
    };
    try {
        if (!copyFromResource)
            book = BookLoader::load(sourcePath);
        if (linkOnly) {
            targetPath = source.absoluteFilePath();
        } else {
            targetPath = copyPath();
            if (!(book.copyForLibrary ? book.copyForLibrary(targetPath) : QFile::copy(sourcePath, targetPath))) {
                pending.error = uiTr("无法复制文件到书架目录");
                return false;
            }
            pending.ownedFile = targetPath;
            // Qt resources and read-only originals can produce read-only copies.
            QFile::setPermissions(targetPath, QFile::permissions(targetPath) | QFileDevice::WriteOwner);
        }
        if (copyFromResource)
            book = BookLoader::load(targetPath);
    } catch (const BookLoadError &e) {
        pending.error = e.message();
        return false;
    } catch (const std::exception &e) {
        pending.error = QString::fromUtf8(e.what());
        return false;
    }

    if (recover >= 0) {
        const auto &prior = records.at(recover);
        if (formatName(book.format).toLower() != prior.format
            || (prior.wordCount > 0 && book.wordCount != prior.wordCount)) {
            pending.error = uiTr("格式或字数与原书不一致，已保留原来的阅读记录");
            return false;
        }
    }
    if (!linkOnly && !copyFromResource && !LocalAssets::save(book, targetPath, &pending.error))
        return false;
    pending.book.publication.reset();
    pending.book.comicArchive.clear(); // close the worker-owned mapping on its own thread
    pending.book.imagePage = {};
    pending.book.previewPage = {};
    pending.book.rasterSize = {};
    pending.book.copyForLibrary = {};
    auto &rec = pending.record;
    if (recover >= 0) {
        pending.recovery = true;
        rec = records.at(recover);
        rec.linkMode = linkOnly;
        rec.fileName = linkOnly ? targetPath : QFileInfo(targetPath).fileName();
        rec.missing = false;
        rec.sha256.clear();
        rec.fileSize = QFileInfo(targetPath).size();
        return true;
    }

    rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec.title = book.title.trimmed().isEmpty() ? QFileInfo(targetPath).completeBaseName() : book.title.trimmed();
    rec.author = book.author.trimmed().isEmpty() ? QStringLiteral("佚名") : book.author.trimmed();
    rec.format = formatName(book.format).toLower();
    rec.formatLabel = formatLabel(book.format);
    rec.linkMode = linkOnly && !copyFromResource;
    rec.fileName = rec.linkMode ? targetPath : QFileInfo(targetPath).fileName();
    rec.publisher = book.publisher.trimmed();
    rec.isbn = book.isbn.trimmed();
    rec.language = book.language.trimmed();
    rec.coverName = rec.id + QStringLiteral(".jpg");
    rec.description = book.description.trimmed();
    rec.fileSize = QFileInfo(targetPath).size();
    rec.addedAt = timestamp;
    rec.lastOpenedAt = 0;
    rec.favorite = false;
    rec.wordCount = book.wordCount;
    rec.progress = 0.0;
    rec.chapter = 0;
    rec.chapterProgress = 0.0;

    pending.ownedCover = LibraryStore::coversDir() + QLatin1Char('/') + rec.coverName;
    if (!makeCover(rec, book.cover, book.isPdf ? targetPath : QString(), false)) {
        pending.error = uiTr("无法生成封面");
        return false;
    }
    return true;
}

bool LibraryModel::commitImport(PendingImport &pending)
{
    const auto &rec = pending.record;
    if (pending.recovery) {
        const int index = recordIndexById(rec.id);
        const auto [chapter, excerpt] = LibraryStore::indexedExcerpt(rec.id);
        if (chapter >= 0 && !excerpt.isEmpty()) {
            QString body;
            if (pending.book.isPdf) {
                PdfReadSession document;
                if (document.load(bookFilePath(rec)) == QPdfDocument::Error::None && document.indexable() && chapter < document.pageCount())
                    body = document.getAllText(chapter).text();
            } else if (pending.book.wordPage && chapter < pending.book.comicPages.size()) {
                body = pending.book.wordPage(chapter).text;
            } else if (chapter < pending.book.chapters.size()) {
                const auto &part = pending.book.chapters.at(chapter);
                body = htmlToPlainText(chapterHtml(pending.book, chapter));
                if (part.separateTitle) body.prepend(part.title + QLatin1Char('\n'));
            }
            if (!collapseWhitespace(body).startsWith(excerpt)) {
                pending.error = uiTr("正文与原有书库索引不符，未将阅读记录关联到这个文件");
                return false;
            }
        }
        if (index < 0 || !LibraryStore::saveFileLocation(rec)) {
            pending.error = uiTr("无法在书库中更新图书路径");
            return false;
        }
        auto &old = m_records[index];
        old.linkMode = rec.linkMode;
        old.fileName = rec.fileName;
        old.missing = false;
        old.sha256.clear();
        old.fileSize = rec.fileSize;
    } else {
        if (!LibraryStore::saveRecords({rec})) {
            pending.error = uiTr("无法保存图书到书库");
            return false;
        }
        m_records.append(rec);
        m_bookCollections.insert(rec.id, QStringList());
        m_bookTags.insert(rec.id, QStringList());
    }
    pending.ownedFile.clear();
    pending.ownedCover.clear();
    indexBookText(rec, &pending.book);
    if (m_preferences.value(QStringLiteral("ocrImport")).toBool() && m_ocr->available()
        && (pending.book.fixedLayout || !pending.book.resources.isEmpty())) m_ocr->scan(rec.id, -1, false, true);
    return true;
}

QStringList LibraryModel::expandSources(const QStringList &paths, const std::stop_token &stop)
{
    QStringList files;
    for (const QString &path : paths) {
        if (stop.stop_requested())
            break;
        if (path.isEmpty())
            continue;
        if (!QFileInfo(path).isDir()) {
            files.append(path);
            continue;
        }
        QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
        while (!stop.stop_requested() && it.hasNext()) {
            const QString file = it.next();
            if (isSupportedFileName(file))
                files.append(file);
        }
    }
    return files;
}

QVariantMap LibraryModel::finishBatch(const ImportBatch &batch, bool canceled)
{
    if (batch.added > 0) {
        rebuildVisible();
        emit libraryChanged();
        emit collectionsChanged();
    }
    const auto issues = batch.errors + batch.duplicates;
    return {{QStringLiteral("added"), batch.added}, {QStringLiteral("failed"), int(batch.errors.size())},
            {QStringLiteral("errors"), batch.errors}, {QStringLiteral("duplicates"), int(batch.duplicates.size())},
            {QStringLiteral("firstError"), issues.value(0)}, {QStringLiteral("firstId"), batch.firstId},
            {QStringLiteral("openFirst"), batch.openFirst}, {QStringLiteral("linked"), batch.linked},
            {QStringLiteral("canceled"), canceled}};
}

QVariantMap LibraryModel::importNow(const QVariantList &sources, bool linkOnly)
{
    if (!m_loadError.isEmpty())
        return {{QStringLiteral("added"), 0}, {QStringLiteral("failed"), 1},
                {QStringLiteral("firstError"), m_loadError}};
    if (m_busy)
        return {{QStringLiteral("added"), 0}, {QStringLiteral("failed"), 1},
                {QStringLiteral("firstError"), uiTr("正在导入其他文件")}};
    setBusy(true);
    ImportBatch batch;
    batch.linked = linkOnly;
    QStringList paths;
    for (const auto &v : sources)
        paths.append(localPathFromVariant(v));
    batch.paths = expandSources(paths);
    for (const auto &path : std::as_const(batch.paths)) {
        PendingImport pending;
        const bool ok = prepareImport(pending, m_records, path, QFileInfo(path).fileName(),
                                      QDateTime::currentMSecsSinceEpoch(), false, true, linkOnly)
                     && commitImport(pending);
        batch.record(pending, ok);
    }
    const auto result = finishBatch(batch, false);
    setBusy(false);
    return result;
}

QVariantMap LibraryModel::importFiles(const QVariantList &sources)
{
    return importNow(sources, false);
}

QVariantMap LibraryModel::importFilesLinked(const QVariantList &sources)
{
    return importNow(sources, true);
}

QVariantMap LibraryModel::importFolder(const QString &path, bool linkOnly)
{
    return importNow({path}, linkOnly);
}

bool LibraryModel::startImport(const QVariantList &sources, bool linkOnly, bool openFirst)
{
    if (!m_loadError.isEmpty()) {
        emit errorOccurred(m_loadError);
        return false;
    }
    if (m_busy || sources.isEmpty())
        return false;
    QStringList paths;
    for (const auto &v : sources)
        paths.append(localPathFromVariant(v));
    auto batch = std::make_shared<ImportBatch>();
    batch->linked = linkOnly;
    batch->openFirst = openFirst;
    m_stopImport = std::stop_source{};
    const auto token = m_stopImport.get_token();
    m_importStatus = uiTr("正在查找图书…");
    setBusy(true);
    emit importProgressChanged();
    m_tasks.submit(ReadingTasks::Import, [this, paths, batch, token] {
        batch->paths = expandSources(paths, token);
        QMetaObject::invokeMethod(this, [this, batch] { importNext(batch); }, Qt::QueuedConnection);
    });
    return true;
}

void LibraryModel::importNext(const std::shared_ptr<ImportBatch> &batch)
{
    const auto token = m_stopImport.get_token();
    if (token.stop_requested() || batch->index >= batch->paths.size()) {
        auto result = finishBatch(*batch, token.stop_requested());
        m_importStatus.clear();
        setBusy(false);
        emit importProgressChanged();
        emit importFinished(result);
        return;
    }
    const QString path = batch->paths.at(batch->index);
    m_importStatus = uiTr("正在导入 %1 / %2 · %3").arg(batch->index + 1).arg(batch->paths.size())
                                                          .arg(QFileInfo(path).fileName());
    emit importProgressChanged();
    // Exactly one file in flight. Only the GUI thread mutates the model and
    // uses its SQLite connection. Each worker receives a read-only snapshot.
    m_tasks.submit(ReadingTasks::Import, [this, batch, token, path, records = m_records]() mutable {
        auto pending = std::make_shared<PendingImport>();
        const bool prepared = !token.stop_requested()
            && prepareImport(*pending, records, path, QFileInfo(path).fileName(), QDateTime::currentMSecsSinceEpoch(),
                             false, true, batch->linked);
        records.clear();
        QMetaObject::invokeMethod(this, [this, batch, token, pending, prepared] {
            if (!token.stop_requested())
                batch->record(*pending, prepared && commitImport(*pending));
            importNext(batch);
        }, Qt::QueuedConnection);
    });
}

void LibraryModel::cancelImport()
{
    if (m_busy && m_stopImport.request_stop()) {
        m_importStatus = uiTr("正在取消，已导入的图书会保留…");
        emit importProgressChanged();
    }
}

bool LibraryModel::updatePdfFile(const QString &id, const QString &path)
{
    refreshIfChanged();
    const int idx = recordIndexById(id);
    if (idx < 0 || QFileInfo(bookFilePath(m_records.at(idx))) != QFileInfo(path))
        return false;
    auto &book = m_records[idx];
    book.fileSize = QFileInfo(path).size();
    book.sha256.clear();
    return LibraryStore::saveFileLocation(book);
}

QVariantMap LibraryModel::getBook(const QString &id) const
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return QVariantMap();
    const BookRecord &r = m_records.at(idx);
    QVariantMap m = r.toJson();
    m.insert(QStringLiteral("filePath"), bookFilePath(r));
    m.insert(QStringLiteral("coverUrl"), coverUrlFor(r));
    m.insert(QStringLiteral("collections"), m_bookCollections.value(r.id));
    m.insert(QStringLiteral("tags"), m_bookTags.value(r.id));
    m.insert(QStringLiteral("missing"), !QFileInfo(bookFilePath(r)).isFile());
    m.insert(QStringLiteral("linkMode"), r.linkMode);
    m.insert(QStringLiteral("publisher"), r.publisher);
    m.insert(QStringLiteral("isbn"), r.isbn);
    m.insert(QStringLiteral("language"), r.language);
    return m;
}

QString LibraryModel::findBookId(const QString &titlePart) const
{
    for (const BookRecord &r : m_records) {
        if (r.title.contains(titlePart, Qt::CaseInsensitive))
            return r.id;
    }
    return QString();
}

QStringList LibraryModel::visibleBookIds() const
{
    QStringList ids;
    ids.reserve(m_visible.size());
    for (const int index : m_visible)
        ids.append(m_records.at(index).id);
    return ids;
}

QVariantMap LibraryModel::reconnectAssets(const QString &id, const QUrl &folder)
{
    auto failure = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("message"), message}};
    };
    const int idx = recordIndexById(id);
    if (idx < 0 || !folder.isLocalFile() || !QFileInfo(folder.toLocalFile()).isDir())
        return failure(uiTr("请选择存放原文档的本地文件夹"));
    const auto &record = m_records.at(idx);
    const auto path = bookFilePath(record);
    const bool html = record.format == QStringLiteral("html");
    if (record.linkMode || (!html && record.format != QStringLiteral("markdown")) || !QFileInfo(path).isFile())
        return failure(uiTr("仅适用于已复制到书架的 HTML 和 Markdown 文件"));
    try {
        const auto loaded = BookLoader::load(path, {}, folder.toLocalFile());
        const auto count = loaded.localAssetFiles.size();
        if (count < 1) return failure(uiTr("未在这个文件夹中找到正文引用的图片或样式，原有资源已保留"));
        {
            const auto bundle=LocalAssets::bundlePath(path);
            qsizetype previous=0;
#ifdef MOREAD_READER_SANDBOX
            if (QFileInfo::exists(bundle)) {
                ReadChannel channel;
                const auto result=channel.start(bundle,{{QStringLiteral("cmd"),QStringLiteral("bundleCount")}});
                previous=result.value(QStringLiteral("entries"),-1).toLongLong();
                if (previous<0 || previous>200000) return failure(uiTr("无法在隔离进程中读取已有资源，已保留原文件。"));
            }
#else
            ZipArchive old;
            if (old.open(bundle)) previous=old.names().size();
#endif
            if (previous > count)
                return failure(uiTr("找到的资源比当前副本少，已保留现有资源，请选择完整的原文件夹"));
        }
        QString error;
        if (!LocalAssets::save(loaded, path, &error)) return failure(error);
        indexBookText(record, &loaded, true);
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("message"), uiTr("已关联 %1 个资源，重新打开图书即可查看").arg(count)}};
    } catch (const BookLoadError &e) {
        return failure(e.message());
    }
}

QVariantMap LibraryModel::restoreMissingBook(const QString &id, const QString &path)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), uiTr("图书不在当前书架中")}};
    const auto original = m_records.at(idx);
    QString message;
    if (!QFileInfo(bookFilePath(original)).isFile()
        && !importOne(path, QFileInfo(path).fileName(), original.addedAt, false, &message, false, original.linkMode, idx))
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), message}};
    refreshMissing();
    rebuildVisible();
    emit libraryChanged();
    return {{QStringLiteral("ok"), true}, {QStringLiteral("message"), uiTr("已找回图书，阅读记录和笔记已保留")}};
}

bool LibraryModel::removeBook(const QString &id)
{
    return removeBooks({id}) > 0;
}

int LibraryModel::removeBooks(const QVariantList &ids)
{
    QStringList selected;
    for (const auto &v : ids) {
        const QString id = v.toString();
        if (!selected.contains(id) && recordIndexById(id) >= 0)
            selected.append(id);
    }
    if (selected.isEmpty() || !checkWrite(LibraryStore::removeBooks(selected)))
        return 0;

    m_ocr->releaseBooks(selected);
    // Delete only owned files, after the database commit. A linked original,
    // a shared copy or a path outside the managed directory must stay intact.
    auto removeOwned = [](const QString &dir, const QString &name) {
        if (name.isEmpty() || QFileInfo(name).fileName() != name || name.contains(QLatin1Char('\\')))
            return;
        const QString path = QDir(dir).filePath(name);
        if (QFileInfo(path).isFile() && !QFile::remove(path))
            qWarning() << "Could not remove library copy" << path;
    };
    for (const auto &id : selected) {
        const BookRecord r = m_records.takeAt(recordIndexById(id));
        if (!r.linkMode && std::none_of(m_records.cbegin(), m_records.cend(), [&](const BookRecord &other) {
                return bookFilePath(other) == bookFilePath(r);
            })) {
            removeOwned(LibraryStore::booksDir(), r.fileName);
            if (r.format == QStringLiteral("html") || r.format == QStringLiteral("markdown"))
                removeOwned(LibraryStore::booksDir(), LocalAssets::bundlePath(r.fileName));
        }
        if (std::none_of(m_records.cbegin(), m_records.cend(), [&](const BookRecord &other) {
                return other.coverName == r.coverName;
            }))
            removeOwned(LibraryStore::coversDir(), r.coverName);
        m_bookCollections.remove(id);
        m_bookTags.remove(id);
    }
    if (!m_tagFilter.isEmpty() && !allTags().contains(m_tagFilter)) {
        m_tagFilter.clear();
        emit filterChanged();
    }
    rebuildVisible();
    emit libraryChanged();
    emit collectionsChanged();
    return selected.size();
}

bool LibraryModel::toggleFavorite(const QString &id)
{
    const int idx = recordIndexById(id);
    if (idx < 0) {
        emit errorOccurred(uiTr("找不到这本书，请刷新书架后重试"));
        return false;
    }
    const bool favorite = !m_records.at(idx).favorite;
    if (!checkWrite(LibraryStore::saveFavorite(id, favorite)))
        return false;
    m_records[idx].favorite = favorite;
    const int row = visibleRowOfRecord(idx);
    if (row >= 0) {
        const QModelIndex mi = index(row);
        emit dataChanged(mi, mi, {FavoriteRole});
    }
    emit statsChanged();
    emit heroChanged();
    if (m_collection == QStringLiteral("favorites"))
        rebuildVisible();
    emit favoriteSaved(favorite);
    return favorite;
}

void LibraryModel::revealBook(const QString &id)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return;
    const QString path = QDir::toNativeSeparators(bookFilePath(m_records.at(idx)));
#ifdef Q_OS_WIN
    QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), path});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

bool LibraryModel::openInNewWindow(const QString &id)
{
    if (recordIndexById(id) < 0)
        return false;
    return QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--book"), id});
}

bool LibraryModel::updateBookMeta(const QString &id, const QVariantMap &fields)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return false;
    BookRecord r = m_records.at(idx);
    if (fields.contains(QStringLiteral("title"))) {
        const QString t = fields.value(QStringLiteral("title")).toString().trimmed();
        if (!t.isEmpty())
            r.title = t;
    }
    if (fields.contains(QStringLiteral("author"))) {
        const QString a = fields.value(QStringLiteral("author")).toString().trimmed();
        r.author = a.isEmpty() ? QStringLiteral("佚名") : a;
    }
    if (fields.contains(QStringLiteral("description")))
        r.description = fields.value(QStringLiteral("description")).toString().trimmed();
    if (fields.contains(QStringLiteral("publisher")))
        r.publisher = fields.value(QStringLiteral("publisher")).toString().trimmed();
    if (fields.contains(QStringLiteral("isbn")))
        r.isbn = fields.value(QStringLiteral("isbn")).toString().trimmed();
    if (fields.contains(QStringLiteral("language")))
        r.language = fields.value(QStringLiteral("language")).toString().trimmed();
    if (!checkWrite(LibraryStore::saveMetadata(r, fields)))
        return false;
    m_records[idx] = r;
    if (fields.contains(QStringLiteral("collections")) || fields.contains(QStringLiteral("tags")))
        reloadOrganization(id);
    else
        rebuildVisible();
    emit libraryChanged();
    emit heroChanged();
    return true;
}

bool LibraryModel::setBookCoverFromFile(const QString &id, const QString &imagePath)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return false;
    BookRecord &r = m_records[idx];
    const QString oldCover = r.coverName;
    const QString newCover = QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".jpg");
    const QString path = QDir(LibraryStore::coversDir()).filePath(newCover);
    if (!CoverFactory::importCover(imagePath, path) || !checkWrite(LibraryStore::saveCover(id, newCover))) {
        QFile::remove(path);
        return false;
    }
    r.coverName = newCover;
    if (!oldCover.isEmpty() && QFileInfo(oldCover).fileName() == oldCover
        && std::none_of(m_records.cbegin(), m_records.cend(), [&](const BookRecord &other) {
            return other.coverName.compare(oldCover, Qt::CaseInsensitive) == 0;
        }))
        QFile::remove(QDir(LibraryStore::coversDir()).filePath(oldCover));
    const int row = visibleRowOfRecord(idx);
    if (row >= 0) {
        const QModelIndex mi = index(row);
        emit dataChanged(mi, mi, {CoverUrlRole});
    }
    emit heroChanged();
    return true;
}

QStringList LibraryModel::bookCollections(const QString &id) const
{
    return m_bookCollections.value(id);
}

void LibraryModel::reloadOrganization(const QString &id)
{
    m_bookCollections.insert(id, LibraryStore::bookCollections(id));
    m_bookTags.insert(id, LibraryStore::bookTags(id));
    if (!m_tagFilter.isEmpty() && !allTags().contains(m_tagFilter)) {
        m_tagFilter.clear();
        emit filterChanged();
    }
    rebuildVisible();
    emit collectionsChanged();
}

bool LibraryModel::organizeBook(const QString &id, const QStringList &collections, const QStringList &tags)
{
    if (recordIndexById(id) < 0 || !LibraryStore::setOrganization(id, {{QStringLiteral("collections"), collections},
                                                                        {QStringLiteral("tags"), tags}}))
        return false;
    reloadOrganization(id);
    return true;
}

bool LibraryModel::setBookCollections(const QString &id, const QStringList &names)
{
    if (recordIndexById(id) < 0 || !checkWrite(LibraryStore::setBookCollections(id, names)))
        return false;
    reloadOrganization(id);
    return true;
}

QStringList LibraryModel::bookTags(const QString &id) const
{
    return m_bookTags.value(id);
}

bool LibraryModel::setBookTags(const QString &id, const QStringList &names)
{
    if (recordIndexById(id) < 0 || !checkWrite(LibraryStore::setBookTags(id, names)))
        return false;
    reloadOrganization(id);
    return true;
}

bool LibraryModel::addCollection(const QString &name)
{
    const bool ok = LibraryStore::addCollection(name);
    emit collectionsChanged();
    return ok;
}

bool LibraryModel::removeCollection(const QString &name)
{
    const bool ok = LibraryStore::removeCollection(name);
    if (!ok)
        return false;
    for (auto it = m_bookCollections.begin(); it != m_bookCollections.end(); ++it)
        it.value().removeAll(name);
    if (m_collection == name) {
        m_collection = QStringLiteral("all");
        emit filterChanged();
    }
    rebuildVisible();
    emit collectionsChanged();
    return ok;
}

QVariantList LibraryModel::searchLibrary(const QString &query)
{
    return describeHits(LibraryStore::searchAllBooks(query, 80));
}

void LibraryModel::requestSearch(const QString &query)
{
    m_stopQuery.request_stop();
    m_stopQuery = std::stop_source{};
    const auto term = query.trimmed();
    if (term.isEmpty()) return;
    const auto database = LibraryStore::databaseFile();
    m_tasks.submit(ReadingTasks::Search, [this, term, database, token = m_stopQuery.get_token()] {
        if (token.stop_requested()) return;
        const auto hits = LibraryStore::searchAllBooks(term, 80, database, token);
        if (token.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, term, hits, token] {
            if (!token.stop_requested()) emit searchCompleted(term, describeHits(hits));
        }, Qt::QueuedConnection);
    });
}

QVariantList LibraryModel::describeHits(const QVariantList &hits) const
{
    QVariantList out;
    QMap<QString, QString> revisions;
    for (const QVariant &v : hits) {
        QVariantMap m = v.toMap();
        const int idx = recordIndexById(m.value(QStringLiteral("bookId")).toString());
        if (idx < 0)
            continue;
        m.insert(QStringLiteral("title"), m_records.at(idx).title);
        m.insert(QStringLiteral("author"), m_records.at(idx).author);
        const int chapter = m.value(QStringLiteral("chapter")).toInt();
        const auto &format = m_records.at(idx).format;
        if (m.value(QStringLiteral("ocr")).toBool()) {
            const auto &record = m_records.at(idx);
            if (!revisions.contains(record.id)) revisions.insert(record.id, LibraryStore::ocrRevision(bookFilePath(record)));
            if (!LibraryStore::hasOcrPage(record.id, revisions.value(record.id), chapter)) continue;
        }
        m.insert(QStringLiteral("chapterTitle"), (m.value(QStringLiteral("ocr")).toBool() ? QStringLiteral("OCR · ") : QString())
            + (format == u"cbz" || format == u"cbr" || format == u"cb7" || format == QStringLiteral("pdf") || format == QStringLiteral("xps") || format == QStringLiteral("djvu")
            ? uiTr("第 %1 页") : uiTr("第 %1 节")).arg(chapter + 1));
        out.append(m);
    }
    return out;
}

QObject *LibraryModel::ocr() const { return m_ocr; }

int LibraryModel::scanLibraryOcr()
{
    if (!m_ocr->available()) return 0;
    int queued = 0;
    for (const auto &entry : std::as_const(m_records)) {
        if (entry.missing || entry.format == u"txt") continue;
        if (m_ocr->enqueueBook(entry.id, bookFilePath(entry), entry.title)) ++queued;
    }
    return queued;
}

int LibraryModel::rebuildSearchIndexAll()
{
    int scheduled = 0;
    for (const auto &record : std::as_const(m_records))
        if (indexBookText(record, nullptr, true))
            ++scheduled;
    return scheduled;
}

int LibraryModel::scanMissing()
{
    refreshMissing();
    rebuildVisible();
    return missingCount();
}

QString LibraryModel::backupAuto()
{
    const QString dir = LibraryStore::dataDir() + QStringLiteral("/backups");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/moread-backup-%1.zip")
                                   .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
    QString err;
    if (!LibraryStore::backupTo(path, &err)) {
        emit errorOccurred(err.isEmpty() ? uiTr("备份失败") : err);
        return QString();
    }
    emit fileCreated(uiTr("书库已备份"), path);
    return path;
}

QVariantMap LibraryModel::restoreBackup(const QString &path)
{
    if (m_busy)
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), uiTr("请在导入结束后恢复书库")}};
    QVariantMap result;
    QString err;
    stopIndexing();
    emit indexChanged();
    if (!LibraryStore::restoreFrom(path, &err)) {
        for (const auto &record : std::as_const(m_records))
            indexBookText(record);
        result.insert(QStringLiteral("ok"), false);
        result.insert(QStringLiteral("message"), err);
        return result;
    }
    bool existed = false;
    QList<BookRecord> restored;
    m_dataVersion = LibraryStore::dataVersion();
    if (!LibraryStore::loadRecords(restored, existed))
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), uiTr("无法重新读取恢复后的书库")}};
    m_records = std::move(restored);
    if (!m_loadError.isEmpty()) {
        m_loadError.clear();
        emit loadErrorChanged();
    }
    m_bookCollections.clear();
    m_bookTags.clear();
    m_collection = m_formatFilter = QStringLiteral("all");
    m_tagFilter.clear();
    m_searchQuery.clear();
    emit filterChanged();
    for (BookRecord &r : m_records) {
        indexBookText(r);
        m_bookCollections.insert(r.id, LibraryStore::bookCollections(r.id));
        m_bookTags.insert(r.id, LibraryStore::bookTags(r.id));
    }
    refreshMissing();
    rebuildVisible();
    emit libraryChanged();
    emit collectionsChanged();
    result.insert(QStringLiteral("ok"), true);
    emit libraryRestored();
    result.insert(QStringLiteral("message"), uiTr("已从备份恢复 %1 本书").arg(m_records.size()));
    return result;
}

QString LibraryModel::exportJson()
{
    const QString path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), QStringLiteral("library-%1.json")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    QString err;
    if (!LibraryStore::exportJson(path, &err)) {
        emit errorOccurred(err.isEmpty() ? uiTr("导出书库失败") : err);
        return QString();
    }
    emit fileCreated(uiTr("书库信息已导出"), path);
    return path;
}

bool LibraryModel::openOutputFolder(const QString &filePath) const
{
    const auto folder = QFileInfo(filePath).absoluteDir();
    return folder.exists() && QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absolutePath()));
}

bool LibraryModel::openDataFolder() const
{
    return openOutputFolder(LibraryStore::databaseFile());
}

bool LibraryModel::refreshNotes(const QString &id, QVariantMap &margin)
{
    const int idx = recordIndexById(id);
    QList<BookmarkRecord> bookmarks;
    QList<AnnotationRecord> annotations;
    if (idx < 0 || !LibraryStore::loadNotes(id, bookmarks, annotations, margin))
        return false;
    m_records[idx].bookmarks = std::move(bookmarks);
    m_records[idx].annotations = std::move(annotations);
    const int row = visibleRowOfRecord(idx);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {BookmarkCountRole});
    emit annotationsRefreshed(id);
    return true;
}

QVariantMap LibraryModel::marginNote(const QString &id) const
{
    if (recordIndexById(id) < 0)
        return QVariantMap();
    return LibraryStore::loadMarginNote(id);
}

bool LibraryModel::saveMarginNote(const QString &id, const QVariantMap &payload)
{
    if (recordIndexById(id) < 0)
        return false;
    return LibraryStore::saveMarginNote(id, payload);
}

QVariantMap LibraryModel::saveMarginRevision(const QString &id, const QVariantMap &base, const QVariantMap &payload)
{
    return LibraryStore::saveMarginRevision(id, base, payload);
}

QString LibraryModel::exportMarginDraft(const QString &id, const QVariantMap &payload)
{
    const auto path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), QStringLiteral("margin-draft-%1.json")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    auto record = payload;
    record.insert(QStringLiteral("bookId"), id);
    record.insert(QStringLiteral("bookTitle"), getBook(id).value(QStringLiteral("title")));
    const auto data = QJsonDocument::fromVariant(record).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return {};
    emit fileCreated(uiTr("边注草稿已另存"), path);
    return path;
}

QVariantList LibraryModel::bookmarks(const QString &id) const
{
    const int idx = recordIndexById(id);
    QVariantList out;
    if (idx < 0)
        return out;
    for (const BookmarkRecord &b : m_records.at(idx).bookmarks)
        out.append(b.toVariant());
    return out;
}

QVariantList LibraryModel::addBookmark(const QString &id, int chapter, double ratio, int page, const QString &excerpt,
                                       const QVariantMap &locator)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return QVariantList();
    BookmarkRecord b;
    b.chapter = chapter;
    b.ratio = qBound(0.0, ratio, 1.0);
    b.page = page;
    b.excerpt = excerpt.left(80);
    b.createdAt = QDateTime::currentMSecsSinceEpoch();
    b.locator.bookId = id;
    b.locator.progression = ratio;
    if (!locator.isEmpty())
        b.locator = Locator::fromVariant(locator);
    if (b.locator.bookId.isEmpty())
        b.locator.bookId = id;
    if (!checkWrite(LibraryStore::insertBookmark(id, b)))
        return bookmarks(id);
    m_records[idx].bookmarks.prepend(b);
    const int row = visibleRowOfRecord(idx);
    if (row >= 0) {
        const QModelIndex mi = index(row);
        emit dataChanged(mi, mi, {BookmarkCountRole});
    }
    return bookmarks(id);
}

QVariantList LibraryModel::removeBookmark(const QString &id, int indexInList)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return QVariantList();
    if (indexInList < 0 || indexInList >= m_records.at(idx).bookmarks.size()
        || !checkWrite(LibraryStore::deleteBookmark(id, m_records.at(idx).bookmarks.at(indexInList).rowId)))
        return bookmarks(id);
    m_records[idx].bookmarks.removeAt(indexInList);
    const int row = visibleRowOfRecord(idx);
    if (row >= 0) {
        const QModelIndex mi = index(row);
        emit dataChanged(mi, mi, {BookmarkCountRole});
    }
    return bookmarks(id);
}

QVariantList LibraryModel::annotations(const QString &id) const
{
    const int idx = recordIndexById(id);
    QVariantList out;
    if (idx < 0)
        return out;
    for (const AnnotationRecord &a : m_records.at(idx).annotations)
        out.append(a.toVariant());
    return out;
}

QString LibraryModel::addAnnotation(const QString &id, const QVariantMap &annotation)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return QString();
    AnnotationRecord a = AnnotationRecord::fromVariant(annotation);
    if (a.id.isEmpty())
        a.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (a.createdAt <= 0)
        a.createdAt = QDateTime::currentMSecsSinceEpoch();
    if (a.type != QStringLiteral("underline") && a.type != QStringLiteral("note") && a.type != QStringLiteral("ink"))
        a.type = QStringLiteral("highlight");
    if (!checkWrite(LibraryStore::insertAnnotation(id, a)))
        return {};
    m_records[idx].annotations.prepend(a);
    return a.id;
}

QList<AnnotationRecord> LibraryModel::annotationRecords(const QString &id) const
{
    const int idx = recordIndexById(id);
    return idx < 0 ? QList<AnnotationRecord>() : m_records.at(idx).annotations;
}

bool LibraryModel::checkAnnotationWrite(int index, bool saved, bool conflict)
{
    if (!conflict)
        return checkWrite(saved);
    const auto id = m_records.at(index).id;
    if (LibraryStore::loadAnnotations(id, m_records[index].annotations))
        emit annotationsRefreshed(id);
    emit errorOccurred(uiTr("另一窗口已修改或删除此标注，本次操作未覆盖原记录"));
    return false;
}

bool LibraryModel::updateAnnotationNote(const QString &id, const QString &annotationId, const QString &note, const QString &color)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return false;
    for (auto &a : m_records[idx].annotations) {
        if (a.id != annotationId)
            continue;
        AnnotationRecord changed = a;
        changed.note = note;
        if (!color.isEmpty() && color != a.color) {
            changed.color = AnnotationColors::normalized(color);
            if (changed.color.isEmpty()) return false;
        }
        if (note.trimmed().isEmpty() && a.type == QStringLiteral("note"))
            changed.type = QStringLiteral("highlight");
        bool conflict = false;
        const bool saved = LibraryStore::editAnnotation(id, a, changed, conflict);
        if (!checkAnnotationWrite(idx, saved, conflict))
            return false;
        a = std::move(changed);
        return true;
    }
    return false;
}

bool LibraryModel::replaceAnnotations(const QString &id, const QStringList &removeIds,
                                      const QList<AnnotationRecord> &replacements)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return false;
    const QSet<QString> removed(removeIds.cbegin(), removeIds.cend());
    auto &list = m_records[idx].annotations;
    QList<AnnotationRecord> originals;
    for (const auto &a : std::as_const(list)) {
        if (removed.contains(a.id))
            originals.append(a);
    }
    if (originals.size() != removed.size())
        return false;
    bool conflict = false;
    const bool saved = LibraryStore::replaceAnnotations(id, originals, replacements, conflict);
    if (!checkAnnotationWrite(idx, saved, conflict))
        return false;
    list.removeIf([&](const AnnotationRecord &a) { return removed.contains(a.id); });
    for (const auto &item : replacements)
        list.prepend(item);
    return true;
}

bool LibraryModel::removeAnnotation(const QString &id, const QString &annotationId)
{
    return replaceAnnotations(id, {annotationId});
}

void LibraryModel::updateReadingState(const QString &id, double progress, int chapter, double chapterProgress,
                                      const QVariantMap &locator)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return;
    BookRecord r = m_records.at(idx);
    const double p = qBound(0.0, progress, 1.0);
    const bool dirty = r.lastOpenedAt == 0 || (r.progress >= 1.0) != (p >= 1.0)
                       || qAbs(r.progress - p) > 0.0005 || r.chapter != chapter
                       || qAbs(r.chapterProgress - chapterProgress) > 0.0005;
    r.progress = p;
    r.chapter = qMax(0, chapter);
    r.chapterProgress = qBound(0.0, chapterProgress, 1.0);
    r.lastOpenedAt = QDateTime::currentMSecsSinceEpoch();
    r.progressLocator = Locator::fromVariant(locator);
    r.progressLocator.bookId = id;
    if (!checkWrite(LibraryStore::saveProgress(r)))
        return;
    const bool statusChanged = !m_records.at(idx).lastOpenedAt || (r.progress >= 1.0) != (m_records.at(idx).progress >= 1.0);
    m_records[idx] = r;
    if (statusChanged && (m_collection == u"reading" || m_collection == u"finished" || m_collection == u"recent"))
        rebuildVisible();
    const int row = visibleRowOfRecord(idx);
    if (row >= 0) {
        const QModelIndex mi = index(row);
        emit dataChanged(mi, mi, {ProgressRole, ProgressPercentRole, LastOpenedRole, LastReadTextRole});
    }
    if (dirty)
        emit statsChanged();
    emit heroChanged();
}

void LibraryModel::updateReadingLocator(const QString &id, const QVariantMap &locator)
{
    const int idx = recordIndexById(id);
    if (idx < 0)
        return;
    Locator l = Locator::fromVariant(locator);
    l.bookId = id;
    BookRecord r = m_records.at(idx);
    r.progressLocator = l;
    if (checkWrite(LibraryStore::saveProgress(r)))
        m_records[idx] = r;
}

QString LibraryModel::fileDialogFilter() const
{
    return supportedExtensionsFilter();
}

} // namespace mread
