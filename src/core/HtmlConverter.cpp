#include "HtmlConverter.h"
#include "InlineTypesetter.h"
#include "PublicationFlow.h"
#include "TextUtils.h"

#include <QDomDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

namespace mread {

namespace {

bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
           || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF)
           || (u >= 0x20000 && u <= 0x2FA1F);
}

bool isSpaceChar(QChar c)
{
    return c.isSpace() || c.unicode() == 0x00A0 || c.unicode() == 0x3000 || c.unicode() == 0xFEFF;
}

const QSet<QString> &blockTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("html"),    QStringLiteral("body"),      QStringLiteral("div"),
        QStringLiteral("section"), QStringLiteral("article"),   QStringLiteral("main"),
        QStringLiteral("header"),  QStringLiteral("footer"),    QStringLiteral("aside"),
        QStringLiteral("nav"),     QStringLiteral("figure"),    QStringLiteral("figcaption"),
        QStringLiteral("center"),  QStringLiteral("address"),   QStringLiteral("details"),
        QStringLiteral("summary"), QStringLiteral("p"),         QStringLiteral("h1"),
        QStringLiteral("h2"),      QStringLiteral("h3"),        QStringLiteral("h4"),
        QStringLiteral("h5"),      QStringLiteral("h6"),        QStringLiteral("blockquote"),
        QStringLiteral("pre"),     QStringLiteral("ul"),        QStringLiteral("ol"),
        QStringLiteral("li"),      QStringLiteral("dl"),        QStringLiteral("dt"),
        QStringLiteral("dd"),      QStringLiteral("table"),     QStringLiteral("hr"),
        QStringLiteral("form"),    QStringLiteral("fieldset"),  QStringLiteral("svg"),
        QStringLiteral("legend"),  QStringLiteral("caption"),   QStringLiteral("listing"),
    };
    return tags;
}

const QSet<QString> &skipTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("head"),    QStringLiteral("title"),   QStringLiteral("meta"),
        QStringLiteral("link"),    QStringLiteral("base"),    QStringLiteral("script"),
        QStringLiteral("style"),   QStringLiteral("noscript"), QStringLiteral("template"),
        QStringLiteral("audio"),   QStringLiteral("video"),   QStringLiteral("canvas"),
        QStringLiteral("iframe"),  QStringLiteral("object"),  QStringLiteral("embed"),
        QStringLiteral("input"),   QStringLiteral("button"),  QStringLiteral("select"),
        QStringLiteral("textarea"), QStringLiteral("map"),    QStringLiteral("area"),
        QStringLiteral("param"),   QStringLiteral("source"),  QStringLiteral("track"),
        QStringLiteral("rt"),      QStringLiteral("rp"),      QStringLiteral("annotation"),
        QStringLiteral("annotation-xml"),
    };
    return tags;
}

bool isBlockTag(const QString &tag)
{
    return blockTags().contains(tag);
}

QString attrOf(const QDomElement &el, const QString &name)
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

QStringList classListOf(const QDomElement &el)
{
    const QString cls = attrOf(el, QStringLiteral("class"));
    QStringList out;
    if (cls.isEmpty())
        return out;
    const QStringList parts = cls.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    for (const QString &p : parts)
        out.append(p.toLower());
    return out;
}

QString plainTextOf(const QDomNode &node, bool skipRt = true)
{
    if (node.isText() || node.isCDATASection())
        return node.nodeValue();
    if (!node.isElement())
        return QString();
    const QDomElement el = node.toElement();
    const QString tag = localTagName(el.tagName());
    if (skipRt && (tag == QStringLiteral("rt") || tag == QStringLiteral("rp") || tag == QStringLiteral("script")
                   || tag == QStringLiteral("style")))
        return QString();
    QString out;
    for (QDomNode c = node.firstChild(); !c.isNull(); c = c.nextSibling())
        out += plainTextOf(c, skipRt);
    if (tag == QStringLiteral("p") || tag == QStringLiteral("div") || tag == QStringLiteral("br"))
        out += QLatin1Char(' ');
    return out;
}

QString collapseText(const QString &raw)
{
    QString out;
    out.reserve(raw.size());
    bool inSpace = false;
    for (const QChar c : raw) {
        if (isSpaceChar(c)) {
            inSpace = true;
        } else {
            if (inSpace && !out.isEmpty())
                out.append(QLatin1Char(' '));
            inSpace = false;
            out.append(c);
        }
    }
    return out;
}

struct InlineFmt {
    QString href;
    QMap<QString, QString> inlineStyles;
    QMap<QString, QString> blockStyles;
    QString direction, alignment;
    QString floatSide;
    int imageWidth = 0, imageHeight = 0;
    QString bidiOpen, bidiClose;
    QString classes;
    QString id;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool code = false;
    bool sup = false;
    bool sub = false;
    bool center = false;
    bool right = false;
    int indent = 0;
};

QString formatOpen(const InlineFmt &f)
{
    QString s = f.bidiOpen;
    if (!f.inlineStyles.isEmpty()) {
        QStringList rules;
        for (auto it = f.inlineStyles.cbegin(); it != f.inlineStyles.cend(); ++it)
            rules << it.key() + QLatin1Char(':') + it.value();
        s += QStringLiteral("<span style=\"%1\">").arg(rules.join(QLatin1Char(';')).toHtmlEscaped());
    }
    if (!f.href.isEmpty())
        s += QStringLiteral("<a href=\"%1\">").arg(f.href.toHtmlEscaped());
    if (f.bold)
        s += QStringLiteral("<b>");
    if (f.italic)
        s += QStringLiteral("<i>");
    if (f.underline)
        s += QStringLiteral("<u>");
    if (f.strike)
        s += QStringLiteral("<s>");
    if (f.code)
        s += QStringLiteral("<code>");
    if (f.sup)
        s += QStringLiteral("<sup>");
    if (f.sub)
        s += QStringLiteral("<sub>");
    return s;
}

QString formatClose(const InlineFmt &f)
{
    QString s;
    if (f.sub)
        s += QStringLiteral("</sub>");
    if (f.sup)
        s += QStringLiteral("</sup>");
    if (f.code)
        s += QStringLiteral("</code>");
    if (f.strike)
        s += QStringLiteral("</s>");
    if (f.underline)
        s += QStringLiteral("</u>");
    if (f.italic)
        s += QStringLiteral("</i>");
    if (f.bold)
        s += QStringLiteral("</b>");
    if (!f.href.isEmpty())
        s += QStringLiteral("</a>");
    if (!f.inlineStyles.isEmpty()) s += QStringLiteral("</span>");
    return s + f.bidiClose;
}

