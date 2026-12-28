#pragma once
#ifdef MOREAD_HAS_OCR
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <QString>

namespace mread::ocr {
QString asset(const QString &part);
Ort::Env &environment();
Ort::SessionOptions options(int threads, bool directML = false);
}
#endif
