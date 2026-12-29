#include "ResearchIndex.h"
#include "UiText.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTextBoundaryFinder>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <array>
#ifdef MOREAD_RESEARCH
#include "OcrRuntime.h"
#include <sentencepiece_processor.h>
#include <intrin.h>
#endif

namespace mread {
using namespace Qt::StringLiterals;
namespace {
void require(bool ok)
{
    if (!ok) throw uiTr("本地检索模型不可用或输入超限");
}
void interrupted(const std::stop_token &stop)
{
    if (stop.stop_requested()) throw uiTr("已取消");
}
QStringList terms(const QString &value)
{
    static const QRegularExpression words(u"[\\p{Han}]+|[\\p{L}\\p{N}]+(?:[-'][\\p{L}\\p{N}]+)*"_s);
    static const QSet<QString> common{u"to"_s,u"an"_s,u"is"_s,u"are"_s,u"of"_s,u"in"_s,u"on"_s,
        u"as"_s,u"the"_s,u"this"_s,u"that"_s,u"it"_s,u"by"_s,u"at"_s,u"for"_s,u"what"_s,u"who"_s,
        u"with"_s,u"from"_s,u"and"_s,u"or"_s,u"be"_s,u"we"_s,u"you"_s,u"their"_s,u"your"_s,
        u"every"_s,u"all"_s,u"its"_s,u"our"_s,u"my"_s,u"not"_s,u"his"_s,u"her"_s,u"was"_s,u"were"_s,u"where"_s,
        u"do"_s,u"does"_s,u"did"_s,u"he"_s,u"she"_s,u"these"_s,u"those"_s,u"doi"_s,u"www"_s,u"https"_s,
        u"以及"_s,u"可以"_s,u"这个"_s,u"我们"_s,u"什么"_s,u"一个"_s,u"他们"_s,u"是否"_s};
    QStringList result;
    const auto input=value.normalized(QString::NormalizationForm_KC).toCaseFolded();
    auto it=words.globalMatch(input);
    while (it.hasNext()) {
        const auto word=it.next().captured();
        if (common.contains(word) || word.isEmpty()) continue;
        if (word.front().script()==QChar::Script_Han && word.size()>1) {
            for (int i=0;i<word.length()-1;++i) {
                const auto pair=word.mid(i,2);
                if (!common.contains(pair)) result.append(pair);
            }
        } else if (word.size()<=64 && (word.size()>1 || word.front().isDigit() || word.front().script()==QChar::Script_Han)) {
            result.append(word);
        }
    }
    return result;
}
int splitAt(const QString &v,int limit)
{
    if (v.size()<=limit) return int(v.size());
    for (int i=limit-1;i>limit/2;--i) if (u".!?。！？；\n"_s.contains(v[i])) return i+1;
    for (int i=limit-1;i>limit/2;--i) if (v[i].isSpace()) return i+1;
    QTextBoundaryFinder b(QTextBoundaryFinder::Grapheme,v);
    b.setPosition(limit);
    if (b.isAtBoundary()) return limit;
    const int pos=int(b.toPreviousBoundary());
    return pos>0?pos:(v.at(limit-1).isHighSurrogate()?limit-1:limit);
}
}

QString ResearchIndex::runtime() { return QCoreApplication::applicationDirPath()+u"/research/"_s; }
bool ResearchIndex::available()
{
#ifdef MOREAD_RESEARCH
    return QFileInfo(runtime()+u"e5-small-int8.onnx"_s).isFile() && QFileInfo(runtime()+u"sentencepiece.bpe.model"_s).isFile();
#else
    return false;
#endif
}
bool ResearchIndex::answerAvailable()
{
#ifdef MOREAD_RESEARCH
    int cpu[4]{};
    __cpuid(cpu,1);
    if (!(cpu[2]&(1<<27)) || !(cpu[2]&(1<<28)) || (_xgetbv(0)&6)!=6) return false;
    __cpuidex(cpu,7,0);
    return (cpu[1]&(1<<5)) && QFileInfo(runtime()+u"moread_answer.exe"_s).isExecutable()
        && QFileInfo(runtime()+u"qwen2.5-0.5b-instruct-q4_k_m.gguf"_s).isFile();
#else
    return false;
#endif
}
QVariantMap ResearchIndex::Passage::fields() const
{
    return {{u"page"_s,page},{u"index"_s,index},{u"text"_s,text},{u"heading"_s,heading},
            {u"document"_s,document}};
}

struct ResearchIndex::Embeddings {
#ifdef MOREAD_RESEARCH
    using Vector=std::array<float,384>;
    sentencepiece::SentencePieceProcessor tokenizer;
    Ort::Session encoder{nullptr};
    std::vector<Vector> memory;
    std::vector<std::string> inputs;
    std::string output;

