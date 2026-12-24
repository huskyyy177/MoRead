#pragma once
#include <QAbstractTextDocumentLayout>
#include <QFont>
#include <QSizeF>
#include <QVector>

namespace mread {
class InlineTypesetter;

// Positions are QTextDocument positions, preserving the original grapheme
// order across vertical columns, page turns and changes of writing direction.
class VerticalLayout
{
public:
    void layout(QTextDocument *document, InlineTypesetter *typesetter, const QSizeF &area, const QFont &font, qreal spacing,
                QVector<int> &pageStarts, QVector<int> &blockPages, bool leftToRight = false);
    int hitTest(const QPointF &point, int page) const;
    void draw(QPainter *painter, const QAbstractTextDocumentLayout::PaintContext &context, int page) const;
private:
    struct Glyph { int pos, len; float start, height; bool uprightPair = false; };
    struct Column {
        QList<Glyph> glyphs;
        int start = 0;
        int span = 1;
        int owner = -1;
        QSizeF illustration;
    };
    QList<Column> columns;
    QTextDocument *doc = nullptr;
    InlineTypesetter *inlineObjects = nullptr;
    QFont base;
    QSizeF size;
    int count = 1;
    bool ltr = false;
    qreal pitch = 0, em = 0;
};
} // namespace mread
