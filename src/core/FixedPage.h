#pragma once
#include "BookData.h"
#include "HtmlConverter.h"
#include <QAbstractTextDocumentLayout>
#include <memory>

namespace mread {
FixedPage layoutFixedPage(const QString &source, const HtmlConvertOptions &options);
QByteArray printFixedPages(const BookData &book);

// A fixed item in a mixed EPUB is a single, scalable page. Painting and
// pointer selection use the same transforms. The logical chapter stays
// available to search, accessibility, annotations and navigation.
class MixedPageLayout final {
public:
    MixedPageLayout();
    ~MixedPageLayout();
    bool prepare(const BookData &book, const FixedPage &page, const QSizeF &size, QTextDocument &logical);
    void draw(QPainter *p, const QAbstractTextDocumentLayout::PaintContext &context) const;
    int hitTest(QPointF point) const;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mread
