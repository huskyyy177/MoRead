#pragma once
#include "LibraryStore.h"
#include "BookData.h"
#include <QPdfDocument>
#include <QUrl>
#include <memory>
#include <stop_token>

namespace mread {
class ReadPdfBackend;
class ReadChannel;

struct ReadSelection {
    bool valid=false;
    QString body;
    QList<QPolygonF> polygons;
    QRectF box;
    bool isValid() const { return valid; }
    QString text() const { return body; }
    QList<QPolygonF> bounds() const { return polygons; }
    QRectF boundingRectangle() const { return box; }
};

struct ReadLink {
    bool valid=false;
    int target=-1;
    QPointF at;
    QUrl address;
    bool isValid() const { return valid; }
    int page() const { return target; }
    QPointF location() const { return at; }
    QUrl url() const { return address; }
};

// The GUI has a single document abstraction for the Qt PDF text model and
// native workspace. On Windows an external PDF never falls back to a local
// parser when the restricted worker is absent or unable to open it.
class PdfReadSession final : public QObject {
public:
    PdfReadSession();
    ~PdfReadSession() override;
    void setPassword(const QString &password) { secret=password; }
    QString password() const { return secret; }
    QPdfDocument::Error load(const QString &path,const QString &id={},const QSet<QString> &managed={},bool native=true);
    static bool requiresRecipient(const QString &path,QPdfDocument::Error error);
    bool openRecipient(const QString &path,const QString &identity,const QString &password,std::stop_token cancel);
    bool recipientOnly() const { return recipient; }
    void load(QIODevice *generated);
    QPdfDocument::Status status() const;
    int pageCount() const { return count; }
    QSizeF pagePointSize(int page) const;
    QVariant metaData(QPdfDocument::MetaDataField name) const;
    QVariantList outline() const;
    ReadLink linkAt(int page,const QPointF &point) const;
    ReadSelection getAllText(int page) const;
    const WordLayer &selectionLayer(int page) const;
    bool pageText(int page,QString *text) const;
    ReadSelection getSelectionAtIndex(int page,int start,int length) const;
    ReadSelection getSelection(int page,QPointF first,QPointF last) const;
    QImage render(int page,QSize size,QPdfDocumentRenderOptions opts={}) const;
    QImage render(int page,QSize size,int rotation,QRect tile) const;
    using Renderer=std::function<QImage(int,QSize,int,QRect)>;
    Renderer isolatedRenderer() const;

    bool available() const { return !info.isEmpty(); }
    bool isolated() const { return bool(channel); }
    bool indexable() const;
    QString nativeError() const { return initial.value(QStringLiteral("nativeError")).toString(); }
    bool sourceUnchanged() const;
    bool scan(int milliseconds=6);
    QVariantMap properties() const;
    QVariantList objects(int page) const;
    QVariantList annotations() const { return notes; }
    QVariantList associatedObjects() const { return associated; }
    QVariantMap interactiveItem(int page,const QPointF &point) const;
    QVariantList fields() const { return forms; }
    QVariantList layers() const { return layerList; }
    bool hasEdits() const { return info.value(QStringLiteral("changed")).toBool(); }
    QVariantList edits() const { return changes; }
    bool setLayer(int index,bool enabled);
    bool setField(int page,int number,const QString &value,QString *error);
    void trim();
    bool writeCopy(const QString &path,const QList<AnnotationRecord> &records,QString *error,
                   const QSet<int> &ocrPages={},const QString &ocrStamp={}) const;
    void markExported();
private:
    QVariantMap ask(const QVariantMap &q) const;
    void update(const QVariantMap &reply);
    std::shared_ptr<ReadChannel> channel;
    std::unique_ptr<ReadPdfBackend> local;
    QString file,bookId,secret;
    qint64 bytes=0,modified=0;
    QSet<QString> managed;
    QVariantMap initial,info;
    QVariantList notes,associated,forms,layerList,changes;
    int count=0;
    bool recipient=false;
    mutable QHash<int,QSizeF> sizes;
    mutable int textPage=-1;
    mutable int glyphPage=-1;
    mutable WordLayer glyphs;
    mutable ReadSelection cached;
};
} // namespace mread
