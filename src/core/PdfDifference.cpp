#include "PdfDifference.h"
#include "UiText.h"
#include <QPainter>
#include <array>
#include <algorithm>
#include <cmath>

namespace mread {
namespace {
using namespace Qt::StringLiterals;
constexpr int limit=1000,grid=48,edge=1200,delta=12;

void interrupted(const std::stop_token &stop)
{
    if (stop.stop_requested()) throw uiTr("已取消比较");
}

QImage pageImage(const PdfReadSession &pdf,int page,int maxEdge)
{
    if (page<0) return {};
    const auto points=pdf.pagePointSize(page);
    if (points.isEmpty()) throw uiTr("无法读取用于比较的页面");
    const auto size=points.scaled(maxEdge,maxEdge,Qt::KeepAspectRatio).toSize().expandedTo({1,1});
    QPdfDocumentRenderOptions opts;
    opts.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    const auto raw=pdf.render(page,size,opts);
    if (raw.size()!=size) throw uiTr("无法读取用于比较的页面");
    QImage paper(size,QImage::Format_RGB32);
    paper.fill(Qt::white);
    QPainter painter(&paper);
    painter.drawImage(QPoint(),raw);
    painter.end();
    return paper;
}

struct Page {
    QString text;
    QSizeF points;
    QImage small;
};

int penalty(const Page &a,const Page &b)
{
    // Strong anchors are exact page text and repeated visual structure.
    // Keep substitution cheaper than two gaps, even for completely new
    // content, while allowing one insertion to realign the remaining pages.
    int difference=0;
    for (int y=0;y<16;++y) {
        const auto *l=a.small.constScanLine(y),*r=b.small.constScanLine(y);
        for (int x=0;x<12;++x) difference+=std::abs(l[x]-r[x]);
    }
    const int visual=qMin(480,difference/3);
    const int dimensions=a.points==b.points?0:60;
    if (a.text.isEmpty() && b.text.isEmpty()) return visual*2+dimensions;
    if (a.text==b.text) return visual/4+dimensions;
    int same=0;
    const int n=qMin<qsizetype>(64,qMin(a.text.size(),b.text.size()));
    for (int k=0;k<n;++k) {
        same+=a.text.at(k)==b.text.at(k);
        same+=a.text.at(a.text.size()-1-k)==b.text.at(b.text.size()-1-k);
    }
    return 560+visual+dimensions-(n?200*same/n:0);
}

QList<QPair<int,int>> alignPages(const QList<Page> &a,const QList<Page> &b,const std::stop_token &stop)
{
    const int w=int(b.size())+1,h=int(a.size())+1,skip=600;
    QVector<int> previous(w),current(w);
    QByteArray direction(w*h,' ');
    for (int j=1;j<w;++j) previous[j]=skip*j;
    for (int i=1;i<h;++i) {
        interrupted(stop);
        current[0]=i*skip;
        for (int j=1;j<w;++j) {
            const int both=previous[j-1]+penalty(a.at(i-1),b.at(j-1));
            const int remove=previous.at(j)+skip,add=current.at(j-1)+skip;
            current[j]=std::min({both,remove,add});
            direction[i*w+j]=current.at(j)==both?'=':current.at(j)==remove?'-':'+';
        }
        previous.swap(current);
    }
    QList<QPair<int,int>> matches;
    for (int i=h-1,j=w-1;i || j;) {
        const auto step=direction.at(i*w+j);
        if (!i || step=='+') matches.append({-1,--j});
        else if (!j || step=='-') matches.append({--i,-1});
        else matches.append({--i,--j});
    }
    std::reverse(matches.begin(),matches.end());
    return matches;
}

QVariantList visualChanges(const QImage &a,const QImage &b,int &pixels)
{
    const int w=a.width(),h=a.height();
    const auto other=b.size()==a.size()?b:b.scaled(w,h,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    std::array<bool,grid*grid> mask{};
    pixels=0;
    for (int y=0;y<h;++y) {
        const auto *p=reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto *q=reinterpret_cast<const QRgb*>(other.constScanLine(y));
        for (int x=0;x<w;++x) {
            if (std::abs(qRed(p[x])-qRed(q[x]))<delta && std::abs(qGreen(p[x])-qGreen(q[x]))<delta &&
                std::abs(qBlue(p[x])-qBlue(q[x]))<delta) continue;
            ++pixels;
            mask[(y*grid/h)*grid+x*grid/w]=true;
        }
    }
    // Cluster adjacent changed tiles into compact, normalized review boxes.
    // Collapse a very noisy page to one bounding region, preserving the count.
    QList<QRect> groups;
    QRect all;
    for (int cell=0;cell<int(mask.size());++cell) {
        if (!mask[cell]) continue;
        QList<int> pending{cell};
        mask[cell]=false;
        QRect bounds;
        while (!pending.isEmpty()) {
            const int index=pending.takeLast(),x=index%grid,y=index/grid;
            bounds|=QRect(x,y,1,1);
            for (int yy=qMax(0,y-1);yy<=qMin(grid-1,y+1);++yy)
                for (int xx=qMax(0,x-1);xx<=qMin(grid-1,x+1);++xx) {
                    const int next=yy*grid+xx;
                    if (mask[next]) { mask[next]=false; pending.append(next); }
                }
        }
        all|=bounds;
        groups.append(bounds);
    }
    if (groups.size()>64) groups={all};
    QVariantList boxes;
    for (const auto &r:std::as_const(groups))
        boxes.append(QVariant(QVariantList{double(r.x())/grid,double(r.y())/grid,double(r.width())/grid,double(r.height())/grid}));
    return boxes;
}
}

bool PdfDifference::current() const { return left.sourceUnchanged() && right.sourceUnchanged(); }

PdfDifference::Preview PdfDifference::preview(int index) const
{
    if (!current() || index<0 || index>=order.size()) throw uiTr("原件发生变化，请重新打开后再检查");
    const auto [i,j]=order.at(index);
    return {pageImage(left,i,edge),pageImage(right,j,edge),index};
}

QVariantMap PdfDifference::analyze(const QString &original,const QString &revision,
                                   const std::stop_token &stop,const std::function<void(int)> &progress)
{
    interrupted(stop);
    const auto open=[&](PdfReadSession &pdf,const QString &path) {
        if (pdf.load(path)!=QPdfDocument::Error::None || !pdf.indexable())
            throw uiTr("仅可比较能直接打开、未加密且允许复制的 PDF");
        if (pdf.pageCount()>limit) throw uiTr("比较时每份 PDF 最多 1,000 页");
    };
    open(left,original);
    interrupted(stop);
    open(right,revision);
    int done=0,last=-1;
    const int total=left.pageCount()+right.pageCount();
    const auto update=[&](int n) { if (last!=n) { last=n; progress(n); } };
    qsizetype characters=0;
    const auto describe=[&](PdfReadSession &pdf) {
        QList<Page> pages;
        for (int i=0;i<pdf.pageCount();++i) {
            interrupted(stop);
            Page page;
            if (!pdf.pageText(i,&page.text) || (characters+=page.text.size())>32000000)
                throw uiTr("文字量超出比较上限，未生成结论");
            page.text=page.text.simplified();
            page.points=pdf.pagePointSize(i);
            page.small=pageImage(pdf,i,144).scaled(12,16,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                            .convertToFormat(QImage::Format_Grayscale8);
            pages.append(std::move(page));
            update(++done*30/total);
        }
        return pages;
    };
    const auto a=describe(left),b=describe(right);
    order=alignPages(a,b,stop);
    QVariantList rows;
    QVariantMap counts{{u"added"_s,0},{u"removed"_s,0},{u"changed"_s,0},{u"same"_s,0}};
    for (const auto &[i,j]:std::as_const(order)) {
        interrupted(stop);
        QVariantMap entry{{u"left"_s,i},{u"right"_s,j},{u"index"_s,rows.size()}};
        QString kind;
        if (i<0) kind=u"added"_s;
        else if (j<0) kind=u"removed"_s;
        else {
            const bool text=a.at(i).text!=b.at(j).text,size=a.at(i).points!=b.at(j).points;
            const auto first=pageImage(left,i,edge),second=pageImage(right,j,edge);
            int pixels=0;
            const auto boxes=visualChanges(first,second,pixels);
            entry.insert(u"text"_s,text);
            entry.insert(u"size"_s,size);
            entry.insert(u"pixels"_s,pixels);
            entry.insert(u"percent"_s,100.*pixels/(first.width()*first.height()));
            entry.insert(u"regions"_s,boxes);
            kind=text || size || pixels ? u"changed"_s:u"same"_s;
        }
        counts[kind]=counts.value(kind).toInt()+1;
        entry.insert(u"kind"_s,kind);
        rows.append(entry);
        update(30+int(rows.size()*67/order.size()));
    }
    interrupted(stop);
    if (!current()) throw uiTr("原件发生变化，请重新打开后再检查");
    return {{u"schema"_s,1},{u"type"_s,u"pdfComparison"_s},{u"leftPages"_s,a.size()},
            {u"rightPages"_s,b.size()},{u"counts"_s,counts},{u"rows"_s,rows},
            {u"pixelEdge"_s,edge},{u"channelThreshold"_s,delta},{u"normalizedWhitespace"_s,true}};
}
} // namespace mread
