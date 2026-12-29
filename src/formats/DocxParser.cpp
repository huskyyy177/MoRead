#include "core/UiText.h"
#include "../core/BookData.h"
#include "../core/InlineTypesetter.h"
#include "../core/BookLoader.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"
#include "../core/ZipArchive.h"

#include <QDomDocument>
#include <QFileInfo>
#include <QRegularExpression>

namespace mread {

namespace {

QString localName(const QString &name)
{
    const qsizetype colon = name.lastIndexOf(QLatin1Char(':'));
    return (colon >= 0 ? name.mid(colon + 1) : name).toLower();
}

QString attrVal(const QDomElement &el, const QString &local)
{
    const QString want = local.toLower();
    const QDomNamedNodeMap attrs = el.attributes();
    for (int i = 0; i < attrs.count(); ++i) {
        const QDomAttr a = attrs.item(i).toAttr();
        if (localName(a.name()) == want)
            return a.value().trimmed();
    }
    return QString();
}

QDomElement firstChildEl(const QDomElement &el, const QString &local)
{
    const QString want = local.toLower();
    for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (n.isElement() && localName(n.toElement().tagName()) == want)
            return n.toElement();
    }
    return QDomElement();
}

QList<QDomElement> childEls(const QDomElement &el, const QString &local)
{
    const QString want = local.toLower();
    QList<QDomElement> out;
    for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (n.isElement() && localName(n.toElement().tagName()) == want)
            out.append(n.toElement());
    }
    return out;
}

bool parseDom(const QByteArray &bytes, QDomDocument &doc)
{
    const QString text = sanitizeXmlForDom(decodeText(bytes));
    return doc.setContent(text) && !doc.documentElement().isNull();
}

bool onOff(const QDomElement &parent, const QString &local, bool *found = nullptr)
{
    const QDomElement e = firstChildEl(parent, local);
    if (e.isNull()) {
        if (found)
            *found = false;
        return false;
    }
    if (found)
        *found = true;
    const QString v = attrVal(e, QStringLiteral("val")).toLower();
    return !(v == QStringLiteral("0") || v == QStringLiteral("false") || v == QStringLiteral("none") || v == QStringLiteral("off"));
}

struct RunFmt {
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool sup = false;
    bool sub = false;
    bool code = false;
};

QString wrapRun(const QString &html, const RunFmt &f)
{
    if (html.isEmpty())
        return html;
    QString open, close;
    if (f.bold) {
        open += QStringLiteral("<b>");
        close.prepend(QStringLiteral("</b>"));
    }
    if (f.italic) {
        open += QStringLiteral("<i>");
        close.prepend(QStringLiteral("</i>"));
    }
    if (f.underline) {
        open += QStringLiteral("<u>");
        close.prepend(QStringLiteral("</u>"));
    }
    if (f.strike) {
        open += QStringLiteral("<s>");
        close.prepend(QStringLiteral("</s>"));
    }
    if (f.code) {
        open += QStringLiteral("<code>");
        close.prepend(QStringLiteral("</code>"));
    }
    if (f.sup) {
        open += QStringLiteral("<sup>");
        close.prepend(QStringLiteral("</sup>"));
    }
    if (f.sub) {
        open += QStringLiteral("<sub>");
        close.prepend(QStringLiteral("</sub>"));
    }
    return open + html + close;
}

struct StyleDef {
    QString id;
    QString name;
    QString basedOn;
    int outlineLevel = -1;
    bool bold = false;
    bool italic = false;
    QString align; // center / right / both / empty
    bool isList = false;
};

struct Numbering {
    QHash<QString, QString> numToAbstract;              // numId -> abstractNumId
    QHash<QString, QHash<QString, QString>> formats;    // abstractNumId -> ilvl -> numFmt
    QHash<QString, QHash<QString, int>> counters;       // numId -> ilvl -> current
    QHash<QString, QHash<QString, int>> startValues;

    void parse(const QByteArray &bytes)
    {
        QDomDocument doc;
        if (bytes.isEmpty() || !parseDom(bytes, doc))
            return;
        const QDomElement root = doc.documentElement();
        std::function<void(const QDomElement &)> walkAbstract = [&](const QDomElement &absEl) {
            const QString aid = attrVal(absEl, QStringLiteral("abstractNumId"));
            if (aid.isEmpty())
                return;
            for (const QDomElement &lvl : childEls(absEl, QStringLiteral("lvl"))) {
                const QString ilvl = attrVal(lvl, QStringLiteral("ilvl"));
                const QDomElement fmt = firstChildEl(lvl, QStringLiteral("numFmt"));
                formats[aid][ilvl] = attrVal(fmt, QStringLiteral("val")).toLower();
                const QDomElement start = firstChildEl(lvl, QStringLiteral("start"));
                startValues[aid][ilvl] = attrVal(start, QStringLiteral("val")).toInt();
            }
        };
        for (QDomNode n = root.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            const QString tag = localName(e.tagName());
            if (tag == QStringLiteral("abstractnum")) {
                walkAbstract(e);
            } else if (tag == QStringLiteral("num")) {
                const QString numId = attrVal(e, QStringLiteral("numId"));
                const QDomElement abs = firstChildEl(e, QStringLiteral("abstractNumId"));
                if (!numId.isEmpty())
                    numToAbstract[numId] = attrVal(abs, QStringLiteral("val"));
            }
        }
    }

