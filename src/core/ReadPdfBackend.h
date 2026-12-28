#pragma once
#include "PdfWorkspace.h"
#include <QBuffer>
#include <QPdfDocument>
#include <QPdfLinkModel>

namespace mread {
// Owns the parser state inside the restricted reader. A QIODevice input
// without a mapping is used for a locally generated fixed-layout page.
class ReadPdfBackend {
public:
    QVariantMap open(const QVariantMap &args, QByteArrayView mapping={}, const QString &path={}, QIODevice *local=nullptr);
    QVariantMap run(const QVariantMap &request,QImage *image=nullptr);
    PdfWorkspace &reviewWorkspace() { return workspace; }
private:
    QVariantMap snapshot(bool withLists);
    QBuffer buffer;
    QPdfDocument pdf;
    QPdfLinkModel links;
    PdfWorkspace workspace;
    int linksPage=-1;
};
} // namespace mread
