#pragma once
#include "PdfReadSession.h"
#include <functional>
#include <stop_token>

namespace mread {
// Both inputs stay in separate reader containers. Only unprotected, copyable
// documents are eligible. No extracted text or page images enter the report.
class PdfDifference {
public:
    struct Preview { QImage left,right; int row=-1; };
    QVariantMap analyze(const QString &original,const QString &revision,const std::stop_token &stop,
                        const std::function<void(int)> &progress);
    Preview preview(int index) const;
    bool current() const;
private:
    PdfReadSession left,right;
    QList<QPair<int,int>> order;
};
}