QString styleAttr(const InlineFmt &fmt)
{
    const bool center = fmt.center, right = fmt.right;
    const int marginLeft = fmt.indent, marginRight = 0;
    QStringList parts;
    if (center)
        parts.append(QStringLiteral("text-align:center"));
    else if (right)
        parts.append(QStringLiteral("text-align:right"));
    if (marginLeft > 0)
        parts.append(QStringLiteral("margin-left:%1px").arg(marginLeft));
    if (marginRight > 0)
        parts.append(QStringLiteral("margin-right:%1px").arg(marginRight));
    for (auto it = fmt.blockStyles.cbegin(); it != fmt.blockStyles.cend(); ++it)
        if (it.key() != u"text-wrap" && it.key() != u"text-wrap-style")
            parts << it.key() + QLatin1Char(':') + it.value();
    int state = 0;
    const auto wrap = fmt.blockStyles.value(QStringLiteral("text-wrap-style"),
                                             fmt.blockStyles.value(QStringLiteral("text-wrap")));
    if (wrap == u"balance") state |= flow::Balance;
    if (wrap == u"pretty") state |= flow::Pretty;
    const auto avoid = [&](const char *name) {
        const auto value = fmt.blockStyles.value(QString::fromLatin1(name));
        return value == u"avoid" || value == u"avoid-page";
    };
    if (avoid("page-break-inside")) state |= flow::KeepTogether;
    if (avoid("page-break-after")) state |= flow::KeepNext;
    if (avoid("page-break-before")) state |= flow::KeepPrevious;
    state |= (fmt.blockStyles.value(QStringLiteral("widows")).toInt() & 15) << 8;
    state |= (fmt.blockStyles.value(QStringLiteral("orphans")).toInt() & 15) << 12;
    const bool rtl = fmt.direction == u"rtl";
    if (rtl) state |= flow::ExplicitRtl;
    if (fmt.direction == u"ltr") state |= flow::ExplicitLtr;
    if (fmt.alignment == u"justify") state |= flow::Justify;
    if (fmt.alignment == u"left" || fmt.alignment == (rtl ? u"end" : u"start")) state |= flow::AlignLeft;
    if (fmt.alignment == u"right" || fmt.alignment == (rtl ? u"start" : u"end")) state |= flow::AlignRight;
    if (state) parts << QStringLiteral("-qt-user-state:%1").arg(flow::marker | state);
    QString attrs;
    if (!fmt.classes.isEmpty()) attrs += QStringLiteral(" class=\"%1\"").arg(fmt.classes.toHtmlEscaped());
    if (!fmt.id.isEmpty()) attrs += QStringLiteral(" id=\"%1\"").arg(fmt.id.toHtmlEscaped());
    if (!fmt.direction.isEmpty()) attrs += QStringLiteral(" dir=\"%1\"").arg(fmt.direction);
    if (!parts.isEmpty()) attrs += QStringLiteral(" style=\"%1\"").arg(parts.join(QLatin1Char(';')).toHtmlEscaped());
    return attrs;
}

class Walker
{
public:
    Walker(const HtmlConvertOptions &opts, const CssLite &css, HtmlConvertResult &result)
        : m_opts(opts), m_css(css), m_result(result), m_baseDir(opts.baseDir)
    {
        if (!m_baseDir.isEmpty() && !m_baseDir.endsWith(QLatin1Char('/')))
            m_baseDir.append(QLatin1Char('/'));
    }

    void run(const QDomElement &root)
    {
        InlineFmt fmt;
        const auto parent = root.parentNode().toElement();
        if (!parent.isNull() && localTagName(parent.tagName()) == QStringLiteral("html"))
            fmt = mergedFmt(parent, QStringLiteral("html"), fmt, true);
        walkNode(root, fmt);
        flushBlock();
    }

    void runChildren(const QDomNode &node)
    {
        InlineFmt fmt;
        walkChildren(node, fmt);
        flushBlock();
    }

private:
    const HtmlConvertOptions &m_opts;
    const CssLite &m_css;
    HtmlConvertResult &m_result;
    QString m_baseDir;

    QString m_out;
    bool m_blockActive = false;
    QString m_blockTag = QStringLiteral("p");
    QString m_blockStyle;
    QString m_blockContent;
    QStringList m_curAnchors;
    QStringList m_queuedAnchors;
    QStringList m_pendingAnchors;
    bool m_pendingSpace = false;
    QChar m_lastChar = QLatin1Char(' ');
    bool m_hasLast = false;
    int m_blockCount = 0;
    int m_imageCount = 0;

    QString baseStyle(const InlineFmt &fmt) const
    {
        return styleAttr(fmt);
    }

    void flushBlock()
    {
        if (!m_blockActive)
            return;
        const QString textOnly = decodeEntities(QString(m_blockContent).remove(QRegularExpression(QStringLiteral("<[^>]*>"))));
        const bool meaningful = !textOnly.trimmed().isEmpty() || m_blockContent.contains(QStringLiteral("<img"));
        if (meaningful) {
            QString style = m_blockStyle;
            m_out += QLatin1Char('<') + m_blockTag + style + QLatin1Char('>') + m_blockContent + QStringLiteral("</")
                     + m_blockTag + QStringLiteral(">\n");
            for (const QString &a : std::as_const(m_curAnchors)) {
                if (!m_result.anchors.contains(a))
                    m_result.anchors.insert(a, m_blockCount);
            }
            ++m_blockCount;
        } else {
            for (int i = m_curAnchors.size() - 1; i >= 0; --i)
                m_pendingAnchors.prepend(m_curAnchors.at(i));
        }
        m_blockActive = false;
        m_blockContent.clear();
        m_curAnchors.clear();
        m_pendingSpace = false;
        m_hasLast = false;
        m_lastChar = QLatin1Char(' ');
    }

    void openBlock(const QString &tag, const QString &style)
    {
        flushBlock();
        m_blockActive = true;
        m_blockTag = tag;
        m_blockStyle = style;
        m_blockContent.clear();
        m_curAnchors = m_pendingAnchors + m_queuedAnchors;
        m_pendingAnchors.clear();
        m_queuedAnchors.clear();
        m_pendingSpace = false;
        m_hasLast = false;
        m_lastChar = QLatin1Char(' ');
    }

    void ensureBlock(const InlineFmt &fmt)
    {
        if (!m_blockActive)
            openBlock(QStringLiteral("p"), baseStyle(fmt));
    }

    void queueAnchor(const QString &id)
    {
        if (!id.isEmpty())
            m_queuedAnchors.append(id);
    }

    void addPendingAnchor(const QString &id)
    {
        if (id.isEmpty())
            return;
        if (m_blockActive)
            m_curAnchors.append(id);
        else
            m_pendingAnchors.append(id);
    }

    void addInlineAnchor(const QDomElement &el)
    {
        const QString id = attrOf(el, QStringLiteral("id"));
        if (!id.isEmpty())
            addPendingAnchor(id);
        if (localTagName(el.tagName()) == QStringLiteral("a")) {
            const QString name = attrOf(el, QStringLiteral("name"));
            if (!name.isEmpty())
                addPendingAnchor(name);
        }
    }

