#include "core/UiText.h"
#include "BookData.h"
#include "TextUtils.h"

#include <QRegularExpression>
#include <QSet>
#include <limits>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <QBuffer>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QSvgRenderer>

namespace mread {

void BookData::applyFontAliases(QTextDocument *document) const
{
    if (fontAliases.isEmpty()) return;
    struct Change { int pos, len; QStringList names; };
    QVector<Change> changes;
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto part = it.fragment();
            auto names = part.charFormat().fontFamilies().toStringList();
            bool changed = false;
            for (auto &name : names) {
                const auto family = fontAliases.constFind(name.trimmed().toCaseFolded());
                if (family == fontAliases.cend()) continue;
                name = family.value();
                changed = true;
            }
            if (changed) changes.append({part.position(), part.length(), names});
        }
    }
    QTextCursor cursor(document);
    for (const auto &change : std::as_const(changes)) {
        cursor.setPosition(change.pos);
        cursor.setPosition(change.pos + change.len, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setFontFamilies(change.names);
        cursor.mergeCharFormat(format);
    }
}

int WordLayer::nearestSpan(const QPointF &point, const QSizeF &page, bool clamp) const
{
    int closest = -1;
    qreal best = std::numeric_limits<qreal>::infinity();
    for (int i = 0; i < spans.size(); ++i) {
        const auto &span = spans[i];
        const auto &r = span.box;
        if (r.isEmpty()) continue;
        const auto dx = qAbs(qBound(r.left(), point.x(), r.right()) - point.x()) * page.width();
        const auto dy = qAbs(qBound(r.top(), point.y(), r.bottom()) - point.y()) * page.height();
        const auto along = span.vertical ? dy : dx;
        const auto across = span.vertical ? dx : dy;
        const auto em = span.vertical ? r.width()*page.width() : r.height()*page.height();
        if (!clamp && (along > em*1.1 || across > em*.6)) continue;
        // Hit a containing glyph before a nearby one. Compare centres for
        // overlapping ink, and prefer the same line in inter-word gaps.
        const auto cx = (point.x()-r.center().x()) * page.width();
        const auto cy = (point.y()-r.center().y()) * page.height();
        const auto dist = along*along + 4*across*across + .0001*(cx*cx + cy*cy);
        if (dist >= best) continue;
        best = dist;
        closest = i;
    }
    return closest;
}

int WordLayer::caret(const QPointF &point, bool clamp, const QSizeF &page) const
{
    const int index = nearestSpan(point, page, clamp);
    if (index < 0) return -1;
    const auto *closest = &spans[index];
    const auto &r = closest->box;
    qreal ratio = qBound(0., closest->vertical ? (point.y() - r.top()) / r.height() : (point.x() - r.left()) / r.width(), 1.);
    const bool reversed = rotation == 180 || (rotation == 90 && !closest->vertical) || (rotation == 270 && closest->vertical);
    if (QStringView(text).mid(closest->start, closest->end - closest->start).isRightToLeft() != reversed) ratio = 1 - ratio;
    auto pos = closest->start + qRound((closest->end - closest->start) * ratio);
    if (pos > closest->start && pos < closest->end && text.at(pos).isLowSurrogate()) --pos;
    return pos;
}

QList<QPolygonF> WordLayer::regions(int from, int to) const
{
    QList<QPolygonF> result;
    for (const auto &span : spans) {
        if (span.end <= from) continue;
        if (span.start >= to) break;
        const auto length = span.end - span.start;
        auto first = qMax(0, from - span.start), last = qMin(length, to - span.start);
        const bool reversed = rotation == 180 || (rotation == 90 && !span.vertical) || (rotation == 270 && span.vertical);
        if (QStringView(text).mid(span.start, length).isRightToLeft() != reversed) {
            std::swap(first, last);
            first = length - first;
            last = length - last;
        }
        const auto &b = span.box;
        const QRectF rect = span.vertical
            ? QRectF(b.x(), b.y() + b.height() * first / length, b.width(), b.height() * (last - first) / length)
            : QRectF(b.x() + b.width() * first / length, b.y(), b.width() * (last - first) / length, b.height());
        if (!rect.isEmpty()) result.append(QPolygonF(rect));
    }
    return result;
}

