#include "VerticalLayout.h"
#include "InlineTypesetter.h"

#include <QPainter>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUrl>
#include <cmath>

namespace mread {
namespace {
bool sideways(const QString &g)
{
    if (g.isEmpty()) return false;
    return (g.front().unicode() < 0x250 && !g.front().isSpace())
        || QStringLiteral("ー—…「」『』（）《》〈〉【】〔〕［］～").contains(g);
}
QTextCharFormat charAt(QTextDocument *document, int pos)
{
    QTextCursor c(document);
    c.setPosition(pos);
    c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    return c.charFormat();
}
} // namespace

void VerticalLayout::layout(QTextDocument *document, InlineTypesetter *typesetter, const QSizeF &area, const QFont &font,
                            qreal spacing, QVector<int> &starts, QVector<int> &pages, bool leftToRight)
{
    ltr = leftToRight;
    doc = document;
    inlineObjects = typesetter;
    columns.clear();
    starts.clear();
    pages.clear();
    size = area;
    base = font;
    em = qMax(10., font.pixelSize() > 0 ? qreal(font.pixelSize()) : font.pointSizeF() * 4. / 3.);
    count = qMax(1, int(area.width() / (em * qMax(1.48, spacing))));
    pitch = area.width() / count;
    const auto newColumn = [&](int pos) {
        if (columns.size() % count == 0) starts << pos;
        columns.append(Column{{}, pos});
    };
    auto nextSheet = [&] {
        while (columns.size() % count) columns.append(Column{{}, columns.last().start, 1, int(columns.size()) - 1});
    };
    static const QString closing = QStringLiteral("，、。？！：；」』）》】〉〕］…ー");
    static const QString opening = QStringLiteral("「『（《【〈〔［");
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
        const auto text = block.text();
        const auto bf = block.blockFormat();
        if (bf.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore) nextSheet();
        newColumn(block.position());
        pages.append(int(starts.size()) - 1);
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
        qreal y = bf.headingLevel() ? 0 : qMin(2 * em, qMax(0., bf.textIndent()));
        int offset = 0;
        bool afterImage = false;
        while (offset < text.size()) {
            int end = int(finder.toNextBoundary());
            if (end < 0) break;
            const int pos = block.position() + offset;
            // Tate-chu-yoko for short dates and numbers, keeping the two
            // original character boundaries accessible to the pointer.
            const auto digit = [&](int i) {
                return i >= 0 && i < text.size() && text.at(i) >= u'0' && text.at(i) <= u'9';
            };
            const bool pair = end == offset + 1 && digit(offset) && digit(end) && !digit(offset - 1) && !digit(end + 1)
                              && (end + 1 == text.size() || text.at(end + 1).combiningClass() == 0);
            if (pair) {
                ++end;
                finder.setPosition(end);
            }
            const auto part = text.mid(offset, end - offset);
            offset = end;
            if (part == QChar(0x2060)) continue;
            if (part == QChar::LineSeparator) {
                newColumn(pos + 1);
                afterImage = false;
                y = 0;
                continue;
            }
            if (afterImage) {
                newColumn(pos);
                afterImage = false;
                y = 0;
            }
            qreal advance = em * (sideways(part) && !pair ? .68 : 1.10);
            if (part == QChar(0x202f)) advance = em * .15;
            if (part == QChar::ObjectReplacementCharacter) {
                const auto fmt = charAt(doc, pos);
                if (fmt.isImageFormat()) {
                    auto image = fmt.toImageFormat();
                    QSizeF extent(image.width(), image.height());
                    if (extent.isEmpty()) extent = QSizeF(em, em);
                    const qreal factor = qMin(1., qMin(area.width() / extent.width(), area.height() / extent.height()));
                    extent *= factor;
                    const int span = qBound(1, int(std::ceil(extent.width() / pitch)), count);
                    if (columns.last().glyphs.isEmpty()) {
                        columns.removeLast();
                        if (!(columns.size() % count)) starts.removeLast();
                    }
                    if (int(columns.size() % count) + span > count) nextSheet();
                    const auto parent = int(columns.size());
                    newColumn(pos);
                    if (pos == block.position()) pages.last() = int(starts.size()) - 1;
                    auto &col = columns.last();
                    col.illustration = extent;
                    col.span = span;
                    col.glyphs.append({pos, 1, float(.5 * (area.height() - extent.height())), float(extent.height())});
                    for (int i = 1; i < span; ++i) columns.append(Column{{}, pos, 1, parent});
                    afterImage = true;
                    continue;
                }
                if (typesetter && fmt.objectType() == InlineTypesetter::Type)
                    advance = qMin(size.height(), typesetter->intrinsicSize(doc, pos, fmt).width() + 2);
            }
            int next = end;
            while (next < text.size() && text.at(next) == QChar(0x2060)) ++next;
            const bool avoid = opening.contains(part) || (next < text.size() && closing.contains(text.at(next)));
            if (!columns.last().glyphs.isEmpty() && y + advance + (avoid ? em * 1.1 : 0) > area.height()) {
                newColumn(pos);
                y = 0;
            }
            columns.last().glyphs.append({pos, int(part.size()), float(y), float(advance), pair});
            y += advance;
        }
        if (bf.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysAfter) nextSheet();
    }
}

