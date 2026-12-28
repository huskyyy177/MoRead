#pragma once
#include "core/BookLoader.h"
#include "core/ZipArchive.h"
#include <QDir>

namespace mread {

// No parser is given a caller-controlled path. ZIP readers use the read-only
// mapping directly. Libraries which require file names see a private copy.
class ReadBookBackend {
public:
    static QImage coverPixels(QByteArrayView bytes,int edge);
    QVariantMap open(const QVariantMap &request,QByteArrayView bytes,const CompanionData &fetch);
    QVariantMap run(const QVariantMap &request,QImage *image,QByteArray *payload);
private:
    QVariantMap metadata() const;
    QString localPath(const QString &extension) const;
    QDir scratch;
    ZipArchive archive;
    BookData book;
    QVector<QByteArray> artwork;
    QString basename;
    QString bundle;
};

} // namespace mread
