#include "FixedPage.h"
#include "TextUtils.h"
#include "InlineTypesetter.h"
#include "PublicationFlow.h"
#include <QTextBlock>
#include <QTextCursor>

#include <QBuffer>
#include <QAbstractTextDocumentLayout>
#include <QDomDocument>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QTextDocument>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace mread {
QByteArray groupFixedPageText(const QByteArray &pdf);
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

QPointF position(const QString &text, QSizeF size)
{
    auto args = text.simplified().split(u' ', Qt::SkipEmptyParts);
    if (args.value(0) == u"top" || args.value(0) == u"bottom") {
        if (args.size() == 1) args.prepend(u"center"_s);
        else args.swapItemsAt(0, 1);
    }
    const auto axis = [](const QString &spec, qreal length) {
        if (spec == u"top" || spec == u"left") return 0.;
        if (spec == u"bottom" || spec == u"right") return length;
        return dimension(spec, length, length / 2);
    };
    return {axis(args.value(0), size.width()), axis(args.value(1), size.height())};
}

QTransform elementTransform(const QString &spec, const QString &origin, const QRectF &box, bool svg)
{
    if (spec.isEmpty() || spec == u"none") return {};
    static const QRegularExpression function(uR"((\w+)\s*\(([^()]*)\))"_s);
    auto it = function.globalMatch(spec.toLower());
    const auto pivot = svg && origin.isEmpty() ? QPointF() : box.topLeft() + position(origin, box.size());
    QTransform transform;
    transform.translate(pivot.x(), pivot.y());
    int count = 0;
    while (it.hasNext() && ++count <= 24) {
        auto m = it.next();
        auto name = m.captured(1);
        auto args = m.captured(2).replace(u',', u' ').simplified().split(u' ', Qt::SkipEmptyParts);
        if (args.isEmpty()) continue;
        const auto x = dimension(args.first(), box.width(), 0.);
        const auto y = dimension(args.value(1), box.height(), 0.);
        if (name == u"translate" || name == u"translate3d") transform.translate(x, y);
        else if (name == u"translatex") transform.translate(x, 0);
        else if (name == u"translatey") transform.translate(0, dimension(args.first(), box.height(), 0));
        else if (name == u"scale") transform.scale(x, args.size() < 2 ? x : y);
        else if (name == u"scalex") transform.scale(x, 1);
        else if (name == u"scaley") transform.scale(1, x);
        else if (name == u"rotate" || name == u"rotatez") {
            auto angle = args.first();
            qreal coefficient = 1;
            if (angle.endsWith(u"deg")) angle.chop(3);
            else if (angle.endsWith(u"rad")) { angle.chop(3); coefficient = 180. / 3.141592653589793; }
            else if (angle.endsWith(u"turn")) { angle.chop(4); coefficient = 360; }
            const QPointF center(args.size() == 3 ? y : 0, dimension(args.value(2), 0, 0));
            transform.translate(center.x(), center.y());
            transform.rotate(dimension(angle, 0, 0) * coefficient);
            transform.translate(-center.x(), -center.y());
        } else if (name == u"matrix" && args.size() == 6) {
            transform = QTransform(x, y, dimension(args.at(2), 0, 0), dimension(args.at(3), 0, 0),
                                   dimension(args.at(4), 0, 0), dimension(args.at(5), 0, 0)) * transform;
        }
    }
    transform.translate(-pivot.x(), -pivot.y());
    return transform;
}

QRectF svgBox(const QDomElement &element)
{
    const auto values = element.attribute(u"viewBox"_s).replace(u',', u' ').simplified().split(u' ');
    if (values.size() != 4) return {};
    QRectF rect(dimension(values[0], 0, 0), dimension(values[1], 0, 0),
                dimension(values[2], 0, 0), dimension(values[3], 0, 0));
    return rect.width() >= .01 && rect.height() >= .01 ? rect : QRectF();
}

