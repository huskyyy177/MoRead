#include "core/UiText.h"
#include "LocalExtensions.h"
#include "LibraryModel.h"
#include "ReaderEngine.h"
#include "CssLite.h"
#include <QClipboard>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

namespace mread {
using namespace Qt::StringLiterals;
namespace {
constexpr int manifestLimit = 1024 * 1024;
const QMap<QString, QString> &kinds()
{
    static const QMap<QString, QString> kinds{
        {u"copy"_s, u"复制到剪贴板"_s}, {u"export"_s, u"导出 Markdown"_s}, {u"glossary"_s, u"查询本地词表"_s},
        {u"note"_s, u"添加笔记"_s}, {u"underline"_s, u"添加下划线"_s}, {u"highlight"_s, u"添加高亮"_s},
        {u"style"_s, u"切换临时样式"_s}, {u"show"_s, u"显示文本"_s},
        {u"search"_s, u"在本书中搜索"_s}, {u"lookup"_s, u"查询离线词典"_s},
        {u"bookmark"_s, u"添加本页书签"_s}, {u"inspect"_s, u"打开文档检查"_s}
    };
    return kinds;
}
QString extensionRoot()
{
    return LibraryStore::dataDir() + u"/extensions"_s;
}
QString filePath(const QString &id)
{
    return extensionRoot() + u"/ext-"_s + id + u".moread.json"_s;
}
QJsonObject loadManifest(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > manifestLimit) return {};
    return QJsonDocument::fromJson(f.read(manifestLimit)).object();
}
const QJsonObject &bundled()
{
    static const auto defaults = QJsonDocument::fromJson(R"json({
        "schema": "moread/commands-1",
        "id": "moread.study", "name": "研究摘录", "version": "1.0",
        "description": "保留页码和出处，整理文献摘录。",
        "actions": [
            {"label":"带出处复制","type":"copy","template":"“{{selection}}”\n—— {{author}}《{{title}}》，第 {{page}} 页"},
            {"label":"保存 Markdown 摘录","type":"export","template":"# {{title}}\n\n{{author}} · {{chapter}} · 第 {{page}} 页\n\n> {{quote}}\n\n摘录于 {{date}}\n"},
            {"label":"标为待核对","type":"note","color":"pink","template":"待核对 · {{date}}"},
            {"label":"复制本页文献信息","type":"copy","template":"{{author}}. {{title}}. {{publisher}} {{year}}. p. {{page}}. {{doi}}"}
        ]})json").object();
    return defaults;
}
bool requiresSelection(const QJsonObject &action)
{
    const auto kind = action.value(u"type").toString();
    const auto text = action.value(u"template").toString();
    return kind == u"note" || kind == u"underline" || kind == u"highlight" || kind == u"glossary" || kind == u"lookup"
        || text.contains(u"{{selection}}") || text.contains(u"{{quote}}");
}

bool modern(const QJsonObject &obj) { return obj.value(u"schema").toString()==u"moread/commands-2"; }

QStringList permissions(const QJsonObject &plugin)
{
    QSet<QString> used;
    static const QMap<QString,QString> effects{
        {u"copy"_s,u"clipboard.write"_s},{u"export"_s,u"export.write"_s},
        {u"note"_s,u"annotations.write"_s},{u"highlight"_s,u"annotations.write"_s},
        {u"underline"_s,u"annotations.write"_s},{u"style"_s,u"style.apply"_s},
        {u"search"_s,u"reader.search"_s},{u"lookup"_s,u"reader.lookup"_s},
        {u"bookmark"_s,u"reader.bookmark"_s},{u"inspect"_s,u"reader.inspect"_s}
    };
    static const QRegularExpression metadata(uR"(\{\{(?:title|author|publisher|isbn|doi|year|journal|chapter|page|format)\}\})"_s);
    for (const auto &value:plugin.value(u"actions").toArray()) {
        const auto a=value.toObject();
        const auto effect=effects.value(a.value(u"type").toString());
        if (!effect.isEmpty()) used.insert(effect);
        if (requiresSelection(a)) used.insert(u"selection.read"_s);
        if (metadata.match(a.value(u"template").toString()).hasMatch()) used.insert(u"metadata.read"_s);
    }
    auto result=used.values();
    result.sort();
    return result;
}

