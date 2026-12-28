#include "ReadBookSession.h"
#include "ReadChannel.h"
#include "LocalAssets.h"
#include "UiText.h"
#include <QBuffer>
#include <QCache>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QMutex>
#include <QTemporaryFile>
#include <cmath>
#include <algorithm>

namespace mread {
namespace {
using namespace Qt::StringLiterals;
using Worker=std::shared_ptr<ReadChannel>;

[[noreturn]] void rejected()
{
    throw BookLoadError(uiTr("隔离读取结果不完整或超出安全限制"));
}

void check(const QVariantMap &reply)
{
    if (reply.contains(u"error"_s)) throw BookLoadError(reply.value(u"error"_s).toString().left(1024));
}

// Related files are admitted solely by the host. Returned names, chapter
// identifiers and archive entry strings are never interpreted as host paths.
class Companions {
public:
    explicit Companions(const QFileInfo &source,BookFormat kind,const QString &assets)
        : format(kind),base(assets.isEmpty()?source.canonicalPath():QDir(assets).canonicalPath())
    {
        if ((kind==BookFormat::Html || kind==BookFormat::Markdown) && assets.isEmpty()) {
            const QFileInfo bundle(LocalAssets::bundlePath(source.absoluteFilePath()));
            if (bundle.exists()) {
                if (!bundle.isFile() || bundle.isSymLink() || bundle.isJunction() || bundle.canonicalPath()!=base ||
                    bundle.size()<=0 || bundle.size()>(512LL<<20)) rejected();
                sidecar=bundle.canonicalFilePath();
            }
        }
    }

