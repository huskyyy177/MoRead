#pragma once
#include "BookData.h"
#include <memory>
#include <stop_token>

namespace mread {

// Coordinates are normalized to the upright recognition image until the
// final projection back to the scan. Sorted regions follow the model's order.
struct OcrRegion {
    int type;
    float order, confidence;
    QRectF box;
    QString label() const;
};

class OcrStructure final {
public:
    OcrStructure();
    ~OcrStructure();
    static bool available(const QString &part);
    int orientation(const QImage &image);
    QList<OcrRegion> regions(const QImage &image);
    QString formula(const QImage &image, const std::stop_token &stop);
    QString table(const QImage &image, const WordLayer &layer, QVariantList *grid = nullptr);
    void extract(const QImage &upright, const QList<OcrRegion> &regions, WordLayer &layer,
                 const std::stop_token &stop, int candidates = 8);
    QImage unwarp(const QImage &image);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace mread
