#pragma once

#include <QStringList>
#include <QVariantMap>
#include <stop_token>

namespace mread::TextDifference {

// One pair per unchanged, substituted, inserted or deleted segment. A negative
// index means there is no corresponding segment on that side.
struct Alignment {
    QList<QPair<int,int>> pairs;
    bool approximate=false;
    QVariantMap counts(const QStringList &a,const QStringList &b) const;
};
Alignment align(const QStringList &a,const QStringList &b,const std::stop_token &stop);
QStringList lines(const QString &text);
}