    QString marker(const QString &numId, int ilvl)
    {
        if (numId.isEmpty())
            return QStringLiteral("• ");
        const QString aid = numToAbstract.value(numId);
        const QString il = QString::number(ilvl);
        const QString fmt = formats.value(aid).value(il, QStringLiteral("bullet"));
        if (fmt == QStringLiteral("none"))
            return QString();
        if (fmt == QStringLiteral("bullet"))
            return (ilvl % 3 == 1 ? QStringLiteral("◦ ") : (ilvl % 3 == 2 ? QStringLiteral("▪ ") : QStringLiteral("• ")));
        auto &cnt = counters[numId];
        if (!cnt.contains(il)) {
            cnt[il] = startValues.value(aid).value(il, 1);
            // Reset deeper levels when a new level starts.
            for (auto it = cnt.begin(); it != cnt.end(); ++it) {
                if (it.key() > il)
                    it.value() = startValues.value(aid).value(it.key(), 1);
            }
        } else {
            cnt[il] += 1;
        }
        const int value = cnt[il];
        if (fmt == QStringLiteral("lowerletter"))
            return QString(QChar(ushort('a' + ((value - 1) % 26)))) + QStringLiteral(". ");
        if (fmt == QStringLiteral("upperletter"))
            return QString(QChar(ushort('A' + ((value - 1) % 26)))) + QStringLiteral(". ");
        if (fmt == QStringLiteral("lowerroman") || fmt == QStringLiteral("upperroman")) {
            static const QStringList roman = {QStringLiteral("i"), QStringLiteral("ii"), QStringLiteral("iii"),
                                              QStringLiteral("iv"), QStringLiteral("v"), QStringLiteral("vi"),
                                              QStringLiteral("vii"), QStringLiteral("viii"), QStringLiteral("ix"),
                                              QStringLiteral("x")};
            QString r = roman.value(qBound(0, value - 1, roman.size() - 1));
            if (fmt == QStringLiteral("upperroman"))
                r = r.toUpper();
            return r + QStringLiteral(". ");
        }
        return QStringLiteral("%1. ").arg(value);
    }
};

class DocxRenderer
{
public:
    DocxRenderer(BookData &book, ResourcePool &pool, const QHash<QString, QString> &relTargets)
        : m_book(book), m_pool(pool), m_rels(relTargets)
    {
    }

    void setStyles(const QHash<QString, StyleDef> &styles) { m_styles = styles; }
    void setNumbering(const Numbering &num) { m_numbering = num; }

    void loadNotes(const QByteArray &bytes, const QString &kind)
    {
        if (bytes.isEmpty()) return;
        QDomDocument doc;
        if (!parseDom(bytes, doc)) return;
        for (auto node = doc.documentElement().firstChildElement(); !node.isNull(); node = node.nextSiblingElement()) {
            const auto id = attrVal(node, QStringLiteral("id"));
            if (id.isEmpty() || id.startsWith(QLatin1Char('-'))) continue;
            const auto author = attrVal(node, QStringLiteral("author"));
            QStringList parts;
            if (!author.isEmpty()) parts << author;
            for (const auto &p : childEls(node, QStringLiteral("p"))) parts << p.text().trimmed();
            notes.insert(kind + id, parts.join(QLatin1Char('\n')).trimmed());
        }
    }

    void renderBody(const QDomElement &body, const QString &fallbackTitle)
    {
        m_fallbackTitle = fallbackTitle;
        m_awaitingFirstHeading = true;
        m_prefaceHtml.clear();
        m_prefaceBlocks = 0;
        startChapter(QString());
        for (QDomNode n = body.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (n.isElement())
                renderBlockElement(n.toElement());
        }
        if (m_awaitingFirstHeading) {
            // No Heading 1 in the document: keep everything as one chapter.
            m_curHtml = m_prefaceHtml + m_curHtml;
            m_curBlocks += m_prefaceBlocks;
            m_prefaceHtml.clear();
            m_prefaceBlocks = 0;
            m_awaitingFirstHeading = false;
        }
        flushChapter();
    }

    const QList<Chapter> &chapters() const { return m_book.chapters; }

private:
    BookData &m_book;
    ResourcePool &m_pool;
    const QHash<QString, QString> &m_rels;
    QHash<QString, StyleDef> m_styles;
    Numbering m_numbering;
    QString m_fallbackTitle;

