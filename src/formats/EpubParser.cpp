#include "core/UiText.h"
#include "PublicationStyles.h"
#include "../core/BookData.h"
#include "../core/FixedPage.h"
#include "../core/BookLoader.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"
#include "../core/ZipArchive.h"

#include <QBuffer>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
#include <QUrl>

namespace mread {

namespace {

QString xmlAttr(const QDomElement &el, const QString &name)
{
    if (el.hasAttribute(name))
        return el.attribute(name).trimmed();
    const QDomNamedNodeMap attrs = el.attributes();
    for (int i = 0; i < attrs.count(); ++i) {
        const QDomAttr a = attrs.item(i).toAttr();
        const QString n = a.name();
        const qsizetype colon = n.lastIndexOf(QLatin1Char(':'));
        const QString local = colon >= 0 ? n.mid(colon + 1) : n;
        if (local.compare(name, Qt::CaseInsensitive) == 0)
            return a.value().trimmed();
    }
    return QString();
}

bool parseXml(const QByteArray &bytes, QDomDocument &doc)
{
    const QString text = sanitizeXmlForDom(decodeText(bytes));
    if (!doc.setContent(text))
        return false;
    return !doc.documentElement().isNull();
}

QDomElement findFirstByLocal(const QDomElement &root, const QString &localName)
{
    if (localTagName(root.tagName()) == localName)
        return root;
    for (QDomNode n = root.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        QDomElement found = findFirstByLocal(n.toElement(), localName);
        if (!found.isNull())
            return found;
    }
    return QDomElement();
}

QString childText(const QDomElement &parent, const QString &localName)
{
    for (QDomNode n = parent.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        const QDomElement e = n.toElement();
        if (localTagName(e.tagName()) == localName)
            return collapseWhitespace(e.text());
    }
    return QString();
}

QString resolveHrefPath(const QDomElement &manifestItem)
{
    return xmlAttr(manifestItem, QStringLiteral("href"));
}

struct ManifestItem {
    QString id;
    QString href;
    QString fullPath;
    QString mediaType;
    QString properties;
    bool fixed = false;
    bool image = false;
};

struct TocRaw {
    QString title;
    QString href;
    int level = 0;
};

void parseNavOl(const QDomElement &ol, int level, const QList<ManifestItem> &items, QList<TocRaw> &out)
{
    if (out.size() > 4000)
        return;
    for (QDomNode n = ol.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        const QDomElement li = n.toElement();
        if (localTagName(li.tagName()) != QStringLiteral("li"))
            continue;
        QString title;
        QString href;
        QDomElement nestedOl;
        for (QDomNode c = li.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (!c.isElement())
                continue;
            const QDomElement ce = c.toElement();
            const QString ct = localTagName(ce.tagName());
            if (ct == QStringLiteral("a") && href.isEmpty()) {
                href = xmlAttr(ce, QStringLiteral("href"));
                title = collapseWhitespace(ce.text());
            } else if (ct == QStringLiteral("span") && title.isEmpty()) {
                title = collapseWhitespace(ce.text());
            } else if (ct == QStringLiteral("ol") && nestedOl.isNull()) {
                nestedOl = ce;
            }
        }
        if (!href.isEmpty() && !title.isEmpty())
            out.append({title, href, level});
        if (!nestedOl.isNull())
            parseNavOl(nestedOl, level + 1, items, out);
    }
}

void parseNcxNavPoints(const QDomElement &parent, int level, QList<TocRaw> &out)
{
    if (out.size() > 4000)
        return;
    for (QDomNode n = parent.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        const QDomElement np = n.toElement();
        if (localTagName(np.tagName()) != QStringLiteral("navpoint"))
            continue;
        QString title;
        QString href;
        for (QDomNode c = np.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (!c.isElement())
                continue;
            const QDomElement ce = c.toElement();
            const QString ct = localTagName(ce.tagName());
            if (ct == QStringLiteral("navlabel")) {
                title = childText(ce, QStringLiteral("text"));
            } else if (ct == QStringLiteral("content")) {
                href = xmlAttr(ce, QStringLiteral("src"));
            }
        }
        if (!href.isEmpty() && !title.isEmpty())
            out.append({title, href, level});
        parseNcxNavPoints(np, level + 1, out);
    }
}

QString rewriteHtmlImages(const QString &raw, const std::function<QString(const QString &)> &resolver)
{
    static const QRegularExpression imgRe(
        QStringLiteral("<img\\b[^>]*\\bsrc\\s*=\\s*[\"']([^\"']+)[\"'][^>]*>"),
        QRegularExpression::CaseInsensitiveOption);
    QString out;
    qsizetype last = 0;
    auto it = imgRe.globalMatch(raw);
    while (it.hasNext()) {
        const auto m = it.next();
        out += QStringView(raw).mid(last, m.capturedStart() - last);
        const QString url = resolver(m.captured(1));
        if (!url.isEmpty())
            out += QStringLiteral("<img src=\"%1\" />").arg(url);
        last = m.capturedEnd();
    }
    out += QStringView(raw).mid(last);
    return out;
}

QByteArray fallbackConvertHtml(const QString &raw, const HtmlConvertOptions &opts, QString *title, QString *firstHeading)
{
    static const QRegularExpression titleRe(QStringLiteral("<title[^>]*>(.*?)</title>"),
                                            QRegularExpression::CaseInsensitiveOption
                                                | QRegularExpression::DotMatchesEverythingOption);
    const auto tm = titleRe.match(raw);
    if (tm.hasMatch() && title)
        *title = collapseWhitespace(decodeEntities(tm.captured(1)));

    QString body = raw;
    static const QRegularExpression headRe(
        QStringLiteral("<(script|style|head)[^>]*>.*?</\\1\\s*>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    body.remove(headRe);
    body = rewriteHtmlImages(body, [&opts](const QString &src) {
        if (!opts.imageResolver)
            return QString();
        return opts.imageResolver(joinZipPath(opts.baseDir, src));
    });
    QTextDocument doc;
    doc.setHtml(body);
    if (firstHeading) {
        QTextBlock b = doc.begin();
        for (; b.isValid(); b = b.next()) {
            if (b.blockFormat().headingLevel() > 0) {
                *firstHeading = collapseWhitespace(b.text());
                break;
            }
        }
    }
    return doc.toHtml().toUtf8();
}

} // namespace

BookData parseEpub(const QString &path, ZipArchive *archive)
{
    ZipArchive local;
    ZipArchive &zip = archive ? *archive : local;
    QString err;
    if (archive ? !zip.isValid() : !zip.open(path, &err))
        throw BookLoadError(uiTr("EPUB 解析失败：%1").arg(err));

    // 1. container.xml -> OPF path
    QString opfPath;
    const QByteArray containerBytes = zip.read(QStringLiteral("META-INF/container.xml"));
    if (!containerBytes.isEmpty()) {
        QDomDocument container;
        if (parseXml(containerBytes, container)) {
            const QDomElement rootfiles = findFirstByLocal(container.documentElement(), QStringLiteral("rootfiles"));
            QDomElement rf = rootfiles.isNull() ? QDomElement() : findFirstByLocal(rootfiles, QStringLiteral("rootfile"));
            if (!rf.isNull())
                opfPath = cleanZipPath(xmlAttr(rf, QStringLiteral("full-path")));
        }
    }
    if (opfPath.isEmpty() || !zip.contains(opfPath)) {
        for (const QString &n : zip.names()) {
            if (n.endsWith(QStringLiteral(".opf"), Qt::CaseInsensitive)) {
                opfPath = n;
                break;
            }
        }
    }
    if (opfPath.isEmpty())
        throw BookLoadError(uiTr("EPUB 缺少 OPF 清单文件"));
    opfPath = cleanZipPath(opfPath);
    const QString opfDir = dirName(opfPath);

    QDomDocument opf;
    if (!parseXml(zip.read(opfPath), opf))
        throw BookLoadError(uiTr("EPUB 的 OPF 清单无法解析"));
    const QDomElement package = opf.documentElement();

    BookData book;
    book.format = BookFormat::Epub;
    book.sourcePath = path;

    // 2. Metadata / manifest / spine / guide
    QDomElement metadata;
    QDomElement manifestEl;
    QDomElement spineEl;
    QDomElement guideEl;
    for (QDomNode n = package.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        const QDomElement e = n.toElement();
        const QString tag = localTagName(e.tagName());
        if (tag == QStringLiteral("metadata"))
            metadata = e;
        else if (tag == QStringLiteral("manifest"))
            manifestEl = e;
        else if (tag == QStringLiteral("spine"))
            spineEl = e;
        else if (tag == QStringLiteral("guide"))
            guideEl = e;
    }

    bool prePaginated = false;
    QString coverMetaId;
    QStringList creators;
    if (!metadata.isNull()) {
        for (QDomNode n = metadata.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            const QString tag = localTagName(e.tagName());
            const QString text = collapseWhitespace(e.text());
            if (tag == QStringLiteral("title") && book.title.isEmpty()) {
                book.title = text;
            } else if (tag == QStringLiteral("creator") && !text.isEmpty()) {
                const QString role = xmlAttr(e, QStringLiteral("role"));
                if (role.isEmpty() || role.contains(QStringLiteral("aut"), Qt::CaseInsensitive)) {
                    if (!creators.contains(text))
                        creators.append(text);
                }
            } else if (tag == QStringLiteral("language") && book.language.isEmpty()) {
                book.language = text;
            } else if (tag == QStringLiteral("publisher") && book.publisher.isEmpty()) {
                book.publisher = text;
            } else if (tag == QStringLiteral("description") && book.description.isEmpty()) {
                book.description = htmlToPlainText(e.text()).left(600);
            } else if (tag == QStringLiteral("meta")) {
                const QString name = xmlAttr(e, QStringLiteral("name")).toLower();
                if ((xmlAttr(e, QStringLiteral("property")) == QStringLiteral("rendition:layout") && text == QStringLiteral("pre-paginated"))
                    || (name == QStringLiteral("fixed-layout") && xmlAttr(e, QStringLiteral("content")) == QStringLiteral("true")))
                    prePaginated = true;
                if (name == QStringLiteral("cover") && coverMetaId.isEmpty())
                    coverMetaId = xmlAttr(e, QStringLiteral("content"));
            }
        }
    }
    book.author = creators.join(QStringLiteral(" / "));

    QList<ManifestItem> items;
    QHash<QString, ManifestItem> itemById;
    if (!manifestEl.isNull()) {
        for (QDomNode n = manifestEl.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            if (localTagName(e.tagName()) != QStringLiteral("item"))
                continue;
            ManifestItem it;
            it.id = xmlAttr(e, QStringLiteral("id"));
            it.href = xmlAttr(e, QStringLiteral("href"));
            it.mediaType = xmlAttr(e, QStringLiteral("media-type")).toLower();
            it.properties = xmlAttr(e, QStringLiteral("properties")).toLower();
            it.fullPath = joinZipPath(opfDir, it.href);
            if (it.id.isEmpty() || it.href.isEmpty())
                continue;
            // OPF may also declare remote resources. Check local entries
            // against the directory already loaded, without reading bodies.
            const QUrl reference(it.href);
            if (reference.isRelative() && reference.authority().isEmpty() && !zip.contains(it.fullPath))
                book.missingLocalAssets = true;
            items.append(it);
            if (!it.mediaType.isEmpty()) book.publicationMediaTypes.insert(it.fullPath, it.mediaType);
            itemById.insert(it.id, it);
        }
    }
    if (items.isEmpty())
        throw BookLoadError(uiTr("EPUB 清单为空"));

    // Stylesheets are resolved relative to their own archive paths. Share
    // expanded sheets between chapters without leaking unrelated styles.
    ResourcePool pool(book);
    PublicationStyles styles(zip, book);
    HtmlConvertOptions baseOpts;
    baseOpts.styleResolver = [&styles](const QString &path) { return styles.file(path); };
    baseOpts.inlineStyles = [&styles](const QString &css, const QString &base) { return styles.expand(css, base); };
    baseOpts.imageResolver = [&zip, &pool](const QString &resolved) -> QString {
        const QByteArray bytes = zip.read(resolved);
        if (bytes.isEmpty())
            return QString();
        return pool.addImage(bytes);
    };
    baseOpts.imageBytesSink = [&pool](const QByteArray &bytes) -> QString { return pool.addImage(bytes); };

    // 3. Spine -> chapters
    QList<ManifestItem> spineItems;
    QString ncxId;
    QList<ManifestItem> nonLinear;
    if (!spineEl.isNull()) {
        ncxId = xmlAttr(spineEl, QStringLiteral("toc"));
        book.rightToLeft = xmlAttr(spineEl, QStringLiteral("page-progression-direction")) == QStringLiteral("rtl");
        for (QDomNode n = spineEl.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            if (localTagName(e.tagName()) != QStringLiteral("itemref"))
                continue;
            const QString idref = xmlAttr(e, QStringLiteral("idref"));
            auto it = itemById.value(idref);
            if (it.id.isEmpty() || !zip.contains(it.fullPath))
                continue;
            const bool isHtml = it.mediaType.contains(QStringLiteral("html")) || it.mediaType.contains(QStringLiteral("xml"))
                                || it.fullPath.endsWith(QStringLiteral(".xhtml"), Qt::CaseInsensitive)
                                || it.fullPath.endsWith(QStringLiteral(".html"), Qt::CaseInsensitive)
                                || it.fullPath.endsWith(QStringLiteral(".htm"), Qt::CaseInsensitive)
                                || it.fullPath.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive);
            it.image = it.mediaType.startsWith(u"image/") && !isHtml;
            if (!isHtml && !it.image) continue;
            const auto props = xmlAttr(e, QStringLiteral("properties")).simplified().split(QLatin1Char(' '));
            it.fixed = (prePaginated || it.image || it.mediaType == u"image/svg+xml"
                        || props.contains(QStringLiteral("rendition:layout-pre-paginated")))
                       && !props.contains(QStringLiteral("rendition:layout-reflowable"));
            const bool linear = xmlAttr(e, QStringLiteral("linear")).compare(QStringLiteral("no"), Qt::CaseInsensitive) != 0;
            if (linear)
                spineItems.append(it);
            else
                nonLinear.append(it);
        }
    }
    if (spineItems.isEmpty())
        spineItems = nonLinear;
    if (spineItems.isEmpty()) {
        for (auto it : std::as_const(items)) {
            it.fixed = prePaginated;
            if (it.mediaType.contains(QStringLiteral("html")) || it.mediaType.contains(QStringLiteral("xml")))
                spineItems.append(it);
        }
    }
    if (spineItems.isEmpty())
        throw BookLoadError(uiTr("EPUB 中没有可显示的章节"));

    // An all-fixed spine uses a paged document. A mixed spine instead keeps
    // the viewport and drawing nodes alongside each fixed chapter's text.
    prePaginated = std::all_of(spineItems.cbegin(), spineItems.cend(), [](const auto &item) { return item.fixed; });
    QSet<QString> coverDocuments;
    for (auto ref = guideEl.firstChildElement(); !ref.isNull(); ref = ref.nextSiblingElement()) {
        if (localTagName(ref.tagName()) == u"reference" && xmlAttr(ref, QStringLiteral("type")).toLower() == u"cover")
            coverDocuments.insert(joinZipPath(opfDir, xmlAttr(ref, QStringLiteral("href")).section(QLatin1Char('#'), 0, 0)));
    }
    QHash<QString, int> chapterByPath;
    QHash<int, bool> chapterHasTocTitle;
    int wordEstimate = 0;
    for (int si = 0; si < spineItems.size(); ++si) {
        const ManifestItem &it = spineItems.at(si);
        if (it.image) {
            const auto url = baseOpts.imageResolver(it.fullPath);
            if (url.isEmpty()) continue;
            const auto image = QImage::fromData(book.resources.value(url.section(QLatin1Char('/'), -1)));
            if (image.isNull()) continue;
            Chapter ch;
            ch.id = it.fullPath;
            ch.publisherFixed = it.fixed;
            ch.title = uiTr("第 %1 页").arg(si + 1);
            ch.html = QStringLiteral("<p><img src=\"%1\"/></p>").arg(url);
            ch.blockCount = 1;
            chapterByPath.insert(it.fullPath.toLower(), int(book.chapters.size()));
            if (it.fixed) {
                FixedPage page;
                page.viewport = image.size();
                FixedNode node;
                node.image = url;
                node.rect = QRectF(QPointF(), page.viewport);
                page.items.append(node);
                if (prePaginated) book.fixedPages.append(page);
                else ch.plate = QSharedPointer<FixedPage>::create(std::move(page));
            }
            book.chapters.append(ch);
            continue;
        }
        const QString raw = decodeText(zip.read(it.fullPath));
        if (raw.trimmed().isEmpty())
            continue;

        HtmlConvertOptions opts = baseOpts;
        opts.baseDir = dirName(it.fullPath);
        HtmlConvertResult res = convertXhtml(raw, opts);
        FixedPage fixed;
        if (it.fixed) fixed = layoutFixedPage(raw, opts);
        Chapter ch;
        ch.id = it.fullPath;
        ch.publisherFixed = it.fixed;
        if ((res.ok && !res.html.trimmed().isEmpty()) || !fixed.items.isEmpty()) {
            ch.html = res.html;
            ch.rightToLeft = res.rightToLeft;
            ch.vertical = res.vertical;
            ch.verticalLtr = res.verticalLtr;
            ch.anchorBlocks = res.anchors;
            ch.footnotes = res.footnotes;
            ch.blockCount = res.blockCount;
            ch.title = res.firstHeading.isEmpty() ? uiTr("第 %1 章").arg(si + 1) : res.firstHeading;
            wordEstimate += estimateWordCount(stripHtml(res.html));
        } else {
            // Fallback for malformed XHTML.
            QString title;
            QString firstHeading;
            const QByteArray htmlBytes = fallbackConvertHtml(raw, opts, &title, &firstHeading);
            const QString html = QString::fromUtf8(htmlBytes);
            if (!stripHtml(html).trimmed().isEmpty() || html.contains(QStringLiteral("<img"))) {
                ch.html = html;
                ch.title = !firstHeading.isEmpty() ? firstHeading : (title.isEmpty() ? uiTr("第 %1 章").arg(si + 1) : title);
                wordEstimate += estimateWordCount(stripHtml(html));
            } else {
                continue;
            }
        }
        const int chapterIndex = book.chapters.size();
        // A first illustration can contain the entire opening chapter.
        // Only omit a cover explicitly marked by the publication.
        if (!prePaginated && (coverDocuments.contains(it.fullPath) || it.id == coverMetaId || it.properties.contains(QStringLiteral("cover-image")))
            && chapterIndex == 0 && spineItems.size() > 1 && collapseWhitespace(stripHtml(ch.html)).isEmpty()
            && !ch.html.contains(QStringLiteral("mread-inline:/"))
            && ch.html.contains(QStringLiteral("<img")))
            continue;
        if (prePaginated) book.fixedPages.append(fixed);
        else if (it.fixed && !fixed.viewport.isEmpty() && !fixed.items.isEmpty()) {
            if (stripHtml(ch.html).trimmed().isEmpty()) {
                // SVG captions can be absent from the ordinary HTML import.
                for (const auto &node : fixed.items) if (!node.html.isEmpty()) ch.html += node.html;
            }
            ch.plate = QSharedPointer<FixedPage>::create(std::move(fixed));
        }
        book.chapters.append(ch);
        chapterByPath.insert(it.fullPath.toLower(), chapterIndex);
    }
    if (book.chapters.isEmpty())
        throw BookLoadError(uiTr("EPUB 中没有找到可读内容"));

    if (prePaginated && std::all_of(book.fixedPages.cbegin(), book.fixedPages.cend(),
                                    [](const FixedPage &p) { return !p.viewport.isEmpty() && !p.items.isEmpty(); }))
        book.fixedLayout = true;
    else book.fixedPages.clear();

    // 4. Cover extraction
    auto readImage = [&zip, &pool](const QString &p) -> QByteArray {
        const QByteArray raw = zip.read(p);
        if (raw.isEmpty())
            return QByteArray();
        return ResourcePool::normalizeImage(raw, 1400);
    };
    QString coverPath;
    for (const ManifestItem &it : std::as_const(items)) {
        if (it.properties.split(QLatin1Char(' ')).contains(QStringLiteral("cover-image"))) {
            coverPath = it.fullPath;
            break;
        }
    }
    if (coverPath.isEmpty() && !coverMetaId.isEmpty()) {
        const ManifestItem it = itemById.value(coverMetaId);
        if (!it.fullPath.isEmpty())
            coverPath = it.fullPath;
    }
    if (coverPath.isEmpty() && !guideEl.isNull()) {
        for (QDomNode n = guideEl.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement ref = n.toElement();
            if (localTagName(ref.tagName()) != QStringLiteral("reference"))
                continue;
            if (xmlAttr(ref, QStringLiteral("type")).compare(QStringLiteral("cover"), Qt::CaseInsensitive) != 0)
                continue;
            const QString href = joinZipPath(opfDir, xmlAttr(ref, QStringLiteral("href")));
            const QString lower = href.toLower();
            if (lower.endsWith(QStringLiteral(".jpg")) || lower.endsWith(QStringLiteral(".jpeg"))
                || lower.endsWith(QStringLiteral(".png")) || lower.endsWith(QStringLiteral(".gif"))
                || lower.endsWith(QStringLiteral(".webp")) || lower.endsWith(QStringLiteral(".svg"))) {
                coverPath = href;
            } else {
                const QString coverDoc = decodeText(zip.read(href));
                static const QRegularExpression coverImgRe(
                    QStringLiteral("<(?:img|image)\\b[^>]*(?:src|href)\\s*=\\s*[\"']([^\"']+)[\"']"),
                    QRegularExpression::CaseInsensitiveOption);
                const auto m = coverImgRe.match(coverDoc);
                if (m.hasMatch())
                    coverPath = joinZipPath(dirName(href), m.captured(1));
            }
            break;
        }
    }
    if (coverPath.isEmpty() || !zip.contains(coverPath)) {
        // Heuristic: prefer images whose id/path contains "cover".
        QString fallback;
        for (const ManifestItem &it : std::as_const(items)) {
            const bool isImage = it.mediaType.startsWith(QStringLiteral("image/"))
                                 || it.fullPath.endsWith(QStringLiteral(".jpg"), Qt::CaseInsensitive)
                                 || it.fullPath.endsWith(QStringLiteral(".jpeg"), Qt::CaseInsensitive)
                                 || it.fullPath.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive);
            if (!isImage || !zip.contains(it.fullPath))
                continue;
            if (it.fullPath.toLower().contains(QStringLiteral("cover"))
                || it.id.toLower().contains(QStringLiteral("cover"))) {
                coverPath = it.fullPath;
                break;
            }
            if (fallback.isEmpty() && zip.entrySize(it.fullPath) > 4000)
                fallback = it.fullPath;
        }
        if (coverPath.isEmpty())
            coverPath = fallback;
    }
    if (!coverPath.isEmpty())
        book.cover = readImage(coverPath);