QTransform mapViewport(const QRectF &view, const QRectF &box, const QString &aspect)
{
    const auto mode = aspect.trimmed().toLower();
    qreal sx = box.width() / view.width(), sy = box.height() / view.height();
    if (mode != u"none") sx = sy = mode.contains(u"slice") ? qMax(sx, sy) : qMin(sx, sy);
    const qreal ax = mode.contains(u"xmin") ? 0 : mode.contains(u"xmax") ? 1 : .5;
    const qreal ay = mode.contains(u"ymin") ? 0 : mode.contains(u"ymax") ? 1 : .5;
    return QTransform(sx, 0, 0, sy, box.x() + (box.width() - view.width() * sx) * ax - view.x() * sx,
                      box.y() + (box.height() - view.height() * sy) * ay - view.y() * sy);
}

class PageText final : public QTextDocument {
    QVariant loadResource(int, const QUrl &) override { return {}; }
public:
    void prepare(const FixedNode &item, const BookData *book = nullptr)
    {
        setUndoRedoEnabled(false);
        setDocumentMargin(0);
        setLayoutEnabled(false);
        QFont base;
        // On systems with no platform default (e.g. offscreen on Windows),
        // the first installed face can be an ultra-condensed display font.
        // PDFium may split each glyph onto its own line with that fallback.
        base.setFamilies({u"Arial"_s, u"Liberation Sans"_s, u"Microsoft YaHei UI"_s, u"Noto Sans"_s});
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
            if (!attributes.contains(key) || (level == 0 && (key == u"opacity" || key == u"transform"))) continue;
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
        if (url.startsWith(u"mread-asset:/") && opts.imageResolver)
            return opts.imageResolver(cleanZipPath(url.mid(13)));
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

    qreal place(const QDomElement &e, const QRectF &parent, qreal flow, qreal em, QColor ink, int z, int depth,
                QTransform inherited = {}, qreal opacity = 1, QPolygonF clip = {}, bool withinSvg = false, QRectF containingBlock = {})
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
        const bool svgRoot = tag == u"svg";
        const bool absolute = (withinSvg && !svgRoot) || positioned(props)
                           || tag == QStringLiteral("image") || tag == QStringLiteral("text");
        // An absolutely positioned descendant uses the nearest positioned
        // ancestor. A paragraph in normal flow does not establish a new origin.
        if (containingBlock.isEmpty()) containingBlock = QRectF(QPointF(), page.viewport);
        const auto container = absolute && !withinSvg && positioned(props)
            ? (value("position") == u"fixed" ? QRectF(QPointF(), page.viewport) : containingBlock) : parent;
        const auto w = container.width(), h = container.height();
        const auto left = dimension(value("left"), w, dimension(value("x"), w, 0), em);
        const auto top = dimension(value("top"), h, dimension(value("y"), h, absolute ? 0 : flow), em);
        const auto width = dimension(value("width"), w, w - left - dimension(value("right"), w, 0, em), em);
        const auto height = dimension(value("height"), h, h - top - dimension(value("bottom"), h, 0, em), em);
        const auto x = value("right").isEmpty() ? left : w - width - dimension(value("right"), w, 0);
        const auto y = value("bottom").isEmpty() ? top : h - height - dimension(value("bottom"), h, 0);
        const QRectF rect(container.x() + x, container.y() + y, width, height);
        if (width <= 0 || height <= 0) return 0.;
        auto transformSpec = value("transform");
        if (transformSpec.isEmpty()) transformSpec = value("-webkit-transform");
        auto origin = value("transform-origin");
        if (origin.isEmpty()) origin = value("-webkit-transform-origin");
        const auto transform = elementTransform(transformSpec, origin, rect, withinSvg) * inherited;
        if (!transform.isInvertible() || qAbs(transform.m11()) > 10000 || qAbs(transform.m12()) > 10000
            || qAbs(transform.m21()) > 10000 || qAbs(transform.m22()) > 10000
            || qAbs(transform.dx()) > 1.e8 || qAbs(transform.dy()) > 1.e8) return 0.;
        opacity *= qBound(0., dimension(value("opacity"), 1, 1), 1.);
        if (!opacity) return 0.;
        if (value("overflow") == u"hidden" || value("overflow") == u"clip" || (svgRoot && value("overflow") != u"visible")) {
            const auto bounds = transform.map(QPolygonF(rect));
            clip = clip.isEmpty() ? bounds : clip.intersected(bounds);
            if (clip.isEmpty()) return 0.;
        }
        if (value("z-index").toInt() != 0) z = value("z-index").toInt();
        const bool heading = tag.size() == 2 && tag.front() == QLatin1Char('h') && tag.back().isDigit();
        const auto px = qBound(3., dimension(value("font-size"), em, heading ? em * 1.65 : em, em), 720.);
        const auto color = value("color").isEmpty() ? value("fill") : value("color");
        if (const QColor c(CssLite::reflowValue(u"color"_s, color)); c.isValid()) ink = c;
        auto bg = value("background-color");
        if (bg.isEmpty()) bg = value("background");
        const QColor paper(CssLite::reflowValue(u"background-color"_s, bg));
        if (tag == QStringLiteral("body") && paper.isValid() && opacity >= 1) page.paper = paper;
        FixedNode item;
        item.rect = rect;
        item.ink = ink;
        if (tag == u"svg") item.vectorArt = staticShapes(e);
        if (tag == u"text") item.rect.translate(0, -px);
        item.fontSize = px;
        item.z = z;
        item.background = paper;
        item.transform = transform;
        item.opacity = opacity;
        item.clip = clip;
        const auto img = tag == QStringLiteral("img") || tag == QStringLiteral("image");
        if (img) item.image = image(attr(e, tag == QStringLiteral("img") ? QStringLiteral("src") : QStringLiteral("href")));
        else {
            static const QRegularExpression url(QStringLiteral(R"re(url\(\s*['"]?([^'")]+)['"]?\s*\))re"));
            QString source = value("background-image");
            if (source.isEmpty()) source = value("background");
            const auto match = url.match(source);
            if (match.hasMatch()) item.image = image(match.captured(1));
        }
        if (!item.image.isEmpty()) {
            auto fit = img ? value("object-fit") : value("background-size");
            if (fit.isEmpty() && !img && value("background").contains(u"cover")) fit = u"cover"_s;
            if (fit == u"cover" || value("preserveAspectRatio").contains(u"slice"))
                item.fit = Qt::KeepAspectRatioByExpanding;
            else if (fit == u"fill" || fit == u"100% 100%" || value("preserveAspectRatio") == u"none")
                item.fit = Qt::IgnoreAspectRatio;
            item.alignment = position(img ? value("object-position") : value("background-position"), QSizeF(1, 1));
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
        item.sourceOrder = int(page.items.size());
        if (paper.isValid() || !item.html.isEmpty() || !item.image.isEmpty() || !item.vectorArt.isEmpty()) page.items.append(item);
        qreal used = 0.;
        if (!item.html.isEmpty() && !absolute && value("height").isEmpty()) {
            PageText measure;
            measure.prepare(item);
            used = measure.size().height();
        }
        if (positioned(props) || value("position") == u"relative" || !transformSpec.isEmpty())
            containingBlock = rect;
        auto childBox = rect;
        auto childTransform = transform;
        if (svgRoot) {
            const auto view = svgBox(e);
            childBox = view.isEmpty() ? QRectF(QPointF(), rect.size()) : view;
            childTransform = mapViewport(childBox, rect, value("preserveAspectRatio")) * transform;
        }
        for (auto c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement()) {
            const auto ct = localTagName(c.tagName());
            if ((ct == u"span" || ct == u"math") && !positioned(style(c))) continue;
            if (ct == QStringLiteral("img") || ct == QStringLiteral("image") || ct == QStringLiteral("svg") || ct == QStringLiteral("p") ||
                ct == QStringLiteral("div") || ct == QStringLiteral("span") || ct == u"math" || ct == QStringLiteral("section") || ct == QStringLiteral("text") ||
                ct == QStringLiteral("figure") || ct == QStringLiteral("g") || ct == QStringLiteral("main") || ct == QStringLiteral("article")
                || (ct.startsWith(QLatin1Char('h')) && ct.size() == 2))
                used += place(c, childBox, used, px, ink, z, depth + 1, childTransform, opacity, clip, withinSvg || svgRoot, containingBlock);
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
    const auto viewBox = svgBox(root);
    if (width <= 0) width = viewBox.width();
    if (height <= 0) height = viewBox.height();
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

namespace {
template<typename PaintText>
void paintNode(QPainter &p, const BookData &book, const FixedNode &item, PaintText text)
{
    p.save();
    if (!item.clip.isEmpty()) {
        QPainterPath clip;
        clip.addPolygon(item.clip);
        p.setClipPath(clip, Qt::IntersectClip);
    }
    p.setWorldTransform(item.transform, true);
    p.translate(item.rect.topLeft());
    p.setOpacity(p.opacity() * item.opacity);
    const QRectF r(QPointF(), item.rect.size());
    p.setClipRect(r, Qt::IntersectClip);
    if (item.background.isValid()) p.fillRect(r, item.background);
    if (!item.image.isEmpty()) {
        auto key = item.image.section(QLatin1Char('/'), -1);
        const auto image = QImage::fromData(book.resources.value(key));
        if (!image.isNull()) {
            const auto scaled = QSizeF(image.size()).scaled(r.size(), item.fit);
            const QPointF topLeft((r.width() - scaled.width()) * item.alignment.x(),
                                  (r.height() - scaled.height()) * item.alignment.y());
            p.drawImage(QRectF(topLeft, scaled), image);
        }
    }
    if (book.isolated && item.vectorId>0 && book.drawVector && !r.isEmpty()) {
        // The original SVG stays in the AppContainer. Scale for the output
        // device, preserving the native text nodes and their selection map.
        const auto matrix=p.deviceTransform();
        const auto w=r.width()*std::hypot(matrix.m11(),matrix.m12());
        const auto h=r.height()*std::hypot(matrix.m21(),matrix.m22());
        if (std::isfinite(w+h) && qMin(w,h)>0) {
            const auto scale=qMin(1.,qMin(4096./qMax(w,h),std::sqrt((6.*1024*1024)/(w*h))));
            const QSize size(qMax(1,int(w*scale)),qMax(1,int(h*scale)));
            const auto pixels=book.drawVector(item.vectorId,size);
            if (!pixels.isNull()) p.drawImage(r,pixels);
        }
    } else if (!book.isolated && !item.vectorArt.isEmpty()) {
        QSvgRenderer shapes(item.vectorArt);
        if (shapes.isValid()) shapes.render(&p, r);
    }
    if (!item.html.isEmpty()) text(r);
    p.restore();
}
} // namespace

struct MixedPageLayout::Impl {
    struct Node {
        QSharedPointer<PageText> text;
        QVector<int> positions;
        int image = -1;
    };
    const BookData *book = nullptr;
    FixedPage page;
    QTransform toContent;
    QVector<Node> nodes;
};

MixedPageLayout::MixedPageLayout() : d(std::make_unique<Impl>()) {}
MixedPageLayout::~MixedPageLayout() = default;

bool MixedPageLayout::prepare(const BookData &book, const FixedPage &page, const QSizeF &size, QTextDocument &logical)
{
    // Large or ambiguous mappings fall back to normal chapter layout. Never
    // hide searchable prose simply because its visual box was unsupported.
    if (page.viewport.isEmpty() || page.items.isEmpty() || size.isEmpty() ||
        page.items.size() > 2048 || logical.characterCount() > 100000) return false;
    d->book = &book;
    d->page = page;
    d->toContent = mapViewport(QRectF({},page.viewport),QRectF({},size),{});
    d->nodes.resize(page.items.size());
    const auto compact = [](const QString &input, QVector<int> &indices) {
        QString value;
        for (int i = 0; i < input.size(); ++i) {
            const auto c = input[i];
            if (c.isSpace() || c == QChar(0x2060) || flow::directionControl(c) ||
                c == QChar::ObjectReplacementCharacter) continue;
            indices.append(i);
            value.append(c);
        }
        return value;
    };
    QHash<QString,QList<int>> pictures;
    for (auto b = logical.begin(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const auto frag = it.fragment();
            if (!frag.isValid() || !frag.charFormat().isImageFormat()) continue;
            const auto key = frag.charFormat().toImageFormat().name();
            for (int i=0; i<frag.length(); ++i) pictures[key].append(frag.position()+i);
        }
    }
    const auto plain = logical.toPlainText();
    QVector<int> indices;
    const auto content = compact(plain, indices);
    QVector<int> order(page.items.size());
    std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](int a, int b) {
        return page.items.at(a).sourceOrder < page.items.at(b).sourceOrder;
    });
    int at = 0;
    for (int i : std::as_const(order)) {
        const auto &item = page.items.at(i);
        auto &node = d->nodes[i];
        if (!item.image.isEmpty() && pictures.contains(item.image) && !pictures[item.image].isEmpty())
            node.image = pictures[item.image].takeFirst();
        if (item.html.isEmpty()) continue;
        node.text = QSharedPointer<PageText>::create();
        node.text->prepare(item,&book);
        const auto local = node.text->toPlainText();
        QVector<int> offsets;
        const auto value = compact(local,offsets);
        if (value.isEmpty()) continue;
        if (!QStringView(content).mid(at).startsWith(value)) return false;
        // Both documents retain UTF-16 cursor positions. The visual text
        // may have different whitespace and no synthetic joiners.
        node.positions.fill(-1,local.size()+1);
        for (int j = 0; j < offsets.size(); ++j) {
            const int p = offsets.at(j), q = indices.at(at++);
            node.positions[p] = q;
            node.positions[p+1] = q+1;
        }
        int previous = indices.at(at - offsets.size());
        for (int &pos : node.positions) {
            if (pos < 0) pos = previous;
            previous = pos;
        }
    }
    return at == content.size();
}

void MixedPageLayout::draw(QPainter *p, const QAbstractTextDocumentLayout::PaintContext &context) const
{
    p->save();
    p->setWorldTransform(d->toContent,true);
    p->setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF canvas({},d->page.viewport);
    p->setClipRect(canvas,Qt::IntersectClip);
    p->fillRect(canvas,d->page.paper);
    for (int i = 0; i < d->page.items.size(); ++i) {
        const auto &item = d->page.items.at(i);
        const auto &node = d->nodes.at(i);
        paintNode(*p,*d->book,item,[&](const QRectF &box) {
            QAbstractTextDocumentLayout::PaintContext ctx;
            ctx.clip = box;
            if (!node.positions.isEmpty()) {
                const auto &map = node.positions;
                const auto relative = [&](int value) {
                    return qMin(int(map.size())-1,int(std::lower_bound(map.cbegin(),map.cend(),value)-map.cbegin()));
                };
                for (const auto &sel : context.selections) {
                    const int a = relative(sel.cursor.selectionStart()), b = relative(sel.cursor.selectionEnd());
                    if (b <= a) continue;
                    QTextCursor cursor(node.text.data());
                    cursor.setPosition(a);
                    cursor.setPosition(b,QTextCursor::KeepAnchor);
                    ctx.selections.append({cursor,sel.format});
                }
            }
            node.text->documentLayout()->draw(p,ctx);
        });
        if (node.image < 0) continue;
        for (const auto &sel : context.selections) {
            if (sel.cursor.selectionStart() <= node.image && sel.cursor.selectionEnd() > node.image) {
                p->save();
                p->setWorldTransform(item.transform,true);
                p->fillRect(item.rect,sel.format.background());
                p->restore();
            }
        }
    }
    p->restore();
}

int MixedPageLayout::hitTest(QPointF point) const
{
    const auto pos = d->toContent.inverted().map(point);
    if (!QRectF({},d->page.viewport).contains(pos)) return -1;
    for (int i = int(d->page.items.size())-1; i >= 0; --i) {
        const auto &node = d->nodes.at(i);
        const auto &item = d->page.items.at(i);
        if (!item.clip.isEmpty() && !item.clip.containsPoint(pos,Qt::OddEvenFill)) continue;
        const auto mapped = item.transform.inverted().map(pos);
        if (!item.rect.contains(mapped)) continue;
        const auto local = mapped-item.rect.topLeft();
        if (!node.positions.isEmpty() && local.y() <= node.text->size().height()) {
            const int at = node.text->documentLayout()->hitTest(local,Qt::FuzzyHit);
            if (at >= 0) return node.positions.value(at,node.positions.last());
        }
        if (node.image >= 0) return node.image + int(local.x() > item.rect.width()*.5);
    }
    return -1;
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
                paintNode(p, book, item, [&](const QRectF &r) {
                    PageText text;
                    text.documentLayout()->setPaintDevice(&writer);
                    text.prepare(item, &book);
                    text.drawContents(&p, r);
                });
            }
        }
        p.end();
    }
    return groupFixedPageText(data);
}
} // namespace mread
