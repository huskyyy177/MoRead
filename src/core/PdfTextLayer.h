#pragma once
#ifdef MOREAD_HAS_MUPDF
#include "MuHelpers.h"
#include <QSet>

namespace mread::nativepdf {
void addTextLayers(fz_context *ctx, pdf_document *doc, const QString &bookId,
                   const QString &stamp, const QSet<int> &pages);
}
#endif