    QString m_curTitle;
    QHash<QString, QString> notes;
    QString m_curHtml;
    QStringList m_tables;
    int m_tableBudget = 1024 * 1024;
    int m_curBlocks = 0;
    QHash<QString, int> m_curAnchors;
    QStringList m_pendingAnchors;
    int m_paraCounter = 0;
    bool m_awaitingFirstHeading = true;
    QString m_prefaceHtml;
    int m_prefaceBlocks = 0;

    void startChapter(const QString &title)
    {
        m_curTitle = title;
        m_curHtml.clear();
        m_curBlocks = 0;
        m_curAnchors.clear();
    }

    void flushChapter()
    {
        if (m_curBlocks <= 0)
            return;
        Chapter ch;
        ch.id = QStringLiteral("docx-%1").arg(m_book.chapters.size() + 1);
        ch.title = m_curTitle.trimmed().isEmpty() ? m_fallbackTitle : m_curTitle.trimmed();
        ch.html = m_curHtml.trimmed();
        ch.blockCount = m_curBlocks;
        ch.anchorBlocks = m_curAnchors;
        ch.footnotes = notes;
        ch.tables.swap(m_tables);
        m_book.chapters.append(ch);
        m_curBlocks = 0;
        m_curHtml.clear();
        m_curAnchors.clear();
    }

    void addBlock(const QString &tag, const QString &style, const QString &content)
    {
        if (content.trimmed().isEmpty())
            return;
        if (m_awaitingFirstHeading) {
            m_prefaceHtml += QLatin1Char('<') + tag + style + QLatin1Char('>') + content + QStringLiteral("</") + tag + QStringLiteral(">\n");
            m_pendingAnchors.clear();
            ++m_prefaceBlocks;
            return;
        }
        m_curHtml += QLatin1Char('<') + tag + style + QLatin1Char('>') + content + QStringLiteral("</") + tag + QStringLiteral(">\n");
        for (const QString &a : std::as_const(m_pendingAnchors)) {
            if (!m_curAnchors.contains(a))
                m_curAnchors.insert(a, m_curBlocks);
        }
        m_pendingAnchors.clear();
        ++m_curBlocks;
    }

    StyleDef resolvedStyle(const QString &styleId) const
    {
        StyleDef out;
        if (styleId.isEmpty())
            return out;
        QString cur = styleId;
        QList<StyleDef> chain;
        int guard = 0;
        while (!cur.isEmpty() && m_styles.contains(cur) && guard++ < 10) {
            const StyleDef &s = m_styles[cur];
            chain.prepend(s);
            cur = s.basedOn;
        }
        for (const StyleDef &s : chain) {
            if (!s.name.isEmpty())
                out.name = s.name;
            if (s.outlineLevel >= 0)
                out.outlineLevel = s.outlineLevel;
            if (s.bold)
                out.bold = true;
            if (s.italic)
                out.italic = true;
            if (!s.align.isEmpty())
                out.align = s.align;
            if (s.isList)
                out.isList = true;
        }
        out.id = styleId;
        return out;
    }

    int headingLevelFromName(const QString &name) const
    {
        static const QRegularExpression hRe(QStringLiteral("^(?:heading|标题)\\s*([1-9])$"),
                                            QRegularExpression::CaseInsensitiveOption);
        const auto m = hRe.match(name.trimmed());
        if (m.hasMatch())
            return qBound(1, m.captured(1).toInt(), 6);
        if (name.trimmed().compare(QStringLiteral("title"), Qt::CaseInsensitive) == 0)
            return 2;
        return 0;
    }

    QString imageUrlFromRel(const QString &rId)
    {
        const QString path = m_rels.value(rId);
        if (path.isEmpty())
            return QString();
        const QByteArray bytes = m_zipRead(path);
        if (bytes.isEmpty())
            return QString();
        return m_pool.addImage(bytes);
    }

    // Zip accessor injected via lambda-like member set by parser.
public:
    std::function<QByteArray(const QString &)> m_zipRead;

private:
    RunFmt runFmt(const QDomElement &rPr)
    {
        RunFmt f;
        if (rPr.isNull())
            return f;
        f.bold = onOff(rPr, QStringLiteral("b"));
        f.italic = onOff(rPr, QStringLiteral("i"));
        bool uFound = false;
        f.underline = onOff(rPr, QStringLiteral("u"), &uFound);
        if (uFound && !f.underline)
            f.underline = !attrVal(firstChildEl(rPr, QStringLiteral("u")), QStringLiteral("val")).isEmpty();
        f.strike = onOff(rPr, QStringLiteral("strike")) || onOff(rPr, QStringLiteral("dstrike"));
        const QDomElement va = firstChildEl(rPr, QStringLiteral("vertAlign"));
        const QString vaVal = attrVal(va, QStringLiteral("val"));
        f.sup = (vaVal == QStringLiteral("superscript"));
        f.sub = (vaVal == QStringLiteral("subscript"));
        return f;
    }

