#pragma once
#ifdef MOREAD_HAS_MUPDF
#include "MuHelpers.h"
#include <QSet>
#include <QMap>
namespace mread { struct WordLayer; }

namespace mread::nativepdf {
void addTextLayers(fz_context *ctx, pdf_document *doc, const QString &bookId,
                   const QString &stamp, const QSet<int> &pages, const QMap<int,WordLayer> *supplied = nullptr);
}
#endif
