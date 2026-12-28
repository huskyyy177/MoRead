#include "ResearchIndex.h"
#include "UiText.h"

#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace mread {
using namespace Qt::StringLiterals;
namespace {
using Positions=QMap<QString,QList<int>>;
struct Reference {
    QString number,authorYear,doi,text;
    int position=-1;
    bool article=false;
};
struct Source {
    bool inReferences=false;
    int beginning=-1;
    QList<Reference> entries,mentions;
    QSet<QString> observed;
    Positions numbers,authors,identifiers;
};

QString identifier(QString text)
{
    while (text.endsWith(u'.') || text.endsWith(u';') ||
           (text.endsWith(u')') && text.count(u')')>text.count(u'('))) text.chop(1);
    if (text.endsWith(u'/') || text.size()>240) return {};
    return text.toLower();
}

QString authorDate(const QString &author,const QString &year)
{
    return author.normalized(QString::NormalizationForm_KC).toCaseFolded()+u' '+year.toLower();
}
}

QVariantMap ResearchIndex::bibliography(const std::stop_token &stop) const
{
    // Source-local keys prevent [1] or a short author-year citation in one
    // document from being attributed to another document's bibliography.
    const auto ci=QRegularExpression::CaseInsensitiveOption;
    static const QRegularExpression doi(uR"(\b10\.[0-9]{4,9}/[-._;()/:A-Z0-9]+)"_s,ci);
    static const QRegularExpression own(uR"(^(?:(?:article\s+|本文)?doi\s*[:：]?\s*)(?:https?://(?:dx\.)?doi\.org/)?10\.)"_s,ci);
    static const QRegularExpression reference(uR"(^\s*(?:\[(\d{1,4})\]|(\d{1,4})[.、])\s*(.{8,}))"_s);
    static const QRegularExpression cite(uR"(\[(\d{1,4}(?:\s*[,，–-]\s*\d{1,4}){0,7})\])"_s);
    static const QRegularExpression year(uR"((?:18|19|20)\d{2}[a-z]?\b)"_s,ci);
    static const QRegularExpression label(uR"(^(?:references|bibliography|works cited|参考文献|引用文献|文献目录)\s*[:：]?$)"_s,ci);
    static const QRegularExpression surname(uR"(^([\p{Han}]{2,6}|[\p{Latin}][\p{Latin}'’-]{1,47}))"_s);
    static const QRegularExpression inlineYear(
        uR"((?<!\p{L})([\p{Han}]{2,6}?|[\p{Latin}][\p{Latin}'’-]{1,47})(?:\s+et\s+al\.?|等|\s*(?:&|and)\s+[\p{Latin}'’-]{2,48})?\s*[,，(（]\s*((?:18|19|20)\d{2}[a-z]?)\b)"_s,ci);
    int available=32000;
    auto remember=[&](Positions &map,const QString &key,int pos) {
        if (key.isEmpty() || available<=0) return;
        auto &list=map[key];
        if (list.size()<128 && (list.isEmpty() || list.last()!=pos)) { list.append(pos); --available; }
    };
    QMap<int,Source> docs;
    QSet<QString> identifiers;
    bool limited=false;
    for (int i=0;i<passages.size();++i) {
        if (stop.stop_requested()) throw uiTr("已取消");
        const auto &p=passages.at(i);
        auto &s=docs[p.document];
        if (s.beginning<0) s.beginning=i;
        for (const auto &part:p.text.split(u'\n')) {
            const auto line=part.trimmed();
            if (line.isEmpty()) continue;
            if (label.match(line).hasMatch()) { s.inReferences=true; continue; }
            if (p.heading) s.inReferences=false;
            const auto match=reference.match(line);
            const QString body=match.hasMatch()?match.captured(3).trimmed():line;
            const auto date=year.match(body.left(130));
            const auto author=surname.match(body);
            const bool numbered=match.hasMatch() && (s.inReferences || date.hasMatch() || doi.match(line).hasMatch());
            const bool dated=s.inReferences && author.hasMatch() && date.hasMatch() &&
                             date.capturedStart()>0 && body.size()>date.capturedEnd()+4;
            const bool entry=numbered || dated;
            QStringList ids;
            auto matches=doi.globalMatch(line);
            while (matches.hasNext() && ids.size()<8) {
                const auto id=identifier(matches.next().captured());
                if (!id.isEmpty() && !ids.contains(id)) ids.append(id);
            }
            const bool article=!s.inReferences && !entry && i-s.beginning<8 && ids.size()==1 && own.match(line).hasMatch();
            const bool continuation=s.inReferences && !entry && ids.size()==1 && !s.entries.isEmpty() &&
                s.entries.last().doi.isEmpty() && i-s.entries.last().position<=1 &&
                (own.match(line).hasMatch() || line.startsWith(u"https://doi.org/",Qt::CaseInsensitive));
            if (continuation) {
                auto &prior=s.entries.last();
                prior.doi=ids.first();
                prior.text=(prior.text+u' '+line).left(640);
            }
            if (entry && s.entries.size()<500) {
                Reference ref;
                if (numbered) ref.number=QString::number((match.captured(1).isEmpty()?match.captured(2):match.captured(1)).toInt());
                if (author.hasMatch() && date.hasMatch()) ref.authorYear=authorDate(author.captured(1),date.captured());
                if (ids.size()==1) ref.doi=ids.first();
                ref.position=i;
                ref.text=line.left(420);
                s.entries.append(ref);
            } else if (entry) limited=true;
            for (const auto &id:ids) {
                if (identifiers.size()<5000) identifiers.insert(id);
                else limited=true;
                if (entry || continuation) continue;
                if (!article && !s.inReferences) remember(s.identifiers,id,i);
                if (s.observed.contains(id)) continue;
                if (s.mentions.size()>=500) { limited=true; continue; }
                s.observed.insert(id);
                s.mentions.append(Reference{{},{},id,line.left(420),i,article});
            }
            if (entry || s.inReferences) continue;
            auto hits=cite.globalMatch(line);
            while (hits.hasNext() && available>0) {
                const auto nums=hits.next().captured(1).replace(u'，',u',').replace(u'–',u'-').split(u',');
                for (const auto &value:nums) {
                    const auto bounds=value.split(u'-');
                    const int a=bounds.first().toInt(),b=bounds.last().toInt();
                    if (a<=0 || b-a>50 || b<a) continue;
                    for (int n=a;n<=b;++n) remember(s.numbers,QString::number(n),i);
                }
            }
            auto shortNames=inlineYear.globalMatch(line);
            while (shortNames.hasNext() && available>0) {
                const auto hit=shortNames.next();
                remember(s.authors,authorDate(hit.captured(1),hit.captured(2)),i);
            }
        }
    }

    const auto position=[&](int i) {
        const auto &p=passages.at(i);
        return QVariantMap{{u"document"_s,p.document},{u"id"_s,i},{u"page"_s,p.page},{u"index"_s,p.index}};
    };
    QVariantList refs,relations;
    QMap<QString,QMap<int,int>> owners,mentions;
    int linkBudget=12000;
    for (auto doc=docs.begin();doc!=docs.end();++doc) {
        if (stop.stop_requested()) throw uiTr("已取消");
        auto &s=doc.value();
        QMap<QString,int> byNumber,byAuthor,byDoi;
        for (const auto &r:std::as_const(s.entries)) {
            if (!r.number.isEmpty()) ++byNumber[r.number];
            if (!r.authorYear.isEmpty()) ++byAuthor[r.authorYear];
            if (!r.doi.isEmpty()) ++byDoi[r.doi];
        }
        std::stable_sort(s.entries.begin(),s.entries.end(),[](const Reference &a,const Reference &b) {
            if (a.number.isEmpty()!=b.number.isEmpty()) return !a.number.isEmpty();
            return a.number.toInt()<b.number.toInt();
        });
        for (const auto &r:std::as_const(s.entries)) {
            auto record=position(r.position);
            record.insert(u"number"_s,r.number);
            record.insert(u"authorYear"_s,r.authorYear);
            record.insert(u"doi"_s,r.doi);
            record.insert(u"text"_s,r.text);
            QSet<int> links;
            const auto add=[&](const QList<int> &list) { for (const auto n:list) links.insert(n); };
            if (byNumber.value(r.number)==1) add(s.numbers.value(r.number));
            if (byAuthor.value(r.authorYear)==1) add(s.authors.value(r.authorYear));
            if (byDoi.value(r.doi)==1) add(s.identifiers.value(r.doi));
            if (byNumber.value(r.number)>1 || byAuthor.value(r.authorYear)>1)
                record.insert(u"ambiguous"_s,true);
            QVariantList sites;
            auto places=links.values();
            std::sort(places.begin(),places.end());
            for (const int i:std::as_const(places)) {
                if (!linkBudget || sites.size()>=128) { limited=true; break; }
                sites.append(position(i));
                --linkBudget;
            }
            record.insert(u"links"_s,sites);
            refs.append(record);
            if (!r.doi.isEmpty() && !mentions[r.doi].contains(doc.key()))
                mentions[r.doi].insert(doc.key(),r.position);
        }
        int claims=0;
        for (const auto &r:std::as_const(s.mentions)) if (r.article) ++claims;
        for (const auto &r:std::as_const(s.mentions)) {
            if (byDoi.contains(r.doi)) continue;
            auto record=position(r.position);
            record.insert(u"doi"_s,r.doi);
            record.insert(u"text"_s,r.text);
            record.insert(u"article"_s,r.article);
            refs.append(record);
            if (r.article && claims==1) owners[r.doi].insert(doc.key(),r.position);
        }
    }

    // A matching standalone article DOI is directional evidence. A DOI
    // appearing only in two bibliographies is a shared reference, never proof
    // that the authors cited each other.
    for (auto it=mentions.cbegin();it!=mentions.cend();++it) {
        if (stop.stop_requested()) throw uiTr("已取消");
        const auto target=owners.value(it.key());
        const auto append=[&](const QString &kind,int a,int b) {
            if (relations.size()>=500) { limited=true; return; }
            relations.append(QVariantMap{{u"kind"_s,kind},{u"doi"_s,it.key()},
                {u"from"_s,position(a)},{u"to"_s,position(b)}});
        };
        for (auto a=it->cbegin();a!=it->cend();++a) {
            if (target.size()==1 && !target.contains(a.key())) append(u"cites"_s,a.value(),target.first());
            auto b=a;
            for (++b;b!=it->cend();++b) append(u"shared"_s,a.value(),b.value());
        }
    }
    return {{u"references"_s,refs},{u"relations"_s,relations},{u"identifiers"_s,identifiers.size()},
            {u"limited"_s,limited || available<=0}};
}
} // namespace mread
