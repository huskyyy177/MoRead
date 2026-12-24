#include "../core/BookData.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"

#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <functional>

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

QDomElement directChild(const QDomElement &el, const QString &name)
{
    for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (n.isElement() && localTagName(n.toElement().tagName()) == name)
            return n.toElement();
    }
    return QDomElement();
}

QList<QDomElement> directChildren(const QDomElement &el, const QString &name)
{
    QList<QDomElement> out;
    for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (n.isElement() && localTagName(n.toElement().tagName()) == name)
            out.append(n.toElement());
    }
    return out;
}

QString collapse(const QString &raw)
{
    static const QRegularExpression re(QStringLiteral("\\s+"));
    QString s = raw;
    s.replace(re, QStringLiteral(" "));
    return s.trimmed();
}

QString plainText(const QDomNode &node)
{
    if (node.isText() || node.isCDATASection())
        return node.nodeValue();
    if (!node.isElement())
        return QString();
    QString out;
    for (QDomNode c = node.firstChild(); !c.isNull(); c = c.nextSibling())
        out += plainText(c);
    const QString tag = localTagName(node.toElement().tagName());
    if (tag == QStringLiteral("p") || tag == QStringLiteral("v") || tag == QStringLiteral("subtitle")
        || tag == QStringLiteral("text-author"))
        out += QLatin1Char(' ');
    return out;
}

QString titleText(const QDomElement &titleEl)
{
    QStringList parts;
    for (QDomNode n = titleEl.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (!n.isElement())
            continue;
        const QDomElement e = n.toElement();
        const QString tag = localTagName(e.tagName());
        if (tag == QStringLiteral("p") || tag == QStringLiteral("v")) {
            const QString t = collapse(plainText(e));
            if (!t.isEmpty())
                parts.append(t);
        }
    }
    if (parts.isEmpty())
        return collapse(plainText(titleEl));
    return parts.join(QStringLiteral(" · "));
}

struct Fmt {
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool code = false;
    bool sup = false;
    bool sub = false;
};

class SectionRenderer
{
public:
    SectionRenderer(ResourcePool &pool, const QHash<QString, QString> &images)
        : m_pool(pool), m_images(images)
    {
    }

    struct Output {
        QString html;
        int blocks = 0;
    };

    Output render(const QDomElement &section, const QString &anchorId)
    {
        m_html.clear();
        m_blocks = 0;
        if (!anchorId.isEmpty())
            m_pendingAnchors.append(anchorId);
        renderBlocks(section, QString());
        Output out;
        out.html = m_html.trimmed();
        out.blocks = m_blocks;
        return out;
    }

private:
    ResourcePool &m_pool;
    const QHash<QString, QString> &m_images;
    QString m_html;
    int m_blocks = 0;
    QStringList m_pendingAnchors;

    void emitBlock(const QString &tag, const QString &style, const QString &content)
    {
        const bool emptyText = collapse(decodeEntities(QString(content).remove(QRegularExpression(QStringLiteral("<[^>]*>"))))).isEmpty()
                               && !content.contains(QStringLiteral("<img")) && !content.contains(QStringLiteral("<table"));
        if (emptyText)
            return;
        m_html += QLatin1Char('<') + tag + style + QLatin1Char('>') + content + QStringLiteral("</") + tag + QStringLiteral(">\n");
        ++m_blocks;
        m_pendingAnchors.clear();
    }

    void emitP(const QString &content, const QString &extraStyle = QString(), bool center = false)
    {
        QString style = extraStyle;
        if (center) {
            if (!style.isEmpty())
                style += QLatin1Char(';');
            style += QStringLiteral("text-align:center");
        }
        emitBlock(QStringLiteral("p"), style.isEmpty() ? QString() : QStringLiteral(" style=\"%1\"").arg(style), content);
    }

    QString imageUrl(const QDomElement &img)
    {
        QString href = xmlAttr(img, QStringLiteral("href"));
        if (href.startsWith(QLatin1Char('#')))
            href.remove(0, 1);
        return m_images.value(href);
    }