    QString authorize(const QString &kind,const QString &name)
    {
        if (!sidecar.isEmpty()) {
            if (kind!=u"assets" || !name.isEmpty() || sidecarSent) return {};
            sidecarSent=true;
            return sidecar;
        }
        const bool djvu=format==BookFormat::Djvu && kind==u"djvu";
        const bool css=format==BookFormat::Html && kind==u"style";
        const bool image=(format==BookFormat::Html || format==BookFormat::Markdown) && kind==u"image";
        if ((!djvu && !css && !image) || base.isEmpty() || name.isEmpty() || name.size()>2048 ||
            name.contains(QChar::Null) || name.contains(u'\\') || name.contains(u':') || QDir::isAbsolutePath(name) ||
            name!=QDir::cleanPath(name) || name==u".." || name.startsWith(u"../") ||
            (djvu && (name.contains(u'/') || name.startsWith(u'.'))) ||
            (css && !name.endsWith(u".css",Qt::CaseInsensitive))) return {};
        const QDir dir(base);
        const QFileInfo candidate(dir.filePath(name));
        if (!candidate.isFile() || candidate.isSymLink() || candidate.isJunction()) return {};
        const auto canon=candidate.canonicalFilePath();
        const auto relative=dir.relativeFilePath(canon);
        if (canon.isEmpty() || relative.startsWith(u"../") || QDir::isAbsolutePath(relative) ||
            (djvu && candidate.canonicalPath()!=base)) return {};
        QFile file(canon);
        if (!file.open(QIODevice::ReadOnly)) return {};
        const auto count=file.size();
        if (count<=0 || count>((djvu?512LL:css?2LL:16LL)<<20) || count>remaining) return {};
        auto prefix=file.read(512);
        if (djvu) {
            if (prefix.startsWith("AT&T")) prefix.remove(0,4);
            const auto type=prefix.mid(8,4);
            if (!prefix.startsWith("FORM") || (type!="DJVU" && type!="DJVI" && type!="THUM" && type!="BM44" && type!="PM44"))
                return {};
        } else {
            if ((image && !ResourcePool::looksLikeImage(prefix)) || (css && prefix.contains('\0'))) return {};
            const auto key=u"r-"_s+QString::fromLatin1(name.toUtf8().toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
            granted.insert(key,canon);
        }
        remaining-=count;
        return canon;
    }
    BookFormat format;
    QString base,sidecar;
    bool sidecarSent=false;
    qint64 remaining=format==BookFormat::Djvu?(2LL<<30):(384LL<<20);
    QHash<QString,QString> granted;
};

double number(QJsonValue v,double limit=1e7)
{
    const auto n=v.toDouble(NAN);
    if (!std::isfinite(n) || qAbs(n)>limit) rejected();
    return n;
}

FixedPage plate(const QJsonObject &obj)
{
    FixedPage p;
    p.viewport={number(obj[u"w"_s]),number(obj[u"h"_s])};
    if (p.viewport.isEmpty()) rejected();
    p.paper=QColor(obj[u"bg"_s].toString());
    const auto items=obj[u"items"_s].toArray();
    if (items.size()>100000) rejected();
    for (const auto &entry:items) {
        const auto v=entry.toObject();
        FixedNode n;
        const auto b=v[u"box"_s].toArray(),m=v[u"m"_s].toArray(),clip=v[u"clip"_s].toArray();
        if (b.size()!=4 || m.size()!=6 || clip.size()%2 || clip.size()>65536) rejected();
        n.rect={number(b[0]),number(b[1]),number(b[2]),number(b[3])};
        n.transform=QTransform(number(m[0]),number(m[1]),number(m[2]),number(m[3]),number(m[4]),number(m[5]));
        for (int i=0;i<clip.size();i+=2) n.clip.append({number(clip[i]),number(clip[i+1])});
        n.html=v[u"html"_s].toString();
        n.image=v[u"image"_s].toString();
        n.vectorId=v[u"graphic"_s].toInt(-1);
        if (n.vectorId<0 || n.vectorId>20000 || v.contains(u"art"_s)) rejected();
        n.background=QColor(v[u"bg"_s].toString());
        n.ink=QColor(v[u"ink"_s].toString());
        n.z=v[u"z"_s].toInt();
        n.sourceOrder=v[u"order"_s].toInt();
        n.fontSize=number(v[u"font"_s],10000);
        n.fit=Qt::AspectRatioMode(qBound(0,v[u"fit"_s].toInt(),2));
        n.alignment={number(v[u"ax"_s]),number(v[u"ay"_s])};
        n.opacity=qBound(0.,number(v[u"opacity"_s]),1.);
        p.items.append(std::move(n));
    }
    return p;
}

Chapter chapter(const QJsonObject &v,const BookData &book)
{
    Chapter c;
    c.id=v[u"id"_s].toString();
    c.title=v[u"title"_s].toString();
    if (c.title==u"source") c.title=book.title;
    c.html=v[u"html"_s].toString();
    c.blockCount=v[u"blocks"_s].toInt();
    if (c.blockCount<0 || c.blockCount>10000000) rejected();
    c.vertical=v[u"vertical"_s].toBool();
    c.verticalLtr=v[u"ltr"_s].toBool();
    c.rightToLeft=v[u"rtl"_s].toBool();
    c.separateTitle=v[u"separate"_s].toBool();
    c.publisherFixed=v[u"publisherFixed"_s].toBool();
    if (v.contains(u"plate"_s)) c.plate=QSharedPointer<FixedPage>::create(plate(v[u"plate"_s].toObject()));
    if (book.streamSize>0) {
        c.fileOffset=v[u"offset"_s].toInteger(-1);
        c.byteCount=v[u"length"_s].toInt();
        if (c.fileOffset<0 || c.byteCount<=0 || c.byteCount>262148 || c.fileOffset>book.streamSize-c.byteCount) rejected();
        if (c.title.startsWith(u"source · ")) c.title.replace(0,6,book.title);
    }
    const auto anchors=v[u"anchors"_s].toObject(),notes=v[u"notes"_s].toObject();
    for (auto it=anchors.begin();it!=anchors.end();++it) c.anchorBlocks.insert(it.key(),it.value().toInt());
    for (auto it=notes.begin();it!=notes.end();++it) c.footnotes.insert(it.key(),it.value().toString());
    return c;
}

void content(const Worker &worker,BookData &book,const QString &cmd,int count,qint64 &budget)
{
    if (count<0 || count>100000) rejected();
    int i=0;
    while (i<count) {
        QByteArray bytes;
        const auto result=worker->call({{u"cmd"_s,cmd},{u"page"_s,i}},&bytes);
        check(result);
        const auto next=result.value(u"next"_s).toInt();
        if (next<=i || next>count || next-i>256 || (budget-=bytes.size())<0) rejected();
        const auto rows=QJsonDocument::fromJson(bytes).array();
        if (rows.size()!=next-i) rejected();
        for (const auto &row:rows) {
            if (!row.isObject()) rejected();
            if (cmd==u"plates") book.fixedPages.append(plate(row.toObject()));
            else book.chapters.append(chapter(row.toObject(),book));
        }
        i=next;
    }
}

QByteArray encoded(const Worker &worker,const QString &cmd,const QString &key,qint64 &budget)
{
    // The GUI never has to decode the source image or preserve an attached
    // profile, EXIF block, animation or compressed payload from the archive.
    const auto image=worker->image({{u"cmd"_s,cmd},{u"key"_s,key}});
    if (image.isNull() || qMax(image.width(),image.height())>2000) return {};
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer,"PNG") || (budget-=bytes.size())<0) rejected();
    return bytes;
}

WordLayer words(const Worker &worker,int page)
{
    const auto r=worker->call({{u"cmd"_s,u"words"_s},{u"page"_s,page}});
    WordLayer layer;
    layer.text=r.value(u"text"_s).toString();
    layer.rotation=r.value(u"rotation"_s).toInt();
    layer.blocks=r.value(u"blocks"_s).toList();
    const auto spans=r.value(u"spans"_s).toList();
    if (layer.text.size()>4000000 || spans.size()>500000 || layer.rotation%90) return {};
    int last=0;
    for (const auto &entry:spans) {
        const auto a=entry.toList();
        if (a.size()!=7) return {};
        const int first=a.at(0).toInt(),end=a.at(1).toInt();
        const QRectF rect(a.at(2).toDouble(),a.at(3).toDouble(),a.at(4).toDouble(),a.at(5).toDouble());
        if (first<last || end<=first || end>layer.text.size() || !rect.isValid() ||
            !QRectF(-10,-10,21,21).contains(rect)) return {};
        layer.spans.push_back({first,end,rect,a.at(6).toBool()});
        last=first;
    }
    return layer;
}

bool copyBundle(const Worker &worker,const QString &dest)
{
    if (dest.isEmpty() || QFileInfo::exists(dest)) return false;
    QTemporaryFile file(QFileInfo(dest).dir().filePath(u".moread-bundle-XXXXXX"_s));
    if (!file.open()) return false;
    qint64 length=-1;
    do {
        QByteArray data;
        const auto r=worker->call({{u"cmd"_s,u"bundle"_s},{u"offset"_s,file.pos()}},&data);
        const auto total=r.value(u"length"_s).toLongLong();
        if (length<0) length=total;
        if (total!=length || data.isEmpty() || data.size()>(4<<20) || length>(2LL<<30) || file.pos()+data.size()>length ||
            (!file.pos() && !data.startsWith("AT&TFORM")) || file.write(data)!=data.size()) return false;
    } while (file.pos()<length);
    if (!file.flush() || !file.rename(dest)) return false;
    file.setAutoRemove(false);
    return true;
}

void pagedContent(const Worker &worker,BookData &book,const QVariantMap &r)
{
    book.comicPages=r.value(u"comic"_s).toStringList();
    if (book.comicPages.size()>100000) rejected();
    if (book.comicPages.isEmpty()) return;
    book.imagePage=[worker](int page) {
        return worker->image({{u"cmd"_s,u"raster"_s},{u"page"_s,page}});
    };
    book.previewPage=[worker](int page,int edge) {
        return worker->image({{u"cmd"_s,u"raster"_s},{u"page"_s,page},{u"edge"_s,qBound(16,edge,4096)}});
    };
    if (r.value(u"rasterSize"_s).toBool()) book.rasterSize=[worker](int page) {
        const auto size=worker->call({{u"cmd"_s,u"geometry"_s},{u"page"_s,page}});
        const QSizeF value(size.value(u"w"_s).toDouble(),size.value(u"h"_s).toDouble());
        return value.isEmpty() || value.width()>1e7 || value.height()>1e7?QSizeF():value;
    };
    if (r.value(u"wordPage"_s).toBool()) book.wordPage=[worker](int page) { return words(worker,page); };
    if (book.format==BookFormat::Djvu && r.value(u"indirect"_s).toBool())
        book.copyForLibrary=[worker](const QString &path) { return copyBundle(worker,path); };
}
} // namespace

