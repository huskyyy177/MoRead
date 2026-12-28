#include "core/UiText.h"
#include "LibraryModel.h"
#include "BookData.h"
#include "CitationLookup.h"
#include "LocalDictionary.h"
#include "TextUtils.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTextStream>
#include <QUuid>
#include <QUrl>

namespace mread {
namespace {
QSqlDatabase libraryDb() { return QSqlDatabase::database(QStringLiteral("moread_library")); }
QString normalizeTerm(const QString &term)
{
    static const QRegularExpression invisibles(QStringLiteral("[\\x{00ad}\\x{200b}\\x{2060}\\x{feff}]"));
    QString word = term;
    word.remove(invisibles).replace(QChar(0x2019), QLatin1Char('\'')).replace(QChar(0x2018), QLatin1Char('\''))
        .replace(QChar(0x2010), QLatin1Char('-')).replace(QChar(0x2011), QLatin1Char('-'));
    return word.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}
QStringList splitRecord(const QString &line, QChar separator)
{
    bool quoted = false;
    QString cell;
    QStringList fields;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('"')) {
            if (quoted && i + 1 < line.size() && line.at(i + 1) == ch) { cell += ch; ++i; }
            else if (quoted || cell.isEmpty()) quoted = !quoted;
            else cell += ch;
        } else if (ch == separator && !quoted) {
            fields.append(cell.trimmed());
            cell.clear();
        } else cell += ch;
    }
    fields.append(cell.trimmed());
    return fields;
}
QString writeExport(const QString &name, const QByteArray &data)
{
    const auto path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), name);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) return {};
    return path;
}
QString texEscape(const QString &input)
{
    QString out;
    for (const auto c : input.simplified()) {
        if (c == QLatin1Char('\\')) out += QStringLiteral("\\textbackslash{}");
        else if (c == QLatin1Char('~')) out += QStringLiteral("\\textasciitilde{}");
        else if (c == QLatin1Char('^')) out += QStringLiteral("\\textasciicircum{}");
        else {
            if (QStringLiteral("#$%&_{}").contains(c)) out += QLatin1Char('\\');
            out += c;
        }
    }
    return out;
}
QVariantMap asMap(const QVariant &text) { return QJsonDocument::fromJson(text.toString().toUtf8()).toVariant().toMap(); }
QString studyFile(const QString &prefix, const QString &ext)
{
    return prefix + QLatin1Char('-') + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QLatin1Char('.') + ext;
}
} // namespace

QVariantList LibraryModel::researchEntries(const QString &query, const QString &type, int limit) const
{
    QVariantList list;
    QSqlQuery q(libraryDb());
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral("SELECT t.book_id,b.title,b.author,t.kind,t.payload,t.ts FROM "
            "(SELECT book_id,type AS kind,payload,created_at AS ts FROM annotations UNION ALL "
            "SELECT book_id,'margin',json,updated_at FROM margin_notes) AS t JOIN books b ON t.book_id=b.id ORDER BY t.ts DESC,t.book_id")))
        return list;
    const auto needle = query.trimmed();
    while (q.next() && (limit < 1 || list.size() < limit)) {
        const auto kind = q.value(3).toString();
        auto row = asMap(q.value(4));
        const auto excerpt = row.value(QStringLiteral("text")).toString();
        const auto note = row.value(QStringLiteral("note")).toString();
        const auto title = q.value(1).toString(), author = q.value(2).toString();
        const auto strokes = row.value(QStringLiteral("strokes")).toList();
        if (kind == QStringLiteral("margin") && strokes.isEmpty() && excerpt.trimmed().isEmpty()) continue;
        if (!type.isEmpty() && kind != type && !(type == QStringLiteral("note") && !note.isEmpty())) continue;
        if (!needle.isEmpty() && !(title + QLatin1Char(' ') + author + QLatin1Char(' ') + excerpt + QLatin1Char(' ') + note)
                                      .contains(needle, Qt::CaseInsensitive)) continue;
        const int page = row.value(QStringLiteral("page"), -1).toInt();
        const int chapter = row.value(QStringLiteral("chapter"), 0).toInt();
        auto location = page >= 0 ? uiTr("第 %1 页").arg(page + 1)
                                  : uiTr("第 %1 章").arg(chapter + 1);
        if (kind == QStringLiteral("margin")) location = uiTr("全书边注");
        const auto label = kind == QStringLiteral("highlight") ? uiTr("高亮")
                        : kind == QStringLiteral("underline") ? uiTr("下划线")
                        : kind == QStringLiteral("note") ? uiTr("笔记")
                        : kind == QStringLiteral("ink") ? uiTr("手绘") : uiTr("边注");
        row.insert(QStringLiteral("bookId"), q.value(0));
        row.insert(QStringLiteral("title"), title);
        row.insert(QStringLiteral("author"), author);
        row.insert(QStringLiteral("type"), kind);
        row.insert(QStringLiteral("label"), label);
        row.insert(QStringLiteral("location"), location);
        row.insert(QStringLiteral("date"), QDateTime::fromMSecsSinceEpoch(q.value(5).toLongLong()).toString(QStringLiteral("yyyy-MM-dd hh:mm")));
        list.append(row);
    }
    return list;
}

