#pragma once

#include <QList>
#include <QRectF>
#include <QSizeF>

namespace mread {

// Text layers can return boxes for a line, a word, or just the ink of a
// punctuation mark. Compare distances in page units to account for aspect ratio.
inline QList<QRectF> annotationLines(const QList<QRectF> &boxes, const QSizeF &page)
{
    if (boxes.size() < 2 || page.isEmpty()) return boxes;
    QList<QRectF> lines;
    for (const auto &r : boxes) {
        if (r.isEmpty()) continue;
        if (!lines.isEmpty()) {
            auto &line = lines.last();
            const auto low = qMin(r.height(), line.height());
            const auto high = qMax(r.height(), line.height());
            const auto gap = qMax(r.left() - line.right(), line.left() - r.right()) * page.width();
            const auto overlap = qMin(r.bottom(), line.bottom()) - qMax(r.top(), line.top());
            const bool aligned = qAbs(line.bottom() - r.bottom()) <= low * 0.28 &&
                                 qAbs(line.top() - r.top()) <= low * 0.45;
            // A comma or the character 一 can be only 1–2 points tall. Require
            // the short box to sit inside the row and span at most one glyph.
            const auto &shorter = r.height() < line.height() ? r : line;
            const bool smallGlyph = low < high * 0.62 && overlap >= low * 0.8 &&
                                    shorter.width() * page.width() <= high * page.height() * 1.15;
            if ((aligned && gap <= low * page.height() * 0.95) ||
                (smallGlyph && gap <= high * page.height() * 0.95)) {
                line = line.united(r);
                continue;
            }
        }
        lines.append(r);
    }
    return lines;
}

} // namespace mread