bool onlyKeys(const QJsonObject &obj,const QStringList &names)
{
    for (auto it=obj.constBegin();it!=obj.constEnd();++it)
        if (!names.contains(it.key())) return false;
    return true;
}

bool cleanName(const QString &value,int limit)
{
    static const QRegularExpression controls(u"[\\x{0000}-\\x{001f}\\x{007f}\\x{202a}-\\x{202e}\\x{2066}-\\x{2069}]"_s);
    return value==value.trimmed() && !value.isEmpty() && value.size()<=limit && !controls.match(value).hasMatch();
}

bool validV2Action(const QJsonObject &action,QSet<QString> &ids)
{
    const auto kind=action.value(u"type").toString();
    const auto id=action.value(u"id").toString();
    static const QRegularExpression validId(u"^[a-z][a-z0-9_-]{0,39}\\z"_s);
    if (!validId.match(id).hasMatch() || ids.contains(id) || !cleanName(action.value(u"label").toString(),64))
        return false;
    ids.insert(id);
    QStringList keys{u"id"_s,u"label"_s,u"type"_s,u"formats"_s,u"layout"_s};
    if (kind==u"copy" || kind==u"show" || kind==u"export" || kind==u"note" || kind==u"search") {
        keys.append(u"template"_s);
        auto pattern=action.value(u"template").toString();
        if (pattern.trimmed().isEmpty() || pattern.contains(QChar::Null) || pattern.size()>8192) return false;
        static const QRegularExpression var(uR"(\{\{(?:title|author|publisher|isbn|doi|year|journal|chapter|page|date|selection|quote|format)\}\})"_s);
        pattern.remove(var);
        if (pattern.contains(u"{{") || pattern.contains(u"}}")) return false;
    }
    if (kind==u"note" || kind==u"highlight" || kind==u"underline") {
        keys.append(u"color"_s);
        const QStringList colors{u"yellow"_s,u"pink"_s,u"green"_s,u"blue"_s};
        if (action.contains(u"color") && !colors.contains(action.value(u"color").toString())) return false;
    }
    if (kind==u"style") keys.append(u"css"_s);
    if (kind==u"glossary") {
        keys.append(u"entries"_s);
        const auto words=action.value(u"entries").toObject();
        if (words.size()>5000) return false;
        for (auto it=words.begin();it!=words.end();++it)
            if (!cleanName(it.key(),128) || it.value().toString().trimmed().isEmpty() || it.value().toString().size()>4096) return false;
    }
    if (!onlyKeys(action,keys)) return false;
    if (action.contains(u"layout")) {
        const auto layout=action.value(u"layout").toString();
        if ((layout!=u"flow" && layout!=u"fixed") || (layout==u"fixed" && kind==u"style")) return false;
    }
    if (action.contains(u"formats")) {
        const auto formats=action.value(u"formats").toArray();
        if (formats.isEmpty() || formats.size()>32) return false;
        QSet<QString> seen;
        static const QRegularExpression format(u"^[A-Z0-9][A-Z0-9.+-]{0,19}\\z"_s);
        for (const auto &f:formats) {
            const auto key=f.toString();
            if (!format.match(key).hasMatch() || seen.contains(key)) return false;
            seen.insert(key);
        }
    }
    return true;
}
}

QString LocalExtensions::expandTemplate(const QString &pattern, const QVariantMap &vars)
{
    static const QRegularExpression names(uR"(\{\{([a-z]+)\}\})"_s);
    auto matches = names.globalMatch(pattern);
    QString value;
    qsizetype start = 0;
    while (matches.hasNext()) {
        const auto m = matches.next();
        value += QStringView(pattern).mid(start, m.capturedStart() - start);
        value += vars.value(m.captured(1)).toString();
        start = m.capturedEnd();
        if (value.size() > 2 * 1024 * 1024) return {};
    }
    value += QStringView(pattern).mid(start);
    return value.size()<=2*1024*1024?value:QString{};
}