QString LibraryModel::exportResearch(const QString &query, const QString &type, const QString &format)
{
    const auto list = researchEntries(query, type, 0);
    if (list.isEmpty()) { emit errorOccurred(uiTr("当前筛选没有笔记")); return {}; }
    const bool json = format == QStringLiteral("json");
    QByteArray data;
    if (json) data = QJsonDocument::fromVariant(list).toJson();
    else {
        QString text = uiTr("# 墨阅笔记\n\n");
        for (const auto &v : list) {
            const auto row = v.toMap();
            auto get = [&](const char *name) { return row.value(QString::fromLatin1(name)).toString(); };
            text += QStringLiteral("## %1 · %2\n\n%3 · %4 · %5\n\n")
                        .arg(get("title"), get("location"), get("author"), get("label"), get("date"));
            if (!get("text").isEmpty())
                text += QStringLiteral("> ") + get("text").replace(QLatin1Char('\n'), QStringLiteral("\n> ")) + QStringLiteral("\n\n");
            if (!get("note").isEmpty()) text += get("note") + QStringLiteral("\n\n");
            if (get("type") == QStringLiteral("ink") || !row.value(QStringLiteral("strokes")).toList().isEmpty())
                text += uiTr("自带手绘，坐标保存在 JSON 导出中。\n\n");
        }
        data = text.toUtf8();
    }
    const auto path = writeExport(studyFile(uiTr("读书笔记"), json ? QStringLiteral("json") : QStringLiteral("md")), data);
    if (path.isEmpty()) emit errorOccurred(uiTr("导出笔记失败"));
    else emit fileCreated(uiTr("已导出 %1 条笔记").arg(list.size()), path);
    return path;
}

QVariantList LibraryModel::citationBooks(const QString &query) const
{
    QVariantList list;
    QSqlQuery q(libraryDb());
    if (!q.exec(QStringLiteral("SELECT b.id,b.title,b.author,b.publisher,b.isbn,b.language,c.json FROM books b "
                               "LEFT JOIN citation_meta c ON c.book_id=b.id ORDER BY b.title,b.id"))) return {};
    while (q.next()) {
        auto row = asMap(q.value(6));
        for (int i = 0; const auto key : {"id","title","author","publisher","isbn","language"}) {
            const auto k = QString::fromLatin1(key);
            const auto original = q.value(i++).toString().simplified();
            if (k == u"id" || row.value(k).toString().isEmpty()) row.insert(k, original);
        }
        if (!query.trimmed().isEmpty()) {
            bool match = false;
            for (const auto &v : std::as_const(row))
                if (v.toString().contains(query.trimmed(), Qt::CaseInsensitive)) { match = true; break; }
            if (!match) continue;
        }
        list.append(row);
    }
    return list;
}

QString LibraryModel::suggestDoi(const QString &id) const
{
    const auto index = recordIndexById(id);
    if (index < 0) return {};
    const auto &book = m_records.at(index);
    // Prefer title metadata and the beginning of the paper, never later
    // bibliography chapters. No file is sent to the lookup service.
    auto doi = CitationLookup::findDoi(book.title + QLatin1Char(' ') + book.description.left(1000));
    if (!doi.isEmpty()) return doi;
    QSqlQuery query(libraryDb());
    query.prepare(QStringLiteral("SELECT substr(text,1,4096) FROM search_index WHERE book_id=? "
                                 "AND chapter IN (0,1) AND page<>-1 ORDER BY chapter LIMIT 2"));
    query.addBindValue(id);
    if (query.exec()) while (query.next()) {
        doi = CitationLookup::findDoi(query.value(0).toString());
        if (!doi.isEmpty()) return doi;
    }
    const auto stamp = LibraryStore::ocrRevision(bookFilePath(book));
    if (!stamp.isEmpty()) return CitationLookup::findDoi(LibraryStore::ocrLayer(id, stamp, 0).text.left(4096));
    return {};
}