    QString renderInline(const QDomNode &node, Fmt fmt)
    {
        if (node.isText() || node.isCDATASection())
            return escapeHtml(collapse(node.nodeValue()));
        if (!node.isElement())
            return QString();
        const QDomElement el = node.toElement();
        const QString tag = localTagName(el.tagName());
        if (tag == QStringLiteral("image")) {
            const QString url = imageUrl(el);
            return url.isEmpty() ? QString() : QStringLiteral("<img src=\"%1\" />").arg(url);
        }
        if (tag == QStringLiteral("br")) {
            return QStringLiteral("<br/>");
        }
        if (tag == QStringLiteral("strong") || tag == QStringLiteral("b"))
            fmt.bold = true;
        else if (tag == QStringLiteral("emphasis") || tag == QStringLiteral("i") || tag == QStringLiteral("em"))
            fmt.italic = true;
        else if (tag == QStringLiteral("strikethrough") || tag == QStringLiteral("s"))
            fmt.strike = true;
        else if (tag == QStringLiteral("u"))
            fmt.underline = true;
        else if (tag == QStringLiteral("code"))
            fmt.code = true;
        else if (tag == QStringLiteral("sup"))
            fmt.sup = true;
        else if (tag == QStringLiteral("sub"))
            fmt.sub = true;

        QString inner;
        for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling())
            inner += renderInline(c, fmt);

