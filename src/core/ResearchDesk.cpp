#include "ResearchDesk.h"
#include "TextDifference.h"
#include "BilingualBook.h"
#include "DocumentBroker.h"
#include "InferenceQueue.h"
#include "TranslationClient.h"
#include "UiText.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QUrl>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <sapi.h>
#endif

namespace mread {
namespace {
using namespace Qt::StringLiterals;

void interrupted(const std::stop_token &stop)
{
    if (stop.stop_requested()) throw uiTr("已取消");
}

#ifndef MOREAD_LITE
QByteArray pipe(const QString &directory,const QString &name,const QStringList &args,
                const QByteArray &input,const std::stop_token &stop,int limit,int timeout)
{
    interrupted(stop);
    QProcess helper;
    helper.setWorkingDirectory(directory);
    helper.setStandardErrorFile(QProcess::nullDevice());
    helper.start(directory+name,args);
    const auto kill=qScopeGuard([&] {
        if (helper.state()!=QProcess::NotRunning) { helper.kill(); helper.waitForFinished(500); }
    });
    if (!helper.waitForStarted(4000) || helper.write(input)!=input.size())
        throw uiTr("本地模型启动失败");
    helper.closeWriteChannel();
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray output;
    while (helper.state()!=QProcess::NotRunning) {
        interrupted(stop);
        helper.waitForFinished(80);
        output+=helper.readAllStandardOutput();
        if (elapsed.elapsed()>timeout || output.size()>limit) throw uiTr("本机模型超时或输出过长");
    }
    output+=helper.readAllStandardOutput();
    if (helper.exitStatus()!=QProcess::NormalExit || helper.exitCode()!=0 || output.isEmpty() || output.size()>limit) {
        if (name==u"moread_answer.exe" && helper.exitCode()==5) throw uiTr("资料过长，请减少勾选的片段");
        throw uiTr("本机模型未能完成任务（%1）").arg(helper.exitCode());
    }
    return output;
}

void bilingual(const ResearchIndex &index,const QString &target,bool pdf,bool toEnglish,
               const std::stop_token &stop,const ResearchIndex::Progress &progress,
               const std::function<bool()> &current)
{
    const auto folder=QCoreApplication::applicationDirPath()+u"/translation/"_s;
    const auto direction=toEnglish?u"zh_en"_s:u"en_zh"_s;
    QSaveFile file(target);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) throw uiTr("无法写入目标目录");
    const auto write=[&](const QString &text) {
        const auto data=text.toUtf8();
        if (file.pos()+data.size()>(64LL<<20) || file.write(data)!=data.size()) throw uiTr("写入失败，请检查磁盘空间");
    };
    const auto title=uiTr("双语阅读副本");
    const bool web=target.endsWith(u".html",Qt::CaseInsensitive);
    BilingualBook book;
    book.toEnglish=toEnglish;
    if (web) write(u"<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"_s
          u"<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; style-src 'unsafe-inline'\">"_s
          u"<style>body{margin:auto;max-width:72rem;padding:4%;font:17px/1.72 system-ui;color:#20332e;background:#fffefa}"_s
          u"h1,h2,h3{color:#194c40}h2{border-top:2px solid #20483e;padding-top:1.25rem}small{color:#62665f}"_s
          u"article{display:grid;grid-template-columns:1fr 1fr;gap:5%;border-top:1px solid #ddd9ce;break-inside:avoid}"_s
          u"p,h3{white-space:pre-wrap;overflow-wrap:anywhere}article>:last-child{color:#1b5848}"_s
          u"@media(max-width:660px){article{display:block}}@media print{h2{break-before:page}}</style><title>"_s+
          title.toHtmlEscaped()+u"</title></head><body><h1>"_s+title.toHtmlEscaped()+u"</h1><small>"_s+
          uiTr("仅含筛选正文。本机机器翻译，请对照原文核实。").toHtmlEscaped()+u"</small>"_s);
    struct Row { QString source; int n=0,page=-1; bool heading=false; };
    QByteArray input;
    QList<Row> batch;
    int last=-1,done=0;
    QString section;
    const auto flush=[&] {
        if (batch.isEmpty()) return;
        interrupted(stop);
        if (!current()) throw uiTr("源文件发生变化，未保存");
        QStringList output;
        if (!input.isEmpty()) {
            auto body=pipe(folder,u"moread_translate.exe"_s,{direction},input,stop,192<<10,180000);
            output=QString::fromUtf8(body).trimmed().split(u'\n');
        }
        int cursor=0;
        for (const auto &row:std::as_const(batch)) {
            if (row.page!=last) {
                last=row.page;
                const auto label=pdf?uiTr("第 %1 页"):uiTr("第 %1 节");
                section=label.arg(last+1);
                if (web) write(u"<h2 id=\"s%1\">%2</h2>"_s.arg(last+1).arg(section.toHtmlEscaped()));
            }
            QString translated=row.source;
            if (row.n) {
                if (cursor+row.n>output.size()) throw uiTr("译文段落数量不一致，未保存");
                translated=output.mid(cursor,row.n).join(toEnglish?u" "_s:QString()).simplified();
                if (translated.isEmpty()) throw uiTr("译文段落数量不一致，未保存");
                cursor+=row.n;
            }
            const QString tag=row.heading?u"h3"_s:u"p"_s;
            if (!web) book.append(row.page,section,row.source,translated,row.heading);
            else write(u"<article><"_s+tag+u">"_s+row.source.toHtmlEscaped()+u"</"_s+tag+u"><"_s+tag+
                  u" lang=\""_s+(toEnglish?u"en"_s:u"zh-Hans"_s)+u"\">"_s+translated.toHtmlEscaped()+
                  u"</"_s+tag+u"></article>\n"_s);
            ++done;
        }
        if (cursor!=output.size()) throw uiTr("译文段落数量不一致，未保存");
        progress(int(done*98LL/index.passages.size()));
        input.clear();
        batch.clear();
    };
    static const QRegularExpression han(u"[\\p{Han}]"_s),latin(u"[a-zA-Z]"_s);
    for (const auto &item:index.passages) {
        interrupted(stop);
        auto text=item.text.simplified();
        QByteArray buffer;
        int n=0;
        if ((toEnglish?han:latin).match(text).hasMatch()) {
            const auto parts=TranslationClient::segments(text);
            if (parts.isEmpty()) throw uiTr("本段文字无法安全分段，未保存");
            for (const auto &part:parts) {
                if (part.simplified().isEmpty()) continue;
                buffer+=part.simplified().toUtf8()+'\n';
                ++n;
            }
        }
        if (input.size()+buffer.size()>8192 || batch.size()>=60) flush();
        input+=buffer;
        batch.append({item.text,n,item.page,item.heading});
    }
    flush();
    if (web) write(u"</body></html>"_s);
    else {
        const auto bytes=book.encode(target.endsWith(u".epub",Qt::CaseInsensitive),stop);
        if (file.write(bytes)!=bytes.size()) throw uiTr("写入失败，请检查磁盘空间");
    }
    interrupted(stop);
    if (!current() || done!=index.passages.size()) throw uiTr("源文件发生变化，未保存");
    if (!file.commit()) throw uiTr("未能保存阅读副本");
}
#endif
}

