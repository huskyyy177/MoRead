#pragma once
#include "BookData.h"
#include <memory>
#include <stop_token>

namespace mread {
class OcrEngine final {
public:
    static bool available();
    static bool needsRecognition(const QString &nativeText);
    explicit OcrEngine(bool english = false);
    ~OcrEngine();
    OcrEngine(const OcrEngine &) = delete;
    OcrEngine &operator=(const OcrEngine &) = delete;
    WordLayer read(const QImage &image, int detail, const std::stop_token &stop = {});
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mread