        const QString t = collapse(inner);
        if (t.isEmpty())
            return QString();
        QString open, close;
        if (fmt.bold) {
            open += QStringLiteral("<b>");
            close.prepend(QStringLiteral("</b>"));
        }
        if (fmt.italic) {
            open += QStringLiteral("<i>");
            close.prepend(QStringLiteral("</i>"));
        }
        if (fmt.underline) {
            open += QStringLiteral("<u>");
            close.prepend(QStringLiteral("</u>"));
        }
        if (fmt.strike) {
            open += QStringLiteral("<s>");
            close.prepend(QStringLiteral("</s>"));
        }
        if (fmt.code) {
            open += QStringLiteral("<code>");
            close.prepend(QStringLiteral("</code>"));
        }
        if (fmt.sup) {
            open += QStringLiteral("<sup>");
            close.prepend(QStringLiteral("</sup>"));
        }
        if (fmt.sub) {
            open += QStringLiteral("<sub>");
            close.prepend(QStringLiteral("</sub>"));
        }
        return open + inner + close;
    }

    void emitTableCell(QDomElement &cell, bool header, QString &tableOut)
    {
        QStringList parts;
        for (QDomNode c = cell.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (c.isElement()) {
                const QString ct = localTagName(c.toElement().tagName());
                if (ct == QStringLiteral("p") || ct == QStringLiteral("v")) {
                    parts.append(collapse(renderInline(c, Fmt())));
                    continue;
                }
            }
            const QString inlineHtml = collapse(renderInline(c, Fmt()));
            if (!inlineHtml.isEmpty())
                parts.append(inlineHtml);
        }
        QString content = parts.join(QStringLiteral("<br/>"));
        while (content.endsWith(QStringLiteral("<br/>")))
            content.chop(5);
        if (content.isEmpty())
            content = QStringLiteral("&nbsp;");
        Fmt hf;
        hf.bold = header;
        if (header)
            content = QStringLiteral("<b>") + content + QStringLiteral("</b>");
        const int colspan = xmlAttr(cell, QStringLiteral("colspan")).toInt();
        const int rowspan = xmlAttr(cell, QStringLiteral("rowspan")).toInt();
        const QString tag = header ? QStringLiteral("th") : QStringLiteral("td");
        tableOut += QLatin1Char('<') + tag;
        if (colspan > 1)
            tableOut += QStringLiteral(" colspan=\"%1\"").arg(colspan);
        if (rowspan > 1)
            tableOut += QStringLiteral(" rowspan=\"%1\"").arg(rowspan);
        tableOut += QLatin1Char('>') + content + QStringLiteral("</") + tag + QLatin1Char('>');
        ++m_blocks;
    }

    void renderTable(const QDomElement &table)
    {
        QString out = QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"6\">\n");
        for (QDomNode r = table.firstChild(); !r.isNull(); r = r.nextSibling()) {
            if (!r.isElement() || localTagName(r.toElement().tagName()) != QStringLiteral("tr"))
                continue;
            out += QStringLiteral("<tr>");
            for (QDomNode c = r.firstChild(); !c.isNull(); c = c.nextSibling()) {
                if (!c.isElement())
                    continue;
                const QString ct = localTagName(c.toElement().tagName());
                if (ct == QStringLiteral("td") || ct == QStringLiteral("th")) {
                    QDomElement cell = c.toElement();
                    emitTableCell(cell, ct == QStringLiteral("th"), out);
                }
            }
            out += QStringLiteral("</tr>\n");
        }
        out += QStringLiteral("</table>\n");
        m_html += out;
        m_pendingAnchors.clear();
    }

    void renderPoem(const QDomElement &poem)
    {
        for (QDomNode n = poem.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            const QString tag = localTagName(e.tagName());
            if (tag == QStringLiteral("stanza")) {
                for (QDomNode v = e.firstChild(); !v.isNull(); v = v.nextSibling()) {
                    if (!v.isElement())
                        continue;
                    const QDomElement ve = v.toElement();
                    const QString vt = localTagName(ve.tagName());
                    if (vt == QStringLiteral("v")) {
                        emitP(QStringLiteral("<i>") + renderInline(ve, Fmt()) + QStringLiteral("</i>"),
                              QStringLiteral("margin-left:32px"));
                    } else if (vt == QStringLiteral("title")) {
                        emitBlock(QStringLiteral("h3"), QString(), escapeHtml(titleText(ve)));
                    } else if (vt == QStringLiteral("subtitle")) {
                        emitP(QStringLiteral("<b>") + renderInline(ve, Fmt()) + QStringLiteral("</b>"),
                              QStringLiteral("margin-left:32px"));
                    }
                }
            } else if (tag == QStringLiteral("title")) {
                emitBlock(QStringLiteral("h3"), QString(), escapeHtml(titleText(e)));
            } else if (tag == QStringLiteral("subtitle")) {
                emitP(QStringLiteral("<b>") + renderInline(e, Fmt()) + QStringLiteral("</b>"),
                      QStringLiteral("margin-left:32px"));
            } else if (tag == QStringLiteral("text-author")) {
                emitP(QStringLiteral("<i>") + renderInline(e, Fmt()) + QStringLiteral("</i>"),
                      QStringLiteral("text-align:right;margin-right:24px"), false);
            } else if (tag == QStringLiteral("date")) {
                emitP(QStringLiteral("<i>") + renderInline(e, Fmt()) + QStringLiteral("</i>"),
                      QStringLiteral("text-align:right;margin-right:24px"), false);
            }
        }
    }

    void renderBlocks(const QDomElement &container, const QString &forcedStyle)
    {
        for (QDomNode n = container.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement()) {
                if (n.isText() && !n.nodeValue().trimmed().isEmpty()) {
                    const QString inlineHtml = collapse(renderInline(n, Fmt()));
                    if (!inlineHtml.isEmpty())
                        emitP(inlineHtml, forcedStyle);
                }
                continue;
            }
            const QDomElement el = n.toElement();
            const QString tag = localTagName(el.tagName());
            const QString id = xmlAttr(el, QStringLiteral("id"));
            if (tag == QStringLiteral("title") || tag == QStringLiteral("section"))
                continue;
            if (!id.isEmpty())
                m_pendingAnchors.append(id);

            if (tag == QStringLiteral("p")) {
                emitP(renderInline(el, Fmt()), forcedStyle);
            } else if (tag == QStringLiteral("subtitle")) {
                emitBlock(QStringLiteral("h3"), QString(),
                     renderInline(el, Fmt()));
            } else if (tag == QStringLiteral("empty-line")) {
                m_pendingAnchors.removeLast();
            } else if (tag == QStringLiteral("image")) {
                const QString url = imageUrl(el);
                if (!url.isEmpty())
                    emitP(QStringLiteral("<img src=\"%1\" />").arg(url), forcedStyle, true);
            } else if (tag == QStringLiteral("poem")) {
                renderPoem(el);
            } else if (tag == QStringLiteral("epigraph") || tag == QStringLiteral("cite")
                       || tag == QStringLiteral("annotation")) {
                const QString margin = tag == QStringLiteral("cite") ? QStringLiteral("margin-left:30px")
                                                                     : QStringLiteral("margin-left:44px;margin-right:20px");
                const bool hasBlockChildren = !directChildren(el, QStringLiteral("p")).isEmpty()
                                              || !directChildren(el, QStringLiteral("poem")).isEmpty();
                if (hasBlockChildren)
                    renderBlocks(el, margin);
                else
                    emitP(QStringLiteral("<i>") + renderInline(el, Fmt()) + QStringLiteral("</i>"), margin);
            } else if (tag == QStringLiteral("text-author")) {
                emitP(QStringLiteral("<i>") + renderInline(el, Fmt()) + QStringLiteral("</i>"),
                      QStringLiteral("text-align:right;margin-right:24px"));
            } else if (tag == QStringLiteral("table")) {
                renderTable(el);
            } else if (tag == QStringLiteral("subtitle")) {
                emitBlock(QStringLiteral("h3"), QString(), renderInline(el, Fmt()));
            } else {
                // Generic container (e.g., unknown wrapper).
                if (!directChildren(el, QStringLiteral("p")).isEmpty() || !directChildren(el, QStringLiteral("image")).isEmpty()) {
                    renderBlocks(el, forcedStyle);
                } else {
                    const QString inlineHtml = collapse(renderInline(el, Fmt()));
                    if (!inlineHtml.isEmpty())
                        emitP(inlineHtml, forcedStyle);
                }
            }
        }
    }
};

} // namespace

