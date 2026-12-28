#pragma once
#include "BookData.h"
#include <memory>
#include <stop_token>

class QPdfDocument;
namespace mread {
class PdfReadSession;
class OcrEngine final {
public:
    static bool available();
    static bool needsRecognition(const QString &nativeText);
    static bool needsRecognition(QPdfDocument &pdf, int page);
    static bool needsRecognition(PdfReadSession &pdf, int page);
    static bool directMLAvailable();
    explicit OcrEngine(bool english = false, bool gpu = false, bool layout = false, bool orient = false,
                       bool handwriting = false, bool quantized = false);
    static bool int8Available();
    bool usingInt8() const;
    bool usingDirectML() const;
    QString analyzeSelection(const QImage &image, const QString &mode, int detail, const std::stop_token &stop);
    ~OcrEngine();
    OcrEngine(const OcrEngine &) = delete;
    OcrEngine &operator=(const OcrEngine &) = delete;
    WordLayer read(const QImage &image, int detail, const std::stop_token &stop = {}, const QImage &next = {},
                   const std::stop_token &prefetch = {}, bool extract = false, int candidates = 8);
    static bool pipelineAvailable();
    bool hasPreparedPage() const;
    void discardPreparedPage();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mread
