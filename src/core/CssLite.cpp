#include "CssLite.h"

#include <QRegularExpression>
#include <algorithm>
#include <QColor>
#include <QSet>

namespace mread {

using namespace Qt::StringLiterals;

namespace {
// Split only outside quoted values, functions and attribute selectors.
QStringList separate(QStringView text, QChar separator)
{
    QStringList parts;
    int depth = 0;
    QChar quote;
    qsizetype start = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (c == u'\\') { ++i; continue; }
        if (!quote.isNull()) {
            if (c == quote) quote = {};
        } else if (c == u'"' || c == u'\'') quote = c;
        else if (c == u'(' || c == u'[') ++depth;
        else if (c == u')' || c == u']') --depth;
        else if (!depth && (c == separator || (separator.isNull() && (c.isSpace() || c == u'+' || c == u'~' || c == u'>')))) {
            const auto part = text.mid(start, i - start).trimmed();
            if (!part.isEmpty()) parts.append(part.toString());
            if (separator.isNull() && !c.isSpace()) parts.append(QString(c));
            start = i + 1;
        }
    }
    const auto tail = text.mid(start).trimmed();
    if (!tail.isEmpty()) parts.append(tail.toString());
    return parts;
}

QString cssColor(const QString &spec)
{
    QColor color(spec);
    if (!color.isValid()) {
        static const QRegularExpression rgb(uR"(^rgba?\(\s*([\d.]+%?)[,\s]+([\d.]+%?)[,\s]+([\d.]+%?)(?:[/,\s]+([\d.]+%?))?\s*\)$)"_s,
                                           QRegularExpression::CaseInsensitiveOption);
        const auto match = rgb.match(spec);
        if (!match.hasMatch()) return {};
        auto channel = [&](int i) {
            auto v = match.captured(i);
            if (v.isEmpty()) return 255;
            const auto pct = v.endsWith(u'%');
            if (pct) v.chop(1);
            return qRound(qBound(0., v.toDouble() * (pct ? 2.55 : i == 4 ? 255. : 1.), 255.));
        };
        color = QColor(channel(1), channel(2), channel(3), channel(4));
    }
    if (color.alpha() == 0) return u"transparent"_s;
    return color.name(color.alpha() == 255 ? QColor::HexRgb : QColor::HexArgb);
}

// Parse a function without splitting commas inside var(), rgb(), or quoted
// strings. A malformed expression must never consume the next declaration.
qsizetype endOfFunction(QStringView text, qsizetype open)
{
    int depth = 1;
    QChar quote;
    for (qsizetype i = open + 1; i < text.size(); ++i) {
        const auto c = text[i];
        if (c == u'\\') { ++i; continue; }
        if (!quote.isNull()) {
            if (c == quote) quote = {};
        } else if (c == u'\'' || c == u'"') quote = c;
        else if (c == u'(') ++depth;
        else if (c == u')' && !--depth) return i;
    }
    return -1;
}

QString variables(QStringView input, const QMap<QString, QString> &env)
{
    QSet<QString> active;
    int budget = 96;
    auto resolve = [&](auto &&self, QStringView text) -> QString {
        if (--budget < 0 || text.size() > 4096 || active.size() > 16) return {};
        QString result;
        QChar quote;
        qsizetype begin = 0;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const auto c = text[i];
            if (c == u'\\') { ++i; continue; }
            if (!quote.isNull()) {
                if (c == quote) quote = {};
                continue;
            }
            if (c == u'\'' || c == u'"') { quote = c; continue; }
            if (c != u'v' || !text.mid(i).startsWith(u"var(")) continue;
            const auto end = endOfFunction(text, i+3);
            if (end < 0) return {};
            const auto args = text.mid(i+4, end-i-4);
            const auto comma = args.indexOf(u',');
            const auto name = args.left(comma < 0 ? args.size() : comma).trimmed().toString();
            if (!name.startsWith(u"--") || name.size() == 2) return {};
            QString replacement;
            const auto found = env.constFind(name);
            if (found != env.cend() && !active.contains(name)) {
                active.insert(name);
                replacement = self(self, QStringView(found.value()));
                active.remove(name);
            }
            if (replacement.isEmpty() && comma >= 0)
                replacement = self(self, args.mid(comma+1).trimmed());
            if (replacement.isEmpty()) return {};
            result += text.mid(begin,i-begin);
            result += replacement;
            if (result.size() > 4096) return {};
            i = end;
            begin = end+1;
        }
        result += text.mid(begin);
        return result.size() <= 4096 ? result : QString();
    };
    return resolve(resolve, input);
}
} // namespace

