#include "FixedPage.h"
#include "TextUtils.h"
#include "InlineTypesetter.h"
#include <QTextBlock>
#include <QTextCursor>

#include <QBuffer>
#include <QAbstractTextDocumentLayout>
#include <QDomDocument>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QTextDocument>
#include <algorithm>

namespace mread {
namespace {
QString attr(const QDomElement &e, const QString &name)
{
    if (e.hasAttribute(name)) return e.attribute(name);
    return e.attribute(QStringLiteral("xlink:") + name);
}
qreal dimension(QString spec, qreal total, qreal fallback, qreal em = 16.)
{
    spec = spec.trimmed().toLower();
    qreal scale = 1.;
    if (spec.endsWith(QLatin1Char('%'))) {
        scale = total / 100;
        spec.chop(1);
    } else if (spec.endsWith(QStringLiteral("px"))) spec.chop(2);
    else if (spec.endsWith(QStringLiteral("pt"))) { spec.chop(2); scale = 4. / 3.; }
    else if (spec.endsWith(QStringLiteral("em"))) { spec.chop(2); scale = em; }
    bool ok;
    auto n = spec.toDouble(&ok) * scale;
    return ok && qIsFinite(n) ? qBound(-65536., n, 65536.) : fallback;
}
using namespace Qt::StringLiterals;

class PageText final : public QTextDocument {
    QVariant loadResource(int, const QUrl &) override { return {}; }
public:
    void prepare(const FixedNode &item, const BookData *book = nullptr)
    {
        setUndoRedoEnabled(false);
        setDocumentMargin(0);
        setLayoutEnabled(false);
        QFont base;
        base.setPixelSize(qRound(item.fontSize));
        setDefaultFont(base);
        setHtml(item.html);
        if (book) book->applyFontAliases(this);
        if (item.html.contains(u"mread-inline:/")) {
            auto *objects = new InlineTypesetter(this, base, item.rect.width(), item.rect.height(), item.ink);
            QList<QPair<int, QTextCharFormat>> spans;
            for (auto block = begin(); block.isValid(); block = block.next()) {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto frag = it.fragment();
                    if (!frag.charFormat().isImageFormat()) continue;
                    QTextCharFormat fmt;
                    QString source;
                    if (objects->decode(frag.charFormat().toImageFormat().name(), &fmt, &source)) {
                        for (int i = 0; i < frag.length(); ++i) spans.append({frag.position() + i, fmt});
                    }
                }
            }
            QTextCursor cursor(this);
            for (const auto &[pos, format] : std::as_const(spans)) {
                cursor.setPosition(pos);
                cursor.setPosition(pos + 1, QTextCursor::KeepAnchor);
                cursor.setCharFormat(format);
            }
        }
        setTextWidth(item.rect.width());
        setLayoutEnabled(true);
    }
};

// Rebuild only static drawing primitives. Images use the publication's resource
// resolver below and text remains a selectable layer on top of the artwork.
QByteArray staticShapes(const QDomElement &root)
{
    static const auto allowed = u"svg g path rect circle ellipse line polyline polygon defs linearGradient radialGradient stop clipPath"_s.split(u' ');
    static const auto attributes = u"id viewBox width height x y x1 y1 x2 y2 cx cy rx ry r points d fill fill-rule stroke stroke-width stroke-linecap stroke-linejoin opacity fill-opacity stroke-opacity transform gradientTransform offset stop-color stop-opacity clip-path preserveAspectRatio"_s.split(u' ');
    QDomDocument output;
    bool hasDrawing = false;
    std::function<void(const QDomElement &, QDomNode, int)> copy = [&](const QDomElement &src, QDomNode parent, int level) {
        const auto name = src.tagName().section(u':', -1);
        if (level > 48 || !allowed.contains(name)) return;
        auto dest = output.createElement(name);
        if (level == 0) dest.setAttribute(u"xmlns"_s, u"http://www.w3.org/2000/svg"_s);
        if (level > 0 && name != u"g" && name != u"defs" && name != u"svg") hasDrawing = true;
        const auto attrs = src.attributes();
        for (int i = 0; i < attrs.size(); ++i) {
            const auto key = attrs.item(i).nodeName();
            const auto value = attrs.item(i).nodeValue();
            if (!attributes.contains(key)) continue;
            if (value.contains(u"url(", Qt::CaseInsensitive) && !value.startsWith(u"url(#")) continue;
            dest.setAttribute(key, value);
        }
        if (level == 0) output.appendChild(dest);
        else parent.appendChild(dest);
        for (auto child = src.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
            copy(child, dest, level + 1);
    };
    copy(root, output, 0);
    return hasDrawing ? output.toByteArray(-1) : QByteArray();
}

class Layout {
public:
    FixedPage page;
    const HtmlConvertOptions &opts;
    CssLite css;
    explicit Layout(const HtmlConvertOptions &options) : opts(options) {}
    QString image(const QString &url)
    {
        if (url.startsWith(QStringLiteral("data:image/")) && opts.imageBytesSink && url.contains(QStringLiteral(";base64,")))
            return opts.imageBytesSink(QByteArray::fromBase64(url.section(QLatin1Char(','), 1).toLatin1()));
        if (url.isEmpty() || url.contains(QLatin1Char(':')) || !opts.imageResolver) return {};
        return opts.imageResolver(joinZipPath(opts.baseDir, url));
    }

    CssProps style(const QDomElement &el) const
    {
        return css.propsFor(localTagName(el.tagName()), el.attribute(u"id"_s),
                            el.attribute(u"class"_s).simplified().toLower().split(u' '), el);
    }
    static bool positioned(const CssProps &props)
    {
        const auto pos = props.values.value(u"position"_s);
        return pos == u"absolute" || pos == u"fixed";
    }
    QString markup(const QDomElement &node, int depth = 0)
    {
        if (depth > 64) return {};
        QString text;
        for (auto c = node.firstChild(); !c.isNull(); c = c.nextSibling()) {
            if (c.isText() || c.isCDATASection()) text += c.nodeValue().toHtmlEscaped();
            if (!c.isElement()) continue;
            const auto e = c.toElement();
            const auto tag = localTagName(e.tagName());
            if (tag == u"br") { text += u"<br/>"; continue; }
            const auto props = style(e);
            if (props.hidden || positioned(props)) continue;
            if (tag == u"math") { text += xmlMathMarkup(e); continue; }
            if (tag == u"ruby") {
                QString base;
                for (auto child = e.firstChild(); !child.isNull(); child = child.nextSibling()) {
                    if (child.isText()) base += child.nodeValue();
                    if (!child.isElement()) continue;
                    const auto name = localTagName(child.toElement().tagName());
                    if (name == u"rt") {
                        text += rubyMarkup(base.trimmed(), child.toElement().text());
                        base.clear();
                    } else if (name != u"rp") base += child.toElement().text();
                }
                text += base.toHtmlEscaped();
                continue;
            }
            static const auto inlines = u"span a i b em strong sup sub u s code small big tspan"_s.split(u' ');
            if (!inlines.contains(tag)) continue;
            auto content = markup(e, depth + 1);
            if (tag != u"span" && tag != u"a" && tag != u"tspan") content = u"<%1>%2</%1>"_s.arg(tag, content);
            QStringList rules;
            for (auto it = props.values.cbegin(); it != props.values.cend(); ++it) {
                const auto v = CssLite::reflowValue(it.key(), it.value());
                if (!v.isEmpty()) rules << it.key() + u':' + v;
            }
            if (!rules.isEmpty()) content = u"<span style=\"%1\">%2</span>"_s.arg(rules.join(u';').toHtmlEscaped(), content);
            text += content;
        }
        return text;
    }

    qreal place(const QDomElement &e, const QRectF &container, qreal flow, qreal em, QColor ink, int z, int depth)
    {
        if (depth > 64 || page.items.size() >= 16000) return 0.;
        auto tag = localTagName(e.tagName());
        if (tag == QStringLiteral("script") || tag == QStringLiteral("style") || tag == QStringLiteral("head")) return 0.;
        auto props = style(e);
        if (props.hidden) return 0.;
        const auto value = [&](const char *key) {
            const auto name = QString::fromLatin1(key);
            return props.values.value(name, e.attribute(name));
        };
        const bool absolute = positioned(props)
                           || tag == QStringLiteral("image") || tag == QStringLiteral("text");
        const auto w = container.width(), h = container.height();
        const auto left = dimension(value("left"), w, dimension(value("x"), w, 0), em);
        const auto top = dimension(value("top"), h, dimension(value("y"), h, absolute ? 0 : flow), em);
        const auto width = dimension(value("width"), w, w - left, em);
        const auto height = dimension(value("height"), h, h - top, em);
        const auto x = value("right").isEmpty() ? left : w - width - dimension(value("right"), w, 0);
        const auto y = value("bottom").isEmpty() ? top : h - height - dimension(value("bottom"), h, 0);
        const QRectF rect(container.x() + x, container.y() + y, width, height);
        if (width <= 0 || height <= 0) return 0.;
        if (value("z-index").toInt() != 0) z = value("z-index").toInt();
        const bool heading = tag.size() == 2 && tag.front() == QLatin1Char('h') && tag.back().isDigit();
        const auto px = qBound(3., dimension(value("font-size"), em, heading ? em * 1.65 : em, em), 720.);
        const auto color = value("color").isEmpty() ? value("fill") : value("color");
        if (const QColor c(CssLite::reflowValue(u"color"_s, color)); c.isValid()) ink = c;
        auto bg = value("background-color");
        if (bg.isEmpty()) bg = value("background");
        const QColor paper(CssLite::reflowValue(u"background-color"_s, bg));
        if (tag == QStringLiteral("body") && paper.isValid()) page.paper = paper;
        FixedNode item;
        item.rect = rect;
        item.ink = ink;
        if (tag == u"svg") item.vectorArt = staticShapes(e);
        if (tag == u"text") item.rect.translate(0, -px);
        item.fontSize = px;
        item.z = z;
        item.background = paper;
        const auto rot = value("transform");
        static const QRegularExpression rotate(QStringLiteral(R"(rotate\(\s*(-?[0-9.]+)deg\))"));
        item.rotation = rotate.match(rot).captured(1).toDouble();
        const auto img = tag == QStringLiteral("img") || tag == QStringLiteral("image");
        if (img) item.image = image(attr(e, tag == QStringLiteral("img") ? QStringLiteral("src") : QStringLiteral("href")));
        else {
            static const QRegularExpression url(QStringLiteral(R"re(url\(\s*['"]?([^'")]+)['"]?\s*\))re"));
            QString source = value("background-image");
            if (source.isEmpty()) source = value("background");
            const auto match = url.match(source);
            if (match.hasMatch()) item.image = image(match.captured(1));
        }
        const auto content = tag == u"math" ? xmlMathMarkup(e) : markup(e).trimmed();
        if (!content.isEmpty()) {
            const bool rtl = value("direction") == u"rtl" || e.attribute(u"dir"_s) == u"rtl"
                             || (props.values.value(u"direction"_s).isEmpty() && e.text().isRightToLeft());
            const auto align = props.center ? u"center"_s : props.right || (rtl && !props.hasAlign()) ? u"right"_s : u"left"_s;
            QStringList rules;
            rules << u"margin:0"_s << u"color:"_s + ink.name() << u"text-align:"_s + align
                  << u"font-size:%1px"_s.arg(px) << ((props.bold || heading) ? u"font-weight:bold"_s : u"font-weight:normal"_s);
            if (props.italic) rules << u"font-style:italic"_s;
            for (const auto &key : {u"font-family"_s, u"letter-spacing"_s, u"line-height"_s, u"word-spacing"_s, u"text-decoration"_s}) {
                const auto v = CssLite::reflowValue(key, props.values.value(key));
                if (!v.isEmpty()) rules << key + u':' + v;
            }
            item.html = u"<p dir=\"%1\" style=\"%2\">%3</p>"_s.arg(rtl ? u"rtl"_s : u"ltr"_s, rules.join(u';').toHtmlEscaped(), content);
        }
        if (paper.isValid() || !item.html.isEmpty() || !item.image.isEmpty() || !item.vectorArt.isEmpty()) page.items.append(item);
        qreal used = 0.;
        if (!item.html.isEmpty() && !absolute && value("height").isEmpty()) {
            PageText measure;
            measure.prepare(item);
            used = measure.size().height();
        }
        for (auto c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement()) {
            const auto ct = localTagName(c.tagName());
            if ((ct == u"span" || ct == u"math") && !positioned(style(c))) continue;
            if (ct == QStringLiteral("img") || ct == QStringLiteral("image") || ct == QStringLiteral("svg") || ct == QStringLiteral("p") ||
                ct == QStringLiteral("div") || ct == QStringLiteral("span") || ct == u"math" || ct == QStringLiteral("section") || ct == QStringLiteral("text") ||
                ct == QStringLiteral("figure") || ct == QStringLiteral("g") || ct == QStringLiteral("main") || ct == QStringLiteral("article")
                || (ct.startsWith(QLatin1Char('h')) && ct.size() == 2))
                used += place(c, rect, used, px, ink, z, depth + 1);
        }
        return absolute ? 0 : (img || !value("height").isEmpty() ? height : used);
    }
};

} // namespace

FixedPage layoutFixedPage(const QString &source, const HtmlConvertOptions &options)
{
    Layout builder(options);
    if (!options.css.isEmpty()) builder.css.parse(options.css);
    QDomDocument doc;
    QString xml = sanitizeXmlForDom(source);
    static const QRegularExpression emptyTags(QStringLiteral("<(link|meta)(?=[\\s/>])([^<>]*?)(?<!/)>"), QRegularExpression::CaseInsensitiveOption);
    xml.replace(emptyTags, QStringLiteral("<\\1\\2/>"));
    if (!doc.setContent(xml, QDomDocument::ParseOption::PreserveSpacingOnlyNodes)) return {};
    auto root = doc.documentElement();
    qreal width = dimension(root.attribute(QStringLiteral("width")), 0, 0);
    qreal height = dimension(root.attribute(QStringLiteral("height")), 0, 0);
    const auto viewBox = root.attribute(QStringLiteral("viewBox")).simplified().split(QLatin1Char(' '));
    if (viewBox.size() == 4) {
        width = viewBox.at(2).toDouble();
        height = viewBox.at(3).toDouble();
    }
    const auto metas = doc.elementsByTagName(QStringLiteral("meta"));
    for (int i = 0; i < metas.size(); ++i) {
        const auto m = metas.at(i).toElement();
        if (m.attribute(QStringLiteral("name")).toLower() != QStringLiteral("viewport")) continue;
        const auto content = m.attribute(QStringLiteral("content")).toLower();
        static const QRegularExpression sizes(QStringLiteral(R"((width|height)\s*=\s*([0-9.]+))"));
        auto it = sizes.globalMatch(content);
        while (it.hasNext()) {
            const auto val = it.next();
            if (val.captured(1) == QStringLiteral("width")) width = val.captured(2).toDouble();
            else height = val.captured(2).toDouble();
        }
    }
    builder.page.viewport = QSizeF(width > 0 ? qBound(16., width, 14400.) : 800.,
                                   height > 0 ? qBound(16., height, 14400.) : 1100.);
    const auto links = doc.elementsByTagName(QStringLiteral("link"));
    if (options.styleResolver) for (int i = 0; i < links.size(); ++i) {
        const auto href = links.at(i).toElement().attribute(QStringLiteral("href"));
        if (!href.isEmpty() && !href.contains(QLatin1Char(':')))
            builder.css.parse(options.styleResolver(joinZipPath(options.baseDir, href)));
    }
    const auto styles = doc.elementsByTagName(QStringLiteral("style"));
    for (int i = 0; i < styles.size(); ++i) {
        const auto text = styles.at(i).toElement().text();
        builder.css.parse(options.inlineStyles ? options.inlineStyles(text, options.baseDir) : text);
    }
    const auto body = doc.elementsByTagName(QStringLiteral("body")).at(0).toElement();
    builder.place(body.isNull() ? root : body, QRectF({}, builder.page.viewport), 0, 18, Qt::black, 0, 0);
    std::stable_sort(builder.page.items.begin(), builder.page.items.end(), [](const auto &a, const auto &b) { return a.z < b.z; });
    return builder.page;
}

QByteArray printFixedPages(const BookData &book)
{
    if (book.fixedPages.isEmpty()) return {};
    QByteArray data;
    QBuffer device(&data);
    if (!device.open(QIODevice::WriteOnly)) return {};
    {
        QPdfWriter writer(&device);
        writer.setResolution(72);
        writer.setTitle(book.title);
        writer.setCreator(QStringLiteral("MoRead"));
        QPainter p;
        for (const auto &page : book.fixedPages) {
            auto size = QPageSize(page.viewport, QPageSize::Point, {}, QPageSize::ExactMatch);
            QPageLayout layout(size, QPageLayout::Portrait, QMarginsF(), QPageLayout::Point);
            layout.setMode(QPageLayout::FullPageMode);
            if (!writer.setPageLayout(layout)) return {};
            if (!p.isActive()) {
                if (!p.begin(&writer)) return {};
            } else if (!writer.newPage()) return {};
            p.fillRect(QRectF({}, page.viewport), page.paper);
            for (const auto &item : page.items) {
                p.save();
                p.translate(item.rect.center());
                p.rotate(item.rotation);
                p.translate(-item.rect.width() * .5, -item.rect.height() * .5);
                const QRectF r(QPointF(), item.rect.size());
                p.setClipRect(r);
                if (item.background.isValid()) p.fillRect(r, item.background);
                if (!item.image.isEmpty()) {
                    auto key = item.image.section(QLatin1Char('/'), -1);
                    const auto image = QImage::fromData(book.resources.value(key));
                    if (!image.isNull()) {
                        const auto scaled = QSizeF(image.size()).scaled(r.size(), Qt::KeepAspectRatio);
                        p.drawImage(QRectF(QPointF((r.width() - scaled.width()) / 2, (r.height() - scaled.height()) / 2), scaled), image);
                    }
                }
                if (!item.vectorArt.isEmpty()) {
                    QSvgRenderer shapes(item.vectorArt);
                    if (shapes.isValid()) shapes.render(&p, r);
                }
                if (!item.html.isEmpty()) {
                    PageText text;
                    text.documentLayout()->setPaintDevice(&writer);
                    text.prepare(item, &book);
                    text.drawContents(&p, r);
                }
                p.restore();
            }
        }
        p.end();
    }
    return data;
}
} // namespace mread
