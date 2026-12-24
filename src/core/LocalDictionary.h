#pragma once
#include <QString>
#include <QVariantMap>
#include <functional>
#include <stop_token>

namespace mread {
QVariantMap dictionaryInfo();
QString englishDefinition(const QString &key);
using DictionarySink = std::function<bool(const QString &, QString)>;
QString importStarDict(const QString &path, const QString &header, const std::stop_token &stop,
                       const DictionarySink &add);
} // namespace mread
