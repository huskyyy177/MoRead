#include "LibraryModel.h"
#include "BookData.h"
#include "UiText.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <cmath>

namespace mread {
using namespace Qt::StringLiterals;
namespace {
struct Source { QString path,title,format; };

QVariantList columnStats(const QString &tsv)
{
    struct Stats { int count=0; double low=0,high=0,mean=0; };
    QMap<int,Stats> values;
    static const QRegularExpression decimal(u"^[+-]?(?:[0-9]+(?:\\.[0-9]+)?|\\.[0-9]+)$"_s);
    for (const auto &row:QStringView(tsv).split(u'\n')) {
        int col=0;
        for (auto cell:row.split(u'\t')) {
            if (++col>256) break;
            const auto clean=cell.trimmed();
            if (clean.size()>40 || !decimal.matchView(clean).hasMatch()) continue;
            bool ok=false;
            const auto value=clean.toDouble(&ok);
            if (!ok || !std::isfinite(value)) continue;
            auto &s=values[col];
            if (!s.count) s.low=s.high=value;
            s.low=qMin(s.low,value); s.high=qMax(s.high,value);
            s.mean+=(value-s.mean)/++s.count;
        }
    }
    QVariantList columns;
    for (auto it=values.cbegin();it!=values.cend();++it)
        columns.append(QVariantMap{{u"column"_s,it.key()},{u"count"_s,it->count},{u"min"_s,it->low},
                                   {u"max"_s,it->high},{u"mean"_s,it->mean}});
    return columns;
}

QVariantMap findStructures(const QString &database,const QMap<QString,Source> &books,const QString &query,
                           const QString &kind,const std::stop_token &stop)
{
    const auto connection=QUuid::createUuid().toString(QUuid::Id128);
    const auto cleanup=qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
    auto db=QSqlDatabase::addDatabase(u"QSQLITE"_s,connection);
    db.setDatabaseName(database);
    db.setConnectOptions(u"QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=2000"_s);
    const QVariantMap error{{u"error"_s,uiTr("无法读取书库中的表格和公式")}};
    if (!db.open()) return error;
    QSqlQuery q(db);
    q.setForwardOnly(true);
    QString sql=u"SELECT t.book_id,t.chapter,s.stamp,t.tsv,t.block FROM search_tables t "
                "JOIN search_state s ON s.book_id=t.book_id WHERE length(t.tsv) BETWEEN 1 AND 64000"_s;
#ifndef MOREAD_LITE
    sql+=u" UNION ALL SELECT book_id,page,stamp,analysis,-1 FROM ocr_pages "
         "WHERE length(CAST(analysis AS BLOB)) BETWEEN 1 AND 524288"_s;
#endif
    if (!q.exec(sql)) return error;
    QString id,revision;
    bool fromWord=false;
    Source source;
    QVariantList rows;
    qsizetype bytes=0;
    bool limited=false;
    static const QRegularExpression spacing(u"\\s+"_s);
    const auto formulaTerm=QString(query).remove(spacing);
    while (q.next()) {
        if (stop.stop_requested()) return {};
        const auto next=q.value(0).toString();
        const auto nativeIndex=q.value(4).toInt();
        if (id!=next || fromWord!=(nativeIndex>=0)) {
            id=next;
            fromWord=nativeIndex>=0;
            source=books.value(id);
            revision=source.path.isEmpty()?QString{}:fromWord?LibraryStore::docxRevision(source.path)
                                                               :LibraryStore::ocrRevision(source.path);
        }
        if (revision.isEmpty() || revision!=q.value(2).toString()) continue;
        QJsonArray blocks;
        bool corrected=false;
        if (fromWord) {
            blocks.append(QJsonObject{{u"tsv"_s,q.value(3).toString()}});
        } else {
            const auto analysis=q.value(3).toByteArray();
            if (!analysis.contains("\"tsv\"") && !analysis.contains("\"latex\"")) continue;
            const auto data=QJsonDocument::fromJson(analysis).object();
            blocks=data.value(u"blocks"_s).toArray();
            corrected=data.value(u"corrected"_s).toBool();
        }
        for (int i=0;i<blocks.size();++i) {
            const auto block=blocks.at(i).toObject();
            const bool formula=!block.value(u"latex"_s).toString().isEmpty();
            const auto category=formula?u"formula"_s:u"table"_s;
            if (!kind.isEmpty() && category!=kind) continue;
            const auto body=block.value(formula?u"latex"_s:u"tsv"_s).toString();
            if (body.isEmpty() || body.size()>64000) continue;
            if (!query.isEmpty()) {
                if (formula && !QString(body).remove(spacing).contains(formulaTerm)) continue;
                if (!formula && !body.contains(query,Qt::CaseInsensitive)) continue;
            }
            if (rows.size()>=300 || (bytes+=body.size()*2)>4000000) { limited=true; break; }
            const int page=q.value(1).toInt();
            const bool fixed=source.format==u"pdf" || source.format==u"xps" || source.format==u"djvu" ||
                             source.format==u"cbz" || source.format==u"cbr" || source.format==u"cb7";
            rows.append(QVariantMap{{u"bookId"_s,id},{u"title"_s,source.title},{u"page"_s,page},
                {u"block"_s,fromWord?nativeIndex:i},{u"fromWord"_s,fromWord},
                {u"location"_s,(fixed?uiTr("第 %1 页"):uiTr("第 %1 节")).arg(page+1)},
                {u"kind"_s,category},{u"body"_s,body},{u"corrected"_s,corrected},
                {u"stats"_s,formula?QVariantList{}:columnStats(body)}});
        }
        if (limited) break;
    }
    if (q.lastError().isValid()) return error;
    return {{u"entries"_s,rows},{u"limited"_s,limited}};
}
} // namespace

void LibraryModel::requestStructures(const QString &query,const QString &kind)
{
    cancelStructures();
    if (!kind.isEmpty() && kind!=u"table" && kind!=u"formula") return;
    m_stopStructures=std::stop_source{};
    const auto token=m_stopStructures.get_token();
    QMap<QString,Source> books;
    for (const auto &book:std::as_const(m_records))
        if (!book.missing) books.insert(book.id,{bookFilePath(book),book.title,book.format});
    m_tasks.submit(ReadingTasks::Structure,[this,token,books=std::move(books),q=query.trimmed().left(256),
                                           kind,db=LibraryStore::databaseFile()] {
        const auto result=findStructures(db,books,q,kind,token);
        if (!token.stop_requested()) QMetaObject::invokeMethod(this,[this,token,result] {
            if (!token.stop_requested()) emit structuresReady(result);
        },Qt::QueuedConnection);
    });
}

bool LibraryModel::structureCurrent(const QVariantMap &entry) const
{
    const auto id=entry.value(u"bookId"_s).toString();
    const int idx=recordIndexById(id),page=entry.value(u"page"_s,-1).toInt(),block=entry.value(u"block"_s,-1).toInt();
    if (idx<0 || page<0 || block<0) return false;
    if (entry.value(u"fromWord"_s).toBool()) {
        const auto revision=LibraryStore::docxRevision(bookFilePath(m_records.at(idx)));
        return LibraryStore::tableCurrent(id,revision,page,block,entry.value(u"body"_s).toString());
    }
    const auto stamp=LibraryStore::ocrRevision(bookFilePath(m_records.at(idx)));
    if (stamp.isEmpty()) return false;
    const auto layer=LibraryStore::ocrLayer(id,stamp,page);
    const auto key=entry.value(u"kind"_s).toString()==u"formula"?u"latex"_s:u"tsv"_s;
    const auto text=entry.value(u"body"_s).toString();
    return !text.isEmpty() && layer.blocks.value(block).toMap().value(key).toString()==text;
}
} // namespace mread
