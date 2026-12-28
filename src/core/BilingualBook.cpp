#include "BilingualBook.h"
#include "UiText.h"
#include <QBuffer>
#include <QDateTime>
#include <QRegularExpression>
#include <QUuid>
#if defined(_MSC_VER) && __has_include(<QtCore/private/qzipwriter_p.h>)
#define MOREAD_BOOK_WRITER 1
#include <QtCore/private/qzipwriter_p.h>
#endif

namespace mread {
namespace {
using namespace Qt::StringLiterals;
#ifdef MOREAD_BOOK_WRITER

const QByteArray xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
const QByteArray office = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
const QByteArray rel = "http://schemas.openxmlformats.org/package/2006/relationships";
const QByteArray word = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";

void checkStop(const std::stop_token &stop)
{
    if (stop.stop_requested()) throw uiTr("已取消，未保存副本");
}

QByteArray plain(QString value)
{
    static const QRegularExpression invalid(u"[\\x{0}-\\x{8}\\x{b}\\x{c}\\x{e}-\\x{1f}\\x{fffe}\\x{ffff}]"_s);
    value.remove(invalid);
    return value.toHtmlEscaped().toUtf8();
}

struct BookPackage {
    QByteArray data;
    QBuffer memory{&data};
    QZipWriter zip{&memory};
    qint64 bytes=0;
    const QByteArray title=plain(uiTr("双语阅读副本"));
    const QByteArray notice=plain(uiTr("仅含筛选正文。本机机器翻译，请对照原文核实。"));
    BookPackage()
    {
        if (!memory.isOpen() && !memory.open(QIODevice::WriteOnly)) throw uiTr("未能保存阅读副本");
        zip.setCreationPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadGroup|QFile::ReadOther);
    }
    void add(const QString &name, const QByteArray &value)
    {
        bytes+=value.size();
        if (bytes>(96LL<<20)) throw uiTr("双语副本体积过大，请尝试导出 HTML。");
        zip.addFile(name,value);
        if (zip.status()!=QZipWriter::NoError) throw uiTr("未能保存阅读副本");
    }