void addHeadingOutline(BookData &book)
{
    QSet<QString> slugs;
    int shallowest = 6;
    for (int ci = 0; ci < book.chapters.size(); ++ci) {
        auto &chapter = book.chapters[ci];
        const auto start = book.toc.size();
        if (chapter.html.contains(QStringLiteral("<h")) || chapter.html.contains(QStringLiteral("<a name="))) {
            QTextDocument doc;
            doc.setLayoutEnabled(false);
            doc.setUndoRedoEnabled(false);
            doc.setHtml(chapter.html);
            for (auto block = doc.begin(); block.isValid(); block = block.next()) {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto names = it.fragment().charFormat().anchorNames();
                    for (const QString &name : names)
                        chapter.anchorBlocks.insert(name, block.blockNumber());
                }
                const int level = block.blockFormat().headingLevel();
                if (level < 1)
                    continue;
                TocEntry entry;
                entry.title = collapseWhitespace(block.text());
                if (entry.title.isEmpty())
                    continue;
                entry.chapter = ci;
                entry.block = block.blockNumber();
                entry.level = level;
                shallowest = qMin(shallowest, level);
                if (book.format == BookFormat::Markdown) {
                    static const QRegularExpression punctuation(QStringLiteral(R"([^\p{L}\p{N}\p{M} _-])"));
                    const QString stem = entry.title.toLower().remove(punctuation).replace(QLatin1Char(' '), QLatin1Char('-'));
                    if (!stem.isEmpty()) {
                        entry.anchor = stem;
                        for (int i = 1; slugs.contains(entry.anchor); ++i)
                            entry.anchor = stem + QLatin1Char('-') + QString::number(i);
                        slugs.insert(entry.anchor);
                        chapter.anchorBlocks.insert(entry.anchor, entry.block);
                    }
                }
                book.toc.append(entry);
            }
        }
        if (book.toc.size() == start) {
            TocEntry entry;
            entry.title = chapter.title;
            entry.chapter = ci;
            book.toc.append(entry);
        }
    }
    for (auto &entry : book.toc)
        entry.level = qMax(0, entry.level - shallowest);
}

QString formatLabel(BookFormat format)
{
    switch (format) {
    case BookFormat::Epub:
        return QStringLiteral("EPUB");
    case BookFormat::Pdf:
        return QStringLiteral("PDF");
    case BookFormat::Mobi:
        return QStringLiteral("MOBI");
    case BookFormat::Azw3:
        return QStringLiteral("AZW3");
    case BookFormat::Txt:
        return QStringLiteral("TXT");
    case BookFormat::Fb2:
        return QStringLiteral("FB2");
    case BookFormat::Docx:
        return QStringLiteral("DOCX");
    case BookFormat::Markdown:
        return QStringLiteral("Markdown");
    case BookFormat::Html:
        return QStringLiteral("HTML");
    case BookFormat::Cbz:
        return QStringLiteral("CBZ");
    case BookFormat::Cbr: return QStringLiteral("CBR");
    case BookFormat::Cb7: return QStringLiteral("CB7");
    case BookFormat::Djvu: return QStringLiteral("DjVu");
    case BookFormat::Chm: return QStringLiteral("CHM");
    case BookFormat::Xps: return QStringLiteral("XPS");
    case BookFormat::Kfx: return QStringLiteral("KFX");
    case BookFormat::Unknown:
        break;
    }
    return uiTr("未知");
}

QString formatName(BookFormat format)
{
    switch (format) {
    case BookFormat::Epub:
        return QStringLiteral("Epub");
    case BookFormat::Pdf:
        return QStringLiteral("Pdf");
    case BookFormat::Mobi:
        return QStringLiteral("Mobi");
    case BookFormat::Azw3:
        return QStringLiteral("Azw3");
    case BookFormat::Txt:
        return QStringLiteral("Txt");
    case BookFormat::Fb2:
        return QStringLiteral("Fb2");
    case BookFormat::Docx:
        return QStringLiteral("Docx");
    case BookFormat::Markdown:
        return QStringLiteral("Markdown");
    case BookFormat::Html:
        return QStringLiteral("Html");
    case BookFormat::Cbz:
        return QStringLiteral("Cbz");
    case BookFormat::Cbr:
    case BookFormat::Cb7:
    case BookFormat::Djvu:
    case BookFormat::Chm:
    case BookFormat::Xps:
    case BookFormat::Kfx:
        return formatLabel(format);
    case BookFormat::Unknown:
        break;
    }
    return QStringLiteral("Unknown");
}

BookFormat formatFromExtension(const QString &suffix)
{
    const QString s = suffix.toLower();
    if (s == QStringLiteral("epub"))
        return BookFormat::Epub;
    if (s == QStringLiteral("pdf"))
        return BookFormat::Pdf;
    if (s == QStringLiteral("mobi") || s == QStringLiteral("prc") || s == QStringLiteral("pdb")
        || s == QStringLiteral("azw"))
        return BookFormat::Mobi;
    if (s == QStringLiteral("azw3"))
        return BookFormat::Azw3;
    if (s == QStringLiteral("txt"))
        return BookFormat::Txt;
    if (s == QStringLiteral("fb2"))
        return BookFormat::Fb2;
    if (s == QStringLiteral("docx"))
        return BookFormat::Docx;
    if (s == QStringLiteral("md") || s == QStringLiteral("markdown"))
        return BookFormat::Markdown;
    if (s == QStringLiteral("html") || s == QStringLiteral("htm") || s == QStringLiteral("xhtml"))
        return BookFormat::Html;
    if (s == QStringLiteral("cbz"))
        return BookFormat::Cbz;
    if (s == QStringLiteral("cbr")) return BookFormat::Cbr;
    if (s == QStringLiteral("cb7")) return BookFormat::Cb7;
    if (s == QStringLiteral("djvu") || s == QStringLiteral("djv")) return BookFormat::Djvu;
    if (s == QStringLiteral("chm")) return BookFormat::Chm;
    if (s == QStringLiteral("xps") || s == QStringLiteral("oxps")) return BookFormat::Xps;
    if (s == QStringLiteral("kfx") || s == QStringLiteral("kfx-zip")) return BookFormat::Kfx;
    return BookFormat::Unknown;
}