bool LibraryModel::saveCitation(const QString &id, const QVariantMap &fields)
{
    QVariantMap data;
    const int index = recordIndexById(id);
    if (index < 0) return false;
    const auto &book = m_records.at(index);
    for (const auto key : {"year", "doi", "journal", "volume", "issue", "pages", "url", "title", "author", "publisher"}) {
        const auto name = QString::fromLatin1(key);
        QString value = fields.value(name).toString().simplified().left(1024);
        if (name == QStringLiteral("doi")) value.remove(QRegularExpression(QStringLiteral("^(?:https?://(?:dx\\.)?doi\\.org/|doi:\\s*)"),
                                                                            QRegularExpression::CaseInsensitiveOption));
        if (name == QStringLiteral("year") && !value.isEmpty() && !QRegularExpression(QStringLiteral("^\\d{4}$")).match(value).hasMatch()) {
            emit errorOccurred(uiTr("请填写四位年份，或留空"));
            return false;
        }
        if ((name == u"title" && value == book.title) || (name == u"author" && value == book.author)
            || (name == u"publisher" && value == book.publisher)) continue;
        if (!value.isEmpty()) data.insert(name, value);
    }
    QSqlQuery q(libraryDb());
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO citation_meta(book_id,json) SELECT id,? FROM books WHERE id=?"));
    q.addBindValue(QString::fromUtf8(QJsonDocument::fromVariant(data).toJson(QJsonDocument::Compact)));
    q.addBindValue(id);
    if (!q.exec() || q.numRowsAffected() != 1) { emit errorOccurred(uiTr("未能保存引用信息")); return false; }
    emit studyChanged();
    return true;
}