    Embeddings()
    {
        QFile file(runtime()+u"sentencepiece.bpe.model"_s);
        require(file.open(QIODevice::ReadOnly) && file.size()<(16<<20));
        const auto model=file.readAll();
        require(tokenizer.LoadFromSerializedProto(std::string(model.constData(),model.size())).ok());
        auto &environment=ocr::environment();
        auto options=ocr::options(3);
        const auto path=(runtime()+u"e5-small-int8.onnx"_s).toStdWString();
        encoder=Ort::Session(environment,path.c_str(),options);
        Ort::AllocatorWithDefaultOptions alloc;
        require(encoder.GetInputCount()>=2 && encoder.GetInputCount()<=3 && encoder.GetOutputCount()>0);
        for (size_t i=0;i<encoder.GetInputCount();++i) {
            const std::string key=encoder.GetInputNameAllocated(i,alloc).get();
            require(key=="input_ids" || key=="attention_mask" || key=="token_type_ids");
            inputs.push_back(key);
        }
        output=encoder.GetOutputNameAllocated(0,alloc).get();
    }

    Vector encode(const QString &text,bool query)
    {
        std::vector<int> pieces;
        require(tokenizer.Encode(((query?u"query: "_s:u"passage: "_s)+text).toStdString(),&pieces).ok() && !pieces.empty());
        // XLM-R reserves 0, 1, 2, 3 for BOS, padding, EOS and unknown.
        std::vector<int64_t> ids{0};
        for (int n:pieces) {
            if (ids.size()>=511) break;
            ids.push_back(n==tokenizer.unk_id()?3:n+1);
        }
        ids.push_back(2);
        const auto count=ids.size();
        std::vector<int64_t> mask(count,1),types(count,0);
        std::array<int64_t,2> shape{1,int64_t(count)};
        auto memoryInfo=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
        std::vector<const char*> keys;
        std::vector<Ort::Value> tensors;
        for (const auto &name:inputs) {
            auto &data=name=="input_ids"?ids:name=="attention_mask"?mask:types;
            tensors.push_back(Ort::Value::CreateTensor<int64_t>(memoryInfo,data.data(),count,shape.data(),2));
            keys.push_back(name.c_str());
        }
        const char *out=output.c_str();
        auto values=encoder.Run(Ort::RunOptions{nullptr},keys.data(),tensors.data(),keys.size(),&out,1);
        require(!values.empty() && values.front().IsTensor());
        const auto dims=values.front().GetTensorTypeAndShapeInfo().GetShape();
        require(dims.size()==3 && dims[0]==1 && dims[1]==int64_t(count) && dims[2]==384);
        auto *matrix=values.front().GetTensorData<float>();
        Vector vector{};
        for (size_t i=0;i<count;++i)
            for (auto &v:vector) v+=*matrix++;
        const auto norm=std::sqrt(std::inner_product(vector.begin(),vector.end(),vector.begin(),0.0));
        require(norm>0 && std::isfinite(norm));
        for (auto &v:vector) v=float(v/norm);
        return vector;
    }
#endif
};
ResearchIndex::ResearchIndex()=default;
ResearchIndex::~ResearchIndex()=default;

void ResearchIndex::load(const QVariantList &source, const std::stop_token &stop)
{
    vectors.reset();
    passages.clear();
    // Bibliographic entries can share a section and occupy adjacent source
    // objects. Give each a distinct destination even when both fit in a chunk.
    static const QRegularExpression entry(
        uR"(^(?:\[\d{1,4}\]|\d{1,4}[.、]\s+|(?:[\p{Latin}'’-]{2,48},\s*[\p{Latin}. -]{1,28}|[\p{Han}]{2,6})\s*[(（](?:18|19|20)\d{2}))"_s);
    int last=-1;
    qsizetype count=0;
    for (const auto &part:source) {
        interrupted(stop);
        const auto unit=part.toList();
        if (unit.size()!=2) throw uiTr("文档组件协议错误");
        const int number=unit.first().toInt();
        if (number<=last || number>=5000) throw uiTr("文档组件协议错误");
        last=number;
        const auto rows=unit.last().toList();
        Passage current;
        auto flush=[&] {
            if (!current.text.isEmpty()) passages.append(std::move(current));
            current={};
        };
        int previous=-1;
        for (const auto &value:rows) {
            interrupted(stop);
            const auto row=value.toList();
            if (row.size()!=3) throw uiTr("文档组件协议错误");
            QString text=row[1].toString().simplified();
            const int index=row.first().toInt();
            if (index<=previous || index>=3000 || text.isEmpty() || text.size()>8192 ||
                (count+=text.size())>4000000) throw uiTr("文档组件协议错误");
            const bool heading=row.last().toBool();
            const int bound=text.size()>120 && text.at(0).script()==QChar::Script_Han?240:420;
            if (heading || index>previous+1 || current.text.size()+text.size()+1>bound || entry.match(text).hasMatch()) flush();
            previous=index;
            while (!text.isEmpty()) {
                const int cut=splitAt(text,bound);
                if (current.text.isEmpty()) { current.page=number; current.index=index; current.heading=heading; }
                else current.text.append(u'\n');
                current.text.append(text.left(cut).trimmed());
                text=text.sliced(cut).trimmed();
                if (!text.isEmpty() || heading) flush();
            }
        }
        flush();
    }
    if (passages.isEmpty()) throw uiTr("没有可供研读的筛选正文");
}

QVariantList ResearchIndex::search(const QString &query,const QString &mode,const std::stop_token &stop,const Progress &progress)
{
    const bool semantic=mode!=u"keyword",keyword=mode!=u"semantic";
    if (semantic && !available()) throw uiTr("未安装语义检索模型");
    const auto n=passages.size();
    if (semantic && n>10000) throw uiTr("语义检索最多支持 10,000 段，请改用关键词");
    auto words=terms(query);
    words.removeDuplicates();
    if (words.size()>48) words=words.mid(0,48);
    QVector<double> bm(n),cosine(n);
    // Preserve standalone headings for speech and bilingual export. Use the
    // nearest heading to contextualise retrieval within this page/section.
    QVector<int> context(n,-1);
    int heading=-1;
    for (int i=0;i<n;++i) {
        const auto &p=passages.at(i);
        if (i && (passages.at(i-1).page!=p.page || passages.at(i-1).document!=p.document)) heading=-1;
        if (p.heading) heading=i;
        else context[i]=heading;
    }
    if (keyword) {
        QMap<QString,int> queryTerms;
        for (int i=0;i<words.size();++i) queryTerms.insert(words[i],i);
        QVector<int> frequency(words.size());
        QList<QMap<int,int>> matches;
        QList<int> lengths;
        double total=0;
        for (const auto &p:std::as_const(passages)) {
            interrupted(stop);
            const auto tokens=terms(p.text);
            total+=tokens.size();
            lengths.append(int(tokens.size()));
            QMap<int,int> local;
            for (const auto &token:tokens) {
                const auto found=queryTerms.constFind(token);
                if (found!=queryTerms.cend() && ++local[*found]==1) ++frequency[*found];
            }
            matches.append(std::move(local));
        }
        const double average=qMax(1.,total/n);
        for (int i=0;i<n;++i) {
            const auto &row=matches.at(i);
            for (auto it=row.cbegin();it!=row.cend();++it) {
                const int df=frequency[it.key()],tf=*it;
                bm[i]+=std::log(1+(n-df+.5)/(df+.5))*(tf*2.2)/(tf+1.2*(.25+.75*lengths[i]/average));
            }
            if (passages.at(i).text.contains(query,Qt::CaseInsensitive)) bm[i]+=3;
        }
    }
#ifdef MOREAD_RESEARCH
    if (semantic) {
        if (!vectors) vectors=std::make_unique<Embeddings>();
        const auto q=vectors->encode(query,true);
        int last=-1;
        for (int i=0;i<n;++i) {
            interrupted(stop);
            if (vectors->memory.size()<=size_t(i)) {
                QString content=passages.at(i).text;
                if (context[i]>=0) content.prepend(passages.at(context[i]).text.left(100)+u'\n');
                vectors->memory.push_back(vectors->encode(content,false));
            }
            const auto &v=vectors->memory[i];
            cosine[i]=std::inner_product(q.begin(),q.end(),v.begin(),0.);
            const int pct=int(96LL*(i+1)/n);
            if (last!=pct) { last=pct; progress(pct); }
        }
    }
#endif
    QVector<double> score(n);
    QVector<int> order(n);
    const auto rank=[&](const QVector<double> &values) {
        std::iota(order.begin(),order.end(),0);
        std::stable_sort(order.begin(),order.end(),[&](int a,int b){ return values[a]>values[b]; });
    };
    const auto fuse=[&](const QVector<double> &values,bool lexical) {
        rank(values);
        int effective=0;
        for (int i=0;i<n;++i) {
            const int id=order[i];
            if (lexical && values[id]<=0) break;
            if (i && values[id]<values[order[i-1]]) effective=i;
            score[id]+=1./(20+effective);
        }
    };
    if (semantic) {
        // A bare section label is a useful destination, but usually contains
        // no evidence. Keep the unmodified E5 similarity available to the UI.
        auto relevance=cosine;
        for (int i=0;i<n;++i) {
            if (passages.at(i).heading && passages.at(i).text.size()<=80 &&
                passages.at(i).text.compare(query,Qt::CaseInsensitive)!=0)
                relevance[i]-=.055;
        }
        fuse(relevance,false);
    }
    if (keyword) fuse(bm,true);
    rank(score);
    QVariantList results;
    for (int i:std::as_const(order)) {
        if (results.size()>=30 || score[i]==0) break;
        auto entry=passages.at(i).fields();
        if (context[i]>=0) entry.insert(u"sectionTitle"_s,passages.at(context[i]).text.left(100));
        entry.insert(u"id"_s,i);
        entry.insert(u"lexical"_s,bm[i]);
        entry.insert(u"similarity"_s,cosine[i]);
        results.append(entry);
    }
    return results;
}

QVariantMap ResearchIndex::overview(const std::stop_token &stop) const
{
    auto result=bibliography(stop);
    QMap<QString,int> frequency;
    QMap<QString,int> first;
    int pages=0,last=-1,document=-1;
    for (int i=0;i<passages.size();++i) {
        interrupted(stop);
        const auto &p=passages.at(i);
        if (last!=p.page || document!=p.document) { ++pages; last=p.page; document=p.document; }
        const auto tokens=terms(p.text);
        QSet<QString> seen;
        for (const auto &word:tokens) {
            if (word.size()<2 || word.size()>32 || !word.front().isLetter() || seen.contains(word) ||
                (frequency.size()>=50000 && !frequency.contains(word))) continue;
            seen.insert(word);
            if (++frequency[word]==1) first.insert(word,i);
        }
    }
    auto names=frequency.keys();
    std::stable_sort(names.begin(),names.end(),[&](const auto &a,const auto &b){return frequency.value(a)>frequency.value(b);});
    names=names.mid(0,14);
    QVariantList nodes,edges;
    for (const auto &name:names) {
        const int i=first.value(name);
        const auto &p=passages.at(i);
        nodes.append(QVariantMap{{u"name"_s,name},{u"count"_s,frequency.value(name)},{u"document"_s,p.document},
                                {u"page"_s,p.page},{u"index"_s,p.index},{u"id"_s,i}});
    }
    QMap<QPair<int,int>,int> joint;
    // Preserve a source position per document for each term, without
    // duplicating any passage text in the index overview or its JSON export.
    struct Occurrence { int position=-1,count=0; };
    QMap<int,QMap<int,Occurrence>> documents;
    for (int position=0;position<passages.size();++position) {
        const auto &p=passages.at(position);
        interrupted(stop);
        const auto tokens=terms(p.text);
        QSet<QString> unique(tokens.cbegin(),tokens.cend());
        for (int i=0;i<names.size();++i) if (unique.contains(names.at(i))) {
            auto &hit=documents[i][p.document];
            if (++hit.count==1) hit.position=position;
            for (int j=i+1;j<names.size();++j) if (unique.contains(names.at(j))) ++joint[{i,j}];
        }
    }
    for (int i=0;i<nodes.size();++i) {
        auto node=nodes.at(i).toMap();
        QVariantList sources;
        const auto entries=documents.value(i);
        for (auto it=entries.cbegin();it!=entries.cend();++it) {
            const auto &p=passages.at(it->position);
            sources.append(QVariantMap{{u"document"_s,p.document},{u"count"_s,it->count},{u"id"_s,it->position},
                                        {u"page"_s,p.page},{u"index"_s,p.index}});
        }
        node.insert(u"documents"_s,sources.size());
        node.insert(u"sources"_s,sources);
        nodes[i]=node;
    }
    for (auto it=joint.cbegin();it!=joint.cend();++it)
        edges.append(QVariantMap{{u"a"_s,it.key().first},{u"b"_s,it.key().second},{u"count"_s,it.value()}});
    result.insert(u"nodes"_s,nodes);
    result.insert(u"edges"_s,edges);
    result.insert(u"pages"_s,pages);
    result.insert(u"passages"_s,passages.size());
    return result;
}
} // namespace mread
