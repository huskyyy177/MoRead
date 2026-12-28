#pragma once
#include <QString>
#include <QByteArray>
#include <QVariantMap>
#include <functional>

namespace mread {
enum class ComicAccess { Open, NeedsPassword, Unavailable };

// A name is only a display key. Archive paths are never created on disk.
ComicAccess decodeComic(const QString &path, const QString &password,
                        const std::function<bool(const QString &)> &accept,
                        const std::function<bool(const QString &, const QByteArray &)> &receive,
                        QVariantMap *inventory=nullptr);
} // namespace mread
