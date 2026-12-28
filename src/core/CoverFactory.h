#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

namespace mread {

class CoverFactory
{
public:
    // Generate an elegant typographic cover (600x840 by default).
    static QImage generateCover(const QString &title, const QString &author, const QString &formatLabel,
                                const QString &seed, const QSize &size = QSize(600, 840));

    // Save raw image data (or generated fallback) as a JPEG cover; returns true on success.
    static bool writeCoverFile(const QByteArray &rawImage, const QString &outPath, int maxDimension = 1100);
    static bool importCover(const QString &source, const QString &outPath, int maxDimension = 1100);
    static QByteArray encodeJpeg(const QImage &image, int quality = 92);
    static QList<QSize> coverPalette();
};

} // namespace mread