    // 5. Table of contents
    QList<TocRaw> rawToc;
    const ManifestItem *navItem = nullptr;
    for (const ManifestItem &it : std::as_const(items)) {
        if (it.properties.split(QLatin1Char(' ')).contains(QStringLiteral("nav"))) {
            navItem = &it;
            break;
        }
    }

    if (navItem) {
        const QString raw = decodeText(zip.read(navItem->fullPath));
        QDomDocument navDoc;
        if (parseXml(raw.toUtf8(), navDoc)) {
            QDomElement navEl;
            const QDomNodeList navs = navDoc.elementsByTagName(QStringLiteral("nav"));
            for (int i = 0; i < navs.count(); ++i) {
                const QDomElement n = navs.at(i).toElement();
                const QString type = xmlAttr(n, QStringLiteral("type")).toLower();
                if (type.split(QLatin1Char(' ')).contains(QStringLiteral("toc"))) {
                    navEl = n;
                    break;
                }
                if (navEl.isNull())
                    navEl = n;
            }
            if (!navEl.isNull()) {
                QDomElement ol;
                for (QDomNode c = navEl.firstChild(); !c.isNull(); c = c.nextSibling()) {
                    if (c.isElement() && localTagName(c.toElement().tagName()) == QStringLiteral("ol")) {
                        ol = c.toElement();
                        break;
                    }
                }
                if (!ol.isNull()) {
                    parseNavOl(ol, 0, items, rawToc);
                    // Nav hrefs are relative to the nav document.
                    const QString navDir = dirName(navItem->fullPath);
                    for (TocRaw &t : rawToc) {
                        const qsizetype hash = t.href.indexOf(QLatin1Char('#'));
                        QString pathPart = hash >= 0 ? t.href.left(hash) : t.href;
                        if (!pathPart.isEmpty())
                            t.href = joinZipPath(navDir, pathPart) + (hash >= 0 ? t.href.mid(hash) : QString());
                    }
                }
            }
        }
    }

