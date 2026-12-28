#pragma once
#include <QVariantList>
#include <stop_token>

namespace mread::ocr {
QString structuredPage(const QString &body, const QVariantList &blocks, bool corrected);
int writeDocument(const QString &dbFile, const QString &bookId, const QString &title, const QString &source,
                  const QString &stamp, const QString &path, bool fixed, const std::stop_token &stop);
} // namespace mread::ocr