QString supportedExtensionsFilter()
{
    return uiTr("电子书 (*.epub *.pdf *.mobi *.azw *.azw3 *.prc *.txt *.fb2 *.docx *.md "
                          "*.markdown *.html *.htm *.xhtml *.cbz *.cb7 *.cbr *.djvu *.djv *.xps *.oxps *.chm *.kfx *.kfx-zip *.pdb);;EPUB (*.epub);;PDF (*.pdf);;"
                          "Kindle (*.mobi *.azw *.azw3 *.prc *.pdb *.kfx *.kfx-zip);;纯文本 (*.txt);;FB2 (*.fb2);;"
                          "Word (*.docx);;Markdown (*.md *.markdown);;网页 (*.html *.htm *.xhtml);;"
                          "漫画 (*.cbz *.cbr *.cb7);;DjVu (*.djvu *.djv);;XPS (*.xps *.oxps);;CHM (*.chm);;所有文件 (*)");
}

BookLoadError::BookLoadError(const QString &message)
    : m_message(message)
    , m_utf8(message.toUtf8().toStdString())
{
}

bool ResourcePool::looksLikeImage(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return false;
    const QByteArray head = bytes.left(512).trimmed().toLower();
    if (head.startsWith("<svg") || (head.startsWith("<?xml") && head.contains("<svg")))
        return true;
    const QByteArray prefix = bytes.left(16);
    return prefix.startsWith("\x89PNG") || prefix.startsWith("\xFF\xD8\xFF") || prefix.startsWith("GIF8")
           || prefix.startsWith("BM") || (prefix.startsWith("RIFF") && prefix.mid(8, 4) == "WEBP")
           || prefix.startsWith(QByteArray("II*\0", 4)) || prefix.startsWith(QByteArray("MM\0*", 4));
}

QByteArray ResourcePool::normalizeImage(const QByteArray &bytes, int maxDimension)
{
    if (bytes.isEmpty())
        return QByteArray();
    const QByteArray head = bytes.left(1024).trimmed();
    const bool isSvg = head.startsWith("<svg")
                       || (head.startsWith("<?xml") && bytes.left(4096).contains("<svg"));
    if (isSvg) {
        QSvgRenderer renderer(bytes);
        if (!renderer.isValid())
            return QByteArray();
        QSizeF sz = renderer.defaultSize();
        if (!sz.isValid() || sz.isEmpty())
            sz = QSizeF(800, 1200);
        if (sz.width() > maxDimension || sz.height() > maxDimension)
            sz.scale(maxDimension, maxDimension, Qt::KeepAspectRatio);
        const QSize target(qMax(1, qRound(sz.width())), qMax(1, qRound(sz.height())));
        QImage img(target, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        renderer.render(&p, QRectF(QPointF(0, 0), QSizeF(target)));
        p.end();
        QByteArray out;
        QBuffer buf(&out);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        return out;
    }

    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    QSize sz = reader.size();
    if (!sz.isValid() || sz.isEmpty()) {
        // Some minimal readers report size only after decoding.
        QImage probe;
        if (!probe.loadFromData(bytes))
            return QByteArray();
        sz = probe.size();
    }
    if (sz.width() <= 0 || sz.height() <= 0)
        return QByteArray();

    // Keep original compressed bytes when no downscaling is necessary.
    if (qMax(sz.width(), sz.height()) <= maxDimension) {
        QImage probe = reader.read();
        if (probe.isNull())
            return QByteArray();
        return bytes;
    }

    QImage img = reader.read();
    if (img.isNull())
        return QByteArray();
    if (qMax(img.width(), img.height()) > maxDimension) {
        img = img.scaled(maxDimension, maxDimension, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPEG", 88);
    return out;
}

QString ResourcePool::addImage(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return QString();
    const auto it = m_dedup.constFind(bytes);
    if (it != m_dedup.constEnd())
        return it.value();
    const QByteArray normalized = normalizeImage(bytes);
    if (normalized.isEmpty())
        return QString();
    const QString key = QString::number(m_nextId++);
    m_book.resources.insert(key, normalized);
    const QString url = QStringLiteral("mread://img/%1").arg(key);
    m_dedup.insert(bytes, url);
    return url;
}

} // namespace mread