    void queueBlockAnchors(const QDomElement &el)
    {
        const QString id = attrOf(el, QStringLiteral("id"));
        if (!id.isEmpty())
            queueAnchor(id);
        if (localTagName(el.tagName()) == QStringLiteral("a")) {
            const QString name = attrOf(el, QStringLiteral("name"));
            if (!name.isEmpty())
                queueAnchor(name);
        }
    }

    void appendRaw(const QString &html)
    {
        ensureBlock(InlineFmt());
        m_blockContent += html;
        m_pendingSpace = false;
    }

    void appendText(const QString &raw, const InlineFmt &fmt)
    {
        if (raw.isEmpty())
            return;
        ensureBlock(fmt);

        bool leadingSpace = false;
        bool trailingSpace = false;
        QString core;
        core.reserve(raw.size());
        bool inSpace = false;
        bool seenNonSpace = false;
        for (const QChar c : raw) {
            if (isSpaceChar(c)) {
                if (!seenNonSpace)
                    leadingSpace = true;
                else
                    inSpace = true;
            } else {
                if (inSpace) {
                    core.append(QLatin1Char(' '));
                    inSpace = false;
                }
                core.append(c);
                seenNonSpace = true;
            }
        }
        trailingSpace = inSpace;
        if (core.isEmpty()) {
            if (!m_blockContent.isEmpty())
                m_pendingSpace = true;
            return;
        }

        if (!m_blockContent.isEmpty() && (m_pendingSpace || leadingSpace) && m_hasLast
            && m_lastChar != QLatin1Char(' ')) {
            const QChar first = core.at(0);
            if (!(isCjkChar(m_lastChar) || isCjkChar(first)))
                m_blockContent += QLatin1Char(' ');
        }
        m_blockContent += formatOpen(fmt) + escapeHtml(core).replace(QLatin1Char('\n'), QLatin1Char(' '))
                          + formatClose(fmt);
        m_lastChar = core.at(core.size() - 1);
        m_hasLast = true;
        m_pendingSpace = trailingSpace;
    }