struct ResearchDesk::Result {
    QVariantList matches;
    QVariantMap overview;
    QString text,error;
};
struct ResearchDesk::Speech {
#ifdef Q_OS_WIN
    ISpVoice *voice=nullptr;
    HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Speech()
    {
        if (SUCCEEDED(initialized) || initialized==RPC_E_CHANGED_MODE)
            CoCreateInstance(CLSID_SpVoice,nullptr,CLSCTX_INPROC_SERVER,IID_ISpVoice,reinterpret_cast<void**>(&voice));
        if (voice) {
            // SAPI requires the reserved flag bits as well as the event
            // bits. A plain bit shift produces audio but queues no words.
            const ULONGLONG events=SPFEI(SPEI_WORD_BOUNDARY)|SPFEI(SPEI_END_INPUT_STREAM);
            if (SUCCEEDED(voice->SetNotifyWin32Event())) voice->SetInterest(events,events);
        }
    }
    ~Speech()
    {
        if (voice) voice->Release();
        if (SUCCEEDED(initialized)) CoUninitialize();
    }
    ULONG stream=0;
#endif
};

ResearchDesk::ResearchDesk(QObject *parent):QObject(parent)
{
    m_timer.setInterval(60);
    connect(&m_timer,&QTimer::timeout,this,&ResearchDesk::tick);
}
ResearchDesk::~ResearchDesk()
{
    reset();
    if (m_thread) { m_thread->wait(); delete m_thread; }
}
bool ResearchDesk::speechAvailable() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}
#ifdef MOREAD_LITE
bool ResearchDesk::translationAvailable() const { return false; }
#else
bool ResearchDesk::translationAvailable() const { return TranslationClient::localAvailable(); }
#endif