    void epub(const BilingualBook &book,const std::stop_token &stop)
    {
        zip.setCompressionPolicy(QZipWriter::NeverCompress);
        add(u"mimetype"_s,"application/epub+zip");
        zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
        add(u"META-INF/container.xml"_s,xml+
            R"(<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="EPUB/package.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");
        add(u"EPUB/reading.css"_s,
            "body{margin:5%;line-height:1.65}h1,h2{line-height:1.35}h1{font-size:1.45em}h2{font-size:1.15em}"
            "section{margin:1.2em 0;break-inside:avoid}section p{white-space:pre-wrap;margin:.35em 0}"
            ".translation{border-left:.18em solid #539082;padding-left:.8em}li{margin:.6em 0}");
        const QByteArray first=book.toEnglish?"zh-Hans":"en";
        const QByteArray second=book.toEnglish?"en":"zh-Hans";
        auto page=[&](const QByteArray &caption,const QByteArray &body) {
            return xml+"<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\""+
                   first+"\"><head><title>"+caption+
                   "</title><link rel=\"stylesheet\" type=\"text/css\" href=\"reading.css\"/></head><body><h1>"+
                   caption+"</h1>"+body+"</body></html>";
        };
        QByteArray nav="<p>"+notice+"</p><nav epub:type=\"toc\"><ol>";
        QByteArray items="<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
                         "<item id=\"css\" href=\"reading.css\" media-type=\"text/css\"/>";
        QByteArray spine="<itemref idref=\"nav\"/>";
        for (const auto &section:book.sections) {
            checkStop(stop);
            const auto base="section"+QByteArray::number(section.number+1);
            const auto file=base+".xhtml";
            auto caption=plain(section.label);
            nav+="<li><a href=\""+file+"\">"+caption;
            if (section.rows.first().heading)
                nav+=" · "+plain(section.rows.first().source.left(100).simplified());
            nav+="</a></li>";
            items+="<item id=\""+base+"\" href=\""+file+"\" media-type=\"application/xhtml+xml\"/>";
            spine+="<itemref idref=\""+base+"\"/>";
            QByteArray body;
            for (const auto &row:section.rows) {
                const QByteArray tag=row.heading?"h2":"p";
                body+="<section><"+tag+" xml:lang=\""+first+"\">"+plain(row.source)+"</"+tag+"><p class=\"translation\" xml:lang=\""+
                      second+"\">"+plain(row.translation)+"</p></section>";
                if (body.size()>(32<<20)) throw uiTr("双语副本体积过大，请尝试导出 HTML。");
            }
            add(u"EPUB/"_s+QString::fromLatin1(file),page(caption,body));
        }
        add(u"EPUB/nav.xhtml"_s,page(title,nav+"</ol></nav>"));
        const auto stamp=QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toLatin1();
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
        add(u"EPUB/package.opf"_s,xml+
            "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"uid\">"
            "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"uid\">urn:uuid:"+id+
            "</dc:identifier><dc:title>"+title+"</dc:title><dc:language>"+first+"</dc:language><dc:language>"+second+
            "</dc:language><meta property=\"dcterms:modified\">"+stamp+"</meta></metadata><manifest>"+items+
            "</manifest><spine>"+spine+"</spine></package>");
    }

    void docx(const BilingualBook &book,const std::stop_token &stop)
    {
        zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
        add(u"[Content_Types].xml"_s,xml+
            R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">)"
            R"(<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>)"
            R"(<Default Extension="xml" ContentType="application/xml"/>)"
            R"(<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>)"
            R"(<Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/></Types>)");
        const auto links=[&](const QByteArray &kind,const QByteArray &file) {
            return xml+"<Relationships xmlns=\""+rel+"\"><Relationship Id=\"rId1\" Type=\""+office+kind+
                   "\" Target=\""+file+"\"/></Relationships>";
        };
        add(u"_rels/.rels"_s,links("officeDocument","word/document.xml"));
        add(u"word/_rels/document.xml.rels"_s,links("styles","styles.xml"));
        QByteArray styles=xml+"<w:styles xmlns:w=\""+word+"\">";
        auto style=[&](const QByteArray &name,int size,int level,const QByteArray &color) {
            styles+="<w:style w:type=\"paragraph\" w:styleId=\""+name+"\"><w:name w:val=\""+name+"\"/><w:pPr>";
            if (level>=0) styles+="<w:keepNext/>";
            styles+="<w:spacing w:after=\"140\" w:line=\"320\" w:lineRule=\"auto\"/>";
            if (name=="Translation") styles+="<w:ind w:left=\"260\"/>";
            if (level>=0) styles+="<w:outlineLvl w:val=\""+QByteArray::number(level)+"\"/>";
            styles+="</w:pPr><w:rPr>";
            if (level>=0 || name=="Title") styles+="<w:b/>";
            styles+="<w:color w:val=\""+color+"\"/><w:sz w:val=\""+QByteArray::number(size)+"\"/></w:rPr></w:style>";
        };
        style("Normal",22,-1,"1D312D");
        style("Translation",22,-1,"19594C");
        style("Title",40,-1,"174C41");
        style("Heading1",32,0,"174C41");
        style("Heading2",26,1,"7A4026");
        add(u"word/styles.xml"_s,styles+"</w:styles>");
        QByteArray body=xml+"<w:document xmlns:w=\""+word+"\"><w:body>";
        auto paragraph=[&](QByteArray text,const QByteArray &name,bool keep=false,bool next=false,const QByteArray &lang={}) {
            body+="<w:p><w:pPr><w:pStyle w:val=\""+name+"\"/>";
            if (keep) body+="<w:keepNext/>";
            if (next) body+="<w:pageBreakBefore/>";
            body+="</w:pPr><w:r>";
            if (!lang.isEmpty()) body+="<w:rPr><w:lang w:val=\""+lang+"\" w:eastAsia=\"zh-CN\"/></w:rPr>";
            body+="<w:t xml:space=\"preserve\">"+text.replace("\n","</w:t><w:br/><w:t xml:space=\"preserve\">")+
                  "</w:t></w:r></w:p>";
            if (body.size()>(92<<20)) throw uiTr("双语副本体积过大，请尝试导出 HTML。");
        };
        paragraph(title,"Title",true);
        paragraph(notice,"Normal",true);
        bool next=false;
        for (const auto &section:book.sections) {
            checkStop(stop);
            paragraph(plain(section.label),"Heading1",true,next);
            next=true;
            for (const auto &row:section.rows) {
                paragraph(plain(row.source),row.heading?"Heading2":"Normal",true,false,book.toEnglish?"zh-CN":"en-US");
                paragraph(plain(row.translation),"Translation",false,false,book.toEnglish?"en-US":"zh-CN");
            }
        }
        add(u"word/document.xml"_s,body+
            "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/></w:sectPr></w:body></w:document>");
    }
};
#endif
}

bool BilingualBook::available()
{
#ifdef MOREAD_BOOK_WRITER
    return true;
#else
    return false;
#endif
}

void BilingualBook::append(int number,const QString &label,const QString &source,const QString &translation,bool heading)
{
    if (number<0 || number>=5000 || (!sections.isEmpty() && sections.last().number>number) ||
        source.isEmpty() || translation.isEmpty()) throw uiTr("译文段落数量不一致，未保存");
    if ((length+=source.size()+translation.size())>(16<<20)) throw uiTr("双语副本体积过大，请尝试导出 HTML。");
    if (sections.isEmpty() || sections.last().number!=number) sections.append(Section{number,label,{}});
    sections.last().rows.append(Row{source,translation,heading});
}

QByteArray BilingualBook::encode(bool epub,const std::stop_token &stop) const
{
#ifdef MOREAD_BOOK_WRITER
    checkStop(stop);
    if (sections.isEmpty()) throw uiTr("没有可供研读的筛选正文");
    BookPackage package;
    if (epub) package.epub(*this,stop);
    else package.docx(*this,stop);
    package.zip.close();
    checkStop(stop);
    if (package.zip.status()!=QZipWriter::NoError || package.data.isEmpty()) throw uiTr("未能保存阅读副本");
    return std::move(package.data);
#else
    Q_UNUSED(epub)
    Q_UNUSED(stop)
    throw uiTr("当前构建仅支持双语 HTML。");
#endif
}
} // namespace mread