    QString resolveImage(const QString &src)
    {
        if (src.isEmpty() || m_imageCount > 300)
            return QString();
        if (src.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
            const qsizetype comma = src.indexOf(QLatin1Char(','));
            const qsizetype b64 = src.indexOf(QStringLiteral(";base64"), 0, Qt::CaseInsensitive);
            if (comma < 0 || b64 < 0 || b64 > comma || !m_opts.imageBytesSink)
                return QString();
            const QByteArray bytes = QByteArray::fromBase64(src.mid(comma + 1).toLatin1());
            if (bytes.isEmpty())
                return QString();
            const QString url = m_opts.imageBytesSink(bytes);
            if (!url.isEmpty())
                ++m_imageCount;
            return url;
        }
        if (src.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("//")))
            return QString();
        if (!m_opts.imageResolver)
            return QString();
        const QString path = m_opts.localFile ? src : joinZipPath(m_baseDir, src);
        const QString url = m_opts.imageResolver(path);
        if (!url.isEmpty())
            ++m_imageCount;
        return url;
    }

    void appendImage(const QString &url, const InlineFmt &fmt = {})
    {
        if (url.isEmpty())
            return;
        ensureBlock(fmt);
        QString extra;
        if (!fmt.floatSide.isEmpty()) extra += QStringLiteral(" style=\"float:%1\"").arg(fmt.floatSide);
        if (fmt.imageWidth) extra += QStringLiteral(" width=\"%1\"").arg(fmt.imageWidth);
        if (fmt.imageHeight) extra += QStringLiteral(" height=\"%1\"").arg(fmt.imageHeight);
        m_blockContent += formatOpen(fmt) + QStringLiteral("<img src=\"%1\"%2 />").arg(url.toHtmlEscaped(), extra) + formatClose(fmt);
        m_pendingSpace = false;
    }

    InlineFmt mergedFmt(const QDomElement &el, const QString &tag, InlineFmt fmt, bool isBlock = false)
    {
        const QString id = attrOf(el, QStringLiteral("id"));
        const auto merged = m_css.propsFor(tag, id, classListOf(el), el);
        auto direction = attrOf(el, QStringLiteral("dir")).toLower();
        const auto cssDirection = merged.values.value(QStringLiteral("direction"));
        if (cssDirection == u"rtl" || cssDirection == u"ltr") direction = cssDirection;
        if (direction == u"auto" && isBlock) {
            direction = el.text().isRightToLeft() ? QStringLiteral("rtl") : QStringLiteral("ltr");
        }
        if (!isBlock) {
            const auto bidi = merged.values.value(QStringLiteral("unicode-bidi"));
            const bool override = tag == u"bdo" || bidi == u"bidi-override" || bidi == u"isolate-override";
            const bool isolate = tag == u"bdi" || bidi == u"isolate" || bidi == u"plaintext" ||
                                 bidi == u"isolate-override" || !direction.isEmpty();
            if (isolate || override || bidi == u"embed") {
                const bool rtl = direction == u"rtl" || (direction.isEmpty() && fmt.direction == u"rtl");
                const bool automatic = direction == u"auto" || bidi == u"plaintext" || (tag == u"bdi" && direction.isEmpty());
                if (isolate) {
                    fmt.bidiOpen.append(QChar(automatic ? 0x2068 : rtl ? 0x2067 : 0x2066));
                    fmt.bidiClose.prepend(QChar(0x2069));
                }
                if (override || bidi == u"embed") {
                    fmt.bidiOpen.append(QChar(override ? (rtl ? 0x202e : 0x202d) : (rtl ? 0x202b : 0x202a)));
                    fmt.bidiClose.prepend(QChar(0x202c));
                }
            }
        }
        if (direction == u"ltr" || direction == u"rtl") fmt.direction = direction;
        if (tag == u"img") {
            auto side = CssLite::reflowValue(QStringLiteral("float"), merged.values.value(QStringLiteral("float"),
                                             attrOf(el, QStringLiteral("align")).toLower()));
            if (side == u"inline-start" || side == u"inline-end")
                side = ((side == u"inline-start") == (fmt.direction == u"rtl")) ? QStringLiteral("right") : QStringLiteral("left");
            fmt.floatSide = side;
            auto dimension = [&](const QString &key) {
                auto value = merged.values.value(key, attrOf(el, key));
                if (value.endsWith(QStringLiteral("px"))) value.chop(2);
                const auto px = value.toDouble();
                return px >= 1 && px <= 16384 ? qRound(px) : 0;
            };
            fmt.imageWidth = dimension(QStringLiteral("width"));
            fmt.imageHeight = dimension(QStringLiteral("height"));
        }

        if (tag == QStringLiteral("a"))
            fmt.href = readingLink(attrOf(el, QStringLiteral("href")));
        if (tag == QStringLiteral("b") || tag == QStringLiteral("strong"))
            fmt.bold = true;
        else if (tag == QStringLiteral("i") || tag == QStringLiteral("em") || tag == QStringLiteral("cite")
                 || tag == QStringLiteral("var"))
            fmt.italic = true;
        else if (tag == QStringLiteral("u") || tag == QStringLiteral("ins"))
            fmt.underline = true;
        else if (tag == QStringLiteral("s") || tag == QStringLiteral("strike") || tag == QStringLiteral("del"))
            fmt.strike = true;
        else if (tag == QStringLiteral("code") || tag == QStringLiteral("kbd") || tag == QStringLiteral("samp")
                 || tag == QStringLiteral("tt"))
            fmt.code = true;
        else if (tag == QStringLiteral("sup"))
            fmt.sup = true;
        else if (tag == QStringLiteral("sub"))
            fmt.sub = true;

        if (isBlock) {
            fmt.classes = attrOf(el, QStringLiteral("class"));
            fmt.id = id;
            const auto inherited = fmt.blockStyles;
            fmt.blockStyles.clear();
            for (const auto &key : {QStringLiteral("line-height"), QStringLiteral("text-indent"), QStringLiteral("white-space"),
                                    QStringLiteral("orphans"), QStringLiteral("widows"), QStringLiteral("text-wrap-style")})
                if (inherited.contains(key)) fmt.blockStyles.insert(key, inherited.value(key));
        }
        for (auto it = merged.values.cbegin(); it != merged.values.cend(); ++it) {
            auto key = it.key();
            const auto raw = it.value();
            if (key.endsWith(QStringLiteral("writing-mode")) && (raw.startsWith(QStringLiteral("vertical")) || raw.startsWith(QStringLiteral("tb-")))) {
                if (isBlock && (!m_result.vertical || tag == QStringLiteral("body"))) {
                    m_result.vertical = true;
                    m_result.verticalLtr = raw.endsWith(QStringLiteral("-lr"));
                }
                continue;
            }
            if (key == u"direction") continue;
            if (key == QStringLiteral("text-decoration")) {
                fmt.underline = raw.contains(QStringLiteral("underline"));
                fmt.strike = raw.contains(QStringLiteral("line-through"));
                continue;
            }
            if (key == QStringLiteral("vertical-align")) {
                fmt.sup = raw == QStringLiteral("super");
                fmt.sub = raw == QStringLiteral("sub");
                continue;
            }
            if (key == QStringLiteral("font-family") && raw.contains(QStringLiteral("mono"), Qt::CaseInsensitive))
                fmt.code = true;
            const auto value = CssLite::reflowValue(key, raw);
            if (value.isEmpty()) continue;
            if (isBlock && (key == u"text-wrap" || key == u"text-wrap-style")) {
                fmt.blockStyles.insert(QStringLiteral("text-wrap-style"), value);
                continue;
            }
            if (key == QStringLiteral("font-family") || key == QStringLiteral("font-size") || key == QStringLiteral("color")
                || key == QStringLiteral("background-color") || key == QStringLiteral("letter-spacing") || key == QStringLiteral("word-spacing"))
                fmt.inlineStyles.insert(key, value);
            else if (isBlock && (key.startsWith(QStringLiteral("margin-")) || key.startsWith(QStringLiteral("padding-")) || key.contains(QStringLiteral("break-")) || key == u"widows" || key == u"orphans"
                     || key == QStringLiteral("text-indent") || key == QStringLiteral("line-height") || key == QStringLiteral("white-space"))) {
                if (key.startsWith(QStringLiteral("break-"))) key.prepend(QStringLiteral("page-"));
                if (key.startsWith(QStringLiteral("padding-")) && tag != QStringLiteral("th") && tag != QStringLiteral("td")) {
                    key.replace(QStringLiteral("padding-"), QStringLiteral("margin-"));
                    if (fmt.blockStyles.contains(key)) continue;
                }
                fmt.blockStyles.insert(key, value);
            }
        }
        if (fmt.direction == QStringLiteral("rtl") && tag == QStringLiteral("body")) m_result.rightToLeft = true;
        if (merged.set & CssProps::SetBold)
            fmt.bold = merged.bold;
        if (merged.set & CssProps::SetItalic)
            fmt.italic = merged.italic;

        if (isBlock) {
            if (merged.set & CssProps::SetAlign) {
                fmt.alignment = merged.values.value(QStringLiteral("text-align"));
                fmt.center = merged.center;
                fmt.right = merged.right;
            }
            const QString alignAttr = attrOf(el, QStringLiteral("align")).toLower();
            if (alignAttr == QStringLiteral("center")) {
                fmt.center = true;
                fmt.right = false;
            } else if (alignAttr == QStringLiteral("right")) {
                fmt.right = true;
                fmt.center = false;
            }
        }
        return fmt;
    }

    bool isHidden(const QDomElement &el, const QString &tag) const
    {
        const QString id = attrOf(el, QStringLiteral("id"));
        CssProps props = m_css.propsFor(tag, id, classListOf(el), el);
        return props.hidden;
    }

    void walkChildren(const QDomNode &node, const InlineFmt &fmt)
    {
        for (QDomNode c = node.firstChild(); !c.isNull(); c = c.nextSibling())
            walkNode(c, fmt);
    }

    void walkNode(const QDomNode &node, const InlineFmt &fmt)
    {
        if (node.isText() || node.isCDATASection()) {
            appendText(node.nodeValue(), fmt);
            return;
        }
        if (!node.isElement())
            return;
        const QDomElement el = node.toElement();
        const QString tag = localTagName(el.tagName());
        if (tag.isEmpty())
            return;
        if (skipTags().contains(tag))
            return;
        if (isHidden(el, tag))
            return;

        if (tag == QStringLiteral("br")) {
            ensureBlock(fmt);
            m_blockContent += QStringLiteral("<br/>");
            m_pendingSpace = false;
            m_hasLast = false;
            return;
        }
        if (tag == QStringLiteral("img")) {
            addInlineAnchor(el);
            appendImage(resolveImage(attrOf(el, QStringLiteral("src"))), mergedFmt(el, tag, fmt, false));
            return;
        }
        if (tag == QStringLiteral("image")) {
            appendImage(resolveImage(attrOf(el, QStringLiteral("href"))), fmt);
            return;
        }
        if (tag == QStringLiteral("math")) {
            const bool display = attrOf(el, QStringLiteral("display")) == QStringLiteral("block");
            if (display) openBlock(QStringLiteral("p"), QStringLiteral(" style=\"text-align:center\""));
            ensureBlock(fmt);
            if (m_pendingSpace) m_blockContent += QLatin1Char(' ');
            appendRaw(xmlMathMarkup(el));
            m_hasLast = false;
            if (display) flushBlock();
            return;
        }
        if (tag == QStringLiteral("wbr"))
            return;
        if (tag == QStringLiteral("svg")) {
            handleBlock(tag, el, fmt);
            return;
        }
        if (isBlockTag(tag)) {
            handleBlock(tag, el, fmt);
            return;
        }

        // Inline elements.
        addInlineAnchor(el);
        InlineFmt f2 = mergedFmt(el, tag, fmt, false);
        if (tag == QStringLiteral("q")) {
            ensureBlock(f2);
            m_blockContent += QStringLiteral("“");
            walkChildren(el, f2);
            ensureBlock(f2);
            m_blockContent += QStringLiteral("”");
            m_hasLast = false;
            return;
        }
        if (tag == QStringLiteral("ruby")) {
            ensureBlock(f2);
            if (m_pendingSpace) m_blockContent += QLatin1Char(' ');
            appendRaw(renderRuby(el));
            m_hasLast = false;
            return;
        }
        walkChildren(el, f2);
    }

    static QString renderRuby(const QDomElement &el)
    {
        QString base, result;
        for (auto c = el.firstChild(); !c.isNull(); c = c.nextSibling()) {
            const auto part = c.isElement() ? localTagName(c.toElement().tagName()) : QString();
            if (part == QStringLiteral("rt")) {
                result += rubyMarkup(base.trimmed(), c.toElement().text().trimmed());
                base.clear();
            } else if (part != QStringLiteral("rp") && part != QStringLiteral("rtc")) {
                base += plainTextOf(c);
            }
        }
        return result + base.toHtmlEscaped();
    }

    void collectCellHtml(const QDomNode &node, const InlineFmt &fmt, QString &buf)
    {
        if (node.isText() || node.isCDATASection()) {
            const QString t = collapseText(node.nodeValue());
            if (!t.isEmpty()) {
                if (!buf.isEmpty() && !buf.endsWith(QLatin1Char(' ')) && !buf.endsWith(QStringLiteral("<br/>")))
                    buf += QLatin1Char(' ');
                buf += formatOpen(fmt) + escapeHtml(t) + formatClose(fmt);
            }
            return;
        }
        if (!node.isElement())
            return;
        const QDomElement el = node.toElement();
        const QString tag = localTagName(el.tagName());
        if (isHidden(el, tag)) return;
        if (tag == QStringLiteral("table") && m_tableDepth < 12) {
            buf += tableHtml(el, fmt);
            return;
        }
        if (tag == QStringLiteral("math")) {
            buf += xmlMathMarkup(el);
            return;
        }
        if (tag == QStringLiteral("ruby")) {
            buf += renderRuby(el);
            return;
        }
        if (skipTags().contains(tag) || tag == QStringLiteral("svg"))
            return;
        const QString id = attrOf(el, QStringLiteral("id"));
        if (!id.isEmpty() && !m_result.anchors.contains(id))
            m_result.anchors.insert(id, m_blockCount);
        if (tag == QStringLiteral("br")) {
            buf += QStringLiteral("<br/>");
            return;
        }
        if (tag == QStringLiteral("img") || tag == QStringLiteral("image")) {
            const QString url = resolveImage(attrOf(el, tag == QStringLiteral("img") ? QStringLiteral("src")
                                                                                      : QStringLiteral("href")));
            if (!url.isEmpty())
                buf += QStringLiteral("<img src=\"%1\" />").arg(url);
            return;
        }
        if (tag == QStringLiteral("p") || tag == QStringLiteral("div") || tag == QStringLiteral("li")
            || tag == QStringLiteral("h1") || tag == QStringLiteral("h2") || tag == QStringLiteral("h3")
            || tag == QStringLiteral("blockquote") || tag == QStringLiteral("tr")) {
            if (!buf.isEmpty() && !buf.endsWith(QStringLiteral("<br/>")))
                buf += QStringLiteral("<br/>");
            InlineFmt f2 = mergedFmt(el, tag, fmt, false);
            for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling())
                collectCellHtml(c, f2, buf);
            return;
        }
        InlineFmt f2 = mergedFmt(el, tag, fmt, false);
        for (QDomNode c = el.firstChild(); !c.isNull(); c = c.nextSibling())
            collectCellHtml(c, f2, buf);
    }

    void handleTable(const QDomElement &el, const InlineFmt &fmt)
    {
        flushBlock();
        queueBlockAnchors(el);
        m_pendingAnchors += m_queuedAnchors;
        m_queuedAnchors.clear();
        m_out += tableHtml(el, fmt);
    }

    int m_tableDepth = 0;
    QString tableHtml(const QDomElement &el, const InlineFmt &parent)
    {
        ++m_tableDepth;
        const auto fmt = mergedFmt(el, QStringLiteral("table"), parent, true);
        QString caption;
        QString table = QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"6\"%1>\n").arg(styleAttr(fmt));
        for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (n.isText() || !n.isElement())
                continue;
            const QDomElement child = n.toElement();
            const QString ct = localTagName(child.tagName());
            if (isHidden(child, ct)) continue;
            if (ct == QStringLiteral("caption")) {
                const auto f = mergedFmt(child, ct, fmt, true);
                for (auto part = child.firstChild(); !part.isNull(); part = part.nextSibling())
                    collectCellHtml(part, f, caption);
                if (!caption.trimmed().isEmpty()) {
                    caption = QStringLiteral("<p align=\"center\"><b>%1</b></p>").arg(caption);
                    ++m_blockCount;
                }
            } else if (ct == QStringLiteral("tr")) {
                appendTableRow(table, child, fmt);
            } else if (ct == QStringLiteral("thead") || ct == QStringLiteral("tbody")
                       || ct == QStringLiteral("tfoot")) {
                const auto group = mergedFmt(child, ct, fmt, true);
                if (ct == QStringLiteral("thead")) table += QStringLiteral("<thead>");
                for (QDomNode r = child.firstChild(); !r.isNull(); r = r.nextSibling()) {
                    if (r.isElement() && localTagName(r.toElement().tagName()) == QStringLiteral("tr"))
                        appendTableRow(table, r.toElement(), group);
                }
                if (ct == QStringLiteral("thead")) table += QStringLiteral("</thead>");
            }
        }
        table += QStringLiteral("</table>\n");
        --m_tableDepth;
        return caption + table;
    }

    void appendTableRow(QString &table, const QDomElement &tr, const InlineFmt &fmt)
    {
        if (isHidden(tr, QStringLiteral("tr"))) return;
        const auto row = mergedFmt(tr, QStringLiteral("tr"), fmt, true);
        table += QStringLiteral("<tr%1>").arg(styleAttr(row));
        for (QDomNode c = tr.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (!c.isElement())
                continue;
            const QDomElement cell = c.toElement();
            const QString tag = localTagName(cell.tagName());
            if (tag != QStringLiteral("td") && tag != QStringLiteral("th"))
                continue;
            if (isHidden(cell, tag)) continue;
            QString content;
            InlineFmt f2 = row;
            if (tag == QStringLiteral("th")) f2.bold = true;
            f2 = mergedFmt(cell, tag, f2, true);
            auto props = m_css.propsFor(tag, attrOf(cell, QStringLiteral("id")), classListOf(cell), cell);
            QString width = props.values.value(QStringLiteral("width"), attrOf(cell, QStringLiteral("width"))).trimmed();
            static const QRegularExpression length(QStringLiteral(R"(^(\d{1,4}(?:\.\d{1,2})?)(%|px)?$)"));
            const auto match = length.match(width);
            const int colspan = qBound(1, attrOf(cell, QStringLiteral("colspan")).toInt(), 256);
            const int rowspan = qBound(1, attrOf(cell, QStringLiteral("rowspan")).toInt(), 1024);
            QString bg = f2.inlineStyles.value(QStringLiteral("background-color"));
            if (bg.isEmpty()) bg = CssLite::reflowValue(QStringLiteral("background-color"), attrOf(cell, QStringLiteral("bgcolor")));
            if (!bg.isEmpty()) {
                f2.blockStyles.insert(QStringLiteral("background-color"), bg);
                f2.inlineStyles.remove(QStringLiteral("background-color"));
            }
            const auto vertical = props.values.value(QStringLiteral("vertical-align"), attrOf(cell, QStringLiteral("valign")));
            if (vertical == QStringLiteral("middle") || vertical == QStringLiteral("bottom") || vertical == QStringLiteral("top"))
                f2.blockStyles.insert(QStringLiteral("vertical-align"), vertical);
            for (QDomNode cn = cell.firstChild(); !cn.isNull(); cn = cn.nextSibling())
                collectCellHtml(cn, f2, content);
            content = content.trimmed();
            while (content.endsWith(QStringLiteral("<br/>")))
                content.chop(5);
            if (content.isEmpty())
                content = QStringLiteral("&nbsp;");
            table += QLatin1Char('<') + tag + styleAttr(f2);
            if (match.hasMatch()) {
                const bool percent = match.captured(2) == QStringLiteral("%");
                int value = qBound(1, qRound(match.captured(1).toDouble()), percent ? 100 : 2048);
                table += QStringLiteral(" width=\"%1%2\"").arg(value).arg(percent ? QStringLiteral("%") : QString());
            }
            if (colspan > 1)
                table += QStringLiteral(" colspan=\"%1\"").arg(colspan);
            if (rowspan > 1)
                table += QStringLiteral(" rowspan=\"%1\"").arg(rowspan);
            table += QLatin1Char('>') + content + QStringLiteral("</") + tag + QLatin1Char('>');
            ++m_blockCount;
        }
        table += QStringLiteral("</tr>\n");
    }

    void walkSvgImages(const QDomNode &node)
    {
        if (!node.isElement())
            return;
        const QDomElement el = node.toElement();
        const QString tag = localTagName(el.tagName());
        if (tag == QStringLiteral("image")) {
            appendImage(resolveImage(attrOf(el, QStringLiteral("href"))));
            return;
        }
        if (tag == QStringLiteral("script") || tag == QStringLiteral("style"))
            return;
        for (QDomNode c = node.firstChild(); !c.isNull(); c = c.nextSibling())
            walkSvgImages(c);
    }

    void handleList(const QDomElement &el, bool ordered, int level, const InlineFmt &fmt)
    {
        flushBlock();
        queueBlockAnchors(el);
        m_pendingAnchors += m_queuedAnchors;
        m_queuedAnchors.clear();
        int index = 1;
        for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
            if (!n.isElement()) {
                if (n.isText() && !n.nodeValue().trimmed().isEmpty())
                    walkNode(n, fmt);
                continue;
            }
            const QDomElement li = n.toElement();
            const QString lt = localTagName(li.tagName());
            if (lt != QStringLiteral("li")) {
                walkNode(n, fmt);
                continue;
            }
            queueBlockAnchors(li);
            InlineFmt lf = mergedFmt(li, QStringLiteral("li"), fmt, true);
            lf.indent = fmt.indent + 24 + level * 22;
            lf.center = false;
            lf.right = false;
            openBlock(QStringLiteral("p"), baseStyle(lf));
            const QString marker = ordered ? QStringLiteral("%1. ").arg(index) : QStringLiteral("• ");
            m_blockContent += escapeHtml(marker);
            m_hasLast = true;
            m_lastChar = QLatin1Char(' ');
            ++index;
            for (QDomNode c = li.firstChild(); !c.isNull(); c = c.nextSibling()) {
                if (c.isElement()) {
                    const QString ct = localTagName(c.toElement().tagName());
                    if (ct == QStringLiteral("ul") || ct == QStringLiteral("ol")) {
                        handleList(c.toElement(), ct == QStringLiteral("ol"), level + 1, fmt);
                        continue;
                    }
                }
                walkNode(c, lf);
            }
        }
        flushBlock();
    }

    void handleBlock(const QString &tag, const QDomElement &el, const InlineFmt &fmt)
    {
        if (tag == QStringLiteral("html")) {
            walkChildrenOfHtml(el, fmt);
            return;
        }
        if (tag == QStringLiteral("body")) {
            addPendingAnchor(attrOf(el, QStringLiteral("id")));
            walkChildren(el, mergedFmt(el, tag, fmt, true));
            return;
        }

        // Transparent containers.
        if (tag == QStringLiteral("div") || tag == QStringLiteral("section") || tag == QStringLiteral("article")
            || tag == QStringLiteral("main") || tag == QStringLiteral("header") || tag == QStringLiteral("footer")
            || tag == QStringLiteral("aside") || tag == QStringLiteral("nav") || tag == QStringLiteral("figure")
            || tag == QStringLiteral("figcaption") || tag == QStringLiteral("address")
            || tag == QStringLiteral("details") || tag == QStringLiteral("summary") || tag == QStringLiteral("form")
            || tag == QStringLiteral("fieldset") || tag == QStringLiteral("legend")
            || tag == QStringLiteral("listing")) {
            flushBlock();
            const QString id = attrOf(el, QStringLiteral("id"));
            if (!id.isEmpty())
                addPendingAnchor(id);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            const QString align = attrOf(el, QStringLiteral("align")).toLower();
            if (align == QStringLiteral("center"))
                f2.center = true;
            else if (align == QStringLiteral("right"))
                f2.right = true;
            walkChildren(el, f2);
            return;
        }
        if (tag == QStringLiteral("center")) {
            flushBlock();
            const QString id = attrOf(el, QStringLiteral("id"));
            if (!id.isEmpty())
                addPendingAnchor(id);
            InlineFmt f2 = fmt;
            f2.center = true;
            f2.right = false;
            walkChildren(el, f2);
            return;
        }
        if (tag == QStringLiteral("blockquote")) {
            flushBlock();
            const QString id = attrOf(el, QStringLiteral("id"));
            if (!id.isEmpty())
                addPendingAnchor(id);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            f2.indent = fmt.indent + 28;
            walkChildren(el, f2);
            return;
        }
        if (tag == QStringLiteral("p")) {
            queueBlockAnchors(el);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            if (f2.center)
                f2.right = false;
            openBlock(QStringLiteral("p"), baseStyle(f2));
            walkChildren(el, f2);
            return;
        }
        if (tag.startsWith(QLatin1Char('h')) && tag.size() == 2 && tag.at(1) >= QLatin1Char('1')
            && tag.at(1) <= QLatin1Char('6')) {
            queueBlockAnchors(el);
            const int level = qBound(1, tag.at(1).digitValue(), 4);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            openBlock(QStringLiteral("h%1").arg(level), baseStyle(f2));
            if (m_result.firstHeading.isEmpty() && level <= 2) {
                m_result.firstHeading = collapseWhitespace(plainTextOf(el, true));
            }
            walkChildren(el, f2);
            return;
        }
        if (tag == QStringLiteral("pre")) {
            queueBlockAnchors(el);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            f2.indent = fmt.indent + 14;
            openBlock(QStringLiteral("p"), baseStyle(f2));
            QString text = el.text();
            text = normalizeNewlines(text);
            const QStringList lines = text.split(QLatin1Char('\n'));
            QStringList rendered;
            for (const QString &line : lines) {
                QString escaped = escapeHtml(line);
                escaped.replace(QStringLiteral("\t"), QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;"));
                static const QRegularExpression leadRe(QStringLiteral("^ +"));
                const auto m = leadRe.match(escaped);
                if (m.hasMatch())
                    escaped.replace(0, m.capturedLength(), QString(m.capturedLength(), QLatin1Char(' ')).replace(QLatin1Char(' '), QStringLiteral("&nbsp;")));
                rendered.append(escaped);
            }
            while (!rendered.isEmpty() && rendered.first().trimmed().isEmpty())
                rendered.removeFirst();
            while (!rendered.isEmpty() && rendered.last().trimmed().isEmpty())
                rendered.removeLast();
            m_blockContent = QStringLiteral("<code>") + rendered.join(QStringLiteral("<br/>")) + QStringLiteral("</code>");
            m_hasLast = false;
            return;
        }
        if (tag == QStringLiteral("ul") || tag == QStringLiteral("ol")) {
            handleList(el, tag == QStringLiteral("ol"), 0, fmt);
            return;
        }
        if (tag == QStringLiteral("li")) {
            queueBlockAnchors(el);
            InlineFmt f2 = mergedFmt(el, tag, fmt, true);
            f2.indent = fmt.indent + 24;
            openBlock(QStringLiteral("p"), baseStyle(f2));
            m_blockContent += QStringLiteral("• ");
            walkChildren(el, f2);
            return;
        }
        if (tag == QStringLiteral("dl")) {
            flushBlock();
            addPendingAnchor(attrOf(el, QStringLiteral("id")));
            for (QDomNode n = el.firstChild(); !n.isNull(); n = n.nextSibling()) {
                if (!n.isElement())
                    continue;
                const QDomElement ch = n.toElement();
                const QString ct = localTagName(ch.tagName());
                if (ct == QStringLiteral("dt")) {
                    queueBlockAnchors(ch);
                    ensureBlock(fmt);
                    openBlock(QStringLiteral("p"), baseStyle(fmt));
                    m_blockContent += QStringLiteral("<b>");
                    walkChildren(ch, fmt);
                    m_blockContent += QStringLiteral("</b>");
                    flushBlock();
                } else if (ct == QStringLiteral("dd")) {
                    queueBlockAnchors(ch);
                    InlineFmt f2 = fmt;
                    f2.indent = fmt.indent + 24;
                    openBlock(QStringLiteral("p"), baseStyle(f2));
                    walkChildren(ch, f2);
                    flushBlock();
                } else {
                    walkNode(n, fmt);
                }
            }
            return;
        }
        if (tag == QStringLiteral("table")) {
            handleTable(el, fmt);
            return;
        }
        if (tag == QStringLiteral("hr")) {
            queueBlockAnchors(el);
            InlineFmt f2 = fmt;
            f2.center = true;
            f2.right = false;
            f2.indent = 0;
            openBlock(QStringLiteral("p"), baseStyle(f2));
            m_blockContent = QStringLiteral("＊　＊　＊");
            m_hasLast = true;
            m_lastChar = QChar(u'＊');
            return;
        }
        if (tag == QStringLiteral("svg")) {
            queueBlockAnchors(el);
            InlineFmt f2 = fmt;
            f2.center = true;
            f2.right = false;
            f2.indent = 0;
            openBlock(QStringLiteral("p"), baseStyle(f2));
            walkSvgImages(el);
            return;
        }
        // Unknown block-like tag: transparent wrapper.
        flushBlock();
        const QString id = attrOf(el, QStringLiteral("id"));
        if (!id.isEmpty())
            addPendingAnchor(id);
        walkChildren(el, fmt);
    }

    void walkChildrenOfHtml(const QDomElement &html, const InlineFmt &fmt)
    {
        bool hasBody = false;
        for (QDomNode c = html.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (c.isElement() && localTagName(c.toElement().tagName()) == QStringLiteral("body")) {
                hasBody = true;
                break;
            }
        }
        if (hasBody) {
            for (QDomNode c = html.firstChild(); !c.isNull(); c = c.nextSibling()) {
                if (c.isElement() && localTagName(c.toElement().tagName()) == QStringLiteral("body"))
                    walkNode(c, fmt);
            }
        } else {
            walkChildren(html, fmt);
        }
    }

public:
    QString finish()
    {
        flushBlock();
        m_result.html = m_out.trimmed();
        m_result.blockCount = m_blockCount;
        m_result.ok = true;
        return m_result.html;
    }
};

} // namespace