void CssProps::updateFlags()
{
    set = 0;
    const auto weight = values.value(u"font-weight"_s);
    const auto style = values.value(u"font-style"_s);
    const auto align = values.value(u"text-align"_s);
    if (weight == u"bold" || weight == u"bolder" || weight == u"lighter" || weight == u"normal" || weight.toInt() > 0) {
        set |= SetBold;
        bold = weight == u"bold" || weight == u"bolder" || weight.toInt() >= 600;
    }
    if (style.startsWith(u"italic") || style.startsWith(u"oblique") || style == u"normal") {
        set |= SetItalic;
        italic = style != u"normal";
    }
    if (!align.isEmpty()) {
        set |= SetAlign;
        center = align == u"center";
        right = align == u"right" || align == u"end";
    }
    if (values.contains(u"display"_s) || values.contains(u"visibility"_s)) set |= SetHidden;
    const auto visibility = values.value(u"visibility"_s);
    hidden = values.value(u"display"_s) == u"none" || visibility == u"hidden" || visibility == u"collapse";
}

void CssProps::merge(const CssProps &other)
{
    if (other.values.isEmpty()) return;
    if (important.isEmpty()) values.insert(other.values);
    else for (auto it = other.values.cbegin(); it != other.values.cend(); ++it) {
        if (!important.contains(it.key()) || other.important.contains(it.key()))
            values.insert(it.key(), it.value());
    }
    important.unite(other.important);
    updateFlags();
}

CssProps CssLite::parseDeclarations(const QString &declarations)
{
    CssProps p;
    if (declarations.isEmpty()) return p;
    static const QRegularExpression bang(uR"(!\s*important\s*$)"_s, QRegularExpression::CaseInsensitiveOption);
    const auto decls = separate(declarations, u';');
    for (const QString &decl : decls) {
        const auto colon = decl.indexOf(u':');
        if (colon <= 0) continue;
        auto key = decl.left(colon).trimmed();
        if (!key.startsWith(u"--")) key = key.toLower();
        auto value = decl.mid(colon + 1).trimmed();
        const auto m = bang.match(value);
        const bool priority = m.hasMatch();
        if (priority) value = value.left(m.capturedStart()).trimmed();
        if (key.isEmpty() || value.isEmpty() || value.size() > 512) continue;
        if (key != u"background-image" && key != u"background" && key != u"font-family" && key != u"font"
            && !key.startsWith(u"--") && !value.contains(u"var(")) value = value.toLower();
        auto insert = [&](const QString &name, const QString &v) {
            if (priority) p.important.insert(name);
            else if (p.important.contains(name)) return;
            p.values.insert(name, v);
        };
        if (key == u"font") {
            static const QRegularExpression shorthand(
                uR"(^((?:(?:italic|oblique|normal|small-caps|bold|bolder|lighter|[1-9]00)\s+)*)([\d.]+(?:px|pt|r?em|%))(?:\s*/\s*([\d.]+(?:px|pt|r?em|%)?|normal))?\s+(.+)$)"_s,
                QRegularExpression::CaseInsensitiveOption);
            const auto match = shorthand.match(value.simplified());
            if (!match.hasMatch()) continue;
            auto style = u"normal"_s;
            auto weight = u"normal"_s;
            const auto terms = match.captured(1).toLower().split(u' ', Qt::SkipEmptyParts);
            for (const auto &term : terms) {
                if (term == u"italic" || term == u"oblique") style = term;
                else if (term != u"small-caps" && term != u"normal") weight = term;
            }
            insert(u"font-style"_s, style);
            insert(u"font-weight"_s, weight);
            insert(u"font-size"_s, match.captured(2).toLower());
            insert(u"line-height"_s, match.captured(3).isEmpty() ? u"normal"_s : match.captured(3).toLower());
            insert(u"font-family"_s, match.captured(4));
        } else if (key == u"margin" || key == u"padding") {
            const auto parts = separate(value, u' ');
            if (parts.isEmpty() || parts.size() > 4) continue;
            insert(key + u"-top"_s, parts.at(0));
            insert(key + u"-right"_s, parts.value(1, parts.at(0)));
            insert(key + u"-bottom"_s, parts.value(2, parts.at(0)));
            insert(key + u"-left"_s, parts.value(3, parts.value(1, parts.at(0))));
        } else if (key == u"background" && (!cssColor(value).isEmpty() || value.startsWith(u"var("))) {
            insert(u"background-color"_s, value);
        } else {
            insert(key, value);
        }
    }
    p.updateFlags();
    return p;
}

