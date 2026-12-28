#include "read_book.h"
#include "core/ReadChannel.h"
#include "core/LocalAssets.h"
#include "core/UiText.h"
#include <QBuffer>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRawFont>
#include <QPainter>
#include <QSvgRenderer>
#include <cmath>

namespace mread {
namespace {
using namespace Qt::StringLiterals;

void stage(const QString &name,QByteArrayView bytes)
{
    QFile file(name);
    if (bytes.empty() || !file.open(QIODevice::WriteOnly|QIODevice::NewOnly))
        throw BookLoadError(uiTr("无法在隔离环境中准备文档")+u" (%1)"_s.arg(file.errorString()));
    for (qsizetype i=0;i<bytes.size();) {
        const qsizetype n=qMin<qsizetype>(8<<20,bytes.size()-i);
        if (file.write(bytes.data()+i,n)!=n) throw BookLoadError(uiTr("隔离环境临时空间不足"));
        i+=n;
    }
    if (!file.flush()) throw BookLoadError(uiTr("隔离环境临时空间不足"));
}

QImage decoded(const QByteArray &bytes,int limit)
{
    if (bytes.isEmpty()) return {};
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    auto size=reader.size();
    if (!size.isEmpty()) {
        if (limit && qMax(size.width(),size.height())>limit) {
            reader.setScaledSize(size.scaled(limit,limit,Qt::KeepAspectRatio).expandedTo({1,1}));
        } else if (qint64(size.width())*size.height()>(16LL<<20) || qMax(size.width(),size.height())>32760) {
            const qreal scale=qMin(32760./qMax(size.width(),size.height()),
                std::sqrt(double(16<<20)/(double(size.width())*size.height())));
            reader.setScaledSize(QSize(qMax(1,int(scale*size.width())),qMax(1,int(scale*size.height()))));
        }
    }
    auto img=reader.read();
    if (limit && qMax(img.width(),img.height())>limit)
        img=img.scaled(limit,limit,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    return img;
}

QString color(QColor c) { return c.isValid()?c.name(QColor::HexArgb):QString(); }

QJsonObject fixed(const FixedPage &page, QVector<QByteArray> &artwork)
{
    QJsonArray items;
    for (const auto &n:page.items) {
        const auto &m=n.transform;
        QJsonArray clip;
        int graphic=0;
        if (!n.vectorArt.isEmpty()) {
            if (artwork.size()>=20000 || n.vectorArt.size()>(8<<20))
                throw BookLoadError(uiTr("文档内容超出隔离读取上限"));
            artwork.append(n.vectorArt);
            graphic=int(artwork.size());
        }
        for (const auto &p:n.clip) { clip.append(p.x()); clip.append(p.y()); }
        items.append(QJsonObject{
            {u"box"_s,QJsonArray{n.rect.x(),n.rect.y(),n.rect.width(),n.rect.height()}},
            {u"html"_s,n.html},{u"image"_s,n.image},{u"graphic"_s,graphic},
            {u"bg"_s,color(n.background)},{u"ink"_s,color(n.ink)},{u"z"_s,n.z},{u"order"_s,n.sourceOrder},
            {u"font"_s,n.fontSize},{u"m"_s,QJsonArray{m.m11(),m.m12(),m.m21(),m.m22(),m.dx(),m.dy()}},
            {u"clip"_s,clip},{u"fit"_s,int(n.fit)},{u"ax"_s,n.alignment.x()},{u"ay"_s,n.alignment.y()},
            {u"opacity"_s,n.opacity}});
    }
    return {{u"w"_s,page.viewport.width()},{u"h"_s,page.viewport.height()},
            {u"bg"_s,color(page.paper)},{u"items"_s,items}};
}

QJsonObject chapter(const Chapter &c, QVector<QByteArray> &artwork)
{
    QJsonObject anchors,notes;
    for (auto it=c.anchorBlocks.cbegin();it!=c.anchorBlocks.cend();++it) anchors.insert(it.key(),it.value());
    for (auto it=c.footnotes.cbegin();it!=c.footnotes.cend();++it) notes.insert(it.key(),it.value());
    QJsonObject row{{u"id"_s,c.id},{u"title"_s,c.title},{u"html"_s,c.html},{u"blocks"_s,c.blockCount},
        {u"anchors"_s,anchors},{u"notes"_s,notes},{u"offset"_s,c.fileOffset},{u"length"_s,c.byteCount},
        {u"vertical"_s,c.vertical},{u"ltr"_s,c.verticalLtr},{u"rtl"_s,c.rightToLeft},
        {u"separate"_s,c.separateTitle},{u"publisherFixed"_s,c.publisherFixed}};
    if (c.plate) row.insert(u"plate"_s,fixed(*c.plate,artwork));
    return row;
}

QVariantMap wordLayer(const WordLayer &words)
{
    QVariantList spans;
    for (const auto &span:words.spans) {
        const auto &b=span.box;
        spans.append(QVariant(QVariantList{span.start,span.end,b.x(),b.y(),b.width(),b.height(),span.vertical}));
    }
    return {{u"text"_s,words.text},{u"rotation"_s,words.rotation},{u"spans"_s,spans},{u"blocks"_s,words.blocks}};
}
} // namespace

QString ReadBookBackend::localPath(const QString &extension) const
{
    return scratch.filePath(basename+u'.'+extension);
}

QVariantMap ReadBookBackend::open(const QVariantMap &q,QByteArrayView bytes,const CompanionData &fetch)
{
    const auto format=BookFormat(q.value(u"format"_s,-1).toInt());
    const auto password=q.value(u"password"_s).toString();
    basename=u"source"_s;
    const auto suffix=formatName(format).toLower();
    const auto staged=[&]() {
        // TempState belongs exclusively to this randomly named AppContainer.
        // QTemporaryDir tries to change ACLs, which a lowbox cannot do.
        scratch=QDir(qEnvironmentVariable("MOREAD_CONTAINER_TEMP"));
        if (!scratch.mkdir(u"book"_s) || !scratch.cd(u"book"_s)) throw BookLoadError(uiTr("无法在隔离环境中准备文档")+u" (folder)"_s);
        const auto path=localPath(suffix);
        stage(path,bytes);
        return path;
    };
    if (q.value(u"inventory"_s).toBool()) {
        if (format!=BookFormat::Cbz && format!=BookFormat::Cbr && format!=BookFormat::Cb7) return {};
        QVariantMap facts;
        bool rejected=false;
        try { book=parseComicArchive(staged(),format,password,&facts); }
        catch (const BookLoadError &) {
            if (password.isEmpty() || (!facts.value(u"lockedDirectory"_s).toBool() && facts.value(u"lockedItems"_s).toInt()<=0)) throw;
            rejected=true;
        }
        const bool locked=rejected || (book.protectedComic && book.comicPages.isEmpty());
        const auto method=facts.take(u"algorithm"_s);
        const bool protectedSource=locked || book.protectedComic;
        const auto access=locked ? (password.isEmpty()?u"passwordRequired"_s:u"badPassword"_s) :
                          protectedSource ? u"password"_s : u"open"_s;
        QVariantMap security{{u"access"_s,access},{u"encryption"_s,protectedSource?u"password"_s:u"none"_s}};
        if (!method.toString().isEmpty()) security.insert(u"algorithm"_s,method);
        if (!locked) {
            facts.insert(u"images"_s,book.comicPages.size());
            facts.insert(u"rtl"_s,book.rightToLeft);
        }
        return {{u"schema"_s,1},{u"format"_s,suffix.toUpper()},{u"security"_s,security},
                {u"facts"_s,facts},{u"preview"_s,!locked},{u"pages"_s,book.comicPages.size()},
                {u"checked"_s,0},{u"warnings"_s,locked?QStringList():QStringList{u"comicInventory"_s}}};
    }
    switch (format) {
    case BookFormat::Epub:
    case BookFormat::Docx:
    case BookFormat::Cbz: {
        QString error;
        if (!archive.openFromData(QByteArray::fromRawData(bytes.data(),bytes.size()),&error)) throw BookLoadError(error);
        const auto path=basename+u'.'+suffix;
        if (format==BookFormat::Epub) book=parseEpub(path,&archive);
        else if (format==BookFormat::Docx) book=parseDocx(path,&archive);
        else if (archive.requiresExtraCodec() || !password.isEmpty()) book=parseComicArchive(staged(),format,password);
        else book=parseCbz(path,&archive);
        break;
    }
    case BookFormat::Cbr:
    case BookFormat::Cb7: book=parseComicArchive(staged(),format,password); break;
    case BookFormat::Djvu: book=parseDjvu(staged(),fetch); break;
    case BookFormat::Xps: book=parseXps(staged()); break;
    case BookFormat::Chm: book=parseChm(staged()); break;
    case BookFormat::Kfx: book=parseKfx(staged()); break;
    case BookFormat::Mobi:
    case BookFormat::Azw3: book=parseMobi(staged()); book.format=format; break;
    case BookFormat::Txt: book=parseTxt(staged()); break;
    case BookFormat::Fb2: book=parseFb2(staged()); break;
    case BookFormat::Html:
    case BookFormat::Markdown: {
        const auto path=staged();
        if (q.value(u"bundle"_s).toBool())
            stage(LocalAssets::bundlePath(path),fetch(u"assets"_s,{}));
        book=format==BookFormat::Html?parseHtml(path,{},fetch):parseMarkdownBook(path,{},fetch);
        break;
    }
    default: throw BookLoadError(uiTr("此格式不支持隔离阅读"));
    }
    return metadata();
}

QVariantMap ReadBookBackend::metadata() const
{
    QVariantList toc;
    for (const auto &e:book.toc)
        toc.append(QVariant(QVariantList{e.title,e.level,e.chapter,e.anchor,e.block,e.fixedPage}));
    QVariantMap types,fonts;
    for (auto it=book.publicationMediaTypes.cbegin();it!=book.publicationMediaTypes.cend();++it)
        types.insert(it.key(),it.value());
    for (auto it=book.embeddedFonts.cbegin();it!=book.embeddedFonts.cend();++it)
        fonts.insert(it.key(),it.value().families);
    return {{u"format"_s,int(book.format)},{u"title"_s,book.title==basename?QString():book.title},
        {u"author"_s,book.author},{u"isbn"_s,book.isbn},{u"language"_s,book.language},
        {u"publisher"_s,book.publisher},{u"description"_s,book.description},{u"fixed"_s,book.fixedLayout},
        {u"protected"_s,book.protectedComic},{u"rtl"_s,book.rightToLeft},{u"pages"_s,book.pdfPageCount},
        {u"stream"_s,book.streamEncoding},{u"chapters"_s,book.chapters.size()},{u"plates"_s,book.fixedPages.size()},
        {u"toc"_s,toc},{u"types"_s,types},{u"fonts"_s,fonts},{u"assets"_s,book.localAssetFiles.keys()},
        {u"missing"_s,book.missingLocalAssets},{u"images"_s,book.resources.keys()},
        {u"comic"_s,book.comicPages},{u"wordPage"_s,bool(book.wordPage)},{u"rasterSize"_s,bool(book.rasterSize)},
        {u"indirect"_s,bool(book.copyForLibrary)},{u"cover"_s,!book.cover.isEmpty()},{u"words"_s,book.wordCount}};
}

QImage ReadBookBackend::coverPixels(QByteArrayView bytes,int edge)
{
    if (bytes.isEmpty() || bytes.size()>(64LL<<20) || edge<1 || edge>2048) return {};
    const auto source=QByteArray::fromRawData(bytes.data(),bytes.size());
    if (!ResourcePool::looksLikeImage(source)) return {};
    auto image=decoded(source,edge);
    if (image.isNull() || image.width()>edge || image.height()>edge) return {};
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied).copy();
}

QVariantMap ReadBookBackend::run(const QVariantMap &q,QImage *image,QByteArray *payload)
{
    const auto cmd=q.value(u"cmd"_s).toString();
    const int page=q.value(u"page"_s,-1).toInt();
    const auto key=q.value(u"key"_s).toString();
    if (cmd==u"chapters" || cmd==u"plates") {
        const bool pages=cmd==u"plates";
        const auto count=pages?book.fixedPages.size():book.chapters.size();
        if (page<0 || page>=count) return {};
        int next=page;
        payload->append('[');
        do {
            if (next!=page) payload->append(',');
            payload->append(QJsonDocument(pages?fixed(book.fixedPages.at(next),artwork):chapter(book.chapters.at(next),artwork))
                            .toJson(QJsonDocument::Compact));
            ++next;
        } while (next<count && next-page<256 && payload->size()<(2<<20));
        payload->append(']');
        return {{u"next"_s,next}};
    }
    if (cmd==u"vector") {
        const int n=q.value(u"graphic"_s).toInt();
        const int w=q.value(u"w"_s).toInt(), h=q.value(u"h"_s).toInt();
        if (n<=0 || n>artwork.size() || qMin(w,h)<=0 || qMax(w,h)>4096 || qint64(w)*h>6*1024*1024) return {};
        QSvgRenderer svg(artwork.at(n-1));
        if (!svg.isValid()) return {};
        *image=QImage(w,h,QImage::Format_ARGB32_Premultiplied);
        if (image->isNull()) return {};
        image->fill(Qt::transparent);
        QPainter p(image);
        p.setRenderHint(QPainter::Antialiasing);
        svg.render(&p,QRectF(0,0,w,h));
        return {{u"w"_s,w},{u"h"_s,h}};
    }
    if (cmd==u"stream" && !book.streamEncoding.isEmpty() && page>=0 && page<book.chapters.size())
        return {{u"html"_s,chapterHtml(book,page)}};
    if (cmd==u"font") {
        const auto it=book.embeddedFonts.constFind(key);
        if (it==book.embeddedFonts.cend()) return {};
        const QRawFont face(it->bytes,16);
        if (face.isValid()) {
            if (q.value(u"data"_s).toBool()) *payload=it->bytes;
            return {{u"family"_s,face.familyName().left(200)}};
        }
        return {};
    }
    if ((cmd==u"entry" || cmd==u"entrySize") && book.format==BookFormat::Epub && !key.isEmpty() && key.size()<=2048) {
        const auto size=archive.entrySize(key);
        if (size<=0 || size>(48<<20)) return {};
        if (cmd==u"entry") {
            bool ok=false;
            *payload=archive.read(key,&ok);
            if (!ok || payload->size()!=size) { payload->clear(); return {}; }
        }
        return {{u"length"_s,size}};
    }
    if (cmd==u"bundle" && book.copyForLibrary && scratch.exists()) {
        if (bundle.isEmpty()) {
            const auto target=scratch.filePath(u"combined.djvu"_s);
            if (!book.copyForLibrary(target)) return {};
            bundle=target;
        }
        QFile file(bundle);
        const auto offset=q.value(u"offset"_s,-1).toLongLong();
        if (offset<0 || offset>=file.size() || file.size()>(2LL<<30) || !file.open(QIODevice::ReadOnly) || !file.seek(offset))
            return {};
        *payload=file.read(4<<20);
        return {{u"length"_s,file.size()}};
    }
    if (cmd==u"cover") *image=decoded(book.cover,1600);
    else if (cmd==u"resource") *image=decoded(book.resources.value(key),2000);
    else {
        if (page<0 || page>=book.comicPages.size()) return {};
        if (cmd==u"words" && book.wordPage) return wordLayer(book.wordPage(page));
        if (cmd==u"geometry" && book.rasterSize) {
            const auto size=book.rasterSize(page);
            return {{u"w"_s,size.width()},{u"h"_s,size.height()}};
        }
        if (cmd!=u"raster") return {};
        const int edge=qBound(0,q.value(u"edge"_s).toInt(),4096);
        if (edge && book.previewPage) *image=book.previewPage(page,edge);
        else if (book.imagePage) *image=book.imagePage(page);
        else if (book.comicArchive) *image=decoded(book.comicArchive->read(book.comicPages.at(page)),edge);
    }
    return {{u"w"_s,image->width()},{u"h"_s,image->height()}};
}
} // namespace mread
