#pragma once
#ifdef MOREAD_HAS_MUPDF
#include "MuHelpers.h"
#include <QSet>
#include <QVariantMap>

namespace mread::nativepdf {
void markListSelection(fz_context *ctx, pdf_document *doc, pdf_obj *widget, const QSet<int> &selected);
void describeReview(fz_context *ctx, pdf_obj *item, QVariantMap &out);
QString restorePdfiumReviews(fz_context *ctx, const QString &original, const QString &written, const QString &password);
void preserveReviews(fz_context *ctx, const QString &original, const QString &written, const QString &password,
                     const QSet<int> &pages, const QString &owner, const QSet<QString> &managed, QByteArrayView mapping = {});
} // namespace mread::nativepdf
#endif