BookData loadIsolatedBook(const QString &path,BookFormat format,const QString &password,
                          const QString &assets,bool allowFonts)
{
    if (password.size()>1024 || password.contains(QChar::Null)) rejected();
    const QFileInfo file(path);
    Companions access(file,format,assets);
    const auto worker=std::make_shared<ReadChannel>();
    const auto result=worker->start(file.absoluteFilePath(),{{u"cmd"_s,u"book"_s},{u"format"_s,int(format)},
        {u"password"_s,password},{u"bundle"_s,!access.sidecar.isEmpty()}},
        [&access](const QString &kind,const QString &name) { return access.authorize(kind,name); });
    check(result);
    if (result.value(u"format"_s,-1).toInt()!=int(format)) rejected();
    BookData book;
    book.format=format;
    book.isolated=true;
    book.sourcePath=path;
    book.title=result.value(u"title"_s).toString().left(4096);
    if (book.title.isEmpty()) book.title=file.completeBaseName();
    book.author=result.value(u"author"_s).toString().left(4096);
    book.isbn=result.value(u"isbn"_s).toString().left(256);
    book.language=result.value(u"language"_s).toString().left(256);
    book.publisher=result.value(u"publisher"_s).toString().left(4096);
    book.description=result.value(u"description"_s).toString().left(65536);
    book.fixedLayout=result.value(u"fixed"_s).toBool();
    book.protectedComic=result.value(u"protected"_s).toBool() || !password.isEmpty();
    book.rightToLeft=result.value(u"rtl"_s).toBool();
    book.wordCount=qMax(0,result.value(u"words"_s).toInt());
    book.pdfPageCount=result.value(u"pages"_s).toInt();
    if (book.pdfPageCount<0 || book.pdfPageCount>1000000) rejected();
    book.missingLocalAssets=result.value(u"missing"_s).toBool();
    for (const auto &key:result.value(u"assets"_s).toStringList()) {
        if (!access.granted.contains(key)) rejected();
        book.localAssetFiles.insert(key,access.granted.value(key));
    }
    book.streamEncoding=result.value(u"stream"_s).toString();
    if (!book.streamEncoding.isEmpty()) {
        if (format!=BookFormat::Txt) rejected();
        book.streamSize=file.size();
        book.streamModified=file.lastModified().toMSecsSinceEpoch();
        book.streamedHtml=[worker](int i) {
            return worker->call({{u"cmd"_s,u"stream"_s},{u"page"_s,i}}).value(u"html"_s).toString().left(4<<20);
        };
    }
    qint64 budget=384LL<<20;
    content(worker,book,u"chapters"_s,result.value(u"chapters"_s,-1).toInt(),budget);
    content(worker,book,u"plates"_s,result.value(u"plates"_s,-1).toInt(),budget);
    const auto hasArt=[](const FixedPage &p) {
        return std::any_of(p.items.cbegin(),p.items.cend(),[](const FixedNode &item){return item.vectorId!=0;});
    };
    if (std::any_of(book.fixedPages.cbegin(),book.fixedPages.cend(),hasArt) ||
        std::any_of(book.chapters.cbegin(),book.chapters.cend(),[&](const Chapter &c){return c.plate && hasArt(*c.plate);})) {
        struct Images {
            QMutex lock;
            QCache<quint64,QImage> cache{32<<20};
        };
        book.drawVector=[worker,store=std::make_shared<Images>()](int id,QSize size)->QImage {
            if (id<=0 || id>20000 || size.isEmpty() || size.width()>4096 || size.height()>4096 ||
                qint64(size.width())*size.height()>6*1024*1024) return {};
            const auto key=quint64(id)<<32 | quint64(size.width())<<16 | quint64(size.height());
            {
                QMutexLocker guard(&store->lock);
                if (auto *hit=store->cache.object(key)) return *hit;
            }
            auto pixels=worker->image({{u"cmd"_s,u"vector"_s},{u"graphic"_s,id},
                                       {u"w"_s,size.width()},{u"h"_s,size.height()}},size);
            if (!pixels.isNull()) {
                QMutexLocker guard(&store->lock);
                store->cache.insert(key,new QImage(pixels),pixels.sizeInBytes());
            }
            return pixels;
        };
    }
    pagedContent(worker,book,result);
    const auto toc=result.value(u"toc"_s).toList();
    if (toc.size()>100000) rejected();
    for (const auto &entry:toc) {
        const auto v=entry.toList();
        if (v.size()!=6) rejected();
        auto title=v.at(0).toString().left(4096);
        if (title==u"source") title=book.title;
        if (book.streamSize && title.startsWith(u"source · ")) title.replace(0,6,book.title);
        book.toc.append({title,qBound(0,v.at(1).toInt(),64),v.at(2).toInt(),v.at(3).toString(),
                         v.at(4).toInt(),v.at(5).toInt()});
    }
    if (format==BookFormat::Epub) {
        book.publication=worker;
        const auto types=result.value(u"types"_s).toMap();
        if (types.size()>100000) rejected();
        for (auto it=types.cbegin();it!=types.cend();++it)
            book.publicationMediaTypes.insert(it.key(),it.value().toString());
    }
    if (result.value(u"cover"_s).toBool()) book.cover=encoded(worker,u"cover"_s,{},budget);
    const auto images=result.value(u"images"_s).toStringList();
    if (images.size()>20000) rejected();
    for (const auto &key:images) {
        if (key.isEmpty() || key.size()>1024) rejected();
        const auto bytes=encoded(worker,u"resource"_s,key,budget);
        if (!bytes.isEmpty()) book.resources.insert(key,bytes);
    }
    const auto fonts=result.value(u"fonts"_s).toMap();
    if (fonts.size()>24) rejected();
    for (auto it=fonts.cbegin();it!=fonts.cend();++it) {
        const auto aliases=it.value().toStringList();
        if (aliases.size()>64 || it.key().isEmpty() || it.key().size()>2048) rejected();
        const auto r=worker->call({{u"cmd"_s,u"font"_s},{u"key"_s,it.key()}});
        check(r);
        const auto family=r.value(u"family"_s).toString().left(200);
        if (!family.isEmpty()) for (const auto &alias:aliases) book.fontAliases.insert(alias.toCaseFolded(),family);
    }
    if (allowFonts && !fonts.isEmpty()) {
        // The preference makes the per-book control available. It never
        // grants future books access to the host's native font parser.
        book.trustedFonts=[worker,fonts]() {
            qint64 room=48LL<<20;
            QHash<QString,BookData::EmbeddedFont> result;
            for (auto it=fonts.cbegin();it!=fonts.cend();++it) {
                QByteArray data;
                const auto r=worker->call({{u"cmd"_s,u"font"_s},{u"key"_s,it.key()},{u"data"_s,true}},&data);
                check(r);
                if (data.size()>(24<<20) || (room-=data.size())<0) rejected();
                if (!data.isEmpty()) result.insert(it.key(),{data,it.value().toStringList()});
            }
            return result;
        };
    }
    const QFileInfo current(path);
    if (!worker->healthy() || file.size()!=current.size() || file.lastModified()!=current.lastModified()) rejected();
    return book;
}

} // namespace mread
