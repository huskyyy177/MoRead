#pragma once

#include <QColor>
#include <QString>

namespace mread::AnnotationColors {

// Keep named swatches in existing libraries theme-aware. A user-specified
// colour is opaque sRGB and must round-trip exactly, including in PDF /C.
inline bool isRgb(const QString &s)
{
    if (s.size() != 7 || s.front() != u'#') return false;
    for (int i = 1; i < 7; ++i) {
        const auto ch = s.at(i).unicode();
        if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'f') && !(ch >= 'A' && ch <= 'F'))
            return false;
    }
    return true;
}

inline QString normalized(const QString &key)
{
    if (key == u"yellow" || key == u"green" || key == u"blue" || key == u"pink") return key;
    return isRgb(key) ? key.toLower() : QString();
}

inline QColor stroke(const QString &key, bool dark = false)
{
    if (isRgb(key)) return QColor::fromString(key);
    if (key == u"green") return QColor::fromRgb(dark ? 0x7bc892 : 0x2f8f5b);
    if (key == u"blue") return QColor::fromRgb(dark ? 0x79b8ee : 0x2f75b8);
    if (key == u"pink") return QColor::fromRgb(dark ? 0xee8fae : 0xc24e7b);
    if (key == u"red") return QColor(200, 57, 57);
    if (key == u"black") return QColor(35, 38, 42);
    return QColor::fromRgb(dark ? 0xe8c15c : 0xc08a18);
}

inline QColor fill(const QString &key, bool dark)
{
    if (key == u"green") return QColor::fromRgb(dark ? 0x3e7f58 : 0x9fd8a6);
    if (key == u"blue") return QColor::fromRgb(dark ? 0x3a6c98 : 0x9ecbf0);
    if (key == u"pink") return QColor::fromRgb(dark ? 0x8e4967 : 0xf3b1c8);
    if (isRgb(key)) return QColor::fromString(key);
    return QColor::fromRgb(dark ? 0x9c7a2e : 0xf2d262);
}

inline QColor pdf(const QString &key)
{
    if (key == u"pink") return QColor(249, 119, 156);
    if (key == u"green") return QColor(99, 194, 139);
    if (key == u"blue") return QColor(87, 155, 238);
    if (key == u"red" || key == u"black" || isRgb(key)) return stroke(key);
    return QColor(255, 213, 67);
}

} // namespace mread::AnnotationColors
