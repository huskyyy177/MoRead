#pragma once

#include <fpdf_annot.h>
#include <fpdf_edit.h>
#include <QJsonObject>
#include <QRectF>
#include <QScopeGuard>
#include <QTextBoundaryFinder>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

// Kept inside the AppContainer. Measure with the exact PDF font in page
// coordinates. No font discovery, substitute system fonts or clipboard I/O.
namespace paragraph {
struct Line {
    FPDF_PAGEOBJECT object;
    QString contents;
    QRectF ink;
    int page=0;
};

// Only individual TrueType outlines. Respect OS/2 restrictions in addition
// to the user's responsibility to check the licence for redistribution.
inline FPDF_FONT embeddedFont(FPDF_DOCUMENT doc, const QByteArray &bytes)
{
    if (bytes.size()<28 || bytes.size()>(32<<20) ||
        !(bytes.startsWith(QByteArray("\0\1\0\0",4)) || bytes.startsWith("true")))
        throw QStringLiteral("无法读取 TrueType 字体");
    const auto data=bytes.constData();
    const auto tables=qFromBigEndian<quint16>(data+4);
    if (!tables || tables>512 || 12+tables*16>bytes.size()) throw QStringLiteral("无法读取 TrueType 字体");
    bool allowed=false;
    for (int i=0;i<tables;++i) {
        const auto entry=data+12+i*16;
        if (QByteArrayView(entry,4)!="OS/2") continue;
        const qint64 offset=qFromBigEndian<quint32>(entry+8);
        const qint64 length=qFromBigEndian<quint32>(entry+12);
        if (length<10 || offset+length>bytes.size()) throw QStringLiteral("无法读取 TrueType 字体");
        const auto rights=qFromBigEndian<quint16>(data+offset+8);
        if (allowed || (rights & (0x0002|0x0004|0x0200)))
            throw QStringLiteral("此字体不支持嵌入，请选择有授权的 TTF 字体");
        allowed=true;
    }
    if (!allowed) throw QStringLiteral("缺少字体嵌入权限信息，请另选字体");
    const auto font=FPDFText_LoadFont(doc,reinterpret_cast<const uint8_t *>(data),
                                      uint32_t(bytes.size()),FPDF_FONT_TRUETYPE,1);
    if (!font) throw QStringLiteral("此字体不支持嵌入，请选择有授权的 TTF 字体");
    return font;
}

inline QRectF bounds(FPDF_PAGEOBJECT object)
{
    float l, b, r, t;
    if (!FPDFPageObj_GetBounds(object, &l, &b, &r, &t) ||
        !std::isfinite(l+b+r+t) || r < l || t < b)
        throw QStringLiteral("无法取得对象位置");
    return {l, b, r-l, t-b};
}

inline QRectF setText(FPDF_PAGEOBJECT object, const QString &s)
{
    if (!FPDFText_SetText(object, reinterpret_cast<FPDF_WIDESTRING>(s.utf16())))
        throw QStringLiteral("原字体无法显示这些文字");
    return bounds(object);
}

inline QStringList wrap(FPDF_PAGEOBJECT probe, const QString &content, double width, double indent)
{
    QStringList lines;
    for (const auto &part : content.split(QLatin1Char('\n'))) {
        const auto text = part.trimmed();
        if (text.isEmpty()) lines.append(QString());
        QTextBoundaryFinder words(QTextBoundaryFinder::Line, text);
        QTextBoundaryFinder chars(QTextBoundaryFinder::Grapheme, text);
        QList<int> stops;
        for (int i = chars.toNextBoundary(); i > 0; i = chars.toNextBoundary()) stops.append(i);
        int start = 0;
        while (start < text.size()) {
            if (lines.size() >= 128) throw QStringLiteral("段落过长，请分段编辑");
            int lo = int(std::upper_bound(stops.begin(), stops.end(), start) - stops.begin());
            int hi = int(stops.size()) - 1, best = start;
            while (lo <= hi) {
                const int mid = lo + (hi - lo) / 2;
                const auto candidate = text.mid(start, stops[mid] - start);
                if (setText(probe, candidate).width() <= width - (lines.isEmpty()?indent:0)) {
                    best = stops[mid];
                    lo = mid + 1;
                } else hi = mid - 1;
            }
            if (best <= start) throw QStringLiteral("行宽不足，请增大宽度");
            words.setPosition(best);
            if (best < text.size() && !words.isAtBoundary()) {
                const auto last = words.toPreviousBoundary();
                if (last > start && std::binary_search(stops.begin(), stops.end(), last)) best = int(last);
            }
            lines.append(text.mid(start, best-start).trimmed());
            start = best;
            while (start < text.size() && text.at(start).isSpace()) ++start;
        }
        if (lines.size() > 128) throw QStringLiteral("段落过长，请分段编辑");
    }
    return lines;
}

inline QRectF pageBox(FPDF_PAGE page)
{
    FS_RECTF crop{};
    if (!page || FPDFPage_GetRotation(page)!=0 || !FPDF_GetPageBoundingBox(page,&crop) ||
        !std::isfinite(crop.left+crop.right+crop.top+crop.bottom) || crop.right<=crop.left || crop.top<=crop.bottom)
        throw QStringLiteral("请选择未旋转页面上的连续横排文字");
    return {crop.left,crop.bottom,crop.right-crop.left,crop.top-crop.bottom};
}

struct Style {
    FPDF_FONT font;
    float size;
    std::array<unsigned,4> fill;
    double gap;
};

struct Fragment {
    int style;
    QString text;
    double offset;
};

struct Row {
    QList<Fragment> fragments;
    double width=0, em=0;
};

inline QList<Line> replace(FPDF_DOCUMENT doc, FPDF_PAGE page, const QJsonObject &args,
                           FPDF_FONT replacement, const std::function<FPDF_PAGE(int)> &load)
{
    const int first = args["index"].toInt(), length = args["lines"].toInt();
    const int count = FPDFPage_CountObjects(page);
    const auto value = args["text"].toString().replace("\r\n", "\n").replace('\r', '\n')
        .replace('\t', "    ").trimmed();
    if (value.isEmpty() || value.size() > 8192 || first < 0 || length < 1 ||
        first + length > count || FPDFPage_GetRotation(page) != 0)
        throw QStringLiteral("请选择未旋转页面上的连续横排文字");
    const auto available=pageBox(page);
    const bool styled=args["preserveRuns"].toBool();
    const auto segments=value.split(u'\n');
    if (styled && (replacement || segments.size()!=length ||
            std::any_of(segments.cbegin(),segments.cend(),[](const auto &part){return part.trimmed().isEmpty();})))
        throw QStringLiteral("保留样式时每个原文对象对应一行，不能增删行或留空");
    QList<Style> styles;
    FS_MATRIX origin{};
    FPDF_FONT font = nullptr;
    float size = 0, previous = 0;
    QRectF lastInk;
    std::array<unsigned,4> fill{};
    QList<FPDF_PAGEOBJECT> inputs;
    for (int i = first; i < first + length; ++i) {
        const auto object = FPDFPage_GetObject(page,i);
        FS_MATRIX at{};
        std::array<unsigned,4> color{};
        float points = 0;
        if (!object || FPDFPageObj_GetType(object) != FPDF_PAGEOBJ_TEXT ||
            FPDFTextObj_GetTextRenderMode(object) != FPDF_TEXTRENDERMODE_FILL ||
            FPDFPageObj_CountMarks(object) != 0 || !FPDFPageObj_GetMatrix(object, &at) ||
            !std::isfinite(at.a+at.b+at.c+at.d+at.e+at.f) ||
            std::abs(at.b) > .0001f || std::abs(at.c) > .0001f || at.a <= 0 || at.d <= 0 ||
            !FPDFTextObj_GetFontSize(object, &points) || !(points*at.d > .1f && points*at.d <= 1000) ||
            !FPDFPageObj_GetFillColor(object,&color[0],&color[1],&color[2],&color[3]) || !color[3])
            throw QStringLiteral("请选择同色、无旋转的普通横排文字");
        const auto face = FPDFTextObj_GetFont(object);
        const auto ink=bounds(object);
        double spacing=0;
        if (i == first) {
            origin = at;
            size = points;
            font = face;
            fill = color;
        } else {
            if (!styled && !replacement && font!=face)
                throw QStringLiteral("原文使用多种字体，请先选择统一的 TTF 字体");
            const auto em=size*origin.d;
            const auto dy=previous-at.f;
            const auto gap=ink.left()-lastInk.right();
            const bool fragment=std::abs(dy)<=em*.17 && gap>=-em*.25 && gap<=em*1.7;
            const bool following=dy>=em*.65 && dy<=em*3. && std::abs(at.e-origin.e)<=em*2.5;
            if ((!fragment && !following) || (!styled && (fill!=color || (!replacement && size!=points))) ||
                points*at.d<(styled?.45:.7)*em || points*at.d>(styled?2.:1.35)*em ||
                std::abs(origin.a-at.a)>.0001f || std::abs(origin.d-at.d)>.0001f)
                throw QStringLiteral("所选文字不在同一段内，请减少原文行数");
            if (styled) {
                if (fragment) spacing=qBound(0.,gap,double(em)*.8);
                else if (segments.at(i-first).trimmed().front().unicode()<256 &&
                         segments.at(i-first-1).trimmed().back().unicode()<256) spacing=em*.27;
            }
        }
        if (!face) throw QStringLiteral("原字体无法显示这些文字");
        styles.append({face,points,color,spacing});
        lastInk=ink;
        previous = at.f;
        inputs.append(object);
    }
    const float initialSize=size;
    if (replacement) font=replacement;
    if (!font) throw QStringLiteral("原字体无法显示这些文字");
    if (args["size"].toInt()>0) size=args["size"].toInt()/origin.d;
    if (!std::isfinite(size) || !(size>.001 && size<=100000)) throw QStringLiteral("无法修改字号");
    if (!styled) styles={{font,size,fill,0}};
    else for (auto &style:styles) {
        style.size*=size/initialSize;
        style.gap*=size/initialSize;
    }
    const auto create = [&](int index) {
        const auto &style=styles.at(index);
        const auto object = FPDFPageObj_CreateTextObj(doc,style.font,style.size);
        if (!object) throw QStringLiteral("无法新建文字对象");
        return object;
    };
    const auto width=args["width"].toDouble();
    const auto indent=args["indent"].toDouble();
    const auto align=args["align"].toInt();
    if (width-indent<1) throw QStringLiteral("首行缩进应小于行宽");
    // Preserve explicit object boundaries in styled mode. Each run is
    // measured with its own PDF font, without guessing a replacement face.
    QList<Row> rows;
    for (int k=0;k<styles.size();++k) {
        const auto &style=styles.at(k);
        const auto probe=create(k);
        const auto freeProbe=qScopeGuard([&]{FPDFPageObj_Destroy(probe);});
        if (!FPDFPageObj_SetMatrix(probe,&origin)) throw QStringLiteral("无法放置文字");
        const auto part=styled?segments.at(k).trimmed():value;
        const double em=style.size*origin.d;
        bool merging=styled && !rows.isEmpty();
        if (merging) {
            const auto space=width-rows.last().width-style.gap;
            QTextBoundaryFinder word(QTextBoundaryFinder::Line,part);
            const auto token=word.toNextBoundary();
            if (token<1 || space<1 || setText(probe,part.left(token).trimmed()).width()>space) merging=false;
        }
        const auto inset=merging?rows.last().width+style.gap:(rows.isEmpty()?indent:0.);
        const auto pieces=wrap(probe,part,width,inset);
        for (int n=0;n<pieces.size();++n) {
            const auto &text=pieces.at(n);
            const double left=n==0?inset:0;
            if (!merging || n) rows.append(Row{});
            if (rows.size()>256) throw QStringLiteral("段落过长，请分段编辑");
            auto &row=rows.last();
            row.em=qMax(row.em,em);
            if (text.isEmpty()) continue;
            const auto rect=setText(probe,text);
            if (rect.isEmpty()) throw QStringLiteral("原字体无法完整表示段落，已保留原文");
            row.fragments.append({k,text,left});
            row.width=left+rect.width();
        }
    }
    const int maxExtra=args["continueNext"].toBool() ? qBound(1,args["extraPages"].toInt(1),12) : 0;
    const int margin=qBound(0,args["pageMargin"].toInt(36),180);
    const auto leading=args["leading"].toDouble()/100.;
    QList<Line> result;
    auto cleanup = qScopeGuard([&] {
        for (const auto &line:std::as_const(result)) if (line.object) FPDFPageObj_Destroy(line.object);
    });
    QList<FPDF_PAGE> pages{page};
    QList<int> positions{first};
    QList<int> sizes{count};
    int target=0;
    QRectF room=available, previousRow;
    double baseline=origin.f, previousEm=0;
    for (const auto &row:std::as_const(rows)) {
        if (previousEm>0) baseline-=qMax(previousEm,row.em)*leading;
        previousEm=row.em;
        if (row.fragments.isEmpty()) continue;
        const auto start=result.size();
        const double shift=(align==1?.5:align==2?1.:0.)*(width-row.width);
        for (const auto &piece:row.fragments) {
            const auto obj=create(piece.style);
            result.append({obj,piece.text,{}});
            auto &line=result.last();
            const auto &ink=styles.at(piece.style).fill;
            if (!FPDFPageObj_SetMatrix(obj,&origin) ||
                !FPDFPageObj_SetFillColor(obj,ink[0],ink[1],ink[2],ink[3]))
                throw QStringLiteral("无法放置文字");
            line.ink=setText(obj,piece.text);
        }
        auto position=[&]() {
            QRectF combined;
            for (int n=0;n<row.fragments.size();++n) {
                auto &line=result[start+n];
                auto at=origin;
                at.f=float(baseline);
                at.e+=float(room.left()-available.left()+shift+row.fragments.at(n).offset);
                if (align || styled) at.e-=float(line.ink.left()-origin.e);
                if (!FPDFPageObj_SetMatrix(line.object,&at)) throw QStringLiteral("无法放置文字");
                combined|=bounds(line.object);
            }
            return combined;
        };
        auto box=position();
        if (start>0 && box.top()<room.top()+(target?margin:0) && maxExtra>0) {
            if (target>=maxExtra) throw QStringLiteral("已超出指定接排页数，已保留原文");
            auto next=load(++target);
            if (!next) throw QStringLiteral("没有可接排的下一页，已保留原文");
            room=pageBox(next);
            if (std::abs(room.width()-available.width())>.5 || std::abs(room.height()-available.height())>.5)
                throw QStringLiteral("下一页版心大小不同，已保留原文");
            const auto objects=FPDFPage_CountObjects(next);
            if (objects<0 || objects>20000) throw QStringLiteral("此页对象过多，暂无法逐项编辑");
            pages.append(next);
            positions.append(objects);
            sizes.append(objects);
            baseline=room.bottom()-margin-row.em;
            previousRow={};
            box=position();
        }
        auto usable=room;
        if (target) usable.adjust(0,margin,0,-margin);
        if (box.isEmpty() || !usable.isValid() || !usable.contains(box))
            throw QStringLiteral("文字超出本页，请缩短段落或调整行宽和行距");
        if (previousRow.intersects(box))
            throw QStringLiteral("重排后相邻行重叠，请增大行距");
        previousRow=box;
        for (auto n=start;n<result.size();++n) {
            result[n].ink=bounds(result.at(n).object);
            result[n].page=target;
        }
    }
    if (result.isEmpty()) throw QStringLiteral("段落过长，请分段编辑");
    // Every destination is checked before the first removal. On all
    // continuation pages, reject collisions even with non-text artwork.
    for (int which=0;which<=target;++which) {
        const auto p=pages.at(which);
        QList<QRectF> additions;
        for (const auto &line:std::as_const(result)) if (line.page==which) additions.append(line.ink);
        if (sizes.at(which)-(which?0:length)+additions.size()>20000)
            throw QStringLiteral("此页对象过多，暂无法逐项编辑");
        const auto guard=[&](const QRectF &box) {
            for (const auto &ink:std::as_const(additions)) if (ink.intersects(box))
                throw which ? QStringLiteral("后续页面已有内容占用接排区域，已保留原文")
                            : QStringLiteral("会与其他文字或表单重叠，请调整范围或行宽");
        };
        for (int i=0;i<sizes.at(which);++i) {
            if (!which && first<=i && i<first+length) continue;
            const auto object=FPDFPage_GetObject(p,i);
            if (!object) throw QStringLiteral("无法取得对象位置");
            if (which || FPDFPageObj_GetType(object)==FPDF_PAGEOBJ_TEXT) guard(bounds(object));
        }
        const int annotations=FPDFPage_GetAnnotCount(p);
        if (annotations<0 || annotations>20000) throw QStringLiteral("无法取得对象位置");
        for (int i=0;i<annotations;++i) {
            auto annot=FPDFPage_GetAnnot(p,i);
            if (!annot) throw QStringLiteral("无法取得对象位置");
            const auto release=qScopeGuard([&] { FPDFPage_CloseAnnot(annot); });
            FS_RECTF rect{};
            if (!which && FPDFAnnot_GetSubtype(annot)!=FPDF_ANNOT_WIDGET) continue;
            if (!FPDFAnnot_GetRect(annot,&rect)) throw QStringLiteral("无法取得对象位置");
            guard(QRectF(rect.left,rect.bottom,rect.right-rect.left,rect.top-rect.bottom).normalized());
        }
    }
    for (const auto obj:inputs) {
        if (!FPDFPage_RemoveObject(page,obj)) throw QStringLiteral("无法移除此对象");
        FPDFPageObj_Destroy(obj);
    }
    auto cursors=positions;
    for (auto &line:result) {
        if (!FPDFPage_InsertObjectAtIndex(pages.at(line.page),line.object,cursors[line.page]++))
            throw QStringLiteral("无法插入对象");
        line.object=nullptr;
    }
    cleanup.dismiss();
    for (auto &line:result) line.object=FPDFPage_GetObject(pages.at(line.page),positions[line.page]++);
    return result;
}

} // namespace paragraph
