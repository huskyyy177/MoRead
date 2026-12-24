#include "Locator.h"

#include <QRegularExpression>

namespace mread {

QVariantMap Locator::toVariant() const
{
    QVariantMap m;
    if (!bookId.isEmpty())
        m.insert(QStringLiteral("bookId"), bookId);
    if (!resourceId.isEmpty())
        m.insert(QStringLiteral("resourceId"), resourceId);
    if (!fragment.isEmpty())
        m.insert(QStringLiteral("fragment"), fragment);
    if (textOffset >= 0)
        m.insert(QStringLiteral("textOffset"), static_cast<qlonglong>(textOffset));
    if (sourceLength >= 0) m.insert(QStringLiteral("sourceLength"), sourceLength);
    if (!exactText.isEmpty())
        m.insert(QStringLiteral("exactText"), exactText.left(600));
    if (!prefix.isEmpty())
        m.insert(QStringLiteral("prefix"), prefix.left(80));
    if (!suffix.isEmpty())
        m.insert(QStringLiteral("suffix"), suffix.left(80));
    m.insert(QStringLiteral("progression"), progression);
    if (scrollOffset > 0.0)
        m.insert(QStringLiteral("scrollOffset"), scrollOffset);
    if (page >= 0)
        m.insert(QStringLiteral("page"), page);
    if (page >= 0 && panFraction)
        m.insert(QStringLiteral("pan"), QVariantList{panFraction->x(), panFraction->y()});
    if (!rect.isNull() && rect.width() > 0.0 && rect.height() > 0.0) {
        QVariantList r;
        r << rect.x() << rect.y() << rect.width() << rect.height();
        m.insert(QStringLiteral("rect"), r);
    }
    if (!cfi.isEmpty())
        m.insert(QStringLiteral("cfi"), cfi);
    return m;
}

Locator Locator::fromVariant(const QVariantMap &m)
{
    Locator l;
    l.bookId = m.value(QStringLiteral("bookId")).toString();
    l.resourceId = m.value(QStringLiteral("resourceId")).toString();
    l.fragment = m.value(QStringLiteral("fragment")).toString();
    l.textOffset = m.contains(QStringLiteral("textOffset")) ? m.value(QStringLiteral("textOffset")).toLongLong() : -1;
    l.sourceLength = m.value(QStringLiteral("sourceLength"), -1).toInt();
    l.exactText = m.value(QStringLiteral("exactText")).toString();
    l.prefix = m.value(QStringLiteral("prefix")).toString();
    l.suffix = m.value(QStringLiteral("suffix")).toString();
    l.progression = m.value(QStringLiteral("progression")).toDouble();
    l.scrollOffset = qBound(0.0, m.value(QStringLiteral("scrollOffset")).toDouble(), 1.0);
    l.page = m.contains(QStringLiteral("page")) ? m.value(QStringLiteral("page")).toInt() : -1;
    const auto pan = m.value(QStringLiteral("pan")).toList();
    if (l.page >= 0 && pan.size() == 2) {
        bool okX = false, okY = false;
        const qreal x = pan.at(0).toDouble(&okX), y = pan.at(1).toDouble(&okY);
        if (okX && okY && qIsFinite(x) && qIsFinite(y))
            l.panFraction = QPointF(qBound(-1.0, x, 1.0), qBound(-1.0, y, 1.0));
    }
    const QVariantList r = m.value(QStringLiteral("rect")).toList();
    if (r.size() >= 4)
        l.rect = QRectF(r.at(0).toDouble(), r.at(1).toDouble(), r.at(2).toDouble(), r.at(3).toDouble());
    l.cfi = m.value(QStringLiteral("cfi")).toString();
    return l;
}

QString Locator::makeCfi(int chapter, qint64 textOffset)
{
    if (chapter < 0 || textOffset < 0)
        return QString();
    return QStringLiteral("epubcfi(/6/%1!/4/2/1:%2)").arg(2 * (chapter + 1)).arg(textOffset);
}

bool Locator::parseCfi(const QString &cfi, int *chapter, qint64 *textOffset)
{
    static const QRegularExpression re(QStringLiteral("^epubcfi\\(/6/(\\d+)!/4/2/1:(\\d+)\\)$"));
    const QRegularExpressionMatch m = re.match(cfi.trimmed());
    if (!m.hasMatch())
        return false;
    bool ok = false;
    const int spineStep = m.captured(1).toInt(&ok);
    if (!ok || spineStep < 2 || spineStep % 2)
        return false;
    const qint64 offset = m.captured(2).toLongLong(&ok);
    if (!ok)
        return false;
    if (chapter)
        *chapter = spineStep / 2 - 1;
    if (textOffset)
        *textOffset = offset;
    return true;
}

} // namespace mread