    QString renderRunContent(const QDomElement &run)
    {
        QString html;
        for (QDomNode n = run.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            const QString tag = localName(e.tagName());
            if (tag == QStringLiteral("t") || tag == QStringLiteral("deltext")) {
                html += escapeHtml(e.text());
            } else if (tag == QStringLiteral("commentreference") || tag == QStringLiteral("footnotereference") ||
                       tag == QStringLiteral("endnotereference")) {
                const auto kind = tag.chopped(9);
                const auto id = attrVal(e, QStringLiteral("id"));
                const auto key = kind + id;
                if (notes.contains(key)) {
                    const auto caption = kind == QStringLiteral("comment") ? uiTr("批注") : id;
                    html += QStringLiteral("<sup><a href=\"#%1\">[%2]</a></sup>").arg(key.toHtmlEscaped(), caption.toHtmlEscaped());
                }
            } else if (tag == QStringLiteral("ruby")) {
                html += rubyMarkup(firstChildEl(e, QStringLiteral("rubyBase")).text(), firstChildEl(e, QStringLiteral("rt")).text());
            } else if (tag == QStringLiteral("omath")) {
                html += xmlMathMarkup(e);
            } else if (tag == QStringLiteral("tab")) {
                html += QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;");
            } else if (tag == QStringLiteral("br") || tag == QStringLiteral("cr")) {
                html += QStringLiteral("<br/>");
            } else if (tag == QStringLiteral("nobreakhyphen")) {
                html += QStringLiteral("‑");
            } else if (tag == QStringLiteral("drawing") || tag == QStringLiteral("pict") || tag == QStringLiteral("object")) {
                // Word can include the same drawing in Choice and Fallback.
                std::function<QString(const QDomElement &)> textbox = [&](const QDomElement &el) {
                    if (localName(el.tagName()) == QStringLiteral("txbxcontent"))
                        return cellInline(el);
                    for (auto c = el.firstChildElement(); !c.isNull(); c = c.nextSiblingElement()) {
                        const auto found = textbox(c);
                        if (!found.isEmpty()) return found;
                    }
                    return QString();
                };
                const auto box = textbox(e);
                if (!box.isEmpty()) {
                    html += QStringLiteral("<br/><b>〔文本框〕</b> ") + box + QStringLiteral("<br/>");
                    continue;
                }
                // Find blip / imagedata descendants.
                QString rId;
                std::function<void(const QDomElement &)> findImg = [&](const QDomElement &el) {
                    if (!rId.isEmpty())
                        return;
                    const QString lt = localName(el.tagName());
                    if (lt == QStringLiteral("blip") || lt == QStringLiteral("imagedata")) {
                        rId = attrVal(el, QStringLiteral("embed"));
                        if (rId.isEmpty())
                            rId = attrVal(el, QStringLiteral("id"));
                        if (rId.isEmpty())
                            rId = attrVal(el, QStringLiteral("href"));
                        if (!rId.isEmpty())
                            return;
                    }
                    for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling()) {
                        if (c.isElement())
                            findImg(c.toElement());
                    }
                };
                findImg(e);
                if (!rId.isEmpty()) {
                    const QString url = imageUrlFromRel(rId);
                    if (!url.isEmpty())
                        html += QStringLiteral("<img src=\"%1\" />").arg(url);
                }
            } else if (tag == QStringLiteral("alternatecontent")) {
                const auto branch = e.firstChildElement();
                if (!branch.isNull()) html += renderRunContent(branch);
            } else if (tag == QStringLiteral("instrtext")) {
                // Field instruction, not the display value.
            }
        }
        return html;
    }

    QString renderRuns(const QDomElement &container, bool applyRunFmt = true)
    {
        QString html;
        for (QDomNode n = container.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement())
                continue;
            const QDomElement e = n.toElement();
            const QString tag = localName(e.tagName());
            if (tag == QStringLiteral("r")) {
                const RunFmt rf = runFmt(firstChildEl(e, QStringLiteral("rPr")));
                const QString content = renderRunContent(e);
                html += applyRunFmt ? wrapRun(content, rf) : content;
            } else if (tag == QStringLiteral("bookmarkstart")) {
                const QString name = attrVal(e, QStringLiteral("name"));
                if (!name.isEmpty() && !name.startsWith(QStringLiteral("_")))
                    m_pendingAnchors.append(name);
            } else if (tag == QStringLiteral("omath") || tag == QStringLiteral("omathpara")) {
                html += xmlMathMarkup(e);
            } else if (tag == QStringLiteral("hyperlink")) {
                const auto anchor = attrVal(e, QStringLiteral("anchor"));
                const auto content = renderRuns(e, applyRunFmt);
                if (anchor.isEmpty()) html += content;
                else html += QStringLiteral("<a href=\"#%1\">%2</a>").arg(anchor.toHtmlEscaped(), content);
            } else if (tag == QStringLiteral("ins") || tag == QStringLiteral("moveto")) {
                html += QStringLiteral("<span style=\"color:#157347\"><u>") + renderRuns(e, applyRunFmt) + QStringLiteral("</u></span>");
            } else if (tag == QStringLiteral("del") || tag == QStringLiteral("movefrom")) {
                html += QStringLiteral("<span style=\"color:#b0493a\"><s>") + renderRuns(e, applyRunFmt) + QStringLiteral("</s></span>");
            } else if (tag == QStringLiteral("smarttag") || tag == QStringLiteral("fldsimple")
                       || tag == QStringLiteral("sdt") || tag == QStringLiteral("sdtcontent")) {
                html += renderRuns(e, applyRunFmt);
            } else if (tag == QStringLiteral("alternatecontent")) {
                html += renderRuns(e.firstChildElement(), applyRunFmt);
            }
        }
        return html;
    }

    void renderParagraph(const QDomElement &p)
    {
        const QDomElement pPr = firstChildEl(p, QStringLiteral("pPr"));
        QString styleId;
        QString jc;
        int directOutline = -1;
        bool hasNum = false;
        QString numId;
        int ilvl = 0;
        if (!pPr.isNull()) {
            styleId = attrVal(firstChildEl(pPr, QStringLiteral("pStyle")), QStringLiteral("val"));
            jc = attrVal(firstChildEl(pPr, QStringLiteral("jc")), QStringLiteral("val")).toLower();
            const QDomElement ol = firstChildEl(pPr, QStringLiteral("outlineLvl"));
            if (!ol.isNull())
                directOutline = attrVal(ol, QStringLiteral("val")).toInt();
            const QDomElement numPr = firstChildEl(pPr, QStringLiteral("numPr"));
            if (!numPr.isNull()) {
                hasNum = true;
                numId = attrVal(firstChildEl(numPr, QStringLiteral("numId")), QStringLiteral("val"));
                ilvl = attrVal(firstChildEl(numPr, QStringLiteral("ilvl")), QStringLiteral("val")).toInt();
            }
        }
        const StyleDef st = resolvedStyle(styleId);
        int heading = headingLevelFromName(st.name);
        if (heading == 0 && st.outlineLevel >= 0 && st.outlineLevel <= 5)
            heading = st.outlineLevel + 1;
        if (heading == 0 && directOutline >= 0 && directOutline <= 5)
            heading = directOutline + 1;
        if (jc.isEmpty())
            jc = st.align;
        const bool isList = hasNum || st.isList;

        QString content = renderRuns(p, true);
        // Trim leading/trailing pure whitespace outside tags.
        const QString plain = collapseWhitespace(decodeEntities(QString(content).remove(QRegularExpression(QStringLiteral("<[^>]*>")))));
        const bool hasImage = content.contains(QStringLiteral("<img"));
        if ((plain.isEmpty() && !hasImage))
            return;

        if (heading == 1) {
            // Start a new chapter; H1 is represented by the chapter title.
            if (m_curBlocks > 0)
                flushChapter();
            const QString title = collapseWhitespace(decodeEntities(QString(content).remove(QRegularExpression(QStringLiteral("<[^>]*>")))));
            startChapter(title);
            if (m_awaitingFirstHeading) {
                // Content before the first Heading 1 (title page, author, tagline) becomes the chapter preface.
                m_curHtml = m_prefaceHtml;
                m_curBlocks = m_prefaceBlocks;
                m_prefaceHtml.clear();
                m_prefaceBlocks = 0;
                m_awaitingFirstHeading = false;
            }
            m_pendingAnchors.clear();
            return;
        }

        QString style;
        QString tag = QStringLiteral("p");
        if (heading >= 2) {
            tag = QStringLiteral("h%1").arg(qMin(heading, 4));
        }
        if (isList && heading == 0) {
            const int margin = 24 + qBound(0, ilvl, 6) * 22;
            style = QStringLiteral("margin-left:%1px").arg(margin);
            const QString marker = m_numbering.marker(numId, ilvl);
            content = escapeHtml(marker) + content;
        } else if (jc == QStringLiteral("center")) {
            style = QStringLiteral("text-align:center");
        } else if (jc == QStringLiteral("right") || jc == QStringLiteral("end")) {
            style = QStringLiteral("text-align:right");
        } else if (st.name.contains(QStringLiteral("quote"), Qt::CaseInsensitive)
                   || st.name.contains(QStringLiteral("引用"))) {
            style = QStringLiteral("margin-left:28px;margin-right:18px");
        }
        addBlock(tag, style.isEmpty() ? QString() : QStringLiteral(" style=\"%1\"").arg(style), content);
    }

    QString cellInline(const QDomElement &cell, int depth = 0)
    {
        QString result;
        for (auto node = cell.firstChildElement(); !node.isNull(); node = node.nextSiblingElement()) {
            const auto tag = localName(node.tagName());
            if (tag == QStringLiteral("p")) {
                const auto h = renderRuns(node, true);
                if (collapseWhitespace(stripHtml(h)).isEmpty() && !h.contains(QStringLiteral("<img"))) continue;
                if (!result.isEmpty() && !result.endsWith(QStringLiteral("</table>\n"))) result += QStringLiteral("<br/>");
                result += h;
            } else if (tag == QStringLiteral("tbl") && depth < 12) {
                int blocks = 0;
                result += tableHtml(node, blocks, depth + 1);
            }
        }
        return result;
    }

    QString tableHtml(const QDomElement &tbl, int &blocks, int depth = 0)
    {
        struct Cell { int span, rows; QString body, attrs; int column; };
        QList<int> widths;
        qint64 totalWidth = 0;
        for (const auto &col : childEls(firstChildEl(tbl, QStringLiteral("tblGrid")), QStringLiteral("gridCol"))) {
            const int w = qBound(0, attrVal(col, QStringLiteral("w")).toInt(), 100000);
            widths.append(w);
            totalWidth += w;
        }
        QList<QList<Cell>> rows;
        QMap<int, QPair<int, int>> merges;
        int headers = 0;
        for (const auto &tr : childEls(tbl, QStringLiteral("tr"))) {
            const auto pr = firstChildEl(tr, QStringLiteral("trPr"));
            if (rows.size() == headers && onOff(pr, QStringLiteral("tblHeader"))) ++headers;
            int column = 0;
            QList<Cell> line;
            for (const auto &tc : childEls(tr, QStringLiteral("tc"))) {
                const auto tcPr = firstChildEl(tc, QStringLiteral("tcPr"));
                const auto span = firstChildEl(tcPr, QStringLiteral("gridSpan"));
                const int cols = qBound(1, attrVal(span, QStringLiteral("val")).toInt(), 256);
                const auto merge = firstChildEl(tcPr, QStringLiteral("vMerge"));
                const bool start = !merge.isNull() && attrVal(merge, QStringLiteral("val")) == QStringLiteral("restart");
                if (!merge.isNull() && !start && merges.contains(column)) {
                    const auto origin = merges.value(column);
                    auto &parent = rows[origin.first][origin.second];
                    if (parent.span == cols && origin.first + parent.rows == rows.size()) {
                        ++parent.rows;
                        const auto remaining = cellInline(tc, depth);
                        if (!remaining.isEmpty()) parent.body += QStringLiteral("<br/>") + remaining;
                        column += cols;
                        continue;
                    }
                }
                for (int i = 0; i < cols; ++i) merges.remove(column + i);
                if (start) merges.insert(column, {int(rows.size()), int(line.size())});
                auto content = cellInline(tc, depth).trimmed();
                if (content.isEmpty()) content = QStringLiteral("&nbsp;");
                QString attrs;
                if (totalWidth > 0 && column + cols <= widths.size()) {
                    int width = 0;
                    for (int c = 0; c < cols; ++c) width += widths.at(column + c);
                    if (width > 0) attrs += QStringLiteral(" width=\"%1%\"").arg(100. * width / totalWidth, 0, 'f', 2);
                }
                const auto fill = attrVal(firstChildEl(tcPr, QStringLiteral("shd")), QStringLiteral("fill"));
                static const QRegularExpression rgb(QStringLiteral("^[a-fA-F0-9]{6}$"));
                if (rgb.match(fill).hasMatch()) attrs += QStringLiteral(" bgcolor=\"#%1\"").arg(fill);
                const auto align = attrVal(firstChildEl(tcPr, QStringLiteral("vAlign")), QStringLiteral("val"));
                if (align == QStringLiteral("center")) attrs += QStringLiteral(" valign=\"middle\"");
                else if (align == QStringLiteral("bottom")) attrs += QStringLiteral(" valign=\"bottom\"");
                line.append({cols, 1, content, attrs, column});
                ++blocks;
                column += cols;
            }
            rows.append(line);
        }
        // Reuse the parsed grid. Only the top-left cell of a merge holds
        // text. Skipped cells remain empty so later numbers keep their column.
        // Nested layouts are unsuitable for flat column statistics.
        if (depth == 0 && rows.size() <= 4096 && m_tables.size() < 300 && m_tableBudget > 0) {
            QString tsv;
            bool valid = true;
            for (const auto &row : std::as_const(rows)) {
                int col = 0;
                for (const auto &cell : row) {
                    if (cell.column + cell.span > 256 || cell.body.contains(QStringLiteral("<table "))) {
                        valid = false;
                        break;
                    }
                    while (col < cell.column) { tsv.append(QLatin1Char('\t')); ++col; }
                    tsv += collapseWhitespace(stripHtml(cell.body));
                    if (tsv.size() > 64000 || tsv.size() > m_tableBudget) { valid = false; break; }
                }
                if (!valid) break;
                tsv.append(QLatin1Char('\n'));
            }
            if (valid && !tsv.trimmed().isEmpty()) {
                tsv.chop(1);
                m_tableBudget -= int(tsv.size());
                m_tables.append(tsv);
            }
        }
        QString table = QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"6\" width=\"100%\">");
        for (int i = 0; i < rows.size(); ++i) {
            if (i == 0 && headers > 0) table += QStringLiteral("<thead>");
            table += QStringLiteral("<tr>");
            for (const auto &cell : rows.at(i)) {
                const auto tag = i < headers ? QStringLiteral("th") : QStringLiteral("td");
                table += QStringLiteral("<%1 colspan=\"%2\" rowspan=\"%3\"%4>%5</%1>").arg(tag).arg(cell.span).arg(cell.rows).arg(cell.attrs, cell.body);
            }
            table += QStringLiteral("</tr>");
            if (i + 1 == headers) table += QStringLiteral("</thead>");
        }
        table += QStringLiteral("</table>\n");
        return table;
    }

    void renderTable(const QDomElement &tbl)
    {
        int blocks = 0;
        const auto table = tableHtml(tbl, blocks);
        if (m_awaitingFirstHeading) {
            m_prefaceHtml += table;
            m_prefaceBlocks += blocks;
        } else {
            m_curHtml += table;
            m_curBlocks += blocks;
        }
    }

    void renderBlockElement(const QDomElement &el)
    {
        const QString tag = localName(el.tagName());
        if (tag == QStringLiteral("p")) {
            renderParagraph(el);
        } else if (tag == QStringLiteral("omath") || tag == QStringLiteral("omathpara")) {
            addBlock(QStringLiteral("p"), QStringLiteral(" style=\"text-align:center\""), xmlMathMarkup(el));
        } else if (tag == QStringLiteral("tbl")) {
            renderTable(el);
        } else if (tag == QStringLiteral("sdt")) {
            const QDomElement content = firstChildEl(el, QStringLiteral("sdtContent"));
            if (!content.isNull()) {
                for (QDomNode n = content.firstChild(); !n.isNull(); n = n.nextSibling()) {
                    if (n.isElement())
                        renderBlockElement(n.toElement());
                }
            }
        } else if (tag == QStringLiteral("customxml")) {
            for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
                if (n.isElement())
                    renderBlockElement(n.toElement());
            }
        }
    }
};

} // namespace

