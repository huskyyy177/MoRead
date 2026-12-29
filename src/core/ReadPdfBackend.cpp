#include "ReadPdfBackend.h"
#include "ReadChannel.h"
#include "WordLayerWire.h"
#include <QPdfBookmarkModel>
#include <QPdfLink>
#include <QPdfSelection>
#include <QUrl>

namespace mread {
namespace {
using namespace Qt::StringLiterals;

QVariantList relativeBox(const QRectF &r) { return {r.x(),r.y(),r.width(),r.height()}; }
QVariantMap itemForWire(QVariantMap item)
{
    if (item.contains(u"rect"_s))
        item[u"rect"_s]=relativeBox(item.value(u"rect"_s).toRectF());
    if (item.contains(u"regions"_s)) {
        auto boxes=item.value(u"regions"_s).toList();
        for (auto &box:boxes) box=relativeBox(box.toRectF());
        item[u"regions"_s]=boxes;
    }
    return item;
}
QVariantList entries(QVariantList rows)
{
    for (auto &r:rows) r=itemForWire(r.toMap());
    return rows;
}

QVariantMap selection(const QPdfSelection &part)
{
    QVariantList geometry;
    const auto contours=part.bounds();
    if (contours.size()>50000 || part.text().size()>2000000) return {{u"limit"_s,true}};
    for (const auto &polygon:contours) {
        QVariantList points;
        for (const auto &pt:polygon) points<<pt.x()<<pt.y();
        geometry.append(QVariant(points));
    }
    return {{u"ok"_s,part.isValid()},{u"text"_s,part.text()},{u"geometry"_s,geometry},
            {u"bbox"_s,relativeBox(part.boundingRectangle())}};
}
} // namespace

QVariantMap ReadPdfBackend::snapshot(bool withLists)
{
    QVariantMap row;
    if (workspace.available()) {
        auto info=workspace.properties();
        info.remove(u"filePath"_s);
        row.insert(u"properties"_s,info);
        if (withLists) {
            row.insert(u"fields"_s,entries(workspace.fields()));
            row.insert(u"notes"_s,entries(workspace.annotations()));
            row.insert(u"associated"_s,entries(workspace.associatedObjects()));
            row.insert(u"layers"_s,workspace.layers());
            row.insert(u"edits"_s,workspace.edits());
        }
    }
    return row;
}

QVariantMap ReadPdfBackend::open(const QVariantMap &args,QByteArrayView mapping,const QString &path,QIODevice *local)
{
    const auto password=args.value(u"password"_s).toString();
    if (!password.isEmpty()) pdf.setPassword(password);
    if (local) pdf.load(local);
    else if (!mapping.isEmpty()) {
        buffer.setData(QByteArray::fromRawData(mapping.data(),mapping.size()));
        if (!buffer.open(QIODevice::ReadOnly)) return {};
        pdf.load(&buffer);
    } else if (!path.isEmpty()) pdf.load(path);
    else return {};
    if (pdf.status()!=QPdfDocument::Status::Ready || pdf.pageCount()<1 || pdf.pageCount()>1000000)
        return {{u"failure"_s,int(pdf.error()==QPdfDocument::Error::None ? QPdfDocument::Error::InvalidFileFormat : pdf.error())}};
    links.setDocument(&pdf);
    const auto id=args.value(u"book"_s).toString();
    const auto known=args.value(u"managed"_s).toStringList();
    QSet<QString> managed(known.cbegin(),known.cend());
    QString message;
    if (!local && args.value(u"native"_s).toBool()) {
        if (!mapping.isEmpty()) workspace.openMemory(mapping,password,id,&message,managed);
        else workspace.open(path,password,id,&message,managed);
    }
    auto row=snapshot(true);
    row.insert(u"nativeError"_s,message.left(512));
    row.insert(u"count"_s,pdf.pageCount());
    row.insert(u"title"_s,pdf.metaData(QPdfDocument::MetaDataField::Title).toString().left(2048));
    row.insert(u"author"_s,pdf.metaData(QPdfDocument::MetaDataField::Author).toString().left(2048));
    row.insert(u"subject"_s,pdf.metaData(QPdfDocument::MetaDataField::Subject).toString().left(8192));
    return row;
}

QVariantMap ReadPdfBackend::run(const QVariantMap &q,QImage *image)
{
    const auto command=q.value(u"cmd"_s).toString();
    const int page=q.value(u"page"_s,-1).toInt();
    if (command==u"outline") {
        QVariantList list;
        QPdfBookmarkModel bookmarks;
        bookmarks.setDocument(&pdf);
        int budget=6000;
        std::function<void(const QModelIndex &,int)> walk=[&](const QModelIndex &parent,int depth) {
            if (depth>32 || budget<=0) return;
            const int count=bookmarks.rowCount(parent);
            for (int i=0;i<count && list.size()<2000 && --budget>=0;++i) {
                const auto idx=bookmarks.index(i,0,parent);
                const auto title=idx.data(int(QPdfBookmarkModel::Role::Title)).toString().trimmed().left(1024);
                if (!title.isEmpty()) list.append(QVariantMap{{u"title"_s,title},{u"level"_s,qMin(depth,8)},
                    {u"page"_s,idx.data(int(QPdfBookmarkModel::Role::Page)).toInt()}});
                walk(idx,depth+1);
            }
        };
        walk({},0);
        return {{u"toc"_s,list}};
    }
    if (command==u"scan") {
        const bool done=workspace.scan(qBound(1,q.value(u"ms"_s,12).toInt(),60));
        auto row=snapshot(true);
        row.insert(u"done"_s,done);
        return row;
    }
    if (command==u"trim") { workspace.trim(); return {{u"ok"_s,true}}; }
    if (command==u"exported") { workspace.markExported(); return snapshot(false); }
    if (command==u"layer") {
        if (!workspace.setLayer(q.value(u"index"_s,-1).toInt(),q.value(u"enabled"_s).toBool())) return {};
        return {{u"layers"_s,workspace.layers()},{u"ok"_s,true}};
    }
    if (page<0 || page>=pdf.pageCount()) return {};
    if (command==u"size") {
        const auto size=pdf.pagePointSize(page);
        return {{u"w"_s,size.width()},{u"h"_s,size.height()}};
    }
    if (command==u"text") return selection(pdf.getAllText(page));
    if (command==u"glyphs") return wire::wordLayer(workspace.selectionLayer(page));
    if (command==u"body") {
        const auto text=pdf.getAllText(page).text();
        if (text.size()>2000000) return {};
        return {{u"ok"_s,true},{u"text"_s,text}};
    }
    if (command==u"range")
        return selection(pdf.getSelectionAtIndex(page,q.value(u"first"_s).toInt(),q.value(u"count"_s).toInt()));
    const QPointF point(q.value(u"x"_s).toDouble(),q.value(u"y"_s).toDouble());
    if (command==u"select")
        return selection(pdf.getSelection(page,point,{q.value(u"right"_s).toDouble(),q.value(u"bottom"_s).toDouble()}));
    if (command==u"link") {
        if (page!=linksPage) { links.setPage(page); linksPage=page; }
        const auto link=links.linkAt(point);
        if (!link.isValid()) return {};
        return {{u"ok"_s,true},{u"page"_s,link.page()},{u"x"_s,link.location().x()},
                {u"y"_s,link.location().y()},{u"url"_s,link.url().toString().left(8192)}};
    }
    if (command==u"objects") return {{u"data"_s,workspace.objects(page)}};
    if (command==u"item") return itemForWire(workspace.interactiveItem(page,point));
    if (command==u"field") {
        QString error;
        const auto value=q.value(u"value"_s).toString();
        if (value.size()>1048576 || !workspace.setField(page,q.value(u"number"_s,-1).toInt(),value,&error))
            return {{u"error"_s,error.left(512)}};
        auto row=snapshot(true);
        row.insert(u"ok"_s,true);
        return row;
    }
    if (command==u"render" && image) {
        const QSize pageSize(q.value(u"w"_s).toInt(),q.value(u"h"_s).toInt());
        const QRect tile(q.value(u"x"_s).toInt(),q.value(u"y"_s).toInt(),
                         q.value(u"tw"_s).toInt(),q.value(u"th"_s).toInt());
        const int rotation=q.value(u"rotation"_s).toInt();
        if (pageSize.isEmpty() || pageSize.width()>1000000 || pageSize.height()>1000000 ||
            tile.isEmpty() || qint64(tile.width())*tile.height()>ReadChannel::maxPlane/4 ||
            !QRect(QPoint(),pageSize).contains(tile) || rotation<0 || rotation>270 || rotation%90) return {};
        if (q.value(u"native"_s).toBool()) {
            *image=workspace.render(page,pageSize,rotation,tile);
        } else {
            if (tile.size()!=pageSize) return {};
            QPdfDocumentRenderOptions opts;
            opts.setRotation(QPdfDocumentRenderOptions::Rotation(rotation/90));
            if (q.value(u"annotations"_s).toBool())
                opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
            *image=pdf.render(page,pageSize,opts);
        }
        return {{u"w"_s,image->width()},{u"h"_s,image->height()}};
    }
    return {};
}
} // namespace mread