bool ResearchDesk::fail(const QString &message)
{
    m_message=message;
    emit changed();
    return false;
}

bool ResearchDesk::current() const
{
    const QFileInfo file(m_source);
    return !m_source.isEmpty() && file.isFile() && !file.isSymLink() && file.size()==m_length &&
           file.lastModified().toMSecsSinceEpoch()==m_modified;
}

bool ResearchDesk::Volume::valid() const
{
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink() && file.size()==size && file.lastModified().toMSecsSinceEpoch()==modified;
}

bool ResearchDesk::validGroup() const
{
    if (!current()) return false;
    if (m_group) for (const auto &v:m_kept)
        if ((!m_strict || v.strict) && !v.valid()) return false;
    return true;
}

int ResearchDesk::reviewCount() const
{
    int total=m_reviewCount;
    if (combined()) for (const auto &v:m_kept) if (!m_strict || v.strict) total+=v.review;
    return total;
}

QVariantList ResearchDesk::documents() const
{
    QVariantList rows;
    if (!m_index || m_overview.isEmpty()) return rows;
    const auto add=[&](const QString &path,bool pdf,bool strict,bool kept,bool valid,int count,int review) {
        auto name=QFileInfo(path).fileName();
        name.remove(QRegularExpression(u"[\\p{Cc}\\p{Cf}]"_s));
        rows.append(QVariantMap{{u"document"_s,rows.size()},{u"name"_s,name.left(260)},
            {u"pdf"_s,pdf},{u"strict"_s,strict},{u"kept"_s,kept},{u"valid"_s,valid},
            {u"passages"_s,count},{u"review"_s,review},{u"eligible"_s,!m_strict || strict}});
    };
    add(m_source,m_pdf,m_strict,m_keep,current(),int(m_index->passages.size()),m_reviewCount);
    for (const auto &v:m_kept) add(v.path,v.pdf,v.strict,true,v.valid(),int(v.passages.size()),v.review);
    return rows;
}

void ResearchDesk::clearGroup()
{
    m_group.reset();
    m_topics.clear();
    m_comparison.clear();
    m_query.clear();
    m_results.clear();
    m_sources.clear();
    m_answer.clear();
}