QString LibraryModel::exportCitations(const QStringList &ids, const QString &format)
{
    const bool json = format == QStringLiteral("csl");
    const bool ris = format == QStringLiteral("ris");
    if (!json && !ris && format != QStringLiteral("bib")) return {};
    const QSet<QString> selected(ids.cbegin(), ids.cend());
    QJsonArray csl;
    int count = 0;
    QString result;
    for (const auto &v : citationBooks({})) {
        const auto row = v.toMap();
        const auto get = [&](const char *k) { return row.value(QString::fromLatin1(k)).toString().simplified(); };
        if (!selected.isEmpty() && !selected.contains(get("id"))) continue;
        ++count;
        const bool article = !get("journal").isEmpty();
        auto authors = get("author").split(QRegularExpression(QStringLiteral("\\s*(?:/|;|；|、|\\band\\b)\\s*")), Qt::SkipEmptyParts);
        authors.removeAll(QStringLiteral("未知作者"));
        authors.removeAll(QStringLiteral("佚名"));
        if (json) {
            QJsonObject entry{{QStringLiteral("id"), get("id")},
                              {QStringLiteral("type"), article ? QStringLiteral("article-journal") : QStringLiteral("book")},
                              {QStringLiteral("title"), get("title")}};
            if (!authors.isEmpty()) {
                QJsonArray people;
                for (const auto &name : authors) people.append(QJsonObject{{QStringLiteral("literal"), name}});
                entry.insert(QStringLiteral("author"), people);
            }
            if (!get("year").isEmpty())
                entry.insert(QStringLiteral("issued"), QJsonObject{{QStringLiteral("date-parts"), QJsonArray{QJsonArray{get("year").toInt()}}}});
            for (const auto pair : {"publisher:publisher","language:language","isbn:ISBN","doi:DOI","url:URL",
                                    "journal:container-title","volume:volume","issue:issue","pages:page"}) {
                const auto key = QByteArray(pair).split(':');
                if (!get(key[0].constData()).isEmpty()) entry.insert(QString::fromLatin1(key[1]), get(key[0].constData()));
            }
            csl.append(entry);
        } else if (ris) {
            result += article ? QStringLiteral("TY  - JOUR\r\n") : QStringLiteral("TY  - BOOK\r\n");
            for (const auto &a : authors) result += QStringLiteral("AU  - ") + a + QStringLiteral("\r\n");
            for (const auto pair : {"title:TI","publisher:PB","language:LA","isbn:SN","doi:DO","year:PY",
                                    "url:UR","journal:JO","volume:VL","issue:IS"}) {
                const auto key = QByteArray(pair).split(':');
                if (!get(key[0].constData()).isEmpty()) result += QString::fromLatin1(key[1]) + QStringLiteral("  - ") + get(key[0].constData()) + QStringLiteral("\r\n");
            }
            if (!get("pages").isEmpty()) {
                const auto pages = get("pages").split(QRegularExpression(QStringLiteral("\\s*[-–—]+\\s*")));
                result += QStringLiteral("SP  - ") + pages.first() + QStringLiteral("\r\n");
                if (pages.size() > 1) result += QStringLiteral("EP  - ") + pages.last() + QStringLiteral("\r\n");
            }
            result += QStringLiteral("ER  - \r\n\r\n");
        } else {
            auto key = get("id").remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9]")));
            if (key.isEmpty()) key = QString::number(count);
            result += (article ? QStringLiteral("@article{") : QStringLiteral("@book{")) + QStringLiteral("moread") + key;
            const auto add = [&](QString name, QString value) {
                if (!value.isEmpty()) result += QStringLiteral(",\n  %1 = {%2}").arg(name, texEscape(value));
            };
            add(QStringLiteral("author"), authors.join(QStringLiteral(" and ")));
            for (const auto field : {"title","publisher","isbn","year","language","doi","url","journal","volume","pages"})
                add(QString::fromLatin1(field), get(field));
            add(QStringLiteral("number"), get("issue"));
            result += QStringLiteral("\n}\n\n");
        }
    }
    if (!count) { emit errorOccurred(uiTr("请选择要导出的书或文章")); return {}; }
    const auto path = writeExport(studyFile(uiTr("文献"), json ? QStringLiteral("json") : format),
                                  json ? QJsonDocument(csl).toJson() : result.toUtf8());
    if (path.isEmpty()) emit errorOccurred(uiTr("导出文献失败"));
    else emit fileCreated(uiTr("已导出 %1 条引用").arg(count), path);
    return path;
}

