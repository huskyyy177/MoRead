#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QRectF>
#include <QPolygonF>
#include <QTransform>
#include <QVariantList>
#include <QColor>
#include <QImage>
#include <QTextDocument>
#include <functional>
#include <memory>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <exception>
#include <string>

namespace mread {

enum class BookFormat {
    Epub,
    Pdf,
    Mobi,
    Azw3,
    Txt,
    Fb2,
    Docx,
    Markdown,
    Html,
    Cbz,
    Cbr,
    Cb7,
    Djvu,
    Chm,
    Xps,
    Kfx,
    Unknown,
};

QString formatLabel(BookFormat format);
QString formatName(BookFormat format);
BookFormat formatFromExtension(const QString &suffix);
QString supportedExtensionsFilter();

class BookLoadError : public std::exception
{
public:
    explicit BookLoadError(const QString &message);
    const char *what() const noexcept override { return m_utf8.c_str(); }
    QString message() const { return m_message; }

private:
    QString m_message;
    std::string m_utf8;
};

struct FixedNode {
    QRectF rect;
    QString html, image;
    QByteArray vectorArt;
    int vectorId = 0; // Nonzero only for artwork held by a reader worker.
    QColor background;
    QColor ink;
    int z = 0;
    int sourceOrder = 0;
    qreal fontSize = 16;
    QTransform transform;
    QPolygonF clip;
    Qt::AspectRatioMode fit = Qt::KeepAspectRatio;
    QPointF alignment = { .5, .5 };
    qreal opacity = 1;
};
struct FixedPage {
    QSizeF viewport;
    QColor paper = Qt::white;
    QList<FixedNode> items;
};

struct Chapter {
    QString id;
    QString title;
    QString html;
    QHash<QString, int> anchorBlocks; // anchor id -> zero-based block ordinal
    int blockCount = 0;
    QHash<QString, QString> footnotes;
    qint64 fileOffset = -1;
    int byteCount = 0;
    bool vertical = false;
    bool verticalLtr = false;
    bool rightToLeft = false;
    bool separateTitle = false; // TXT heading outside the body to preserve existing text offsets
    QSharedPointer<const FixedPage> plate; // pre-paginated item inside a reflowable spine
    bool publisherFixed = false; // Preserve OPF intent even for CSS-only pages.
    QStringList tables; // Plain tab-separated rows captured by the DOCX parser.
};

struct TocEntry {
    QString title;
    int level = 0;
    int chapter = 0;
    QString anchor;
    int block = -1;
    int fixedPage = -1;
};

class ZipArchive;
class ReadChannel;
using CompanionData=std::function<QByteArray(const QString &kind, const QString &name)>;

struct WordLayer {
    struct Span { int start, end; QRectF box; bool vertical = false; };
    QString text;
    QVector<Span> spans;
    QVariantList blocks;
    int rotation = 0;
    bool corrected = false;
    QVariantList uncertain; // UTF-16 ranges and mean confidence
    int nearestSpan(const QPointF &point, const QSizeF &page, bool clamp) const;
    int caret(const QPointF &point, bool clamp, const QSizeF &page = QSizeF(1, 1)) const;
    QList<QPolygonF> regions(int from, int to) const;
};

struct BookData {
    QString title;
    QString author;
    QString isbn;
    QString language;
    QString publisher;
    QString description;
    BookFormat format = BookFormat::Unknown;
    bool fixedLayout = false;
    bool isPdf = false;
    bool recipientPdf = false; // A matching PKCS#12 identity must be selected for each session.
    bool protectedComic = false;
    bool isolated = false;
    std::shared_ptr<ReadChannel> publication;
    std::function<QImage(int, QSize)> drawVector;
    std::function<QString(int)> streamedHtml;
    bool rightToLeft = false;
    int pdfPageCount = 0;
    QString sourcePath;
    QString streamEncoding;
    qint64 streamSize = 0;
    qint64 streamModified = 0;

    QList<Chapter> chapters;
    QList<FixedPage> fixedPages;
    QList<TocEntry> toc;
    QHash<QString, QByteArray> resources; // numeric key -> encoded image bytes
    // Archive path -> font bytes and CSS names. Registration is deferred to
    // an open reader, never done by library import or index workers.
    struct EmbeddedFont {
        QByteArray bytes;
        QStringList families;
    };
    QHash<QString, EmbeddedFont> embeddedFonts;
    std::function<QHash<QString, EmbeddedFont>()> trustedFonts;
    QHash<QString, QString> fontAliases;
    QHash<QString, QString> publicationMediaTypes; // OPF paths, including extensionless items
    void applyFontAliases(QTextDocument *document) const;
    QHash<QString, QString> localAssetFiles; // referenced file key -> local source (only during import)
    bool missingLocalAssets = false;
    QStringList comicPages; // ZIP entry names in display order
    QSharedPointer<ZipArchive> comicArchive;
    std::function<QImage(int)> imagePage;
    std::function<WordLayer(int)> wordPage;
    // Native paged documents can report geometry and generate thumbnails
    // without allocating a full-size image or converting the complete book.
    std::function<QSizeF(int)> rasterSize;
    std::function<QImage(int, int)> previewPage;
    std::function<bool(const QString &)> copyForLibrary;

    QByteArray cover; // encoded image bytes (PNG/JPEG)
    int wordCount = 0;
};

// Build an outline from actual document blocks, including nested headings.
void addHeadingOutline(BookData &book);

class ResourcePool
{
public:
    explicit ResourcePool(BookData &book) : m_book(book) {}

    // Store image bytes (raster or SVG) and return a "mread://img/<id>" URL. Empty on failure.
    QString addImage(const QByteArray &bytes);
    // Normalize SVG to PNG, validate raster data. Returns empty when invalid.
    static QByteArray normalizeImage(const QByteArray &bytes, int maxDimension = 2000);
    static bool looksLikeImage(const QByteArray &bytes);

private:
    BookData &m_book;
    int m_nextId = 1;
    QHash<QByteArray, QString> m_dedup; // raw bytes -> URL (only exact duplicates)
};

} // namespace mread