LocalExtensions::LocalExtensions(LibraryModel *library) : QObject(library), m_library(library)
{
    refresh();
}

QString LocalExtensions::validate(const QJsonObject &obj)
{
    const bool v2=modern(obj);
    if ((!v2 && obj.value(u"schema").toString() != u"moread/commands-1") ||
        QJsonDocument(obj).toJson(QJsonDocument::Compact).size()>manifestLimit)
        return uiTr("请选择有效的 MoRead 阅读扩展（1 MiB 以内）。");
    static const QRegularExpression validId(u"^[a-z][a-z0-9._-]{1,63}\\z"_s);
    const auto id = obj.value(u"id").toString();
    if (!validId.match(id).hasMatch() || id.startsWith(u"moread.") || id.contains(u"..")) return uiTr("扩展标识无效或使用了保留名称。");
    const auto name = obj.value(u"name").toString().trimmed();
    if (name.isEmpty() || name.size() > 48 || obj.value(u"version").toString().isEmpty()) return uiTr("请提供扩展名称和版本。");
    if (v2) {
        static const QRegularExpression version(uR"(^[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}(?:-[a-zA-Z0-9.-]{1,20})?\z)"_s);
        if (!onlyKeys(obj,{u"schema"_s,u"id"_s,u"name"_s,u"version"_s,u"description"_s,u"author"_s,
                           u"actions"_s,u"permissions"_s,u"enabled"_s}) ||
            !version.match(obj.value(u"version").toString()).hasMatch() ||
            !cleanName(obj.value(u"name").toString(),48) || !cleanName(id,64) ||
            (obj.contains(u"enabled") && !obj.value(u"enabled").isBool()) ||
            (obj.contains(u"description") && !cleanName(obj.value(u"description").toString(),256)) ||
            (obj.contains(u"author") && !cleanName(obj.value(u"author").toString(),100)))
            return uiTr("扩展清单字段或版本不符合 commands-2 规范。");
    }
    const auto actions = obj.value(u"actions").toArray();
    if (actions.isEmpty() || actions.size() > 48) return uiTr("每个扩展需要提供 1 到 48 个操作。");
    QSet<QString> ids;
    for (const auto &v : actions) {
        const auto a = v.toObject();
        const auto kind = a.value(u"type").toString(), label = a.value(u"label").toString().trimmed();
        if (!kinds().contains(kind) || label.isEmpty() || label.size() > 64) return uiTr("扩展含有未知操作或缺少操作名称。");
        if (v2 && !validV2Action(a,ids))
            return uiTr("请检查操作标识、适用格式、模板变量和参数。操作标识必须唯一。");
        if (!v2 && (kind==u"lookup" || kind==u"search" || kind==u"bookmark" || kind==u"inspect"))
            return uiTr("此操作需要 commands-2 清单及相应权限。");
        const auto pattern = a.value(u"template").toString();
        if (pattern.size() > 8192 || ((kind == u"copy" || kind == u"export" || kind == u"show") && pattern.isEmpty()))
            return uiTr("操作模板为空或超过 8192 个字符。");
        const auto css = a.value(u"css").toString();
        if (kind == u"style" && (css.size() > 32768 || CssLite::safeStyleSheet(css).isEmpty()))
            return uiTr("样式没有可用的排版规则。");
        if (kind == u"glossary" && a.value(u"entries").toObject().isEmpty()) return uiTr("术语表没有提供词条。");
    }
    if (v2) {
        QStringList requested;
        for (const auto &key:obj.value(u"permissions").toArray()) requested<<key.toString();
        requested.sort();
        if (!obj.value(u"permissions").isArray() || requested!=permissions(obj))
            return uiTr("声明的权限与实际操作不匹配。需要的权限为 %1").arg(permissions(obj).join(u", "_s));
    }
    return {};
}