QString localTagName(const QString &name)
{
    const qsizetype colon = name.lastIndexOf(QLatin1Char(':'));
    return (colon >= 0 ? name.mid(colon + 1) : name).toLower();
}

QString sanitizeXmlForDom(const QString &source)
{
    QString s = source;
    s.remove(QChar(0xFEFF));

    // Drop DOCTYPE (including an optional internal subset).
    for (;;) {
        const qsizetype start = s.indexOf(QStringLiteral("<!DOCTYPE"), 0, Qt::CaseInsensitive);
        if (start < 0)
            break;
        qsizetype i = start + 9;
        int bracket = 0;
        while (i < s.size()) {
            const QChar c = s.at(i);
            if (c == QLatin1Char('['))
                ++bracket;
            else if (c == QLatin1Char(']') && bracket > 0)
                --bracket;
            else if (c == QLatin1Char('>') && bracket == 0) {
                ++i;
                break;
            }
            ++i;
        }
        s.remove(start, i - start);
    }

    // HTML named entities -> characters (XML only knows amp/lt/gt/quot/apos).
    static const QRegularExpression entRe(QStringLiteral("&([A-Za-z][A-Za-z0-9]{1,15});"));
    QString out;
    out.reserve(s.size() + 32);
    qsizetype last = 0;
    auto it = entRe.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        const QString name = m.captured(1);
        if (name == QStringLiteral("amp") || name == QStringLiteral("lt") || name == QStringLiteral("gt")
            || name == QStringLiteral("quot") || name == QStringLiteral("apos"))
            continue;
        const QString decoded = decodeEntities(m.captured(0));
        out += QStringView(s).mid(last, m.capturedStart() - last);
        if (decoded != m.captured(0))
            out += decoded;
        else
            out += QStringLiteral("&amp;") + name + QLatin1Char(';');
        last = m.capturedEnd();
    }
    out += QStringView(s).mid(last);
    s = out;

    // Escape bare ampersands so attribute values such as URLs remain well-formed XML.
    static const QRegularExpression bareAmpRe(QStringLiteral("&(?!(?:amp|lt|gt|quot|apos|#[0-9]+|#x[0-9A-Fa-f]+);)"));
    s.replace(bareAmpRe, QStringLiteral("&amp;"));

    // Self-close HTML void tags.
    static const QRegularExpression voidRe(
        QStringLiteral("<(br|hr|img|input|source|area|base|col|embed|param|track|wbr)(?=[\\s/>])([^<>]*?)(?<!/)>"),
        QRegularExpression::CaseInsensitiveOption);
    s.replace(voidRe, QStringLiteral("<\\1\\2/>"));
    return s;
}