namespace {
const QMap<QString, QString> &starterTerms()
{
    static const QMap<QString, QString> terms{
        {QStringLiteral("abstract"), QStringLiteral("摘要。概括研究问题、方法、主要结果和结论的短文。")},
        {QStringLiteral("annotation"), QStringLiteral("批注。在正文或图像的特定位置附加的说明或标记。")},
        {QStringLiteral("appendix"), QStringLiteral("附录。放在正文之后的补充材料。")},
        {QStringLiteral("baseline"), QStringLiteral("基线。用来衡量干预效果或方法改进程度的参照。")},
        {QStringLiteral("bibliography"), QStringLiteral("参考文献目录，书目。")},
        {QStringLiteral("citation"), QStringLiteral("引文，引用。指出某一观点或材料的出处。")},
        {QStringLiteral("confidence interval"), QStringLiteral("置信区间。按一定置信水平从样本数据构造的参数估计区间。")},
        {QStringLiteral("correlation"), QStringLiteral("相关性。两个变量一同变化的程度。仅凭相关性无法确定因果关系。")},
        {QStringLiteral("dataset"), QStringLiteral("数据集。按统一规则收集、组织的一组数据。")},
        {QStringLiteral("doi"), QStringLiteral("数字对象标识符。可用于长期标识论文、数据集等资源。")},
        {QStringLiteral("empirical"), QStringLiteral("实证的，基于观察或实验的。")},
        {QStringLiteral("evidence"), QStringLiteral("证据。用于支持或质疑论断的材料。")},
        {QStringLiteral("hypothesis"), QStringLiteral("假说，假设。可以通过观察或实验检验的暂定解释。")},
        {QStringLiteral("methodology"), QStringLiteral("方法论。研究中选用方法的原则和理论依据。")},
        {QStringLiteral("peer review"), QStringLiteral("同行评议。由同领域研究人员评价研究工作的过程。")},
        {QStringLiteral("reference"), QStringLiteral("参考文献，参照，引用。")},
        {QStringLiteral("reproducibility"), QStringLiteral("可复现性。在给定材料和方法的条件下获得一致结果的能力。")},
        {QStringLiteral("sample"), QStringLiteral("样本。从总体中抽取的一组观测对象。")},
        {QStringLiteral("standard deviation"), QStringLiteral("标准差。方差的平方根，用于描述数据的离散程度。")},
        {QStringLiteral("variance"), QStringLiteral("方差。用与均值之差的平方来衡量离散程度的统计量。")}
    };
    return terms;
}

QString populateDictionary(QSqlDatabase &db, const QString &path, const QString &name,
                           const std::stop_token &stop, int &count)
{
    QFile src(path);
    if (name.isEmpty() || !src.open(QIODevice::ReadOnly)) return uiTr("无法打开词典文件");
    const auto ext = QFileInfo(src).suffix().toLower();
    const QString invalid = uiTr("词典格式无法识别，原有词典已保留");
    const QString failure = uiTr("无法写入词典，请检查书库和磁盘空间");
    QSqlQuery q(db);
    // Stage in a connection-local table so parsing does not lock book progress writes.
    if (!q.exec(QStringLiteral("CREATE TEMP TABLE pending_terms (term TEXT PRIMARY KEY, definition TEXT) WITHOUT ROWID"))
        || !q.prepare(QStringLiteral("INSERT INTO pending_terms VALUES (?,?) ON CONFLICT(term) DO UPDATE SET "
                                    "definition=substr(definition||char(10)||excluded.definition,1,65536)"))) return failure;
    const auto add = [&](const QString &word, QString value) {
        if (stop.stop_requested()) return false;
        const QString key = normalizeTerm(word);
        value = value.trimmed();
        if (key.isEmpty() || key.size() > 256 || value.isEmpty()) return true;
        if (key.contains(QChar::ReplacementCharacter) || value.contains(QChar::ReplacementCharacter)) return false;
        q.bindValue(0, key);
        q.bindValue(1, value.left(65536));
        return q.exec();
    };
    if (ext == QStringLiteral("ifo")) {
        const auto error = importStarDict(path, QString::fromUtf8(src.read(65536)), stop, add);
        if (!error.isEmpty()) return error;
    } else if (ext == QStringLiteral("json")) {
        if (src.size() > 64 * 1024 * 1024) return uiTr("JSON 词典超过 64 MiB，请使用 TSV");
        const auto obj = QJsonDocument::fromJson(src.readAll()).object();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
            if (!it.value().isString() || !add(it.key(), it.value().toString())) return invalid;
    } else {
        const auto separator = ext == QStringLiteral("csv") ? QLatin1Char(',') : QLatin1Char('\t');
        QTextStream in(&src);
        in.setEncoding(QStringConverter::Utf8);
        bool first = true;
        while (!in.atEnd()) {
            const auto line = in.readLine(1048577);
            if (line.trimmed().isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
            auto columns = splitRecord(line, separator);
            if (columns.size() < 2 || line.size() > 1048576) return invalid;
            const auto term = columns.takeFirst();
            if (!(first && (term.toLower() == QStringLiteral("word") || term.toLower() == QStringLiteral("term")
                             || term == QStringLiteral("词条")) && (columns.first().toLower() == QStringLiteral("definition")
                             || columns.first() == QStringLiteral("释义")))
                && !add(term, columns.join(separator).replace(QStringLiteral("\\n"), QStringLiteral("\n")))) return invalid;
            first = false;
        }
    }
    if (src.error() != QFileDevice::NoError || stop.stop_requested() || !q.exec(QStringLiteral("SELECT COUNT(*) FROM pending_terms"))
        || !q.next() || q.value(0).toInt() == 0) return invalid;
    count = q.value(0).toInt();
    q.finish();
    if (!db.transaction()) return failure;
    q.prepare(QStringLiteral("DELETE FROM dictionaries WHERE name=?"));
    q.addBindValue(name);
    if (q.exec() && q.prepare(QStringLiteral("INSERT INTO dictionaries SELECT ?,term,definition FROM pending_terms"))) {
        q.addBindValue(name);
        if (q.exec() && !stop.stop_requested() && db.commit()) return {};
    }
    db.rollback();
    return failure;
}
} // namespace

bool LibraryModel::loadDictionary(const QString &filePath)
{
    if (m_busy || !m_loadError.isEmpty()) return false;
    const auto path = localPathFromVariant(filePath);
    const auto dbPath = LibraryStore::databaseFile();
    const auto name = QFileInfo(path).completeBaseName().trimmed();
    m_stopImport = std::stop_source{};
    m_importStatus = uiTr("正在导入词典 · ") + name;
    setBusy(true);
    emit importProgressChanged();
    m_tasks.submit(ReadingTasks::Import, [this, path, dbPath, name, token = m_stopImport.get_token()] {
        const QString connection = QUuid::createUuid().toString();
        int count = 0;
        QString error;
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            db.setDatabaseName(dbPath);
            db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=3000"));
            error = db.open() ? populateDictionary(db, path, name, token, count) : uiTr("书库无法打开");
            db.close();
        }
        QSqlDatabase::removeDatabase(connection);
        if (token.stop_requested() && !error.isEmpty()) error = uiTr("已取消词典导入");
        QMetaObject::invokeMethod(this, [this, name, count, error] {
            m_importStatus.clear();
            setBusy(false);
            emit importProgressChanged();
            if (error.isEmpty()) emit studyChanged();
            emit dictionaryLoaded(name, error.isEmpty() ? count : 0, error);
        }, Qt::QueuedConnection);
    });
    return true;
}

