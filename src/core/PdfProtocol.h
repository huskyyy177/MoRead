#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>

namespace mread::pdfipc {
constexpr int maxRequest = 2 << 20;
constexpr int maxReply = 32 << 20;
constexpr int blockSize = 128 << 10;

inline bool number(const QJsonValue &value, double low, double high, bool integral = false)
{
    const double n = value.toDouble();
    return value.isDouble() && n >= low && n <= high && (!integral || n == std::trunc(n));
}

inline bool request(const QJsonObject &obj)
{
    const auto cmd = obj.value(QStringLiteral("cmd")).toString();
    const auto bounded = [&](const char *key, int limit) {
        const auto v = obj.value(QString::fromLatin1(key));
        return v.isString() && v.toString().size() <= limit && !v.toString().contains(QChar::Null);
    };
    if (!number(obj.value(QStringLiteral("id")), 1, 2147483647, true)) return false;
    if (cmd == u"open")
        return obj.size() == 6 && number(obj.value(QStringLiteral("input")), 1, 0xffffffffLL, true)
            && number(obj.value(QStringLiteral("page")), 0, 1000000, true)
            && obj.value(QStringLiteral("trusted")).isBool() && bounded("password", 4096);
    if (cmd == u"save" || cmd == u"committed" || cmd == u"undo" || cmd == u"redo") return obj.size() == 2;
    if (cmd == u"page") return obj.size() == 3 && number(obj.value(QStringLiteral("page")), 0, 1000000, true);
    if (cmd == u"click") return obj.size() == 4 && number(obj.value(QStringLiteral("x")), 0, 1)
        && number(obj.value(QStringLiteral("y")), 0, 1);
    if (cmd == u"fill") return obj.size() == 3 && bounded("text", 65535);
    if (cmd != u"edit") return false;
    const auto action = obj.value(QStringLiteral("action")).toString();
    if (action == u"paragraph") {
        const auto asset=obj.value(QStringLiteral("asset"));
        const auto align=obj.value(QStringLiteral("align"));
        const auto indent=obj.value(QStringLiteral("indent"));
        const auto spill=obj.value(QStringLiteral("continueNext"));
        const auto maxPages=obj.value(QStringLiteral("extraPages"));
        const auto margin=obj.value(QStringLiteral("pageMargin"));
        const auto styled=obj.value(QStringLiteral("preserveRuns"));
        const auto size=obj.value(QStringLiteral("size"));
        return obj.size() == 8 + int(!asset.isUndefined()) + int(!align.isUndefined()) +
                int(!indent.isUndefined()) + int(!spill.isUndefined()) + int(!size.isUndefined())
                + int(!maxPages.isUndefined()) + int(!margin.isUndefined()) + int(!styled.isUndefined())
            && (asset.isUndefined() || number(asset, 1, 0xffffffffLL, true))
            && (align.isUndefined() || number(align, 0, 2, true))
            && (indent.isUndefined() || number(indent, 0, 500))
            && (size.isUndefined() || number(size, 0, 400, true))
            && (spill.isUndefined() || spill.isBool())
            && (maxPages.isUndefined() || number(maxPages,1,12,true))
            && (margin.isUndefined() || number(margin,0,180,true))
            && (styled.isUndefined() || (styled.isBool() && (!styled.toBool() || asset.isUndefined())))
            && number(obj.value(QStringLiteral("index")), 0, 19999, true)
            && number(obj.value(QStringLiteral("lines")), 1, 128, true)
            && number(obj.value(QStringLiteral("width")), 12, 10000)
            && number(obj.value(QStringLiteral("leading")), 100, 300, true)
            && bounded("text", 8192);
    }
    if (action != u"addText" && action != u"addImage" && action != u"addRect" && action != u"text" &&
        action != u"image" && action != u"style" && action != u"transform" && action != u"delete") return false;
    for (auto i = obj.begin(); i != obj.end(); ++i) {
        const auto &key = i.key();
        if (key == u"cmd" || key == u"action" || key == u"id") continue;
        if (key == u"index" && number(*i, -1, 20000, true)) continue;
        if (key == u"asset" && (action == u"addText" || action == u"addImage" || action == u"image")
            && number(*i, 1, 0xffffffffLL, true)) continue;
        if (key == u"text" && (action == u"addText" || action == u"text") && bounded("text", 16384)) continue;
        if ((key == u"color" || key == u"stroke") && i->isString() && i->toString().size() <= 32) continue;
        if ((key == u"dx" || key == u"dy" || key == u"scale" || key == u"rotate" || key == u"size" ||
             key == u"weight") && number(*i, -10000, 10000)) continue;
        return false;
    }
    return (action != u"image" && action != u"addImage") || obj.contains(QStringLiteral("asset"));
}

inline bool plane(const QJsonObject &image)
{
    const auto w=image.value(QStringLiteral("w")),h=image.value(QStringLiteral("h"));
    if (image.size()!=3 || !number(w,1,1800,true) || !number(h,1,1800,true)) return false;
    const auto value=image.value(QStringLiteral("data"));
    return value.isString() && value.toString().size()==4*((w.toInt()*h.toInt()*4+2)/3);
}

inline bool snapshot(const QJsonObject &obj, bool interactive)
{
    const auto field = [&](const char *name) { return obj.value(QString::fromLatin1(name)); };
    if (!number(field("count"), 1, 1000000, true) || !number(field("page"), 0, field("count").toInt() - 1, true) ||
        !number(field("width"), .001, 1e7) || !number(field("height"), .001, 1e7) ||
        !plane(field("image").toObject()) ||
        !field("interactive").isBool() || field("interactive").toBool() != interactive ||
        !number(field("selected"), -1, 20000, true) || !number(field("field"), -1, 256, true) ||
        (!field("alert").isUndefined() && (!field("alert").isString() || field("alert").toString().size() > 8192)))
        return false;
    for (auto key : {"xfa", "canUndo", "canRedo", "textField", "copyText", "changed"})
        if (!field(key).isBool()) return false;
    const auto rows = field("objects").toArray();
    if (interactive ? !field("objects").isUndefined() : !field("objects").isArray() || rows.size() > 20000) return false;
    if (obj.size() != 15 + int(!interactive) + int(!field("alert").isUndefined())) return false;
    qsizetype total = 0;
    for (const auto &row : rows) {
        const auto data = row.toObject();
        if (!number(data.value(QStringLiteral("index")), 0, 20000, true) ||
            !number(data.value(QStringLiteral("type")), 0, 5, true)) return false;
        for (const auto key : {"x", "y", "w", "h"})
            if (!number(data.value(QString::fromLatin1(key)), -1e7, 1e7)) return false;
        for (auto it = data.begin(); it != data.end(); ++it) {
            const auto &key = it.key();
            if (key == u"index" || key == u"type" || key == u"x" || key == u"y" || key == u"w" || key == u"h") continue;
            if ((key == u"size" || key == u"children") && number(it.value(), -1e7, 1e7)) continue;
            if ((key == u"embedded" || key == u"subset") && it->isBool()) continue;
            if ((key == u"text" || key == u"font" || key == u"color" || key == u"stroke") &&
                it->isString() && it->toString().size() <= (key == u"text" ? 65536 : 256)) {
                if (key == u"text" && ((total += it->toString().size()) > 2000000 || !field("copyText").toBool())) {
                    if (!it->toString().isEmpty()) return false;
                }
                continue;
            }
            return false;
        }
    }
    return true;
}
} // namespace mread::pdfipc
