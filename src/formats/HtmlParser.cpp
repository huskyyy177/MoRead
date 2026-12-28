#include "core/UiText.h"
#include "../core/BookData.h"
#include "../core/BookLoader.h"
#include "../core/LocalAssets.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>

namespace mread {

namespace {

QString findTitle(const QString &html)
{
    static const QRegularExpression re(QStringLiteral("<title[^>]*>(.*?)</title>"),
                                       QRegularExpression::CaseInsensitiveOption
                                           | QRegularExpression::DotMatchesEverythingOption);
    const auto m = re.match(html);
    return m.hasMatch() ? collapseWhitespace(decodeEntities(m.captured(1))) : QString();
}

QString findMeta(const QString &html, const QString &name)
{
    static const QRegularExpression re(
        QStringLiteral("<meta\\b[^>]*\\bname\\s*=\\s*[\"']%1[\"'][^>]*\\bcontent\\s*=\\s*[\"']([^\"']+)[\"'][^>]*>")
            .arg(QRegularExpression::escape(name)),
        QRegularExpression::CaseInsensitiveOption);
    auto m = re.match(html);
    if (!m.hasMatch()) {
        static const QRegularExpression re2(
            QStringLiteral("<meta\\b[^>]*\\bcontent\\s*=\\s*[\"']([^\"']+)[\"'][^>]*\\bname\\s*=\\s*[\"']%1[\"'][^>]*>")
                .arg(QRegularExpression::escape(name)),
            QRegularExpression::CaseInsensitiveOption);
        m = re2.match(html);
    }
    return m.hasMatch() ? collapseWhitespace(decodeEntities(m.captured(1))) : QString();
}

} // namespace

BookData parseHtml(const QString &path, const QString &assetFolder, CompanionData fetch)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw BookLoadError(uiTr("无法打开 HTML 文件"));
    if (f.size() > 100 * 1024 * 1024)
        throw BookLoadError(uiTr("HTML 文件过大"));
    const QString raw = decodeText(f.readAll());
    if (f.error() != QFileDevice::NoError)
        throw BookLoadError(uiTr("无法完整读取 HTML 文件"));

    BookData book;
    book.format = BookFormat::Html;
    book.sourcePath = path;
    book.title = findTitle(raw);
    if (book.title.isEmpty())
        book.title = QFileInfo(path).completeBaseName();
    book.author = findMeta(raw, QStringLiteral("author"));
    if (book.author.isEmpty())
        book.author = QStringLiteral("佚名");

    ResourcePool pool(book);
    LocalAssets assets(book, pool, assetFolder, std::move(fetch));
    HtmlConvertOptions opts;
    opts.localFile = true;
    opts.styleResolver = [&assets](const QString &href) { return assets.style(href); };
    opts.imageResolver = [&assets](const QString &href) { return assets.image(href); };
    opts.imageBytesSink = [&pool](const QByteArray &b) -> QString { return pool.addImage(b); };

    HtmlConvertResult res = convertXhtml(raw, opts);
    QString html;
    QString firstHeading = res.firstHeading;
    if (res.ok && !res.html.trimmed().isEmpty()) {
        html = res.html;
    } else {
        // Fallback: let QTextDocument parse malformed HTML, rewriting image paths first.
        QString body = raw;
        static const QRegularExpression headRe(
            QStringLiteral("<(script|style|head)[^>]*>.*?</\\1\\s*>"),
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        body.remove(headRe);
        static const QRegularExpression imgRe(
            QStringLiteral("<img\\b[^>]*\\bsrc\\s*=\\s*[\"']([^\"']+)[\"'][^>]*>"),
            QRegularExpression::CaseInsensitiveOption);
        QString rewritten;
        qsizetype last = 0;
        auto it = imgRe.globalMatch(body);
        while (it.hasNext()) {
            const auto m = it.next();
            rewritten += QStringView(body).mid(last, m.capturedStart() - last);
            const QString url = opts.imageResolver(decodeEntities(m.captured(1)));
            if (!url.isEmpty())
                rewritten += QStringLiteral("<img src=\"%1\" />").arg(url);
            last = m.capturedEnd();
        }
        rewritten += QStringView(body).mid(last);
        QTextDocument doc;
        doc.setHtml(rewritten);
        html = doc.toHtml();
        if (firstHeading.isEmpty()) {
            for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
                if (b.blockFormat().headingLevel() > 0) {
                    firstHeading = collapseWhitespace(b.text());
                    break;
                }
            }
        }
    }
    if (firstHeading.isEmpty())
        firstHeading = book.title;

    Chapter ch;
    ch.id = QStringLiteral("html-1");
    ch.title = firstHeading;
    ch.html = html;
    ch.rightToLeft = res.rightToLeft;
    ch.vertical = res.vertical;
    ch.verticalLtr = res.verticalLtr;
    ch.blockCount = res.ok ? res.blockCount : html.count(QStringLiteral("<p"));
    ch.anchorBlocks = res.anchors;
    ch.footnotes = res.footnotes;
    if (collapseWhitespace(stripHtml(html)).isEmpty() && !html.contains(QStringLiteral("<img")))
        throw BookLoadError(uiTr("HTML 文件中没有可显示的正文"));
    book.chapters.append(ch);
    addHeadingOutline(book);
    book.wordCount = estimateWordCount(stripHtml(html));
    return book;
}

} // namespace mread
