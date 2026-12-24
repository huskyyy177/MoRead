#pragma once

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVariantMap>
#include <optional>

namespace mread {

// Unified reading location shared by bookmarks, annotations, reading progress and
// search hits. Reflow formats use chapter + text offset (plus a lightweight EPUB CFI);
// fixed-layout formats use page + normalized coordinates.
struct Locator {
    QString bookId;
    QString resourceId;       // reflow: chapter index (as text) / spine id; fixed: page index
    QString fragment;         // anchor id (reflow) or area name (fixed)
    qint64 textOffset = -1;   // UTF-16 position, source text for locators with sourceLength >= 0
    int sourceLength = -1;    // absent on legacy Qt-document locators
    QString exactText;        // selected / anchored text (for resilience and excerpts)
    QString prefix;
    QString suffix;
    double progression = 0.0; // 0..1 through the book
    double scrollOffset = 0.0; // fraction of the current spread above the viewport
    std::optional<QPointF> panFraction; // each axis in [-1,1] relative to its scroll range
    int page = -1;            // fixed-layout page index (0-based)
    QRectF rect;              // fixed-layout normalized rect (page coordinates 0..1)
    QString cfi;              // EPUB CFI (simplified) for reflow locations

    bool isValid() const { return !bookId.isEmpty() && (page >= 0 || textOffset >= 0 || !fragment.isEmpty()); }
    bool isFixed() const { return page >= 0; }

    QVariantMap toVariant() const;
    static Locator fromVariant(const QVariantMap &m);

    // Simplified EPUB CFI: epubcfi(/6/{spineStep}!/4/2/1:{offset})
    static QString makeCfi(int chapter, qint64 textOffset);
    static bool parseCfi(const QString &cfi, int *chapter, qint64 *textOffset);
};

} // namespace mread