QString CssLite::reflowValue(const QString &property, const QString &value)
{
    static const auto allowed = QStringLiteral(
        "font-size font-weight font-style line-height letter-spacing word-spacing text-align text-indent text-decoration "
        "vertical-align white-space margin-top margin-bottom margin-left margin-right padding-top padding-bottom "
        "padding-left padding-right page-break-before page-break-after break-before break-after direction").split(QLatin1Char(' '));
    if (property == QStringLiteral("color") || property == QStringLiteral("background-color")) {
        return value.isEmpty() ? QString() : cssColor(value);
    }
    if (property == QStringLiteral("font-family")) {
        static const QRegularExpression names(QStringLiteral(R"(^[\p{L}\d _,'"-]{1,140}$)"));
        return names.match(value).hasMatch() ? value : QString();
    }
    if (property == u"text-wrap" || property == u"text-wrap-style")
        return value == u"balance" || value == u"pretty" || value == u"auto" || value == u"wrap" ? value : QString();
    if (property == u"widows" || property == u"orphans") {
        bool ok = false;
        int count = value.toInt(&ok);
        return ok && count > 0 ? QString::number(qMin(15, count)) : QString();
    }
    if (property == u"break-inside" || property == u"page-break-inside")
        return value == u"avoid" || value == u"avoid-page" || value == u"auto" ? value : QString();
    if (property == u"float")
        return value == u"left" || value == u"right" || value == u"inline-start" || value == u"inline-end" ? value : QString();
    if (!allowed.contains(property)) return {};
    static const QRegularExpression token(QStringLiteral(R"(^(?:[a-z-]+(?: [a-z-]+)?|[-+]?(?:\d{1,4}(?:\.\d{1,4})?|\.\d{1,4})(?:px|em|rem|pt|%)?)$)"));
    if (!token.match(value).hasMatch()) return {};
    QString v = value;
    if (property.contains(QStringLiteral("break-")) &&
        (v == u"page" || v == u"left" || v == u"right" || v == u"recto" || v == u"verso"))
        v = QStringLiteral("always");
    if (v.endsWith(QStringLiteral("em"))) {
        const qreal factor = v.chopped(v.endsWith(QStringLiteral("rem")) ? 3 : 2).toDouble();
        if (property == QStringLiteral("font-size") || property == QStringLiteral("line-height"))
            return QString::number(qBound(55, qRound(factor * 100), 420)) + QLatin1Char('%');
        return QString::number(qBound(-80, qRound(factor * 19), 240)) + QStringLiteral("px");
    }
    if (property == QStringLiteral("line-height") && v.toDouble() > 0)
        return QString::number(qBound(90, qRound(v.toDouble() * 100), 350)) + QLatin1Char('%');
    return v;
}

QString CssLite::safeStyleSheet(const QString &source)
{
    static const QRegularExpression rules(QStringLiteral(R"(([\p{L}\d,.#>* _-]+)\{([^{}]*)\})"));
    QString result;
    auto it = rules.globalMatch(source);
    while (it.hasNext()) {
        const auto m = it.next();
        auto selector = m.captured(1).trimmed();
        if (selector.isEmpty()) continue;
        const auto props = parseDeclarations(m.captured(2));
        QStringList declarations;
        for (auto v = props.values.cbegin(); v != props.values.cend(); ++v) {
            const auto value = reflowValue(v.key(), v.value());
            if (!value.isEmpty()) declarations << v.key() + QLatin1Char(':') + value;
        }
        if (!declarations.isEmpty())
            result += selector + QLatin1Char('{') + declarations.join(QLatin1Char(';')) + QStringLiteral("}\n");
    }
    return result;
}

void CssLite::parse(const QString &cssText)
{
    static const QRegularExpression comments(uR"(/\*.*?\*/)"_s, QRegularExpression::DotMatchesEverythingOption);
    parseRules(QString(cssText).remove(comments), 0);
    std::stable_sort(m_rules.begin(), m_rules.end(), [](const Rule &a, const Rule &b) {
        return a.specificity < b.specificity;
    });
}

