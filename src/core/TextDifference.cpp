#include "TextDifference.h"
#include "UiText.h"
#include <algorithm>
#include <QMap>

namespace mread::TextDifference {
using namespace Qt::StringLiterals;

QStringList lines(const QString &text)
{
    QStringList out;
    qsizetype start=0;
    for (qsizetype i=0;i<=text.size();++i) {
        if (i<text.size() && text[i]!=u'\r' && text[i]!=u'\n' && text[i]!=u'\u2028' && text[i]!=u'\u2029') continue;
        auto s=QStringView(text).mid(start,i-start).toString().simplified();
        if (!s.isEmpty()) out.append(std::move(s));
        start=i+1;
    }
    return out;
}

QVariantMap Alignment::counts(const QStringList &a,const QStringList &b) const
{
    int add=0,remove=0,same=0,change=0;
    for (const auto &[i,j]:pairs) {
        if (i<0) ++add;
        else if (j<0) ++remove;
        else if (a.at(i)==b.at(j)) ++same;
        else ++change;
    }
    return {{u"added"_s,add},{u"removed"_s,remove},{u"changed"_s,change},
            {u"same"_s,same},{u"approximate"_s,approximate}};
}

Alignment align(const QStringList &a,const QStringList &b,const std::stop_token &stop)
{
    // Unique matching lines in increasing order provide anchors even for
    // long documents. Resolve small gaps by LCS, bounding total work and
    // marking oversized gaps explicitly when only positional pairing fits.
    const auto check=[&] { if (stop.stop_requested()) throw uiTr("已取消比较"); };
    check();
    const int n=int(a.size()),m=int(b.size());
    QMap<QString,int> left,right;
    auto collect=[&](const QStringList &rows,QMap<QString,int> &index) {
        for (int i=0;i<rows.size();++i) {
            if (i%256==0) check();
            auto it=index.find(rows.at(i));
            if (it==index.end()) index.insert(rows.at(i),i);
            else *it=-1;
        }
    };
    collect(a,left); collect(b,right);
    QList<QPair<int,int>> candidates;
    QList<int> tails,pred;
    for (int i=0;i<n;++i) {
        if (i%256==0) check();
        const auto &s=a.at(i);
        const int j=right.value(s,-1);
        if (j<0 || left.value(s,-1)!=i) continue;
        const auto it=std::lower_bound(tails.begin(),tails.end(),j,
            [&](int at,int v) { return candidates.at(at).second<v; });
        pred.append(it==tails.begin()?-1:*(it-1));
        if (it==tails.end()) tails.append(int(candidates.size()));
        else *it=int(candidates.size());
        candidates.append({i,j});
    }
    QList<QPair<int,int>> anchors;
    for (int k=tails.isEmpty()?-1:tails.last();k>=0;k=pred.at(k)) anchors.append(candidates.at(k));
    std::reverse(anchors.begin(),anchors.end());
    anchors.append({n,m});
    Alignment result;
    int x=0,y=0;
    qint64 remaining=2000000;
    const auto gap=[&](int endA,int endB) {
        while (x<endA || y<endB)
            result.pairs.append({x<endA?x++:-1,y<endB?y++:-1});
    };
    for (const auto &[i,j]:std::as_const(anchors)) {
        check();
        while (x<i && y<j && a.at(x)==b.at(y)) result.pairs.append({x++,y++});
        int u=i,v=j;
        while (x<u && y<v && a.at(u-1)==b.at(v-1)) { --u; --v; }
        const int h=u-x,w=v-y;
        const qint64 work=qint64(w)*h;
        if (work && work<=remaining) {
            remaining-=work;
            QByteArray direction(work,0);
            QVector<int> prev(w+1),curr(w+1);
            for (int r=0;r<h;++r) {
                if (r%32==0) check();
                for (int c=0;c<w;++c) {
                    if (a.at(x+r)==b.at(y+c)) {
                        curr[c+1]=prev[c]+1;
                        direction[r*w+c]='=';
                    } else {
                        curr[c+1]=qMax(curr[c],prev[c+1]);
                        direction[r*w+c]=curr[c]>prev[c+1]?'<':'^';
                    }
                }
                prev.swap(curr);
            }
            QList<QPair<int,int>> matches;
            for (int r=h,c=w;r && c;) {
                const char d=direction.at((r-1)*w+c-1);
                if (d=='=') matches.append({x+ --r,y+ --c});
                else if (d=='<') --c;
                else --r;
            }
            for (auto it=matches.crbegin();it!=matches.crend();++it) {
                gap(it->first,it->second);
                result.pairs.append({x++,y++});
            }
        } else if (work) result.approximate=true;
        gap(u,v);
        while (x<i) result.pairs.append({x++,y++});
        if (i<n) result.pairs.append({x++,y++});
    }
    return result;
}
} // namespace mread::TextDifference