QVariantMap LocalExtensions::describe(const QJsonObject &obj)
{
    if (obj.isEmpty()) return {};
    QStringList items;
    for (const auto &entry : obj.value(u"actions").toArray()) {
        const auto cmd = entry.toObject();
        items << cmd.value(u"label").toString() + u" · "_s + translatedLabel(kinds().value(cmd.value(u"type").toString()));
    }
    return {{u"id"_s, obj.value(u"id").toString()}, {u"name"_s, obj.value(u"name").toString()},
            {u"version"_s, obj.value(u"version").toString().left(40)},
            {u"description"_s, obj.value(u"description").toString().left(256)},
            {u"enabled"_s, obj.value(u"enabled").toBool(true)}, {u"items"_s, items},
            {u"schema"_s,obj.value(u"schema").toString()},{u"permissions"_s,permissions(obj)},
            {u"author"_s,obj.value(u"author").toString()},
            {u"builtin"_s, obj.value(u"id") == bundled().value(u"id")}};
}

QVariantList LocalExtensions::installed() const
{
    QVariantList list;
    for (const auto &plugin : m_plugins) list.append(describe(plugin));
    return list;
}

QVariantList LocalExtensions::commands() const
{
    QVariantList list;
    for (const auto &plugin : m_plugins) {
        if (!plugin.value(u"enabled").toBool(true)) continue;
        int n = 0;
        for (const auto &v : plugin.value(u"actions").toArray()) {
            const auto a = v.toObject();
            const auto kind = a.value(u"type").toString();
            const bool version2=modern(plugin);
            const auto id=version2?a.value(u"id").toString():QString::number(n++);
            list.append(QVariantMap{{u"key"_s, plugin.value(u"id").toString() + u'/' + id},
                                    {u"formats"_s,version2?a.value(u"formats").toArray().toVariantList():QVariantList{}},
                                    {u"layout"_s,version2?a.value(u"layout").toString():QString{}},
                                    {u"name"_s, a.value(u"label").toString()}, {u"plugin"_s, plugin.value(u"name").toString()},
                                    {u"kind"_s, kind}, {u"effect"_s, translatedLabel(kinds().value(kind))}, {u"needsText"_s, requiresSelection(a)}});
        }
    }
    return list;
}

QVariantMap LocalExtensions::preview() const
{
    auto info = describe(m_pending);
    if (!info.isEmpty()) info.insert(u"replaces"_s, m_plugins.contains(m_pending.value(u"id").toString()));
    return info;
}

void LocalExtensions::refresh()
{
    m_plugins.clear();
    m_error.clear();
    m_pending = {};
    auto builtin = bundled();
    for (const auto key : {u"name"_s, u"description"_s})
        builtin.insert(key, translatedLabel(builtin.value(key).toString()));
    auto actions = builtin.value(u"actions").toArray();
    for (int i = 0; i < actions.size(); ++i) {
        auto action = actions.at(i).toObject();
        for (const auto key : {u"label"_s, u"template"_s})
            if (action.contains(key)) action.insert(key, translatedLabel(action.value(key).toString()));
        actions[i] = action;
    }
    builtin.insert(u"actions"_s, actions);
    const auto path = extensionRoot();
    builtin.insert(u"enabled"_s, !QFile::exists(path + u"/study.disabled"_s));
    m_plugins.insert(builtin.value(u"id").toString(), builtin);
    const QDir folder(path);
    const auto files = folder.entryInfoList({u"ext-*.moread.json"_s}, QDir::Files | QDir::NoSymLinks);
    for (const auto &file : files) {
        const auto obj = loadManifest(file.absoluteFilePath());
        const auto id = obj.value(u"id").toString();
        if (!validate(obj).isEmpty() || file.fileName() != QFileInfo(filePath(id)).fileName()) {
            m_error = uiTr("跳过无法读取的扩展 ") + file.fileName();
            continue;
        }
        m_plugins.insert(id, obj);
    }
    emit changed();
}

bool LocalExtensions::fail(const QString &error)
{
    m_error = error;
    emit changed();
    return false;
}