QString LibraryModel::localDefinition(const QString &word) const
{
    const auto raw = normalizeTerm(word);
    if (raw.isEmpty() || raw.size() > 256) return {};
    static const QRegularExpression edges(QStringLiteral("^[\\p{P}\\s]+|[\\p{P}\\s]+$"));
    QStringList keys{raw, QString(raw).remove(edges)};
    keys.removeAll(QString());
    keys.removeDuplicates();
    QSqlQuery q(libraryDb());
    q.prepare(QStringLiteral("SELECT name,definition FROM dictionaries WHERE term=? ORDER BY name"));
    for (const auto &key : std::as_const(keys)) {
        q.bindValue(0, key);
        QStringList result;
        if (q.exec()) {
            while (q.next())
                result.append(QStringLiteral("〔%1〕\n%2").arg(q.value(0).toString(), q.value(1).toString()));
        }
        if (!result.isEmpty()) return result.join(QStringLiteral("\n\n"));
    }
    for (const auto &key : std::as_const(keys)) {
        if (starterTerms().contains(key)) return uiTr("〔学术常用词〕\n") + starterTerms().value(key);
        const auto result = englishDefinition(key);
        if (!result.isEmpty()) return result;
    }
    return {};
}

QVariantMap LibraryModel::lexiconInfo() const { return dictionaryInfo(); }

QVariantList LibraryModel::localDictionaries() const
{
    QVariantList result;
    QSqlQuery q(libraryDb());
    if (q.exec(QStringLiteral("SELECT name,COUNT(*) FROM dictionaries GROUP BY name ORDER BY name")))
        while (q.next())
            result.append(QVariantMap{{QStringLiteral("name"), q.value(0)}, {QStringLiteral("count"), q.value(1)}});
    const auto lexicon = dictionaryInfo();
    if (const auto count = lexicon.value(QStringLiteral("heads")).toInt(); count > 0) {
        result.append(QVariantMap{{QStringLiteral("name"), uiTr("汉英反查 · ECDICT")},
                                  {QStringLiteral("builtin"), true}, {QStringLiteral("count"), lexicon.value(QStringLiteral("reverse"))}});
        result.append(QVariantMap{{QStringLiteral("name"), uiTr("英汉词典 · ECDICT")},
                                  {QStringLiteral("builtin"), true}, {QStringLiteral("count"), count}});
    }
    result.append(QVariantMap{{QStringLiteral("name"), uiTr("学术常用词")}, {QStringLiteral("builtin"), true},
                              {QStringLiteral("count"), int(starterTerms().size())}});
    return result;
}

bool LibraryModel::removeDictionary(const QString &name)
{
    if (m_busy) return false;
    QSqlQuery q(libraryDb());
    q.prepare(QStringLiteral("DELETE FROM dictionaries WHERE name=?"));
    q.addBindValue(name);
    if (!q.exec() || q.numRowsAffected() <= 0) { emit errorOccurred(uiTr("移除词典失败")); return false; }
    emit studyChanged();
    return true;
}

} // namespace mread
