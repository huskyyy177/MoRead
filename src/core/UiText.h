#pragma once

#include <QCoreApplication>

namespace mread {

// The shared catalogue is for product strings only. Never pass book or user
// content through it. Use a complete format string before substituting values.
inline QString uiTr(const char *source)
{
    return QCoreApplication::translate("MoRead", source);
}

inline QString translatedLabel(const QString &label)
{
    return uiTr(label.toUtf8().constData());
}

bool applyUiLanguage(const QString &language);

} // namespace mread