int VerticalLayout::hitTest(const QPointF &point, int page) const
{
    const int first = page * count;
    if (first < 0 || first >= columns.size()) return -1;
    int index = qMin(int(columns.size() - 1), first + qBound(0, int((ltr ? point.x() : size.width() - point.x()) / pitch), count - 1));
    while (columns.at(index).owner >= first && columns.at(index).owner < index) index = columns.at(index).owner;
    const auto &col = columns.at(index);
    for (const auto &g : col.glyphs) {
        if (g.uprightPair && point.y() >= g.start && point.y() <= g.start + g.height) {
            const auto x = (index - first + .5) * pitch;
            const auto dx = point.x() - (ltr ? x : size.width() - x);
            return g.pos + qBound(0, qRound(dx * 2 / em) + 1, 2);
        }
        if (point.y() < g.start + .5 * g.height) return g.pos;
    }
    return col.glyphs.isEmpty() ? col.start : col.glyphs.last().pos + col.glyphs.last().len;
}

void VerticalLayout::draw(QPainter *p, const QAbstractTextDocumentLayout::PaintContext &context, int page) const
{
    p->save();
    p->setRenderHint(QPainter::TextAntialiasing);
    QTextBlock current;
    QString text;
    QTextBlock::iterator fragment;
    for (int i = 0; i < count; ++i) {
        const int index = page * count + i;
        if (index >= columns.size()) break;
        const auto &col = columns.at(index);
        if (col.owner >= 0) continue;
        const auto x = (i + .5 * col.span) * pitch;
        const auto cx = ltr ? x : size.width() - x;
        for (const auto &g : col.glyphs) {
            if (!current.isValid() || !current.contains(g.pos)) {
                current = doc->findBlock(g.pos);
                if (!current.isValid()) continue;
                text = current.text();
                fragment = current.begin();
            }
            while (!fragment.atEnd() && fragment.fragment().position() + fragment.fragment().length() <= g.pos) ++fragment;
            const auto fmt = fragment.atEnd() ? QTextCharFormat() : fragment.fragment().charFormat();
            auto ink = fmt.hasProperty(QTextFormat::ForegroundBrush) ? fmt.foreground().color() : context.palette.color(QPalette::Text);
            const auto width = col.illustration.isEmpty() ? em * 1.04 : col.illustration.width();
            const QRectF cell(cx - .5 * width, g.start, width, g.height);
            if (fmt.background().style() == Qt::SolidPattern) p->fillRect(cell, fmt.background());
            if (fmt.isImageFormat()) {
                const auto url = QUrl(fmt.toImageFormat().name());
                auto illustration = doc->resource(QTextDocument::ImageResource, url).value<QImage>();
                if (!illustration.isNull()) p->drawImage(cell, illustration);
            }
            for (const auto &sel : context.selections) {
                if (g.pos >= sel.cursor.selectionEnd() || g.pos + g.len <= sel.cursor.selectionStart()) continue;
                if (sel.format.hasProperty(QTextFormat::BackgroundBrush)) {
                    auto part = cell;
                    if (g.uprightPair) {
                        if (sel.cursor.selectionStart() > g.pos) part.setLeft(cx);
                        if (sel.cursor.selectionEnd() < g.pos + g.len) part.setRight(cx);
                    }
                    p->fillRect(part, sel.format.background());
                }
                if (sel.format.fontUnderline()) {
                    p->setPen(QPen(sel.format.underlineColor(), 1.4));
                    p->drawLine(cell.topRight(), cell.bottomRight());
                }
            }
            if (fmt.isImageFormat()) continue;
            if (fmt.objectType() == InlineTypesetter::Type && inlineObjects) {
                const auto s = inlineObjects->intrinsicSize(doc, g.pos, fmt);
                p->save();
                p->translate(cell.center());
                if (inlineObjects->isRuby(fmt)) {
                    inlineObjects->drawVerticalRuby(p, em, g.height, fmt);
                } else {
                    p->rotate(90);
                    const auto zoom = qMin(1., qMin(pitch / s.height(), g.height / s.width()));
                    p->scale(zoom, zoom);
                    inlineObjects->drawObject(p, QRectF(-s.width() / 2, -s.height() / 2, s.width(), s.height()), doc, g.pos, fmt);
                }
                p->restore();
                continue;
            }
            if (g.height < .25 * em) continue;
            const auto glyph = text.mid(g.pos - current.position(), g.len);
            QFont f = base;
            if (fmt.hasProperty(QTextFormat::FontFamilies)) f.setFamilies(fmt.fontFamilies().toStringList());
            const qreal desired = fmt.fontPointSize() > 0 ? fmt.fontPointSize() / .75 : em;
            f.setPixelSize(qRound(qMin(desired, (g.uprightPair ? .85 : 1.15) * em)));
            f.setBold(fmt.fontWeight() >= QFont::DemiBold);
            f.setItalic(fmt.fontItalic());
            p->setFont(f);
            p->setPen(ink);
            p->save();
            p->translate(cell.center());
            if (!g.uprightPair && sideways(glyph)) p->rotate(90);
            if (QStringLiteral("。，、").contains(glyph)) p->translate(em * .22, -em * .22);
            p->drawText(QRectF(-em, -em, 2 * em, 2 * em), Qt::AlignCenter, glyph);
            p->restore();
        }
    }
    p->restore();
}
} // namespace mread