bool ResearchDesk::keepCurrent(bool keep)
{
    if (busy() || m_thread || !m_index || m_overview.isEmpty()) return false;
    if (keep && !current()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (keep && m_kept.size()>=7) return fail(uiTr("最多保留 7 份材料，请先移除一份。"));
    if (keep) {
        qsizetype length=0, count=0;
        const auto measure=[&](const QList<ResearchIndex::Passage> &rows) {
            count+=rows.size();
            for (const auto &p:rows) length+=p.text.size();
        };
        measure(m_index->passages);
        for (const auto &v:std::as_const(m_kept)) measure(v.passages);
        if (count>40000 || length>4000000) return fail(uiTr("资料集超过 4 万段或 400 万字，请减少材料。"));
    }
    m_keep=keep;
    m_message.clear();
    emit resultsChanged();
    emit changed();
    return true;
}

bool ResearchDesk::forgetDocument(int number)
{
    if (busy() || m_thread || number<1 || number>m_kept.size()) return false;
    m_kept.removeAt(number-1);
    clearGroup();
    m_message.clear();
    emit resultsChanged();
    emit changed();
    return true;
}

bool ResearchDesk::combine(bool enabled)
{
    if (busy() || m_thread || !m_index || m_overview.isEmpty()) return false;
    clearGroup();
    m_message.clear();
    emit resultsChanged();
    emit changed();
    if (!enabled) return true;
    if (!current()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    auto group=std::make_shared<ResearchIndex>();
    group->passages=m_index->passages;
    qsizetype length=0;
    if (group->passages.size()>40000) return fail(uiTr("资料集超过 4 万段或 400 万字，请减少材料。"));
    for (const auto &p:std::as_const(group->passages)) length+=p.text.size();
    int number=0;
    for (const auto &v:std::as_const(m_kept)) {
        ++number;
        if (m_strict && !v.strict) continue;
        if (!v.valid()) return fail(uiTr("资料集中的文件已发生变化，请移除后重新检查。"));
        for (const auto &p:v.passages) {
            if (group->passages.size()>=40000 || (length+=p.text.size())>4000000)
                return fail(uiTr("资料集超过 4 万段或 400 万字，请减少材料。"));
            auto copy=p;
            copy.document=number;
            group->passages.append(std::move(copy));
        }
    }
    if (group->passages.size()==m_index->passages.size()) return fail(uiTr("没有可合并的材料。请检查筛选条件。"));
    m_group=group;
    if (start(u"combine"_s,[group](Result &r,const std::stop_token &stop,const ResearchIndex::Progress &) {
        r.overview=group->overview(stop);
    })) return true;
    m_group.reset();
    return false;
}

bool ResearchDesk::comparePassages(int original,int revision)
{
    if (busy() || m_thread || !combined() || original==revision) return false;
    auto allowed=[&](int i) {
        return i==0 || (i>0 && i<=m_kept.size() && (!m_strict || m_kept.at(i-1).strict));
    };
    if (!allowed(original) || !allowed(revision)) return false;
    m_comparison.clear();
    emit resultsChanged();
    return start(u"passages"_s,[group=m_group,original,revision](Result &result,const std::stop_token &stop,const ResearchIndex::Progress &report) {
        // Only the filtered index participates. Never re-open an input or
        // recover text which was excluded by the inspection policy.
        struct Side { QStringList text; QList<int> ids; };
        Side a,b;
        for (int i=0;i<group->passages.size();++i) {
            const auto &p=group->passages.at(i);
            if (stop.stop_requested()) throw uiTr("已取消比较");
            if (p.document!=original && p.document!=revision) continue;
            auto &side=p.document==original?a:b;
            for (const auto &line:TextDifference::lines(p.text)) {
                if (side.ids.size()>=80000) throw uiTr("单份材料超过 8 万个文本片段，无法逐段对照");
                side.text.append(line);
                side.ids.append(i);
            }
        }
        if (a.ids.isEmpty() || b.ids.isEmpty()) throw uiTr("没有可供研读的筛选正文");
        report(25);
        const auto alignment=TextDifference::align(a.text,b.text,stop);
        report(75);
        const auto entry=[&](const Side &side,int n) {
            if (n<0) return QVariantMap{};
            const auto id=side.ids.at(n);
            auto data=group->passages.at(id).fields();
            data.insert(u"id"_s,id);
            data.insert(u"text"_s,side.text.at(n));
            data.insert(u"segment"_s,n);
            return data;
        };
        QVariantList rows;
        bool limited=false;
        for (const auto &[i,j]:alignment.pairs) {
            if (stop.stop_requested()) throw uiTr("已取消比较");
            if (i>=0 && j>=0 && a.text.at(i)==b.text.at(j)) continue;
            if (rows.size()==2000) { limited=true; break; }
            rows.append(QVariantMap{{u"left"_s,entry(a,i)},{u"right"_s,entry(b,j)},
                {u"kind"_s,i<0?u"added"_s:j<0?u"removed"_s:u"changed"_s}});
        }
        result.overview={{u"schema"_s,1},{u"type"_s,u"filteredPassages"_s},{u"zeroBased"_s,true},
            {u"original"_s,original},{u"revision"_s,revision},{u"counts"_s,alignment.counts(a.text,b.text)},
            {u"limited"_s,limited},{u"rows"_s,rows}};
    });
}

bool ResearchDesk::saveComparison(const QString &target)
{
    if (busy() || !combined() || m_comparison.isEmpty()) return false;
    if (!validGroup()) return fail(uiTr("资料集中的文件已发生变化，请移除后重新检查。"));
    const auto name=destination(target,u".json"_s);
    const auto error=uiTr("无法保存报告，请另选本地 JSON 文件");
    if (name.isEmpty()) return fail(error);
    auto data=m_comparison;
    QVariantList rows;
    for (const auto &value:data.value(u"rows"_s).toList()) {
        auto row=value.toMap();
        for (const auto &key:{u"left"_s,u"right"_s}) {
            auto side=row.value(key).toMap();
            side.remove(u"text"_s);
            row.insert(key,side);
        }
        rows.append(row);
    }
    data.insert(u"rows"_s,rows);
    const auto bytes=QJsonDocument::fromVariant(data).toJson();
    QSaveFile file(name);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()) return fail(error);
    m_message=uiTr("报告已保存 · %1").arg(QDir::toNativeSeparators(name));
    emit changed();
    return true;
}

QVariantMap ResearchDesk::context(int document,int id) const
{
    if (!combined() || !validGroup() || document<=0 || document>m_kept.size() ||
        id<0 || id>=m_group->passages.size()) return {};
    const auto &p=m_group->passages.at(id);
    if (p.document!=document) return {};
    auto result=p.fields();
    result.insert(u"id"_s,id);
    const auto same=[&](int n) {
        return n>=0 && n<m_group->passages.size() && m_group->passages.at(n).document==document;
    };
    result.insert(u"previous"_s,same(id-1));
    result.insert(u"next"_s,same(id+1));
    return result;
}

QString ResearchDesk::destination(const QString &target,const QString &suffix) const
{
    const QUrl url(target,QUrl::StrictMode);
    if (url.isLocalFile() && (!url.isValid() || url.hasQuery() || url.hasFragment() || !url.host().isEmpty())) return {};
    auto value=QDir::fromNativeSeparators(url.isLocalFile()?url.toLocalFile():target);
    if (value.isEmpty() || !QDir::isAbsolutePath(value) || value.startsWith(u"//") ||
        value.contains(QChar::Null) || value.mid(2).contains(u':')) return {};
    if (!value.endsWith(suffix,Qt::CaseInsensitive)) value+=suffix;
    const QFileInfo file(value);
    if (file==QFileInfo(m_source) || file.isSymLink() || (file.exists() && !file.isFile())) return {};
    for (const auto &v:m_kept) if (file==QFileInfo(v.path)) return {};
    return file.absoluteFilePath();
}

void ResearchDesk::load(const QString &source,bool pdf,const QVariantList &units,int reviewCount,bool strict)
{
    leaveSource(source,true);
    m_strict=strict;
    m_reviewCount=qMax(0,reviewCount);
    m_source=source;
    m_pdf=pdf;
    const QFileInfo file(source);
    m_length=file.size();
    m_modified=file.lastModified().toMSecsSinceEpoch();
    m_index=std::make_shared<ResearchIndex>();
    start(u"prepare"_s,[index=m_index,units](Result &r,const std::stop_token &stop,const ResearchIndex::Progress &) {
        index->load(units,stop);
        interrupted(stop);
        r.overview=index->overview(stop);
    });
}

void ResearchDesk::cancel()
{
    if (!busy()) return;
    if (m_task==u"combine") {
        clearGroup();
        emit resultsChanged();
    }
    ++m_serial;
    m_stop.request_stop();
    if (!m_thread) InferenceQueue::shared().release(this);
    m_task.clear();
    m_progress=0;
    m_message=uiTr("已取消");
    emit changed();
}

void ResearchDesk::reset()
{
    m_kept.clear();
    leaveSource();
}

void ResearchDesk::leaveSource(const QString &next,bool switching)
{
    cancel();
    stopSpeech();
    if (m_thread) {
        m_thread->disconnect(this);
        m_thread->wait();
        delete m_thread;
        m_thread=nullptr;
    }
    InferenceQueue::shared().release(this);
    // Only the explicitly retained, already filtered paragraphs survive a
    // document switch. New visual checks invalidate the active snapshot.
    if (switching && m_keep && m_index && !m_overview.isEmpty() && current() &&
        !next.isEmpty() && QFileInfo(m_source)!=QFileInfo(next) && m_kept.size()<7) {
        m_kept.append(Volume{m_source,m_length,m_modified,m_pdf,m_strict,m_reviewCount,m_index->passages});
    }
    if (!next.isEmpty()) m_kept.removeIf([&](const Volume &v) { return QFileInfo(v.path)==QFileInfo(next); });
    m_keep=false;
    m_strict=false;
    clearGroup();
    m_index.reset();
    m_reviewCount=0;
    m_message.clear();
    m_overview.clear();
    m_source.clear();
    emit changed();
    emit resultsChanged();
}

bool ResearchDesk::start(const QString &task,Action action)
{
    if (!m_index || busy() || m_thread) return false;
    if (!current()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (m_group && !validGroup()) {
        clearGroup();
        emit resultsChanged();
        return fail(uiTr("资料集中的文件已发生变化，请移除后重新检查。"));
    }
    m_stop=std::stop_source{};
    m_task=task;
    m_progress=0;
    m_message.clear();
    const auto serial=++m_serial;
    emit changed();
    InferenceQueue::shared().schedule(this,InferenceQueue::Interactive,
        [this,task,serial,action=std::move(action),token=m_stop.get_token()] {
        if (token.stop_requested() || serial!=m_serial) { InferenceQueue::shared().release(this); return; }
        auto result=std::make_shared<Result>();
        auto *job=QThread::create([this,result,token,serial,action] {
            try {
                action(*result,token,[this,serial](int n) {
                    QMetaObject::invokeMethod(this,[this,serial,n] {
                        if (serial==m_serial) { m_progress=n; emit changed(); }
                    });
                });
            } catch (const QString &reason) { result->error=reason; }
            catch (...) { result->error=uiTr("未能完成本地研读，请检查输入范围"); }
        });
        m_thread=job;
        connect(job,&QThread::finished,this,[this,job,result,task,serial] {
            if (job!=m_thread) return;
            job->deleteLater();
            m_thread=nullptr;
            InferenceQueue::shared().release(this);
            if (serial!=m_serial) { emit changed(); return; }
            m_task.clear();
            m_message=current() && (!m_group || validGroup())?result->error:uiTr("原件发生变化，请重新打开后再检查");
            if (!m_message.isEmpty() && (task==u"combine" || !validGroup())) clearGroup();
            m_progress=m_message.isEmpty()?100:0;
            if (m_message.isEmpty()) {
                if (task==u"prepare") m_overview=result->overview;
                if (task==u"combine") m_topics=result->overview;
                if (task==u"passages") m_comparison=result->overview;
                if (task==u"search") {
                    m_results=result->matches;
                    if (m_results.isEmpty()) m_message=uiTr("未找到匹配片段");
                }
                if (task==u"answer") m_answer=result->text;
                if (task==u"translate") m_message=uiTr("已保存双语副本 · %1").arg(QDir::toNativeSeparators(result->text));
            }
            emit resultsChanged();
            emit changed();
        });
        job->start(QThread::LowPriority);
    });
    return true;
}

bool ResearchDesk::search(const QString &query,const QString &mode)
{
#ifdef MOREAD_LITE
    if (mode!=u"keyword") return false;
#endif
    if (busy() || !m_index || m_overview.isEmpty() || m_thread || query.simplified().isEmpty() ||
        query.size()>400 || query.contains(QChar::Null) ||
        (mode!=u"keyword" && mode!=u"semantic" && mode!=u"hybrid")) return false;
    m_query=query.simplified();
    m_answer.clear(); m_sources.clear(); m_results.clear();
    emit resultsChanged();
    return start(u"search"_s,[index=combined()?m_group:m_index,q=m_query,mode](Result &r,const std::stop_token &stop,const ResearchIndex::Progress &notify) {
        r.matches=index->search(q,mode,stop,notify);
    });
}

#ifdef MOREAD_LITE
bool ResearchDesk::ask(const QVariantList &,bool) { return false; }
bool ResearchDesk::bookExportAvailable() const { return false; }
bool ResearchDesk::translate(const QString &,bool) { return false; }
#else
bool ResearchDesk::ask(const QVariantList &indices,bool reviewed)
{
    if (busy() || !m_index || m_thread || indices.isEmpty() || indices.size()>4 || m_query.isEmpty()) return false;
    // Approval belongs to this request only. Do not carry it across searches,
    // changes of evidence, or sessions rebuilt after a visual review.
    if (reviewCount() && !reviewed) return fail(uiTr("请先核对本次问答资料。"));
    if (!answerAvailable()) return false;
    const bool zh=m_query.contains(QRegularExpression(u"[\\p{Han}]"_s)) ||
        (!m_query.contains(QRegularExpression(u"[a-zA-Z]"_s)) && uiTr("取消")!=u"Cancel");
    QByteArray input=zh?"zh\n":"en\n";
    input+=m_query.toUtf8()+'\n';
    QVariantList chosen;
    QStringList lines;
    for (const auto &value:indices) {
        bool ok=false;
        const int position=value.toInt(&ok);
        if (!ok || position<0 || position>=m_results.size() || chosen.contains(m_results.at(position))) return false;
        const auto text=m_results.at(position).toMap().value(u"text"_s).toString().simplified();
        if (text.isEmpty() || text.size()>512 || text.contains(QChar::Null)) return false;
        lines.append(text);
        input+=text.toUtf8()+'\n';
        chosen.append(m_results.at(position));
    }
    m_answer.clear(); m_sources=chosen;
    emit resultsChanged();
    return start(u"answer"_s,[input,lines](Result &r,const std::stop_token &stop,const ResearchIndex::Progress &notify) {
        // A new selection or a different document order may recreate a
        // previously absent instruction. Apply the same policy to this order.
        DocumentBroker::Request job;
        job.operation=u"inspectEvidence"_s;
        job.options.insert(u"lines"_s,lines);
        const auto resultMap=DocumentBroker().run(job,stop);
        const auto decision=resultMap.value(u"accepted"_s);
        if (decision.metaType().id()!=QMetaType::Bool || !decision.toBool())
            throw uiTr("所选片段组合后含疑似指令或敏感信息，未发送给问答模型。请重新选择。");
        interrupted(stop);
        notify(10);
        const auto result=pipe(ResearchIndex::runtime(),u"moread_answer.exe"_s,{},input,stop,16384,180000);
        r.text=QString::fromUtf8(result).trimmed();
        if (r.text.isEmpty()) throw uiTr("资料不足，未生成回答");
    });
}

bool ResearchDesk::bookExportAvailable() const { return BilingualBook::available(); }

bool ResearchDesk::translate(const QString &target,bool toEnglish)
{
    if (busy() || !m_index || !translationAvailable() || m_overview.isEmpty()) return false;
    const auto suffix=target.endsWith(u".epub",Qt::CaseInsensitive)?u".epub"_s:
                      target.endsWith(u".docx",Qt::CaseInsensitive)?u".docx"_s:u".html"_s;
    if (suffix!=u".html" && !bookExportAvailable()) return fail(uiTr("当前构建仅支持双语 HTML。"));
    const auto path=destination(target,suffix);
    if (path.isEmpty()) return fail(uiTr("请选择其他文件保存阅读副本"));
    return start(u"translate"_s,[this,index=m_index,path,toEnglish,pdf=m_pdf](Result &r,const std::stop_token &stop,const ResearchIndex::Progress &notify) {
        bilingual(*index,path,pdf,toEnglish,stop,notify,[this]{return current();});
        r.text=path;
    });
}

#endif
bool ResearchDesk::saveReferences(const QString &target)
{
    if (busy() || m_overview.isEmpty()) return false;
    if (!current()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    const auto path=destination(target,u".json"_s);
    if (path.isEmpty()) return fail(uiTr("无法保存报告，请另选本地 JSON 文件"));
    if (combined() && !validGroup()) return fail(uiTr("资料集中的文件已发生变化，请移除后重新检查。"));
    auto report=topics();
    report.insert(u"sourceUnit"_s,combined()?u"mixed"_s:m_pdf?u"page"_s:u"section"_s);
    if (combined()) {
        QVariantList manifest;
        for (const auto &item:documents()) {
            auto fields=item.toMap();
            if (!fields.value(u"eligible"_s).toBool()) continue;
            fields.remove(u"name"_s);
            fields.remove(u"kept"_s);
            fields.remove(u"valid"_s);
            manifest.append(fields);
        }
        report.insert(u"documents"_s,manifest);
    }
    report.insert(u"zeroBased"_s,true);
    const auto data=QJsonDocument::fromVariant(report).toJson();
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit())
        return fail(uiTr("无法保存报告，请另选本地 JSON 文件"));
    m_message=uiTr("报告已保存 · %1").arg(QDir::toNativeSeparators(path));
    emit changed();
    return true;
}
QVariantMap ResearchDesk::passage(int number) const
{
    if (!m_index || m_overview.isEmpty() || number<0 || number>=m_index->passages.size()) return {};
    auto fields=m_index->passages.at(number).fields();
    fields.insert(u"id"_s,number);
    return fields;
}

bool ResearchDesk::speak(int number,int speed)
{
#ifdef Q_OS_WIN
    return speakToStream(number,speed,nullptr);
#else
    Q_UNUSED(number) Q_UNUSED(speed)
    return false;
#endif
}

#ifdef Q_OS_WIN
bool ResearchDesk::speakToStream(int number,int speed,IStream *destination)
{
    if (passage(number).isEmpty() || !current()) return false;
    stopSpeech();
    m_speech=std::make_unique<Speech>();
    if (!m_speech->voice || FAILED(m_speech->voice->SetRate(qBound(-5,speed,5)))) {
        m_speech.reset();
        return fail(uiTr("无法使用 Windows 本地语音，请检查已安装的语音包和输出设备"));
    }
    if (destination) {
        ISpStream *stream=nullptr;
        const auto release=qScopeGuard([&]{ if (stream) stream->Release(); });
        WAVEFORMATEX pcm{WAVE_FORMAT_PCM,1,22050,44100,2,16,0};
        if (FAILED(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_ISpStream,reinterpret_cast<void**>(&stream))) ||
            FAILED(stream->SetBaseStream(destination,SPDFID_WaveFormatEx,&pcm)) ||
            FAILED(m_speech->voice->SetOutput(stream,FALSE))) {
            m_speech.reset();
            return fail(uiTr("无法使用 Windows 本地语音，请检查已安装的语音包和输出设备"));
        }
    }
    m_message.clear();
    m_speaking=number;
    return readNext();
}
#endif

bool ResearchDesk::readNext()
{
#ifdef Q_OS_WIN
    m_spoken=passage(m_speaking);
    if (m_spoken.isEmpty() || !current()) { stopSpeech(); return false; }
    const auto value=m_spoken.value(u"text"_s).toString().toStdWString();
    if (FAILED(m_speech->voice->Speak(value.c_str(),SPF_ASYNC|SPF_IS_NOT_XML,&m_speech->stream))) {
        stopSpeech();
        return fail(uiTr("无法使用 Windows 本地语音，请检查已安装的语音包和输出设备"));
    }
    m_timer.start();
    emit speechChanged();
    emit changed();
    return true;
#else
    return false;
#endif
}

void ResearchDesk::pauseSpeech()
{
#ifdef Q_OS_WIN
    if (!speaking() || !m_speech || !m_speech->voice) return;
    if (SUCCEEDED(m_paused?m_speech->voice->Resume():m_speech->voice->Pause())) {
        m_paused=!m_paused;
        emit speechChanged();
    }
#endif
}
void ResearchDesk::stopSpeech()
{
    m_timer.stop();
#ifdef Q_OS_WIN
    if (m_speech && m_speech->voice) m_speech->voice->Speak(nullptr,SPF_ASYNC|SPF_PURGEBEFORESPEAK,nullptr);
#endif
    m_speech.reset();
    m_speaking=-1;
    m_paused=false;
    m_spoken.clear();
    emit speechChanged();
}
void ResearchDesk::tick()
{
#ifdef Q_OS_WIN
    if (!m_speech || m_paused) return;
    SPEVENT item{};
    ULONG received=0;
    bool finished=false;
    while (m_speech->voice->GetEvents(1,&item,&received)==S_OK && received) {
        if (item.ulStreamNum!=m_speech->stream) continue;
        if (item.eEventId==SPEI_END_INPUT_STREAM) finished=true;
        if (item.eEventId==SPEI_WORD_BOUNDARY) {
            const auto text=m_spoken.value(u"text"_s).toString();
            const int pos=int(item.lParam),length=int(item.wParam);
            if (pos>=0 && length>0 && pos<text.size() && length<=text.size()-pos) {
                m_spoken.insert(u"start"_s,pos);
                m_spoken.insert(u"end"_s,pos+length);
                emit speechChanged();
            }
        }
    }
    if (finished || m_speech->voice->WaitUntilDone(0)==S_OK) {
        ++m_speaking;
        readNext();
    }
#endif
}
} // namespace mread
