#pragma once
#include "BookData.h"

namespace mread::wire {
using namespace Qt::StringLiterals;

inline QVariantMap wordLayer(const WordLayer &words)
{
    QVariantList spans;
    for (const auto &span:words.spans) {
        const auto &b=span.box;
        spans.append(QVariant(QVariantList{span.start,span.end,b.x(),b.y(),b.width(),b.height(),span.vertical}));
    }
    return {{u"text"_s,words.text},{u"rotation"_s,words.rotation},{u"spans"_s,spans},{u"blocks"_s,words.blocks}};
}

inline WordLayer decodeWords(const QVariantMap &r)
{
    WordLayer layer;
    layer.text=r.value(u"text"_s).toString();
    layer.rotation=r.value(u"rotation"_s).toInt();
    layer.blocks=r.value(u"blocks"_s).toList();
    const auto spans=r.value(u"spans"_s).toList();
    if (layer.text.size()>4000000 || spans.size()>500000 || layer.rotation%90) return {};
    layer.spans.reserve(spans.size());
    int last=0;
    for (const auto &entry:spans) {
        const auto a=entry.toList();
        if (a.size()!=7) return {};
        const int first=a.at(0).toInt(),end=a.at(1).toInt();
        const QRectF rect(a.at(2).toDouble(),a.at(3).toDouble(),a.at(4).toDouble(),a.at(5).toDouble());
        if (first<last || end<=first || end>layer.text.size() || !rect.isValid() || !qIsFinite(rect.x()+rect.y()+rect.width()+rect.height()) ||
            !QRectF(-10,-10,21,21).contains(rect)) return {};
        layer.spans.push_back({first,end,rect,a.at(6).toBool()});
        last=first;
    }
    return layer;
}
} // namespace mread::wire
