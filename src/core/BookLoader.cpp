#include "core/UiText.h"
#include "BookLoader.h"
#include "ReadBookSession.h"
#include "TextUtils.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include "PdfReadSession.h"
#include <QSizeF>

namespace mread {

BookFormat BookLoader::detectFormat(const QString &path, const QByteArray &head)
{
    const QFileInfo fi(path);
    BookFormat fmt = formatFromExtension(fi.suffix());
    if (fmt != BookFormat::Unknown)
        return fmt;

    // Sniff by content.
    QByteArray probe = head;
    if (probe.isEmpty()) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
            probe = f.read(2048);
    }
    if (probe.startsWith("%PDF-"))
        return BookFormat::Pdf;
    if (probe.startsWith("AT&TFORM")) return BookFormat::Djvu;
    if (probe.startsWith("ITSF")) return BookFormat::Chm;
    if (probe.startsWith("CONT")) return BookFormat::Kfx;
    if (probe.startsWith("PK\x03\x04")) {
        if (probe.contains("word/document.xml") || probe.contains("word/"))
            return BookFormat::Docx;
        return BookFormat::Epub;
    }
    if (probe.size() > 100) {
        const QByteArray mid = probe.mid(60, 8);
        if (mid == "BOOKMOBI" || mid == "TEXtREAd")
            return BookFormat::Mobi;
    }
    const QByteArray lower = probe.toLower();
    if (lower.contains("<fictionbook"))
        return BookFormat::Fb2;
    if (lower.contains("<html") || lower.contains("<!doctype html"))
        return BookFormat::Html;
    return BookFormat::Unknown;
}

QByteArray BookLoader::renderPdfCoverData(const QString &path, int maxWidth)
{
    PdfReadSession pdf;
    const auto err = pdf.load(path,{},{},false);
    if (err != QPdfDocument::Error::None || pdf.pageCount() <= 0)
        return QByteArray();
    const QSizeF pt = pdf.pagePointSize(0);
    if (pt.isEmpty())
        return QByteArray();
    const QSize target = pt.scaled(maxWidth, maxWidth * 3, Qt::KeepAspectRatio).toSize();
    if (target.isEmpty())
        return QByteArray();
    const QImage img = pdf.render(0, target);
    if (img.isNull())
        return QByteArray();
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

BookData BookLoader::load(const QString &path, const QString &password, const QString &assetFolder, bool allowFonts)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile())
        throw BookLoadError(uiTr("找不到文件：%1").arg(path));
    if (fi.size() == 0)
        throw BookLoadError(uiTr("文件为空：%1").arg(fi.fileName()));
    // Defensive limit: refuse absurdly large inputs instead of exhausting memory.
    if (fi.size() > 2LL * 1024 * 1024 * 1024)
        throw BookLoadError(uiTr("文件超过 2 GB，暂时无法打开：%1").arg(fi.fileName()));

    BookFormat fmt = BookLoader::detectFormat(path);
    BookData book;
#ifdef MOREAD_READER_SANDBOX
    if (fmt != BookFormat::Unknown && fmt != BookFormat::Pdf && !path.startsWith(u":/")) {
        book = loadIsolatedBook(path, fmt, password, assetFolder, allowFonts);
    } else
#endif
    switch (fmt) {
    case BookFormat::Epub:
        book = parseEpub(path);
        break;
    case BookFormat::Txt:
        book = parseTxt(path);
        break;
    case BookFormat::Fb2:
        book = parseFb2(path);
        break;
    case BookFormat::Html:
        book = parseHtml(path, assetFolder);
        break;
    case BookFormat::Markdown:
        book = parseMarkdownBook(path, assetFolder);
        break;
    case BookFormat::Docx:
        book = parseDocx(path);
        break;
    case BookFormat::Mobi:
    case BookFormat::Azw3:
        book = parseMobi(path);
        book.format = fmt;
        break;
    case BookFormat::Cbz:
        book = password.isEmpty() ? parseCbz(path) : parseComicArchive(path, fmt, password);
        break;
    case BookFormat::Cbr:
    case BookFormat::Cb7:
        book = parseComicArchive(path, fmt, password);
        break;
    case BookFormat::Djvu:
        book = parseDjvu(path);
        break;
    case BookFormat::Chm:
        book = parseChm(path);
        break;
    case BookFormat::Xps:
        book = parseXps(path);
        break;
    case BookFormat::Kfx:
        book = parseKfx(path);
        break;
    case BookFormat::Pdf: {
        book.format = BookFormat::Pdf;
        book.fixedLayout = true;
        book.isPdf = true;
        book.sourcePath = path;
        PdfReadSession pdf;
        const auto err = pdf.load(path,{},{},false);
        book.isolated = pdf.isolated();
        // A locked document is still importable. Metadata and page access
        // become available in the reader once the user supplies the password.
        book.recipientPdf = PdfReadSession::requiresRecipient(path, err);
        if (err == QPdfDocument::Error::IncorrectPassword || book.recipientPdf) {
            book.title = fi.completeBaseName();
            book.author = QStringLiteral("未知作者");
            break;
        }
        if (err == QPdfDocument::Error::UnsupportedSecurityScheme)
            throw BookLoadError(uiTr("此 PDF 的加密方式暂不受支持"));
        if (err != QPdfDocument::Error::None && !pdf.nativeError().isEmpty()) throw BookLoadError(pdf.nativeError());
        if (err != QPdfDocument::Error::None)
            throw BookLoadError(uiTr("无法读取 PDF 文件，请检查文件是否完整"));
        if (pdf.pageCount() <= 0)
            throw BookLoadError(uiTr("PDF 文件没有可显示的页面"));
        book.pdfPageCount = pdf.pageCount();
        book.title = pdf.metaData(QPdfDocument::MetaDataField::Title).toString().trimmed();
        if (book.title.isEmpty())
            book.title = fi.completeBaseName();
        book.author = pdf.metaData(QPdfDocument::MetaDataField::Author).toString().trimmed();
        if (book.author.isEmpty())
            book.author = QStringLiteral("未知作者");
        book.description = pdf.metaData(QPdfDocument::MetaDataField::Subject).toString().trimmed();
        break;
    }
    case BookFormat::Unknown:
    default:
        throw BookLoadError(
            uiTr("暂不支持该文件格式：%1").arg(fi.suffix().isEmpty() ? fi.fileName() : fi.suffix()));
    }

    book.sourcePath = path;
    if (book.title.trimmed().isEmpty())
        book.title = fi.completeBaseName();
    if (book.author.trimmed().isEmpty())
        book.author = QStringLiteral("佚名");
    if (book.format == BookFormat::Unknown)
        book.format = fmt;
    if (!book.fixedLayout && book.chapters.isEmpty())
        throw BookLoadError(uiTr("没有找到可显示的正文内容"));
    return book;
}

} // namespace mread
