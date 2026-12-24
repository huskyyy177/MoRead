#pragma once
#include "BookData.h"
#include "HtmlConverter.h"

namespace mread {
FixedPage layoutFixedPage(const QString &source, const HtmlConvertOptions &options);
QByteArray printFixedPages(const BookData &book);
} // namespace mread