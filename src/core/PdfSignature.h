#pragma once
#include <QVariantMap>
#include <QString>

namespace mread {
class PdfSignature final {
public:
    static bool available();
    static QVariantMap inspect(const QString &path, const QString &password, int page, int number);
    static QString sign(const QString &path, const QString &password, int pages, const QString &destination,
                        int page, int number, const QString &reason, const QString &location, const QString &position);
};
} // namespace mread
