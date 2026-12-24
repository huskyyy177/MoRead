#pragma once
#include <QAbstractTextDocumentLayout>
#include <QDomElement>
#include <QPainterPath>
#include <QTextFormat>
#include <QVector>

namespace mread {
QString mathMarkup(const QString &tex, bool display = false);
QString xmlMathMarkup(const QDomElement &root);
QString rubyMarkup(const QString &base, const QString &reading);

// Native vector objects in the text layout, never executable TeX or HTML.
class InlineTypesetter final : public QObject, public QTextObjectInterface
{
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    enum { Type = QTextFormat::UserObject + 45, Index = QTextFormat::UserProperty + 55 };
    InlineTypesetter(QTextDocument *document, const QFont &font, qreal maxWidth, qreal maxHeight, QColor color);
    bool decode(const QString &uri, QTextCharFormat *format, QString *source);
    QSizeF intrinsicSize(QTextDocument *, int, const QTextFormat &fmt) override;
    void drawObject(QPainter *, const QRectF &, QTextDocument *, int, const QTextFormat &) override;
    bool isRuby(const QTextFormat &fmt) const { return !m_objects.value(fmt.intProperty(Index)).ruby.isEmpty(); }
    void drawVerticalRuby(QPainter *p, qreal em, qreal height, const QTextFormat &fmt) const;
    void setColor(const QColor &c) { m_color = c; }
private:
    struct Object { QSizeF size; QPainterPath path; QString ruby; };
    QFont m_font;
    qreal m_maxWidth, m_maxHeight;
    QColor m_color;
    QVector<Object> m_objects;
};
} // namespace mread
