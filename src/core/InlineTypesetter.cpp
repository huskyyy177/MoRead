#include "InlineTypesetter.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPathStroker>
#include <QRegularExpression>
#include <QTextDocument>
#include <QTextStream>

namespace mread {
namespace {
QString markup(const QString &type, const QString &payload)
{
    if (payload.size() > 32768) return payload.toHtmlEscaped();
    const auto encoded = payload.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QStringLiteral("<img src=\"mread-inline:/%1/%2\" />").arg(type, QString::fromLatin1(encoded));
}
QString tag(const QDomElement &e) { return e.tagName().section(QLatin1Char(':'), -1).toLower(); }
QString attribute(const QDomElement &e, const QString &key)
{
    const auto attrs = e.attributes();
    for (int i = 0; i < attrs.size(); ++i)
        if (attrs.item(i).nodeName().section(QLatin1Char(':'), -1) == key)
            return attrs.item(i).nodeValue();
    return {};
}
QList<QDomElement> children(const QDomElement &e)
{
    QList<QDomElement> out;
    for (auto c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
        if (!tag(c).endsWith(QStringLiteral("pr")) && !tag(c).startsWith(QStringLiteral("annotation")))
            out.append(c);
    return out;
}
struct Node {
    enum Kind { Run, Row, Fraction, Radical, Scripts, Stack, Grid, Accent, Ruby } kind = Run;
    QString text;
    QList<Node> parts;
    bool italic = false;
};
Node run(QString text, bool italic = false) { return {Node::Run, std::move(text), {}, italic}; }
Node row(QList<Node> pieces) { return {Node::Row, {}, std::move(pieces)}; }
Node wrapped(Node inner, const QString &left, const QString &right)
{
    return row({run(left), std::move(inner), run(right)});
}
Node xmlNode(const QDomElement &el, int depth = 0)
{
    if (el.isNull() || depth > 46) return {};
    const auto t = tag(el);
    const auto ch = children(el);
    auto at = [&](int i) { return xmlNode(ch.value(i), depth + 1); };
    auto named = [&](const QString &key) {
        for (const auto &c : ch) if (tag(c) == key) return xmlNode(c, depth + 1);
        return Node();
    };
    auto option = [&](const QString &key, const QString &fallback) {
        const auto first = el.firstChildElement();
        for (auto c = first.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
            if (tag(c) == key) return attribute(c, QStringLiteral("val"));
        return fallback;
    };
    if (t == QStringLiteral("mi") || t == QStringLiteral("mn") || t == QStringLiteral("mo") ||
        t == QStringLiteral("mtext") || t == QStringLiteral("t") || t == QStringLiteral("ms"))
        return run(el.text(), t == QStringLiteral("mi") && el.text().size() == 1);
    if (t == QStringLiteral("mspace")) return run(QStringLiteral(" "));
    if (t == QStringLiteral("semantics")) return at(0);
    if (t == QStringLiteral("mfrac") || t == QStringLiteral("f"))
        return {Node::Fraction, {}, {at(0), at(1)}};
    if (t == QStringLiteral("mroot")) return {Node::Radical, {}, {at(0), at(1)}};
    if (t == QStringLiteral("rad")) return {Node::Radical, {}, {named(QStringLiteral("e")), named(QStringLiteral("deg"))}};
    if (t == QStringLiteral("msub") || t == QStringLiteral("ssub"))
        return {Node::Scripts, {}, {at(0), at(1), Node()}};
    if (t == QStringLiteral("msup") || t == QStringLiteral("ssup"))
        return {Node::Scripts, {}, {at(0), Node(), at(1)}};
    if (t == QStringLiteral("msubsup") || t == QStringLiteral("ssubsup")) return {Node::Scripts, {}, {at(0), at(1), at(2)}};
    if (t == QStringLiteral("mover") || t == QStringLiteral("limupp"))
        return {Node::Stack, {}, {at(0), Node(), at(1)}};
    if (t == QStringLiteral("munder") || t == QStringLiteral("limlow"))
        return {Node::Stack, {}, {at(0), at(1), Node()}};
    if (t == QStringLiteral("munderover")) return {Node::Stack, {}, {at(0), at(1), at(2)}};
    if (t == QStringLiteral("nary")) {
        Node op{Node::Stack, {}, {run(option(QStringLiteral("chr"), QStringLiteral("∫"))),
                                 named(QStringLiteral("sub")), named(QStringLiteral("sup"))}};
        return row({op, named(QStringLiteral("e"))});
    }
    if (t == QStringLiteral("acc") || t == QStringLiteral("bar"))
        return {Node::Accent, option(QStringLiteral("chr"), QStringLiteral("¯")), {at(0)}};
    if (t == QStringLiteral("d"))
        return wrapped(named(QStringLiteral("e")), option(QStringLiteral("begchr"), QStringLiteral("(")),
                       option(QStringLiteral("endchr"), QStringLiteral(")")));
    QList<Node> parts;
    for (int i = 0; i < ch.size(); ++i) {
        if (i && t == QStringLiteral("mfenced")) parts.append(run(QStringLiteral(", ")));
        parts.append(at(i));
    }
    if (t == QStringLiteral("msqrt")) return {Node::Radical, {}, {row(parts), Node()}};
    if (t == QStringLiteral("mfenced"))
        return wrapped(row(parts), el.attribute(QStringLiteral("open"), QStringLiteral("(")),
                       el.attribute(QStringLiteral("close"), QStringLiteral(")")));
    if (t == QStringLiteral("mtable") || t == QStringLiteral("m") || t == QStringLiteral("eqarr"))
        return {Node::Grid, {}, parts};
    if (parts.isEmpty()) return run(el.text().trimmed());
    return row(parts);
}

QString symbol(const QString &command)
{
    static const auto symbols = [] {
        QHash<QString, QString> result;
        const QString words = QStringLiteral(
            "alpha α beta β gamma γ delta δ epsilon ϵ varepsilon ε zeta ζ eta η theta θ vartheta ϑ iota ι kappa κ lambda λ mu μ nu ν xi ξ "
            "omicron ο pi π varpi ϖ rho ρ sigma σ tau τ upsilon υ phi ϕ varphi φ chi χ psi ψ omega ω "
            "Gamma Γ Delta Δ Theta Θ Lambda Λ Xi Ξ Pi Π Sigma Σ Upsilon Υ Phi Φ Psi Ψ Omega Ω "
            "sum ∑ int ∫ iint ∬ iiint ∭ oint ∮ prod ∏ coprod ∐ bigcup ⋃ bigcap ⋂ bigoplus ⨁ "
            "times × div ÷ pm ± mp ∓ circ ∘ cdot · ast ∗ bullet • infty ∞ partial ∂ nabla ∇ ell ℓ hbar ℏ "
            "lt < gt > le ≤ ge ≥ leq ≤ geq ≥ neq ≠ ne ≠ approx ≈ equiv ≡ sim ∼ simeq ≃ propto ∝ ll ≪ gg ≫ "
            "leftarrow ← rightarrow → to → mapsto ↦ Rightarrow ⇒ Leftarrow ⇐ Leftrightarrow ⇔ iff ⇔ implies ⇒ leftrightarrow ↔ "
            "forall ∀ exists ∃ neg ¬ land ∧ lor ∨ wedge ∧ vee ∨ cap ∩ cup ∪ in ∈ notin ∉ ni ∋ setminus ∖ "
            "subset ⊂ supset ⊃ subseteq ⊆ supseteq ⊇ emptyset ∅ angle ∠ perp ⊥ parallel ∥ degree ° "
            "ldots … cdots ⋯ dots … vdots ⋮ ddots ⋱ otimes ⊗ oplus ⊕ sqrt √ vert | Vert ‖ lvert | rvert | "
            "langle ⟨ rangle ⟩ lfloor ⌊ rfloor ⌋ lceil ⌈ rceil ⌉ prime ′ therefore ∴ because ∵");
        const auto tokens = words.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (int i = 1; i < tokens.size(); i += 2) result.insert(tokens.at(i - 1), tokens.at(i));
        return result;
    }();
    return symbols.value(command, command);
}

class Latex
{
public:
    explicit Latex(QString source) : s(std::move(source)) {}
    Node parse(int depth = 0, QChar terminator = {})
    {
        QList<Node> parts;
        if (depth > 46) { pos = s.size(); return {}; }
        while (pos < s.size()) {
            const QChar ch = s.at(pos);
            if (ch == terminator) { ++pos; break; }
            if (ch.isSpace()) { ++pos; continue; }
            if (ch == QLatin1Char('^') || ch == QLatin1Char('_')) {
                ++pos;
                Node base = parts.isEmpty() ? Node() : parts.takeLast();
                if (base.kind != Node::Scripts && base.kind != Node::Stack) {
                    const bool large = base.text == QStringLiteral("∑") || base.text == QStringLiteral("∏") ||
                                       base.text == QStringLiteral("lim") || base.text == QStringLiteral("⋃");
                    base = {large ? Node::Stack : Node::Scripts, {}, {base, Node(), Node()}};
                }
                base.parts[ch == QLatin1Char('^') ? 2 : 1] = atom(depth + 1);
                parts.append(base);
            } else {
                parts.append(atom(depth + 1));
            }
        }
        return row(parts);
    }
private:
    QString s;
    qsizetype pos = 0;
    QString groupText()
    {
        while (pos < s.size() && s.at(pos).isSpace()) ++pos;
        if (pos >= s.size() || s.at(pos) != QLatin1Char('{')) return {};
        const auto begin = ++pos;
        int level = 1;
        while (pos < s.size() && level) {
            if (s.at(pos) == QLatin1Char('{')) ++level;
            if (s.at(pos) == QLatin1Char('}')) --level;
            ++pos;
        }
        return s.mid(begin, pos - begin - int(!level));
    }
    Node atom(int depth)
    {
        while (pos < s.size() && s.at(pos).isSpace()) ++pos;
        if (pos >= s.size() || depth > 46) { pos = s.size(); return {}; }
        const QChar ch = s.at(pos++);
        if (ch == QLatin1Char('{')) return parse(depth + 1, QLatin1Char('}'));
        if (ch != QLatin1Char('\\')) {
            if (ch.isHighSurrogate() && pos < s.size() && s.at(pos).isLowSurrogate()) {
                const auto c = s.mid(pos - 1, 2);
                ++pos;
                return run(c);
            }
            return run(QString(ch), ch.isLetter());
        }
        const auto start = pos;
        while (pos < s.size() && s.at(pos).isLetter()) ++pos;
        if (pos == start && pos < s.size()) ++pos;
        const auto cmd = s.mid(start, pos - start);
        if (cmd == QStringLiteral("frac") || cmd == QStringLiteral("dfrac") || cmd == QStringLiteral("tfrac"))
            return {Node::Fraction, {}, {atom(depth + 1), atom(depth + 1)}};
        if (cmd == QStringLiteral("binom")) {
            Node n{Node::Stack, {}, {atom(depth + 1), atom(depth + 1), Node()}};
            return wrapped(n, QStringLiteral("("), QStringLiteral(")"));
        }
        if (cmd == QStringLiteral("sqrt")) {
            Node index;
            if (pos < s.size() && s.at(pos) == QLatin1Char('[')) {
                ++pos;
                index = parse(depth + 1, QLatin1Char(']'));
            }
            return {Node::Radical, {}, {atom(depth + 1), index}};
        }
        if (cmd == QStringLiteral("begin")) {
            const auto env = groupText();
            const auto end = QStringLiteral("\\end{%1}").arg(env);
            const auto at = s.indexOf(end, pos);
            if (at < 0) return run(env);
            const auto contents = s.mid(pos, at - pos);
            pos = at + end.size();
            Node matrix{Node::Grid};
            for (const auto &line : contents.split(QStringLiteral("\\\\"))) {
                QList<Node> cells;
                for (const auto &cell : line.split(QLatin1Char('&'))) cells.append(Latex(cell).parse(depth + 1));
                matrix.parts.append(row(cells));
            }
            if (env == QStringLiteral("pmatrix")) return wrapped(matrix, QStringLiteral("("), QStringLiteral(")"));
            if (env == QStringLiteral("bmatrix")) return wrapped(matrix, QStringLiteral("["), QStringLiteral("]"));
            if (env == QStringLiteral("vmatrix")) return wrapped(matrix, QStringLiteral("|"), QStringLiteral("|"));
            if (env == QStringLiteral("cases")) return wrapped(matrix, QStringLiteral("{"), QString());
            return matrix;
        }
        if (cmd == QStringLiteral("text") || cmd == QStringLiteral("mathrm") || cmd == QStringLiteral("operatorname") ||
            cmd == QStringLiteral("textrm") || cmd == QStringLiteral("textbf")) return run(groupText());
        if (cmd == QStringLiteral("mathbb")) {
            auto g = groupText();
            const int index = int(QStringLiteral("RNZQCHP").indexOf(g));
            return run(index >= 0 && g.size() == 1 ? QString(QStringLiteral("ℝℕℤℚℂℍℙ").at(index)) : g);
        }
        if (cmd == QStringLiteral("mathbf") || cmd == QStringLiteral("mathit") || cmd == QStringLiteral("mathcal") ||
            cmd == QStringLiteral("boldsymbol")) return atom(depth + 1);
        if (cmd == QStringLiteral("overline") || cmd == QStringLiteral("bar") || cmd == QStringLiteral("hat") ||
            cmd == QStringLiteral("widehat") || cmd == QStringLiteral("vec") || cmd == QStringLiteral("dot") ||
            cmd == QStringLiteral("tilde") || cmd == QStringLiteral("ddot")) return {Node::Accent, cmd, {atom(depth + 1)}};
        if (cmd == QStringLiteral("left") || cmd == QStringLiteral("right") || cmd == QStringLiteral("limits") ||
            cmd == QStringLiteral("displaystyle") || cmd == QStringLiteral("!") || cmd == QStringLiteral("nonumber")) {
            if (pos < s.size() && s.at(pos) == QLatin1Char('.')) ++pos;
            return {};
        }
        if (cmd == QStringLiteral(",") || cmd == QStringLiteral(";") || cmd == QStringLiteral(":") || cmd == QStringLiteral(" "))
            return run(QStringLiteral(" "));
        if (cmd == QStringLiteral("quad") || cmd == QStringLiteral("qquad")) return run(QStringLiteral("　"));
        return run(symbol(cmd));
    }
};

QString speakable(const Node &node, int depth = 0)
{
    if (depth > 52) return {};
    QStringList pieces;
    for (const auto &part : node.parts) pieces << speakable(part, depth + 1);
    if (node.kind == Node::Run) return node.text;
    if (node.kind == Node::Ruby) return pieces.value(0);
    if (node.kind == Node::Fraction) return QStringLiteral("(%1)/(%2)").arg(pieces.value(0), pieces.value(1));
    if (node.kind == Node::Radical) return QStringLiteral("√(%1)").arg(pieces.value(0));
    if (node.kind == Node::Scripts || node.kind == Node::Stack) {
        auto text = pieces.value(0);
        if (!pieces.value(1).isEmpty()) text += QStringLiteral("_{%1}").arg(pieces.value(1));
        if (!pieces.value(2).isEmpty()) text += QStringLiteral("^{%1}").arg(pieces.value(2));
        return text;
    }
    return pieces.join(node.kind == Node::Grid ? QStringLiteral("; ") : QString());
}
struct Box {
    QPainterPath outline;
    qreal width = 0, top = 0, bottom = 0;
    void put(const Box &other, qreal x, qreal y)
    {
        outline.setFillRule(Qt::WindingFill);
        outline.addPath(other.outline.translated(x, y));
        width = qMax(width, x + other.width);
        top = qMax(top, other.top - y);
        bottom = qMax(bottom, other.bottom + y);
    }
    void stroke(const QList<QPointF> &points, qreal pen)
    {
        if (points.size() < 2) return;
        QPainterPath p(points.first());
        for (int i = 1; i < points.size(); ++i) p.lineTo(points.at(i));
        QPainterPathStroker stroker;
        stroker.setWidth(pen);
        outline.addPath(stroker.createStroke(p));
        const auto bounds = outline.boundingRect();
        top = qMax(top, -bounds.top());
        bottom = qMax(bottom, bounds.bottom());
        width = qMax(width, bounds.right());
    }
};

class Arrange
{
    QFont base;
    bool ruby;
public:
    explicit Arrange(QFont font, bool isRuby) : base(std::move(font)), ruby(isRuby) {}
    Box layout(const Node &node, qreal em, int depth = 0) const
    {
        if (depth > 52) return {};
        em = qMax(6.0, em);
        Box b;
        auto at = [&](int i, qreal factor = 1.0) -> Box {
            if (i < 0 || i >= node.parts.size()) return {};
            return layout(node.parts.at(i), em * factor, depth + 1);
        };
        if (node.kind == Node::Run) {
            if (node.text.isEmpty()) return b;
            QFont f = base;
            if (!ruby) f.setFamilies({QStringLiteral("Cambria Math"), QStringLiteral("STIX Two Math"),
                                      QStringLiteral("Latin Modern Math"), QStringLiteral("DejaVu Serif"), base.family()});
            const bool large = !ruby && node.text.size() == 1 && QStringLiteral("∑∫∬∭∏⋃⋂").contains(node.text);
            const bool op = !ruby && node.text.size() == 1 && QStringLiteral("+=-−±÷×<>≈≠≥≤∈→↔").contains(node.text);
            f.setPixelSize(qRound(em * (large ? 1.38 : 1)));
            f.setItalic(node.italic);
            const QFontMetricsF metrics(f);
            const qreal pad = op ? em * .12 : 0.;
            b.outline.addText(pad, 0, f, node.text);
            const auto ink = b.outline.boundingRect();
            if (ink.left() < 0) b.outline.translate(-ink.left(), 0);
            b.top = qMax(em * .5, -ink.top());
            b.bottom = qMax(0., ink.bottom());
            b.width = qMax(metrics.horizontalAdvance(node.text) + 2 * pad, b.outline.boundingRect().right() + pad);
        } else if (node.kind == Node::Row) {
            QList<Box> boxes;
            qreal total = 0;
            for (int i = 0; i < node.parts.size(); ++i) {
                boxes.append(at(i));
                total = qMax(total, boxes.last().top + boxes.last().bottom);
            }
            for (int i = 0; i < boxes.size(); ++i) {
                auto &child = boxes[i];
                const auto &text = node.parts.at(i).text;
                if (total > 1.28 * em && text.size() == 1 && QStringLiteral("()[]{}|‖").contains(text)
                    && child.top + child.bottom > 0) {
                    const qreal grow = total / (child.top + child.bottom);
                    child.outline = QTransform::fromScale(1, grow).map(child.outline);
                    child.top *= grow;
                    child.bottom *= grow;
                    b.put(child, b.width, (child.top - child.bottom) / 2 - .25 * em);
                } else {
                    b.put(child, b.width, 0);
                }
            }
        } else if (node.kind == Node::Fraction) {
            const auto num = at(0, .87), den = at(1, .87);
            qreal w = qMax(num.width, den.width) + em * .36;
            const auto axis = -em * .26;
            b.put(num, (w - num.width) / 2, axis - .16 * em - num.bottom);
            b.put(den, (w - den.width) / 2, axis + .16 * em + den.top);
            b.stroke({{em * .065, axis}, {w - em * .065, axis}}, em * .052);
            b.width = w;
        } else if (node.kind == Node::Radical) {
            const auto inner = at(0), index = at(1, .56);
            const qreal roof = -inner.top - .13 * em;
            qreal x = qMax(.06 * em, index.width - .20 * em);
            b.put(index, 0, -.54 * em);
            b.put(inner, x + .73 * em, 0);
            b.stroke({{x, -.26 * em}, {x + .16 * em, -.40 * em}, {x + .36 * em, inner.bottom + .05 * em},
                      {x + .65 * em, roof}, {b.width + .04 * em, roof}}, .060 * em);
            b.width += .09 * em;
        } else if (node.kind == Node::Scripts || node.kind == Node::Stack) {
            const auto center = at(0), sub = at(1, .68), sup = at(2, .68);
            if (node.kind == Node::Stack) {
                const auto w = qMax(center.width, qMax(sub.width, sup.width));
                b.put(center, (w - center.width) / 2, 0);
                if (sub.width > 0) b.put(sub, (w - sub.width) / 2, center.bottom + .09 * em + sub.top);
                if (sup.width > 0) b.put(sup, (w - sup.width) / 2, -center.top - .09 * em - sup.bottom);
            } else {
                b.put(center, 0, 0);
                if (sub.width > 0) b.put(sub, center.width + .02 * em, qMax(.25 * em, center.bottom + .15 * em));
                if (sup.width > 0) b.put(sup, center.width + .02 * em, -qMax(.43 * em, center.top * .72) - sup.bottom);
            }
            b.width += .05 * em;
        } else if (node.kind == Node::Accent) {
            auto inner = at(0);
            b.put(inner, 0, 0);
            const auto w = inner.width;
            const qreal y = -inner.top - .13 * em;
            if (node.text == QStringLiteral("hat") || node.text == QStringLiteral("widehat"))
                b.stroke({{0, y}, {w / 2, y - .18 * em}, {w, y}}, em * .055);
            else if (node.text == QStringLiteral("dot") || node.text == QStringLiteral("ddot")) {
                b.put(layout(run(node.text == QStringLiteral("dot") ? QStringLiteral("·") : QStringLiteral("¨")), em * .8), w * .3, y + em * .15);
            } else if (node.text == QStringLiteral("tilde")) {
                auto mark = layout(run(QStringLiteral("~")), em * .85);
                b.put(mark, (w - mark.width) / 2, y + .14 * em);
            } else {
                b.stroke({{0, y}, {w, y}}, em * .048);
                if (node.text == QStringLiteral("vec")) b.stroke({{w - .2 * em, y - .13 * em}, {w, y}, {w - .2 * em, y + .13 * em}}, em * .045);
            }
        } else if (node.kind == Node::Ruby) {
            const auto inner = at(0), label = at(1, .5);
            const auto w = qMax(inner.width, label.width);
            b.put(inner, (w - inner.width) / 2, 0);
            b.put(label, (w - label.width) / 2, -inner.top - label.bottom - em * .09);
        } else if (node.kind == Node::Grid) {
            QList<QList<Box>> matrix;
            QList<qreal> widths, above, below;
            qreal h = 0;
            for (const auto &r : node.parts) {
                qreal a = 0, d = 0;
                QList<Box> line;
                for (const auto &cell : r.parts) {
                    Box c = layout(cell, .87 * em, depth + 1);
                    const int col = int(line.size());
                    if (col >= widths.size()) widths.append(0.0);
                    widths[col] = qMax(widths.at(col), c.width);
                    a = qMax(a, c.top);
                    d = qMax(d, c.bottom);
                    line.append(std::move(c));
                }
                matrix.append(std::move(line));
                above.append(a); below.append(d);
                h += a + d + .32 * em;
            }
            qreal y = -h * .5 - .08 * em;
            for (int i = 0; i < matrix.size(); ++i) {
                y += above.at(i);
                qreal x = em * .2;
                for (int j = 0; j < matrix.at(i).size(); ++j) {
                    const auto &cell = matrix.at(i).at(j);
                    b.put(cell, x + .5 * (widths.at(j) - cell.width), y);
                    x += widths.at(j) + .62 * em;
                }
                y += below.at(i) + .32 * em;
            }
            b.width += .16 * em;
        }
        return b;
    }
};
} // namespace

QString mathMarkup(const QString &tex, bool display)
{
    return markup(display ? QStringLiteral("display") : QStringLiteral("tex"), tex.trimmed());
}
QString xmlMathMarkup(const QDomElement &root)
{
    QString xml;
    QTextStream out(&xml);
    root.save(out, -1);
    out.flush();
    const auto linear = speakable(xmlNode(root));
    if (xml.size() > 32768 || linear.isEmpty()) return root.text().toHtmlEscaped();
    return markup(QStringLiteral("math"), xml);
}
QString rubyMarkup(const QString &base, const QString &reading)
{
    if (base.isEmpty() || reading.isEmpty()) return base.toHtmlEscaped();
    return markup(QStringLiteral("ruby"), base + QLatin1Char('\n') + reading);
}

InlineTypesetter::InlineTypesetter(QTextDocument *document, const QFont &font, qreal maxWidth, qreal maxHeight, QColor color)
    : QObject(document), m_font(font), m_maxWidth(maxWidth), m_maxHeight(maxHeight), m_color(color)
{
    document->documentLayout()->registerHandler(Type, this);
}

bool InlineTypesetter::decode(const QString &uri, QTextCharFormat *format, QString *source)
{
    if (!uri.startsWith(QStringLiteral("mread-inline:/")) || uri.size() > 180000) return false;
    const auto type = uri.section(QLatin1Char('/'), 1, 1);
    const auto input = QString::fromUtf8(QByteArray::fromBase64(uri.section(QLatin1Char('/'), 2).toLatin1(), QByteArray::Base64UrlEncoding));
    if (input.isEmpty() || input.size() > 32768) return false;
    Node root;
    const bool ruby = type == QStringLiteral("ruby");
    if (ruby) {
        root = {Node::Ruby, {}, {run(input.section(QLatin1Char('\n'), 0, 0)), run(input.section(QLatin1Char('\n'), 1))}};
        *source = root.parts.first().text;
    } else if (type == QStringLiteral("math")) {
        QDomDocument dom;
        if (!dom.setContent(input)) return false;
        root = xmlNode(dom.documentElement());
        *source = speakable(root);
    } else {
        root = Latex(input).parse();
        *source = input;
    }
    if (source->isEmpty()) return false;
    const auto em = (m_font.pixelSize() > 0 ? m_font.pixelSize() : m_font.pointSizeF() * 4.0 / 3.0)
                    * (type == QStringLiteral("display") ? 1.18 : 1.0);
    auto b = Arrange(m_font, ruby).layout(root, em);
    if (b.outline.isEmpty()) b = Arrange(m_font, false).layout(run(*source), em);
    const auto ink = b.outline.boundingRect();
    const auto w = qMax(b.width, ink.right()) - qMin(0.0, ink.left()) + 2;
    const auto h = qMax(b.top, -ink.top()) + qMax(b.bottom, ink.bottom()) + 2;
    const auto scale = qMin(1., qMin(m_maxWidth / w, m_maxHeight / h));
    QTransform transform;
    transform.scale(scale, scale);
    transform.translate(1 - qMin(0.0, ink.left()), 1 + qMax(b.top, -ink.top()));
    format->setObjectType(Type);
    format->setProperty(Index, int(m_objects.size()));
    format->setVerticalAlignment(ruby ? QTextCharFormat::AlignBaseline : QTextCharFormat::AlignMiddle);
    m_objects.append({QSizeF(w * scale, h * scale), transform.map(b.outline), ruby ? input : QString()});
    return true;
}
void InlineTypesetter::drawVerticalRuby(QPainter *p, qreal em, qreal height, const QTextFormat &fmt) const
{
    const auto ruby = m_objects.value(fmt.intProperty(Index)).ruby;
    p->setPen(m_color);
    for (int i = 0; i < 2; ++i) {
        const auto text = ruby.section(QLatin1Char('\n'), i, i).toUcs4();
        if (text.isEmpty()) continue;
        QFont font = m_font;
        const qreal step = height / text.size();
        font.setPixelSize(qMax(5, qRound(qMin(step, i == 0 ? em : em * .46))));
        p->setFont(font);
        for (int j = 0; j < text.size(); ++j) {
            const char32_t codepoint = text.at(j);
            p->drawText(QRectF((i == 0 ? -.5 : .25) * em, -height * .5 + j * step, em, step), Qt::AlignCenter,
                        QString::fromUcs4(&codepoint, 1));
        }
    }
}

QSizeF InlineTypesetter::intrinsicSize(QTextDocument *, int, const QTextFormat &fmt)
{
    return m_objects.value(fmt.intProperty(Index)).size;
}
void InlineTypesetter::drawObject(QPainter *p, const QRectF &rect, QTextDocument *, int, const QTextFormat &fmt)
{
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->translate(rect.topLeft());
    p->fillPath(m_objects.value(fmt.intProperty(Index)).path, m_color);
    p->restore();
}
} // namespace mread