BookData parseFb2(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw BookLoadError(QStringLiteral("无法打开 FB2 文件"));
    if (f.size() > 150 * 1024 * 1024)
        throw BookLoadError(QStringLiteral("FB2 文件过大"));
    const QString text = sanitizeXmlForDom(decodeText(f.readAll()));
    QDomDocument doc;
    if (!doc.setContent(text))
        throw BookLoadError(QStringLiteral("FB2 文件格式有误，无法解析 XML"));
    const QDomElement root = doc.documentElement();
    if (localTagName(root.tagName()) != QStringLiteral("fictionbook"))
        throw BookLoadError(QStringLiteral("不是有效的 FB2 文件"));

    BookData book;
    book.format = BookFormat::Fb2;
    book.sourcePath = path;
    ResourcePool pool(book);

    // Meta
    QDomElement description = directChild(root, QStringLiteral("description"));
    QDomElement titleInfo = description.isNull() ? QDomElement() : directChild(description, QStringLiteral("title-info"));
    QString coverRef;
    if (!titleInfo.isNull()) {
        book.title = collapse(plainText(directChild(titleInfo, QStringLiteral("book-title"))));
        QStringList authors;
        for (const QDomElement &a : directChildren(titleInfo, QStringLiteral("author"))) {
            const QString firstName = collapse(plainText(directChild(a, QStringLiteral("first-name"))));
            const QString middleName = collapse(plainText(directChild(a, QStringLiteral("middle-name"))));
            const QString lastName = collapse(plainText(directChild(a, QStringLiteral("last-name"))));
            const QString nickname = collapse(plainText(directChild(a, QStringLiteral("nickname"))));
            const QString cjkParts = lastName + firstName + middleName;
            bool hasCjk = false;
            for (const QChar c : cjkParts) {
                if (c.unicode() >= 0x3400 && c.unicode() <= 0x9FFF) {
                    hasCjk = true;
                    break;
                }
            }
            QString display;
            if (hasCjk) {
                display = cjkParts;
                if (display.isEmpty())
                    display = nickname;
            } else {
                QStringList parts;
                for (const QString &p : {firstName, middleName, lastName}) {
                    if (!p.isEmpty())
                        parts.append(p);
                }
                display = parts.isEmpty() ? nickname : parts.join(QLatin1Char(' '));
            }
            if (!display.isEmpty())
                authors.append(display);
        }
        book.author = authors.join(QStringLiteral(" / "));
        book.language = collapse(plainText(directChild(titleInfo, QStringLiteral("lang"))));
        QDomElement annotation = directChild(titleInfo, QStringLiteral("annotation"));
        if (!annotation.isNull())
            book.description = collapse(plainText(annotation)).left(600);
        QDomElement coverPage = directChild(titleInfo, QStringLiteral("coverpage"));
        if (!coverPage.isNull()) {
            QDomElement img = directChild(coverPage, QStringLiteral("image"));
            if (!img.isNull()) {
                coverRef = xmlAttr(img, QStringLiteral("href"));
                if (coverRef.startsWith(QLatin1Char('#')))
                    coverRef.remove(0, 1);
            }
        }
    }
    if (book.title.isEmpty())
        book.title = QFileInfo(path).completeBaseName();

    // Binary resources
    QHash<QString, QString> imageUrls;
    const QDomNodeList binaries = root.elementsByTagName(QStringLiteral("binary"));
    for (int i = 0; i < binaries.count(); ++i) {
        const QDomElement b = binaries.at(i).toElement();
        const QString id = xmlAttr(b, QStringLiteral("id"));
        if (id.isEmpty())
            continue;
        QByteArray b64 = b.text().toLatin1();
        b64.replace('\n', "").replace('\r', "").replace(' ', "").replace('\t', "");
        if (b64.isEmpty())
            continue;
        const QByteArray raw = QByteArray::fromBase64(b64);
        if (raw.isEmpty())
            continue;
        const QString url = pool.addImage(raw);
        if (!url.isEmpty())
            imageUrls.insert(id, url);
        if (id == coverRef)
            book.cover = ResourcePool::normalizeImage(raw, 1400);
    }
    // Some FB2 files embed cover via <image l:href="#...jpg"> in body; fall back to first binary.
    if (book.cover.isEmpty() && book.resources.size() > 0) {
        // Prefer resource whose original id contains cover.
        for (auto it = imageUrls.constBegin(); it != imageUrls.constEnd(); ++it) {
            if (it.key().toLower().contains(QStringLiteral("cover"))) {
                const QString key = it.value().section(QLatin1Char('/'), -1);
                book.cover = book.resources.value(key);
                break;
            }
        }
    }

    int chapterNo = 0;
    int wordEstimate = 0;
    const QDomNodeList bodies = root.elementsByTagName(QStringLiteral("body"));
    QSet<QString> handledBodies;
    for (int bi = 0; bi < bodies.count(); ++bi) {
        const QDomElement body = bodies.at(bi).toElement();
        // Skip bodies nested inside another body (elementsByTagName is global, bodies are direct children though).
        if (body.parentNode().toElement() != root)
            continue;
        const QString bodyTitle = [&] {
            QDomElement t = directChild(body, QStringLiteral("title"));
            return t.isNull() ? QString() : titleText(t);
        }();
        const QList<QDomElement> sections = directChildren(body, QStringLiteral("section"));

        // Direct non-section, non-title content of the body (epigraph, poem, etc.)
        bool hasDirectContent = false;
        for (QDomNode c = body.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (!c.isElement())
                continue;
            const QString ct = localTagName(c.toElement().tagName());
            if (ct != QStringLiteral("title") && ct != QStringLiteral("section")) {
                hasDirectContent = true;
                break;
            }
        }
        QString prefixHtml;
        int prefixBlocks = 0;
        bool prefixUsed = false;
        auto addChapter = [&](const QString &title, const QString &htmlIn, const QString &anchor, int blocksIn) {
            QString html = htmlIn;
            int blocks = blocksIn;
            if (!prefixUsed && !prefixHtml.isEmpty()) {
                html = prefixHtml + QLatin1Char('\n') + html;
                blocks += prefixBlocks;
                prefixUsed = true;
            }
            if (collapse(stripHtml(html)).isEmpty() && !html.contains(QStringLiteral("<img")))
                return;
            Chapter ch;
            ch.id = QStringLiteral("fb2-%1").arg(++chapterNo);
            ch.title = title.isEmpty() ? QStringLiteral("第 %1 章").arg(chapterNo) : title;
            ch.html = html;
            ch.blockCount = blocks;
            if (!anchor.isEmpty())
                ch.anchorBlocks.insert(anchor, 0);
            book.chapters.append(ch);
            TocEntry e;
            e.title = ch.title;
            e.chapter = book.chapters.size() - 1;
            e.level = 0;
            book.toc.append(e);
            wordEstimate += estimateWordCount(stripHtml(html));
        };

        if (hasDirectContent) {
            SectionRenderer directRenderer(pool, imageUrls);
            const auto out = directRenderer.render(body, QString());
            if (!sections.isEmpty()) {
                // Epigraph / body preamble: attach it to the first section as a prefix.
                prefixHtml = out.html;
                prefixBlocks = out.blocks;
            } else {
                QString title = bodyTitle;
                if (title.isEmpty()) {
                    title = xmlAttr(body, QStringLiteral("name")) == QStringLiteral("notes")
                                ? QStringLiteral("注释")
                                : (chapterNo == 0 ? book.title : QStringLiteral("第 %1 章").arg(chapterNo + 1));
                }
                addChapter(title, out.html, QString(), out.blocks);
            }
        }

        std::function<void(const QDomElement &, const QString &, int)> emitSection =
            [&](const QDomElement &section, const QString &parentTitle, int level) {
                const QDomElement titleEl = directChild(section, QStringLiteral("title"));
                const QString secTitle = titleEl.isNull() ? QString() : titleText(titleEl);
                const QList<QDomElement> nested = directChildren(section, QStringLiteral("section"));

                // Does this section have own content besides title and nested sections?
                bool own = false;
                for (QDomNode c = section.firstChild(); !c.isNull(); c = c.nextSibling()) {
                    if (c.isElement()) {
                        const QString ct = localTagName(c.toElement().tagName());
                        if (ct == QStringLiteral("title") || ct == QStringLiteral("section"))
                            continue;
                        own = true;
                        break;
                    } else if (c.isText() && !c.nodeValue().trimmed().isEmpty()) {
                        own = true;
                        break;
                    }
                }

                const QString anchor = xmlAttr(section, QStringLiteral("id"));
                if (own || nested.isEmpty()) {
                    SectionRenderer r(pool, imageUrls);
                    const auto out = r.render(section, anchor);
                    QString title = secTitle;
                    if (title.isEmpty())
                        title = !parentTitle.isEmpty() ? parentTitle : QStringLiteral("第 %1 章").arg(chapterNo + 1);
                    if (!collapse(stripHtml(out.html)).isEmpty() || out.html.contains(QStringLiteral("<img"))) {
                        addChapter(title, out.html, anchor, out.blocks);
                        if (!book.toc.isEmpty())
                            book.toc.last().level = qBound(0, level, 6);
                    }
                }
                for (const QDomElement &nestedSec : nested)
                    emitSection(nestedSec, secTitle.isEmpty() ? parentTitle : secTitle, level + 1);
            };

        for (const QDomElement &sec : sections)
            emitSection(sec, bodyTitle, 0);

        if (!hasDirectContent && sections.isEmpty()) {
            SectionRenderer r(pool, imageUrls);
            const auto out = r.render(body, QString());
            addChapter(bodyTitle.isEmpty() ? book.title : bodyTitle, out.html, QString(), out.blocks);
        }
    }

    if (book.chapters.isEmpty())
        throw BookLoadError(QStringLiteral("FB2 文件中没有找到正文"));
    if (book.toc.isEmpty()) {
        for (int i = 0; i < book.chapters.size(); ++i) {
            TocEntry e;
            e.title = book.chapters.at(i).title;
            e.chapter = i;
            book.toc.append(e);
        }
    }
    // Keep TOC index consistent if the first TOC entry wasn't added through addChapter.
    book.toc.clear();
    for (int i = 0; i < book.chapters.size(); ++i) {
        TocEntry e;
        e.title = book.chapters.at(i).title;
        e.chapter = i;
        e.level = 0;
        book.toc.append(e);
    }
    book.wordCount = wordEstimate;
    return book;
}

} // namespace mread