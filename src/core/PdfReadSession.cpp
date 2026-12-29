#include "PdfReadSession.h"
#include "ReadChannel.h"
#include "BookData.h"
#include "WordLayerWire.h"
#include <QScopeGuard>
#include <QCoreApplication>
#include <QSettings>
#include <QFile>
#include <QJsonDocument>
#include "ReadPdfBackend.h"
#include "UiText.h"
#include <QFileInfo>
#include <QDateTime>
#include <cmath>

namespace mread {
namespace {
using namespace Qt::StringLiterals;

QRectF rectangle(const QVariant &wire)
{
    const auto v=wire.toList();
    if (v.size()!=4) return {};
    const QRectF r(v[0].toDouble(),v[1].toDouble(),v[2].toDouble(),v[3].toDouble());
    if (!r.isValid() || !QRectF(-1e7,-1e7,2e7,2e7).contains(r)) return {};
    return r;
}
QVariantMap unpackItem(QVariantMap item)
{
    if (item.contains(u"rect"_s)) item[u"rect"_s]=rectangle(item.value(u"rect"_s));
    if (item.contains(u"regions"_s)) {
        auto regions=item.value(u"regions"_s).toList();
        for (auto &line:regions) line=rectangle(line);
        item[u"regions"_s]=regions;
    }
    return item;
}
QVariantList unpackRows(QVariantList rows)
{
    for (auto &row:rows) row=unpackItem(row.toMap());
    return rows;
}
ReadSelection decode(const QVariantMap &reply)
{
    ReadSelection value;
    value.valid=reply.value(u"ok"_s).toBool();
    value.body=reply.value(u"text"_s).toString().left(2000000);
    value.box=rectangle(reply.value(u"bbox"_s));
    const auto polygons=reply.value(u"geometry"_s).toList();
    if (polygons.size()>50000) return {};
    for (const auto &poly:polygons) {
        const auto coords=poly.toList();
        if (coords.size()<6 || coords.size()>512 || coords.size()%2) return {};
        QPolygonF points;
        for (int i=0;i<coords.size();i+=2) {
            const auto x=coords[i].toDouble(),y=coords[i+1].toDouble();
            if (!std::isfinite(x+y) || qAbs(x)>1e7 || qAbs(y)>1e7) return {};
            points.append(QPointF(x,y));
        }
        value.polygons.append(points);
    }
    return value;
}
QVariantMap painting(int page,QSize size,int rotation,QRect tile,bool native,bool annotations)
{
    return {{u"cmd"_s,u"render"_s},{u"page"_s,page},{u"w"_s,size.width()},{u"h"_s,size.height()},
            {u"rotation"_s,rotation},{u"x"_s,tile.x()},{u"y"_s,tile.y()},{u"tw"_s,tile.width()},
            {u"th"_s,tile.height()},{u"native"_s,native},{u"annotations"_s,annotations}};
}
} // namespace

PdfReadSession::PdfReadSession()=default;
PdfReadSession::~PdfReadSession()=default;

bool PdfReadSession::requiresRecipient(const QString &path,QPdfDocument::Error error)
{
#if defined(MOREAD_READER_SANDBOX) && defined(MOREAD_DOCUMENT_RUNTIME)
    if ((error!=QPdfDocument::Error::UnsupportedSecurityScheme && error!=QPdfDocument::Error::InvalidFileFormat) ||
        !QFileInfo(QCoreApplication::applicationDirPath()+u"/document/runtime/recipient_reader.py"_s).isFile())
        return false;
    // PDFium can report an unrecognised security handler as a format error.
    // Do not ask for a credential based on a file extension or this error alone.
    ReadChannel probe;
    return probe.startRecipient(QFileInfo(path).absoluteFilePath()).value(u"recipient"_s).toBool();
#else
    Q_UNUSED(path)
    Q_UNUSED(error)
    return false;
#endif
}

bool PdfReadSession::openRecipient(const QString &path,const QString &identity,const QString &password,
                                   std::stop_token cancel)
{
#if defined(MOREAD_READER_SANDBOX) && defined(MOREAD_DOCUMENT_RUNTIME)
    if (channel || local || !secret.isEmpty() || identity.isEmpty() || cancel.stop_requested()) return false;
    const QFileInfo source(path);
    file=source.absoluteFilePath();
    modified=source.lastModified().toMSecsSinceEpoch();
    bytes=source.size();
    channel=std::make_shared<ReadChannel>();
    const auto report=channel->startRecipient(file,identity,password,cancel);
    if (!report.value(u"recipient"_s).toBool() || !sourceUnchanged() || cancel.stop_requested()) return false;
    count=report.value(u"count"_s).toInt();
    if (count<1 || count>100000) { count=0; return false; }
    // Never populate the native editing, extraction or signing workspace.
    recipient=true;
    return true;
#else
    Q_UNUSED(path)
    Q_UNUSED(identity)
    Q_UNUSED(password)
    Q_UNUSED(cancel)
    return false;
#endif
}

QPdfDocument::Error PdfReadSession::load(const QString &path,const QString &id,const QSet<QString> &known,bool native)
{
    const QFileInfo source(path);
    if (!source.isFile()) return QPdfDocument::Error::FileNotFound;
    if (channel || local || secret.size()>1024 || secret.contains(QChar::Null)) return QPdfDocument::Error::Unknown;
    file=source.absoluteFilePath();
    bookId=id;
    managed=known;
    bytes=source.size();
    modified=source.lastModified().toMSecsSinceEpoch();
    const QVariantMap open{{u"cmd"_s,u"pdf"_s},{u"password"_s,secret},{u"native"_s,native},
                           {u"book"_s,id},{u"managed"_s,QStringList(known.begin(),known.end())}};
#ifdef MOREAD_READER_SANDBOX
    channel=std::make_shared<ReadChannel>();
    initial=channel->start(file,open);
#else
    local=std::make_unique<ReadPdfBackend>();
    initial=local->open(open,{},file);
#endif
    if (initial.contains(u"error"_s)) {
        initial[u"nativeError"_s]=initial.value(u"error"_s);
        return QPdfDocument::Error::Unknown;
    }
    const int code=initial.value(u"failure"_s).toInt();
    if (code>0 && code<=int(QPdfDocument::Error::UnsupportedSecurityScheme))
        return QPdfDocument::Error(code);
    count=initial.value(u"count"_s).toInt();
    if (count<1 || count>1000000 || !sourceUnchanged()) { count=0; return QPdfDocument::Error::InvalidFileFormat; }
    update(initial);
    for (const auto &name:{u"properties"_s,u"notes"_s,u"associated"_s,u"edits"_s,u"fields"_s,u"layers"_s})
        initial.remove(name);
    if (available() && info.value(u"pageCount"_s).toInt()!=count) {
        info.clear();
        initial.insert(u"nativeError"_s,uiTr("页面数量不一致，已停用原生工具"));
    }
    return QPdfDocument::Error::None;
}

void PdfReadSession::load(QIODevice *generated)
{
    if (!generated || channel || local) return;
    local=std::make_unique<ReadPdfBackend>();
    initial=local->open({}, {}, {}, generated);
    count=initial.value(u"count"_s).toInt();
}
QPdfDocument::Status PdfReadSession::status() const
{
    return count>0 && (!channel || channel->healthy()) ? QPdfDocument::Status::Ready : QPdfDocument::Status::Error;
}
bool PdfReadSession::sourceUnchanged() const
{
    const QFileInfo f(file);
    return (!channel || channel->healthy()) && f.isFile() && f.size()==bytes &&
           f.lastModified().toMSecsSinceEpoch()==modified;
}
bool PdfReadSession::indexable() const
{
    return available() && info.value(u"canCopy"_s).toBool() && !info.value(u"encrypted"_s).toBool()
           && secret.isEmpty() && status()==QPdfDocument::Status::Ready;
}

QVariantMap PdfReadSession::ask(const QVariantMap &q) const
{
    if (recipient && q.value(u"cmd"_s).toString()!=u"size") return {};
    if (channel) return channel->call(q);
    return local ? local->run(q) : QVariantMap{};
}

void PdfReadSession::update(const QVariantMap &r)
{
    if (r.contains(u"properties"_s)) info=r.value(u"properties"_s).toMap();
    if (r.contains(u"notes"_s)) notes=unpackRows(r.value(u"notes"_s).toList());
    if (r.contains(u"fields"_s)) forms=unpackRows(r.value(u"fields"_s).toList());
    if (r.contains(u"associated"_s)) associated=unpackRows(r.value(u"associated"_s).toList());
    if (r.contains(u"layers"_s)) layerList=r.value(u"layers"_s).toList();
    if (r.contains(u"edits"_s)) changes=r.value(u"edits"_s).toList();
}

QVariantMap PdfReadSession::properties() const
{
    auto result=info;
    result.insert(u"filePath"_s,file);
    result.insert(u"isolated"_s,isolated());
    if (channel && !channel->healthy()) result.insert(u"unreadable"_s,qMax(1,count));
    return result;
}

QVariant PdfReadSession::metaData(QPdfDocument::MetaDataField name) const
{
    if (name==QPdfDocument::MetaDataField::Title) return initial.value(u"title"_s);
    if (name==QPdfDocument::MetaDataField::Subject) return initial.value(u"subject"_s);
    if (name==QPdfDocument::MetaDataField::Author) return initial.value(u"author"_s);
    return {};
}

QSizeF PdfReadSession::pagePointSize(int page) const
{
    if (page<0 || page>=count) return {};
    if (sizes.contains(page)) return sizes.value(page);
    const auto r=ask({{u"cmd"_s,u"size"_s},{u"page"_s,page}});
    const QSizeF size(r.value(u"w"_s).toDouble(),r.value(u"h"_s).toDouble());
    if (size.isEmpty() || !std::isfinite(size.width()+size.height()) || size.width()>1e7 || size.height()>1e7) return {};
    sizes.insert(page,size);
    return size;
}
QVariantList PdfReadSession::outline() const { return ask({{u"cmd"_s,u"outline"_s}}).value(u"toc"_s).toList(); }
ReadLink PdfReadSession::linkAt(int page,const QPointF &point) const
{
    const auto v=ask({{u"cmd"_s,u"link"_s},{u"page"_s,page},{u"x"_s,point.x()},{u"y"_s,point.y()}});
    return {v.value(u"ok"_s).toBool(),v.value(u"page"_s,-1).toInt(),
            {v.value(u"x"_s).toDouble(),v.value(u"y"_s).toDouble()},QUrl(v.value(u"url"_s).toString())};
}
bool PdfReadSession::pageText(int page,QString *text) const
{
    if (!text || !indexable() || page<0 || page>=count) return false;
    const auto reply=ask({{u"cmd"_s,u"body"_s},{u"page"_s,page}});
    if (!reply.value(u"ok"_s).toBool()) return false;
    *text=reply.value(u"text"_s).toString();
    return text->size()<=2000000;
}
const WordLayer &PdfReadSession::selectionLayer(int page) const
{
    if (glyphPage!=page) {
        glyphs = page>=0 && page<count && info.value(u"canCopy"_s).toBool()
            ? wire::decodeWords(ask({{u"cmd"_s,u"glyphs"_s},{u"page"_s,page}})) : WordLayer{};
        glyphPage=page;
    }
    return glyphs;
}

ReadSelection PdfReadSession::getAllText(int page) const
{
    if (page<0 || page>=count) return {};
    if (textPage!=page) {
        cached=decode(ask({{u"cmd"_s,u"text"_s},{u"page"_s,page}}));
        textPage=page;
    }
    return cached;
}
ReadSelection PdfReadSession::getSelectionAtIndex(int page,int start,int length) const
{
    if (page<0 || page>=count || start<0 || length<=0 || length>INT_MAX-start) return {};
    return decode(ask({{u"cmd"_s,u"range"_s},{u"page"_s,page},{u"first"_s,start},{u"count"_s,length}}));
}
ReadSelection PdfReadSession::getSelection(int page,QPointF first,QPointF last) const
{
    if (page<0 || page>=count) return {};
    return decode(ask({{u"cmd"_s,u"select"_s},{u"page"_s,page},{u"x"_s,first.x()},{u"y"_s,first.y()},
                       {u"right"_s,last.x()},{u"bottom"_s,last.y()}}));
}

QImage PdfReadSession::render(int page,QSize size,QPdfDocumentRenderOptions opts) const
{
    const auto q=painting(page,size,90*int(opts.rotation()),QRect(QPoint(),size),false,
                          opts.renderFlags().testFlag(QPdfDocumentRenderOptions::RenderFlag::Annotations));
    if (channel) return channel->image(q,size);
    QImage image;
    if (local) local->run(q,&image);
    return image;
}
QImage PdfReadSession::render(int page,QSize size,int rotation,QRect tile) const
{
    const auto q=painting(page,size,rotation,tile,true,true);
    if (channel) return channel->image(q,tile.size());
    QImage image;
    if (local) local->run(q,&image);
    return image;
}
PdfReadSession::Renderer PdfReadSession::isolatedRenderer() const
{
    if (!channel || (!available() && !recipient)) return {};
    return [worker=channel](int page,QSize size,int rotation,QRect tile) {
        return worker->image(painting(page,size,rotation,tile,true,true),tile.size());
    };
}

bool PdfReadSession::scan(int milliseconds)
{
    if (!available() || info.value(u"scanned"_s).toInt()>=count) return true;
    const auto r=ask({{u"cmd"_s,u"scan"_s},{u"ms"_s,milliseconds}});
    if (!r.contains(u"done"_s)) { info[u"unreadable"_s]=count; return true; }
    update(r);
    return r.value(u"done"_s).toBool();
}
QVariantList PdfReadSession::objects(int page) const
{
    return ask({{u"cmd"_s,u"objects"_s},{u"page"_s,page}}).value(u"data"_s).toList();
}
QVariantMap PdfReadSession::interactiveItem(int page,const QPointF &point) const
{
    if (notes.isEmpty() && forms.isEmpty()) return {};
    auto item=ask({{u"cmd"_s,u"item"_s},{u"page"_s,page},{u"x"_s,point.x()},{u"y"_s,point.y()}});
    return item.contains(u"error"_s) ? QVariantMap{} : unpackItem(item);
}
bool PdfReadSession::setLayer(int index,bool enabled)
{
    const auto r=ask({{u"cmd"_s,u"layer"_s},{u"index"_s,index},{u"enabled"_s,enabled}});
    update(r);
    textPage=glyphPage=-1;
    glyphs={};
    return r.value(u"ok"_s).toBool();
}
bool PdfReadSession::setField(int page,int number,const QString &value,QString *error)
{
    const auto r=ask({{u"cmd"_s,u"field"_s},{u"page"_s,page},{u"number"_s,number},{u"value"_s,value}});
    update(r);
    if (error) *error=r.value(u"error"_s).toString();
    return r.value(u"ok"_s).toBool();
}
void PdfReadSession::trim()
{
    textPage=glyphPage=-1;
    glyphs={};
    cached={};
    ask({{u"cmd"_s,u"trim"_s}});
}
void PdfReadSession::markExported() { update(ask({{u"cmd"_s,u"exported"_s}})); }

bool PdfReadSession::writeCopy(const QString &path,const QList<AnnotationRecord> &records,QString *error,
                               const QSet<int> &ocrPages,const QString &ocrStamp) const
{
    // A writer receives only data for the current revision. The host controls
    // the destination and commits it only after a fresh reader can open it.
    if (!sourceUnchanged() || info.value(u"scanned"_s).toInt()!=count || info.value(u"unreadable"_s).toInt()) {
        if (error) *error=uiTr("文件已变化或页面尚未完整读取");
        return false;
    }
    if (channel) {
        const auto fail=[&](const QVariantMap &reply={}) {
            if (error) *error=reply.value(u"error"_s,uiTr("隔离进程未能完整写入 PDF 副本")).toString();
            return false;
        };
        if (QFileInfo::exists(path) ||
            (!ocrPages.isEmpty() && (ocrStamp.isEmpty() || LibraryStore::ocrRevision(file)!=ocrStamp))) return fail();
        const auto author=QSettings().value(u"preferences/pdfAuthor"_s,u"MoRead"_s).toString().left(80);
        const auto release=qScopeGuard([&] { ask({{u"cmd"_s,u"reviewClose"_s}}); });
        auto r=ask({{u"cmd"_s,u"reviewBegin"_s},{u"author"_s,author},
                    {u"notes"_s,records.size()},{u"layers"_s,ocrPages.size()}});
        if (!r.value(u"ok"_s).toBool()) return fail(r);
        QVariantList batch;
        qsizetype bytes=0;
        const auto flush=[&] {
            if (batch.isEmpty()) return true;
            r=ask({{u"cmd"_s,u"reviewNotes"_s},{u"notes"_s,batch}});
            batch.clear();
            bytes=0;
            return r.value(u"ok"_s).toBool();
        };
        for (const auto &note:records) {
            auto row=note.toVariant();
            row.remove(u"locator"_s);
            row.remove(u"sourceRanges"_s);
            const auto size=QJsonDocument::fromVariant(row).toJson(QJsonDocument::Compact).size();
            if (bytes+size>(2<<20) && !flush()) return fail(r);
            batch.append(row);
            bytes+=size+1;
        }
        if (!flush()) return fail(r);
        for (int page:ocrPages) {
            const auto layer=LibraryStore::ocrLayer(bookId,ocrStamp,page);
            QVariantList spans;
            for (const auto &span:layer.spans) {
                const auto &b=span.box;
                spans.append(QVariant(QVariantList{span.start,span.end,b.x(),b.y(),b.width(),b.height(),span.vertical}));
            }
            r=ask({{u"cmd"_s,u"reviewLayer"_s},{u"page"_s,page},{u"text"_s,layer.text},
                   {u"rotation"_s,layer.rotation},{u"spans"_s,spans}});
            if (!r.value(u"ok"_s).toBool()) return fail(r);
        }
        r=ask({{u"cmd"_s,u"reviewWrite"_s}});
        const auto length=r.value(u"length"_s).toLongLong();
        if (!r.value(u"ok"_s).toBool() || length<this->bytes || length>(2LL<<30)) return fail(r);
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return fail();
        bool done=false;
        const auto remove=qScopeGuard([&] { if (!done) out.remove(); });
        while (out.pos()<length) {
            QByteArray data;
            r=channel->call({{u"cmd"_s,u"reviewData"_s},{u"offset"_s,out.pos()}},&data);
            if (r.value(u"length"_s).toLongLong()!=length || data.isEmpty() || data.size()>(4<<20)
                || out.pos()+data.size()>length || out.write(data)!=data.size()) return fail(r);
        }
        if (!out.flush() || !sourceUnchanged()) return fail();
        done=true;
        return true;
    }
    PdfWorkspace writer;
    if (!writer.open(file,secret,bookId,error,managed)) return false;
    while (!writer.scan(60)) {}
    for (const auto &entry:changes) {
        const auto item=entry.toMap();
        if (!writer.setField(item.value(u"page"_s).toInt(),item.value(u"number"_s).toInt(),
                            item.value(u"value"_s).toString(),error)) return false;
    }
    return writer.writeCopy(path,records,error,ocrPages,ocrStamp);
}
} // namespace mread