BookData parseDocx(const QString &path, ZipArchive *archive)
{
    ZipArchive local;
    ZipArchive &zip = archive ? *archive : local;
    QString err;
    if (archive ? !zip.isValid() : !zip.open(path, &err))
        throw BookLoadError(uiTr("DOCX 解析失败：%1").arg(err));
    const QByteArray docBytes = zip.read(QStringLiteral("word/document.xml"));
    if (docBytes.isEmpty())
        throw BookLoadError(uiTr("不是有效的 DOCX 文件（缺少 word/document.xml）"));

    QDomDocument doc;
    if (!parseDom(docBytes, doc))
        throw BookLoadError(uiTr("DOCX 正文 XML 无法解析"));
    const QDomElement root = doc.documentElement();
    QDomElement body;
    for (QDomNode n = root.firstChild(); !n.isNull(); n = n.nextSibling()) {
        if (n.isElement() && localName(n.toElement().tagName()) == QStringLiteral("body")) {
            body = n.toElement();
            break;
        }
    }
    if (body.isNull())
        throw BookLoadError(uiTr("DOCX 缺少正文内容"));

    BookData book;
    book.format = BookFormat::Docx;
    book.sourcePath = path;
    book.title = QFileInfo(path).completeBaseName();

    // Core properties.
    const QByteArray coreBytes = zip.read(QStringLiteral("docProps/core.xml"));
    if (!coreBytes.isEmpty()) {
        QDomDocument core;
        if (parseDom(coreBytes, core)) {
            std::function<void(const QDomElement &)> walk = [&](const QDomElement &el) {
                const QString lt = localName(el.tagName());
                const QString text = collapseWhitespace(el.text());
                if (lt == QStringLiteral("title") && book.title == QFileInfo(path).completeBaseName() && !text.isEmpty())
                    book.title = text;
                else if (lt == QStringLiteral("creator") && book.author.isEmpty() && !text.isEmpty())
                    book.author = text;
                else if (lt == QStringLiteral("description") && book.description.isEmpty() && !text.isEmpty())
                    book.description = text.left(600);
                for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling()) {
                    if (c.isElement())
                        walk(c.toElement());
                }
            };
            walk(core.documentElement());
        }
    }

    // Relationships (images).
    QHash<QString, QString> rels;
    const QByteArray relBytes = zip.read(QStringLiteral("word/_rels/document.xml.rels"));
    if (!relBytes.isEmpty()) {
        QDomDocument rd;
        if (parseDom(relBytes, rd)) {
            std::function<void(const QDomElement &)> walk = [&](const QDomElement &el) {
                if (localName(el.tagName()) == QStringLiteral("relationship")) {
                    const QString id = attrVal(el, QStringLiteral("id"));
                    const QString target = attrVal(el, QStringLiteral("target"));
                    const QString type = attrVal(el, QStringLiteral("type")).toLower();
                    if (!id.isEmpty() && !target.isEmpty() && type.contains(QStringLiteral("image"))) {
                        if (!target.contains(QStringLiteral("://")) && !target.startsWith(QStringLiteral("mailto:"))) {
                            QString normalized;
                            if (target.startsWith(QLatin1Char('/')))
                                normalized = cleanZipPath(target);
                            else
                                normalized = joinZipPath(QStringLiteral("word/"), target);
                            rels.insert(id, normalized);
                        }
                    }
                }
                for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling()) {
                    if (c.isElement())
                        walk(c.toElement());
                }
            };
            walk(rd.documentElement());
        }
    }

    // Styles.
    QHash<QString, StyleDef> styles;
    const QByteArray stylesBytes = zip.read(QStringLiteral("word/styles.xml"));
    if (!stylesBytes.isEmpty()) {
        QDomDocument sd;
        if (parseDom(stylesBytes, sd)) {
            std::function<void(const QDomElement &)> walk = [&](const QDomElement &el) {
                if (localName(el.tagName()) == QStringLiteral("style")) {
                    StyleDef s;
                    s.id = attrVal(el, QStringLiteral("styleId"));
                    const QDomElement nameEl = firstChildEl(el, QStringLiteral("name"));
                    s.name = attrVal(nameEl, QStringLiteral("val"));
                    const QDomElement based = firstChildEl(el, QStringLiteral("basedOn"));
                    s.basedOn = attrVal(based, QStringLiteral("val"));
                    const QDomElement pPr = firstChildEl(el, QStringLiteral("pPr"));
                    if (!pPr.isNull()) {
                        const QDomElement ol = firstChildEl(pPr, QStringLiteral("outlineLvl"));
                        if (!ol.isNull())
                            s.outlineLevel = attrVal(ol, QStringLiteral("val")).toInt();
                        const QDomElement jc = firstChildEl(pPr, QStringLiteral("jc"));
                        if (!jc.isNull())
                            s.align = attrVal(jc, QStringLiteral("val")).toLower();
                        if (!firstChildEl(pPr, QStringLiteral("numPr")).isNull())
                            s.isList = true;
                    }
                    const QDomElement rPr = firstChildEl(el, QStringLiteral("rPr"));
                    if (!rPr.isNull()) {
                        s.bold = onOff(rPr, QStringLiteral("b"));
                        s.italic = onOff(rPr, QStringLiteral("i"));
                    }
                    if (!s.id.isEmpty())
                        styles.insert(s.id, s);
                }
                for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling()) {
                    if (c.isElement())
                        walk(c.toElement());
                }
            };
            walk(sd.documentElement());
        }
    }

    Numbering numbering;
    numbering.parse(zip.read(QStringLiteral("word/numbering.xml")));

    ResourcePool pool(book);
    DocxRenderer renderer(book, pool, rels);
    renderer.m_zipRead = [&zip](const QString &p) -> QByteArray { return zip.read(p); };
    renderer.loadNotes(zip.read(QStringLiteral("word/comments.xml")), QStringLiteral("comment"));
    renderer.loadNotes(zip.read(QStringLiteral("word/footnotes.xml")), QStringLiteral("footnote"));
    renderer.loadNotes(zip.read(QStringLiteral("word/endnotes.xml")), QStringLiteral("endnote"));
    renderer.setStyles(styles);
    renderer.setNumbering(numbering);
    renderer.renderBody(body, book.title);

    if (book.chapters.isEmpty())
        throw BookLoadError(uiTr("DOCX 中没有找到正文内容"));
    if (book.author.isEmpty())
        book.author = QStringLiteral("佚名");

    for (int i = 0; i < book.chapters.size(); ++i) {
        TocEntry e;
        e.title = book.chapters.at(i).title;
        e.chapter = i;
        book.toc.append(e);
    }

    int words = 0;
    for (const Chapter &ch : std::as_const(book.chapters))
        words += estimateWordCount(stripHtml(ch.html));
    book.wordCount = words;

    // Cover: thumbnail first, then first embedded image.
    for (const QString &thumb : {QStringLiteral("docProps/thumbnail.jpeg"), QStringLiteral("docProps/thumbnail.jpg"),
                                 QStringLiteral("docProps/thumbnail.png")}) {
        if (zip.contains(thumb)) {
            const QByteArray norm = ResourcePool::normalizeImage(zip.read(thumb), 1400);
            if (!norm.isEmpty()) {
                book.cover = norm;
                break;
            }
        }
    }
    if (book.cover.isEmpty() && !book.resources.isEmpty()) {
        // First image in insertion order is not guaranteed by QHash; pick a cover-like id if present.
        QString firstKey = book.resources.constBegin().key();
        for (auto it = book.resources.constBegin(); it != book.resources.constEnd(); ++it) {
            if (it.value().size() > 3000) {
                firstKey = it.key();
                break;
            }
        }
        book.cover = ResourcePool::normalizeImage(book.resources.value(firstKey), 1400);
    }
    return book;
}

} // namespace mread