    if (rawToc.isEmpty()) {
        const ManifestItem *ncxItem = nullptr;
        if (!ncxId.isEmpty() && itemById.contains(ncxId))
            ncxItem = &itemById[ncxId];
        if (!ncxItem) {
            for (const ManifestItem &it : std::as_const(items)) {
                if (it.mediaType == QStringLiteral("application/x-dtbncx+xml")
                    || it.fullPath.endsWith(QStringLiteral(".ncx"), Qt::CaseInsensitive)) {
                    ncxItem = &it;
                    break;
                }
            }
        }
        if (ncxItem) {
            QDomDocument ncxDoc;
            if (parseXml(zip.read(ncxItem->fullPath), ncxDoc)) {
                QDomElement navMap = findFirstByLocal(ncxDoc.documentElement(), QStringLiteral("navmap"));
                if (!navMap.isNull()) {
                    parseNcxNavPoints(navMap, 0, rawToc);
                    const QString ncxDir = dirName(ncxItem->fullPath);
                    for (TocRaw &t : rawToc) {
                        const qsizetype hash = t.href.indexOf(QLatin1Char('#'));
                        const QString pathPart = hash >= 0 ? t.href.left(hash) : t.href;
                        if (!pathPart.isEmpty())
                            t.href = joinZipPath(ncxDir, pathPart) + (hash >= 0 ? t.href.mid(hash) : QString());
                    }
                }
            }
        }
    }

