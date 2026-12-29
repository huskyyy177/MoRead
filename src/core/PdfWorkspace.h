#pragma once
#include "LibraryStore.h"
#include <QImage>
#include <QVariantMap>
#include <memory>

namespace mread {

// One workspace per open book. Native selection geometry uses the same
// top-left origin as rendering. Qt PDF handles links and search.
class PdfWorkspace final
{
public:
    PdfWorkspace();
    ~PdfWorkspace();
    bool open(const QString &path, const QString &password, const QString &bookId, QString *error,
              const QSet<QString> &managed = {});
    // The mapped file stays read-only and must outlive the workspace.
    bool openMemory(QByteArrayView mapping, const QString &password, const QString &bookId, QString *error,
                    const QSet<QString> &managed = {});
    bool available() const;
    bool sourceUnchanged() const;
    bool scan(int milliseconds = 6);
    QVariantMap properties() const;
    QVariantList objects(int page) const;
    WordLayer selectionLayer(int page) const;
    QVariantList annotations() const;
    QVariantList associatedObjects() const;
    QVariantMap interactiveItem(int page, const QPointF &point) const;
    QVariantList fields() const;
    QVariantList layers() const;
    bool hasEdits() const;
    QVariantList edits() const;
    bool setLayer(int index, bool enabled);
    bool setField(int page, int number, const QString &value, QString *error);
    QImage render(int page, const QSize &pagePixels, int rotation, const QRect &tile);
    void trim();

    // Writes a new PDF at an unused staging path. Callers perform the atomic
    // replacement after releasing open file handles on Windows.
    bool writeCopy(const QString &path, const QList<AnnotationRecord> &records, QString *error,
                   const QSet<int> &ocrPages = {}, const QString &ocrStamp = {},
                   const QMap<int, WordLayer> *supplied = nullptr, const QString &author = {}) const;
    void markExported();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mread