bool CssLite::Selector::parse(QStringView rest, qint64 &weight, int depth)
{
    if (depth > 8 || rest.isEmpty() || rest.size() > 4096) return false;
    static constexpr qint64 classWeight = 1LL << 20;
    static constexpr qint64 idWeight = 1LL << 40;
    static const QRegularExpression tagName(uR"(^([\p{L}_-][\p{L}\p{N}_-]*|\*))"_s);
    static const QRegularExpression idOrClass(uR"(^([.#])([\p{L}\p{N}_-]+))"_s);
    static const QRegularExpression attribute(
        uR"re(^\[\s*([\w:|-]+?)\s*(?:([~|^$*]?=)\s*(?:"([^"]*)"|'([^']*)'|([^\s\]]+))\s*([iIsS])?)?\s*\])re"_s);
    static const QRegularExpression pseudo(
        uR"(^:(first-child|last-child|only-child|first-of-type|last-of-type|only-of-type|empty|root|link|nth-child|nth-of-type|nth-last-child|nth-last-of-type|lang|dir|not|is|where)\b)"_s,
        QRegularExpression::CaseInsensitiveOption);
    const auto name = tagName.matchView(rest);
    if (name.hasMatch()) {
        if (name.captured(1) != u"*") {
            tag = name.captured(1).toLower();
            ++weight;
        }
        rest = rest.mid(name.capturedLength());
    }
    while (!rest.isEmpty()) {
        if (const auto m = idOrClass.matchView(rest); m.hasMatch()) {
            if (m.captured(1) == u"#") {
                if (!id.isEmpty() && id != m.captured(2)) return false;
                id = m.captured(2);
                weight += idWeight;
            } else {
                classes.append(m.captured(2).toLower());
                weight += classWeight;
            }
            rest = rest.mid(m.capturedLength());
        } else if (const auto a = attribute.matchView(rest); a.hasMatch()) {
            auto key = a.captured(1);
            key.replace(u'|', u':');
            tests.append({key, a.captured(2), a.captured(3) + a.captured(4) + a.captured(5),
                          a.captured(6).toLower() == u"i"});
            weight += classWeight;
            rest = rest.mid(a.capturedLength());
        } else if (const auto test = pseudo.matchView(rest); test.hasMatch()) {
            const auto op = test.captured(1).toLower();
            rest = rest.mid(test.capturedLength());
            const bool list = op == u"is" || op == u"where" || op == u"not";
            QStringView argument;
            if (list || op.startsWith(u"nth-") || op == u"lang" || op == u"dir") {
                if (!rest.startsWith(u'(')) return false;
                const auto end = endOfFunction(rest, 0);
                if (end < 0) return false;
                argument = rest.mid(1, end-1).trimmed();
                if (argument.isEmpty()) return false;
                rest = rest.mid(end+1);
            }
            if (list) {
                Group group;
                group.negate = op == u"not";
                qint64 strongest = 0;
                for (const auto &part : separate(argument, u',')) {
                    Selector alternative;
                    qint64 specificity = 0;
                    if (!alternative.parse(part, specificity, depth+1)) {
                        if (group.negate) return false;
                        continue; // :is and :where use forgiving selector lists
                    }
                    group.options.append(std::move(alternative));
                    strongest = qMax(strongest, specificity);
                }
                if (group.options.isEmpty()) return false;
                groups.append(std::move(group));
                if (op != u"where") weight += strongest;
            } else {
                if (op == u"lang" && argument.size() >= 2 && argument.front() == argument.back()
                    && (argument.front() == u'"' || argument.front() == u'\'')) argument = argument.sliced(1,argument.size()-2);
                tests.append({op, u":"_s, argument.toString()});
                weight += classWeight;
            }
        } else return false;
    }
    return true;
}

void CssLite::parseRules(const QString &css, int depth)
{
    if (depth > 8) return;
    for (qsizetype pos = 0; pos < css.size();) {
        const auto open = css.indexOf(u'{', pos);
        if (open < 0) break;
        const auto selectorText = css.mid(pos, open - pos).section(u';', -1).trimmed();
        int nesting = 1;
        QChar quote;
        qsizetype i = open + 1;
        for (; i < css.size() && nesting; ++i) {
            const auto c = css[i];
            if (c == u'\\') { ++i; continue; }
            if (!quote.isNull()) {
                if (c == quote) quote = {};
            } else if (c == u'"' || c == u'\'') quote = c;
            else if (c == u'{') ++nesting;
            else if (c == u'}') --nesting;
        }
        if (nesting) break;
        const auto body = css.mid(open + 1, i - open - 2);
        pos = i;
        if (selectorText.startsWith(u'@')) {
            if (selectorText.startsWith(u"@media", Qt::CaseInsensitive)) {
                const auto queries = separate(QStringView(selectorText).mid(6), u',');
                for (auto query : queries) {
                    query = query.simplified().toLower();
                    if (query.startsWith(u"only ")) query.remove(0, 5);
                    if (query == u"screen" || query == u"all" || query == u"not print") {
                        parseRules(body, depth + 1);
                        break;
                    }
                }
            } else if (selectorText.startsWith(u"@layer")) {
                parseRules(body, depth + 1);
            }
            continue;
        }
        const CssProps props = parseDeclarations(body);
        if (props.values.isEmpty()) continue;
        const auto selectors = separate(selectorText, u',');
        for (const auto &selector : selectors) {
            const auto parts = separate(selector, {});
            Rule rule;
            rule.props = props;
            QChar combinator;
            bool valid = !parts.isEmpty() && parts.size() <= 48;
            for (const auto &part : parts) {
                if (!valid) break;
                if (part == u">" || part == u"+" || part == u"~") {
                    if (!combinator.isNull() || rule.chain.isEmpty()) valid = false;
                    combinator = part.front();
                    continue;
                }
                Selector s;
                s.combinator = combinator;
                combinator = {};
                if (!s.parse(part,rule.specificity)) { valid = false; break; }
                rule.chain.append(s);
            }
            if (valid && combinator.isNull() && !rule.chain.isEmpty()) m_rules.append(rule);
        }
    }
}

namespace {
bool nth(QString pattern, int index)
{
    pattern = pattern.toLower().remove(u' ');
    if (pattern == u"odd") return (index % 2) != 0;
    if (pattern == u"even") return (index % 2) == 0;
    if (!pattern.contains(u'n')) return pattern.toInt() == index;
    static const QRegularExpression expression(uR"(^([+-]?\d*)n([+-]\d+)?$)"_s);
    const auto m = expression.match(pattern);
    if (!m.hasMatch()) return false;
    const auto multiplier = m.captured(1);
    const qint64 a = multiplier == u"-" ? -1 : (multiplier == u"+" || multiplier.isEmpty()) ? 1 : multiplier.toInt();
    const qint64 offset = qint64(index) - m.captured(2).toInt();
    return a ? (offset % a == 0 && offset / a >= 0) : offset == 0;
}

QStringList classesOf(const QDomElement &el)
{
    return el.attribute(u"class"_s).simplified().toLower().split(u' ', Qt::SkipEmptyParts);
}
QString localName(const QDomElement &el)
{
    return el.tagName().section(u':', -1).toLower();
}
} // namespace

bool CssLite::Selector::matches(const QString &tagName, const QString &elementId, const QStringList &classNames,
                                const QDomElement &element) const
{
    if ((!tag.isEmpty() && tag != tagName) || (!id.isEmpty() && id != elementId)) return false;
    for (const auto &cls : classes)
        if (!classNames.contains(cls)) return false;
    for (const auto &group : groups) {
        const auto matched = std::any_of(group.options.cbegin(), group.options.cend(), [&](const Selector &option) {
            return option.matches(tagName, elementId, classNames, element);
        });
        if (matched == group.negate) return false;
    }
    if (!tests.isEmpty() && element.isNull()) return false;
    for (const auto &[name, op, v, insensitive] : tests) {
        if (op != u":") {
            if (!element.hasAttribute(name)) return false;
            if (op.isEmpty()) continue;
            const auto attr = element.attribute(name);
            const auto cs = insensitive ? Qt::CaseInsensitive : Qt::CaseSensitive;
            if (op == u"=" && attr.compare(v, cs) != 0) return false;
            if (op != u"=" && v.isEmpty()) return false;
            if (op == u"~=" && !attr.simplified().split(u' ').contains(v, cs)) return false;
            if (op == u"|=" && attr.compare(v, cs) != 0 && !attr.startsWith(v + u'-', cs)) return false;
            if (op == u"^=" && !attr.startsWith(v, cs)) return false;
            if (op == u"$=" && !attr.endsWith(v, cs)) return false;
            if (op == u"*=" && !attr.contains(v, cs)) return false;
        } else if (name == u"root") {
            if (!element.parentNode().isDocument()) return false;
        } else if (name == u"link") {
            if (tagName != u"a" || !element.hasAttribute(u"href"_s)) return false;
        } else if (name == u"empty") {
            if (element.hasChildNodes()) return false;
        } else if (name == u"lang" || name == u"dir") {
            QString value;
            for (auto el = element; !el.isNull() && value.isEmpty(); el = el.parentNode().toElement())
                value = el.attribute(name, el.attribute(u"xml:"_s + name));
            if (v.isEmpty() || (value.compare(v, Qt::CaseInsensitive) && !value.startsWith(v + u'-', Qt::CaseInsensitive))) return false;
        } else {
            const auto filter = name.endsWith(u"-of-type") ? element.tagName() : QString();
            if ((name.startsWith(u"first-") || name.startsWith(u"only-")) && !element.previousSiblingElement(filter).isNull()) return false;
            if ((name.startsWith(u"last-") || name.startsWith(u"only-")) && !element.nextSiblingElement(filter).isNull()) return false;
            if (name.startsWith(u"nth-")) {
                int index = 1;
                const bool reverse = name.startsWith(u"nth-last-");
                auto neighbour = [&](const QDomElement &e) {
                    return reverse ? e.nextSiblingElement(filter) : e.previousSiblingElement(filter);
                };
                for (auto e = neighbour(element); !e.isNull(); e = neighbour(e)) ++index;
                if (!nth(v, index)) return false;
            }
        }
    }
    return true;
}

bool CssLite::Rule::matchesAncestors(int at, const QDomElement &element, int &budget) const
{
    if (at < 0) return true;
    const auto op = chain.at(at + 1).combinator;
    const bool sibling = op == u'+' || op == u'~';
    auto e = element;
    while (--budget > 0) {
        e = sibling ? e.previousSiblingElement() : e.parentNode().toElement();
        if (e.isNull()) break;
        if (chain.at(at).matches(localName(e), e.attribute(u"id"_s), classesOf(e), e)
            && matchesAncestors(at - 1, e, budget)) return true;
        if (op == u'>' || op == u'+') break;
    }
    return false;
}

CssProps CssLite::cascade(const QString &tag, const QString &id, const QStringList &classes,
                          const QDomElement &element, bool variablesOnly) const
{
    CssProps result;
    for (const Rule &rule : m_rules) {
        if (variablesOnly) {
            const auto v = rule.props.values.lowerBound(u"--"_s);
            if (v == rule.props.values.cend() || !v.key().startsWith(u"--")) continue;
        }
        if (!rule.chain.last().matches(tag, id, classes, element)) continue;
        int budget = 1024;
        if (rule.matchesAncestors(int(rule.chain.size()) - 2, element, budget)) result.merge(rule.props);
    }
    if (element.hasAttribute(u"style"_s)) result.merge(parseDeclarations(element.attribute(u"style"_s)));
    return result;
}

CssProps CssLite::propsFor(const QString &tag, const QString &id, const QStringList &classes,
                           const QDomElement &element) const
{
    auto result = cascade(tag, id, classes, element);
    QMap<QString, QString> env;
    bool inherited = false;
    for (auto it = result.values.begin(); it != result.values.end(); ++it) {
        if (it.key().startsWith(u"--") || !it.value().contains(u"var(")) continue;
        if (!inherited) {
            for (auto v = result.values.cbegin(); v != result.values.cend(); ++v)
                if (v.key().startsWith(u"--")) env.insert(v.key(), v.value());
            for (auto p = element.parentNode().toElement(); !p.isNull(); p = p.parentNode().toElement()) {
                const auto parent = cascade(localName(p), p.attribute(u"id"_s), classesOf(p), p, true);
                for (auto v = parent.values.cbegin(); v != parent.values.cend(); ++v)
                    if (v.key().startsWith(u"--") && !env.contains(v.key())) env.insert(v.key(), v.value());
            }
            inherited = true;
        }
        it.value() = variables(it.value(), env);
    }
    if (inherited) result.updateFlags();
    return result;
}

} // namespace mread