HtmlConvertResult convertXhtml(const QString &source, const HtmlConvertOptions &options)
{
    HtmlConvertResult result;
    if (source.trimmed().isEmpty())
        return result;

    QString clean = sanitizeXmlForDom(source);
    // In OPF metadata, <meta> may have body text. Only HTML treats it as void.
    static const QRegularExpression headVoids(
        QStringLiteral("<(link|meta)(?=[\\s/>])([^<>]*?)(?<!/)>"), QRegularExpression::CaseInsensitiveOption);
    clean.replace(headVoids, QStringLiteral("<\\1\\2/>"));
    QDomDocument doc;
    if (!doc.setContent(clean, QDomDocument::ParseOption::PreserveSpacingOnlyNodes))
        return result;

    QDomElement root = doc.documentElement();
    if (root.isNull())
        return result;

    CssLite css;
    if (!options.css.isEmpty())
        css.parse(options.css);

    if (options.styleResolver) {
        const auto sheets = doc.elementsByTagName(QStringLiteral("link"));
        int remaining = 2 * 1024 * 1024;
        for (int i = 0; i < sheets.count() && remaining > 0; ++i) {
            const auto link = sheets.at(i).toElement();
            const auto href = readingLink(attrOf(link, QStringLiteral("href")));
            if (!attrOf(link, QStringLiteral("rel")).contains(QStringLiteral("stylesheet"), Qt::CaseInsensitive)
                || href.isEmpty() || href.contains(QLatin1Char(':')))
                continue;
            const QString text = options.styleResolver(options.localFile ? href : joinZipPath(options.baseDir, href));
            if (text.size() <= remaining) {
                css.parse(text);
                remaining -= int(text.size());
            }
        }
    }

    // Extract inline <style> blocks and <title>.
    const QDomNodeList styles = doc.elementsByTagName(QStringLiteral("style"));
    for (int i = 0; i < styles.count(); ++i) {
        const QString text = styles.at(i).toElement().text();
        if (!text.trimmed().isEmpty())
            css.parse(options.inlineStyles ? options.inlineStyles(text, options.baseDir) : text);
    }

    // Find <title> and <body> by local names (handles namespace prefixes).
    QString title;
    QDomElement body;
    std::function<void(const QDomNode &)> scan = [&](const QDomNode &n) {
        if (!n.isElement())
            return;
        const QDomElement e = n.toElement();
        const QString tag = localTagName(e.tagName());
        const QString id = attrOf(e, QStringLiteral("id"));
        if (!id.isEmpty()) {
            const QStringList roles = (attrOf(e, QStringLiteral("role")) + QLatin1Char(' ')
                + attrOf(e, QStringLiteral("type")) + QLatin1Char(' ') + attrOf(e, QStringLiteral("class")))
                .toLower().simplified().split(QLatin1Char(' '));
            static const QRegularExpression noteId(QStringLiteral(R"(^(?:fn|footnote|endnote|note|ftn)[_-]?\d+$)"),
                                                    QRegularExpression::CaseInsensitiveOption);
            if (roles.contains(QStringLiteral("footnote")) || roles.contains(QStringLiteral("endnote"))
                || roles.contains(QStringLiteral("doc-footnote")) || roles.contains(QStringLiteral("doc-endnote"))
                || (tag != QStringLiteral("a") && noteId.match(id).hasMatch())) {
                QString text = collapseWhitespace(plainTextOf(e));
                if (text.endsWith(QStringLiteral("↩")))
                    text.chop(1);
                result.footnotes.insert(id, text.trimmed());
            }
        }
        if (tag == QStringLiteral("title") && title.isEmpty())
            title = collapseWhitespace(plainTextOf(e, false));
        if (tag == QStringLiteral("body") && body.isNull())
            body = e;
        for (QDomNode c = n.firstChild(); !c.isNull(); c = c.nextSibling())
            scan(c);
    };
    scan(root);
    result.title = title;

    if (!body.isNull() && body.attribute(QStringLiteral("dir")).isEmpty() && !root.attribute(QStringLiteral("dir")).isEmpty())
        body.setAttribute(QStringLiteral("dir"), root.attribute(QStringLiteral("dir")));
    const auto rootStyle = css.propsFor(localTagName(root.tagName()), attrOf(root, QStringLiteral("id")), classListOf(root), root);
    for (auto it = rootStyle.values.cbegin(); it != rootStyle.values.cend(); ++it)
        if (it.key().endsWith(QStringLiteral("writing-mode")) && it.value().startsWith(QStringLiteral("vertical"))) {
            result.vertical = true;
            result.verticalLtr = it.value().endsWith(QStringLiteral("-lr"));
        }
    Walker walker(options, css, result);
    if (!body.isNull())
        walker.run(body);
    else
        walker.run(root);
    walker.finish();
    return result;
}

} // namespace mread