bool LocalExtensions::inspect(const QString &url)
{
    const QUrl u(url);
    const auto path = u.isLocalFile() ? u.toLocalFile() : url;
    m_pending = {};
    if (!QDir::isAbsolutePath(path) || !path.endsWith(u".json", Qt::CaseInsensitive))
        return fail(uiTr("请选择本地 JSON 文件。"));
    const auto obj = loadManifest(path);
    const auto problem = validate(obj);
    if (!problem.isEmpty()) return fail(problem);
    m_pending = obj;
    m_error.clear();
    emit changed();
    return true;
}

bool LocalExtensions::write(const QJsonObject &obj, bool update)
{
    if (!QDir().mkpath(extensionRoot())) return fail(uiTr("无法创建扩展目录。"));
    const auto path = filePath(obj.value(u"id").toString());
    if (!update && QFile::exists(path)) return fail(uiTr("相同标识的扩展已存在，请重新预览。"));
    QSaveFile f(path);
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (data.size() > manifestLimit || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        return fail(uiTr("无法保存扩展，请检查目录权限与文件大小。"));
    refresh();
    return true;
}

bool LocalExtensions::install()
{
    if (m_pending.isEmpty()) return false;
    auto obj = m_pending;
    obj.insert(u"enabled"_s, true);
    return write(obj, m_plugins.contains(obj.value(u"id").toString()));
}

void LocalExtensions::discard()
{
    m_pending = {};
    m_error.clear();
    emit changed();
}

bool LocalExtensions::setEnabled(const QString &id, bool enabled)
{
    auto plugin = m_plugins.value(id);
    if (plugin.isEmpty()) return false;
    if (id == bundled().value(u"id").toString()) {
        QFile flag(extensionRoot() + u"/study.disabled"_s);
        if (!QDir().mkpath(extensionRoot()) || (enabled ? (flag.exists() && !flag.remove()) : !flag.open(QIODevice::WriteOnly)))
            return fail(uiTr("未能更新扩展设置。"));
        flag.close();
        refresh();
        return true;
    }
    plugin.insert(u"enabled"_s, enabled);
    return write(plugin, true);
}

bool LocalExtensions::remove(const QString &id)
{
    if (id == bundled().value(u"id").toString() || !m_plugins.contains(id)) return false;
    if (!QFile::remove(filePath(id))) return fail(uiTr("无法移除此扩展。"));
    refresh();
    return true;
}

QVariantMap LocalExtensions::execute(QObject *session, const QString &command)
{
    const auto respond = [](const QString &message, bool done = false) -> QVariantMap {
        return {{u"message"_s, message}, {u"done"_s, done}};
    };
    auto *reader = qobject_cast<ReaderEngine *>(session);
    if (!reader || !reader->hasBook() || reader->pdfPasswordRequired()) return respond(uiTr("请先打开图书。"));
    const auto obj = m_plugins.value(command.section(u'/', 0, 0));
    bool ok = false;
    const auto key=command.section(u'/',1);
    int row=key.toInt(&ok);
    const auto actions = obj.value(u"actions").toArray();
    if (modern(obj)) {
        ok=false;
        for (int i=0;i<actions.size();++i) if (actions.at(i).toObject().value(u"id").toString()==key) {
            row=i;
            ok=true;
            break;
        }
    }
    if (!ok || row < 0 || row >= actions.size() || !obj.value(u"enabled").toBool(false)) return respond(uiTr("此操作已停用。"));
    const auto a = actions.at(row).toObject();
    const auto type = a.value(u"type").toString();
    if (modern(obj)) {
        const auto formats=a.value(u"formats").toArray();
        const auto layout=a.value(u"layout").toString();
        if ((!formats.isEmpty() && !formats.contains(reader->formatLabel().toUpper())) ||
            (!layout.isEmpty() && (layout==u"fixed")!=reader->fixedLayout()))
            return respond(uiTr("该操作不适用于当前格式或排版。"));
    }
    if (reader->isPdf() && requiresSelection(a) && !reader->pdfInfo().value(u"canCopy"_s).toBool())
        return respond(uiTr("此文档不允许扩展读取选区。"));
    const auto selection = reader->hasSelection() && !reader->selectedIsImage() ? reader->selectedText().trimmed() : QString();
    if (requiresSelection(a) && selection.isEmpty()) return respond(uiTr("请在正文中选择文字后再使用此操作。"));
    if (type==u"bookmark") {
        if (reader->isCurrentPageBookmarked()) return respond(uiTr("本页已有书签。"));
        if (!reader->toggleBookmark()) return respond(uiTr("未能添加书签。"));
        return respond(uiTr("已添加书签"),true);
    }
    if (type==u"inspect") return {{u"done"_s,true},{u"intent"_s,u"inspect"_s}};
    if (type==u"lookup") {
        if (selection.size()>128) return respond(uiTr("请选取不超过 128 字的词语。"));
        reader->lookupOffline(selection);
        return respond({},true);
    }
    if (type == u"style") {
        if (reader->fixedLayout()) return respond(uiTr("样式只用于可重排的图书。"));
        reader->toggleExtensionStyle(command, a.value(u"css").toString());
        return respond(reader->extensionStyle().isEmpty() ? uiTr("已移除临时样式") : uiTr("已应用临时样式，再执行一次可还原"), true);
    }
    if (type == u"glossary") {
        const auto entries = a.value(u"entries").toObject();
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (it.key().compare(selection, Qt::CaseInsensitive) == 0) return respond(it.key() + u"\n\n"_s + it.value().toString());
        return respond(uiTr("这个扩展未收录所选词语。"));
    }
    const auto pattern = a.value(u"template").toString();
    QVariantMap fields = m_library->getBook(reader->bookId());
    if (pattern.contains(u"{{year}}") || pattern.contains(u"{{doi}}") || pattern.contains(u"{{journal}}")) {
        const auto info = LibraryStore::readingSnapshot(reader->bookId()).value(u"citation").toObject().toVariantMap();
        for (auto it = info.cbegin(); it != info.cend(); ++it) fields.insert(it.key(), it.value());
    }
    QVariantMap vars{
        {u"format"_s, reader->formatLabel()},
        {u"selection"_s, selection}, {u"quote"_s, QString(selection).replace(u"\n"_s, u"\n> "_s)},
        {u"page"_s, reader->selectionPage() + 1}, {u"chapter"_s, reader->selectionChapterTitle()},
        {u"date"_s, QDate::currentDate().toString(Qt::ISODate)}
    };
    for (const auto &key : {u"title"_s,u"author"_s,u"isbn"_s,u"publisher"_s,u"doi"_s,u"year"_s,u"journal"_s})
        vars.insert(key, fields.value(key));
    const auto text = expandTemplate(pattern, vars);
    if (!pattern.isEmpty() && text.isEmpty()) return respond(uiTr("模板结果为空或过长。"));
    if (type==u"search") {
        const auto query=text.simplified();
        if (query.isEmpty() || query.size()>512) return respond(uiTr("请提供 1 到 512 字的检索词。"));
        return {{u"done"_s,true},{u"intent"_s,u"search"_s},{u"query"_s,query}};
    }
    if (type == u"show") return respond(text);
    if (type == u"copy") {
        auto *clipboard = QGuiApplication::clipboard();
        if (!clipboard) return respond(uiTr("系统剪贴板不可用。"));
        clipboard->setText(text);
        return respond(uiTr("已复制到剪贴板"), true);
    }
    if (type == u"export") {
        const auto path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), reader->title().left(48) + uiTr("-摘录.md"));
        QSaveFile file(path);
        const auto data = text.toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) return respond(uiTr("无法写入导出目录。"));
        emit m_library->fileCreated(uiTr("已导出摘录"), path);
        return respond({}, true);
    }
    if (type == u"note" || type == u"underline" || type == u"highlight") {
        QString color = a.value(u"color").toString();
        if (color != u"green" && color != u"blue" && color != u"pink") color = u"yellow"_s;
        if (reader->addAnnotationFromSelection(type, color, text).isEmpty()) return respond(uiTr("标注未保存。"));
        return respond(uiTr("已保存标注"), true);
    }
    return respond(uiTr("不支持此扩展操作。"));
}
} // namespace mread