    auto resolveChapter = [&chapterByPath](const QString &resolvedPath) -> int {
        const QString key = cleanZipPath(resolvedPath).toLower();
        auto it = chapterByPath.constFind(key);
        if (it != chapterByPath.constEnd())
            return it.value();
        // Fallback: match by file name.
        const QString base = baseName(key);
        for (auto c = chapterByPath.constBegin(); c != chapterByPath.constEnd(); ++c) {
            if (baseName(c.key()) == base)
                return c.value();
        }
        return -1;
    };

    for (const TocRaw &t : std::as_const(rawToc)) {
        if (book.toc.size() >= 4000)
            break;
        const qsizetype hash = t.href.indexOf(QLatin1Char('#'));
        const QString pathPart = hash >= 0 ? t.href.left(hash) : t.href;
        const QString anchor = hash >= 0 ? percentDecode(t.href.mid(hash + 1)) : QString();
        const int ch = resolveChapter(pathPart);
        if (ch < 0)
            continue;
        TocEntry e;
        e.title = t.title;
        e.level = qBound(0, t.level, 8);
        e.chapter = ch;
        e.anchor = anchor;
        book.toc.append(e);
        if (!chapterHasTocTitle.value(ch, false)) {
            book.chapters[ch].title = t.title;
            chapterHasTocTitle.insert(ch, true);
        }
    }
    if (book.toc.isEmpty()) {
        for (int i = 0; i < book.chapters.size(); ++i) {
            TocEntry e;
            e.title = book.chapters.at(i).title;
            e.level = 0;
            e.chapter = i;
            book.toc.append(e);
        }
    }

    book.wordCount = wordEstimate;
    return book;
}

} // namespace mread
