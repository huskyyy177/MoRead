#include "core/UiText.h"
#include "../core/BookData.h"
#include "../core/LocalAssets.h"
#include "../core/MarkdownConverter.h"
#include "../core/TextUtils.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace mread {

BookData parseMarkdownBook(const QString &path, const QString &assetFolder, CompanionData fetch)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw BookLoadError(uiTr("无法打开 Markdown 文件"));
    if (f.size() > 80 * 1024 * 1024)
        throw BookLoadError(uiTr("Markdown 文件过大"));
    const QString raw = decodeText(f.readAll());
    if (f.error() != QFileDevice::NoError)
        throw BookLoadError(uiTr("无法完整读取 Markdown 文件"));
    if (raw.trimmed().isEmpty())
        throw BookLoadError(uiTr("Markdown 文件内容为空"));

    BookData book;
    book.format = BookFormat::Markdown;
    book.sourcePath = path;
    ResourcePool pool(book);
    LocalAssets assets(book, pool, assetFolder, std::move(fetch));
    MarkdownOptions opts;
    opts.imageResolver = [&assets](const QString &src) { return assets.image(src); };
    opts.imageBytesSink = [&pool](const QByteArray &b) -> QString { return pool.addImage(b); };

    const MarkdownResult md = convertMarkdown(raw, opts);
    if (md.chapters.isEmpty())
        throw BookLoadError(uiTr("Markdown 文件中没有正文"));

    book.title = md.title.trimmed().isEmpty() ? QFileInfo(path).completeBaseName() : md.title.trimmed();
    book.author = md.author.trimmed().isEmpty() ? QStringLiteral("佚名") : md.author.trimmed();
    int idx = 0;
    for (const MarkdownChapter &mc : md.chapters) {
        Chapter ch;
        ch.id = QStringLiteral("md-%1").arg(++idx);
        ch.title = mc.title;
        ch.html = mc.html;
        ch.blockCount = mc.blockCount;
        book.chapters.append(ch);
    }
    addHeadingOutline(book);
    book.wordCount = md.wordCount;
    return book;
}

} // namespace mread
