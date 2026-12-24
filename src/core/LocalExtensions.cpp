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
        {u"style"_s, u"切换临时样式"_s}, {u"show"_s, u"显示文本"_s}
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
    return kind == u"note" || kind == u"underline" || kind == u"highlight" || kind == u"glossary"
        || text.contains(u"{{selection}}") || text.contains(u"{{quote}}");
}
QString expand(const QString &pattern, const QVariantMap &vars)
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
    return value;
}
}

LocalExtensions::LocalExtensions(LibraryModel *library) : QObject(library), m_library(library)
{
    refresh();
}

QString LocalExtensions::validate(const QJsonObject &obj)
{
    if (obj.value(u"schema").toString() != u"moread/commands-1") return u"请选择有效的 MoRead 阅读扩展（1 MiB 以内）。"_s;
    static const QRegularExpression validId(u"^[a-z][a-z0-9._-]{1,63}$"_s);
    const auto id = obj.value(u"id").toString();
    if (!validId.match(id).hasMatch() || id.startsWith(u"moread.") || id.contains(u"..")) return u"扩展标识无效或使用了保留名称。"_s;
    const auto name = obj.value(u"name").toString().trimmed();
    if (name.isEmpty() || name.size() > 48 || obj.value(u"version").toString().isEmpty()) return u"请提供扩展名称和版本。"_s;
    const auto actions = obj.value(u"actions").toArray();
    if (actions.isEmpty() || actions.size() > 48) return u"每个扩展需要提供 1 到 48 个操作。"_s;
    for (const auto &v : actions) {
        const auto a = v.toObject();
        const auto kind = a.value(u"type").toString(), label = a.value(u"label").toString().trimmed();
        if (!kinds().contains(kind) || label.isEmpty() || label.size() > 64) return u"扩展含有未知操作或缺少操作名称。"_s;
        const auto pattern = a.value(u"template").toString();
        if (pattern.size() > 8192 || ((kind == u"copy" || kind == u"export" || kind == u"show") && pattern.isEmpty()))
            return u"操作模板为空或超过 8192 个字符。"_s;
        const auto css = a.value(u"css").toString();
        if (kind == u"style" && (css.size() > 32768 || CssLite::safeStyleSheet(css).isEmpty()))
            return u"样式没有可用的排版规则。"_s;
        if (kind == u"glossary" && a.value(u"entries").toObject().isEmpty()) return u"术语表没有提供词条。"_s;
    }
    return {};
}

QVariantMap LocalExtensions::describe(const QJsonObject &obj)
{
    if (obj.isEmpty()) return {};
    QStringList items;
    for (const auto &entry : obj.value(u"actions").toArray()) {
        const auto cmd = entry.toObject();
        items << cmd.value(u"label").toString() + u" · "_s + kinds().value(cmd.value(u"type").toString());
    }
    return {{u"id"_s, obj.value(u"id").toString()}, {u"name"_s, obj.value(u"name").toString()},
            {u"version"_s, obj.value(u"version").toString().left(40)},
            {u"description"_s, obj.value(u"description").toString().left(256)},
            {u"enabled"_s, obj.value(u"enabled").toBool(true)}, {u"items"_s, items},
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
            list.append(QVariantMap{{u"key"_s, plugin.value(u"id").toString() + u'/' + QString::number(n++)},
                                    {u"name"_s, a.value(u"label").toString()}, {u"plugin"_s, plugin.value(u"name").toString()},
                                    {u"kind"_s, kind}, {u"effect"_s, kinds().value(kind)}, {u"needsText"_s, requiresSelection(a)}});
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
    const auto path = extensionRoot();
    builtin.insert(u"enabled"_s, !QFile::exists(path + u"/study.disabled"_s));
    m_plugins.insert(builtin.value(u"id").toString(), builtin);
    const QDir folder(path);
    const auto files = folder.entryInfoList({u"ext-*.moread.json"_s}, QDir::Files | QDir::NoSymLinks);
    for (const auto &file : files) {
        const auto obj = loadManifest(file.absoluteFilePath());
        const auto id = obj.value(u"id").toString();
        if (!validate(obj).isEmpty() || file.fileName() != QFileInfo(filePath(id)).fileName()) {
            m_error = u"跳过无法读取的扩展 "_s + file.fileName();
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
        return fail(u"请选择本地 JSON 文件。"_s);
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
    if (!QDir().mkpath(extensionRoot())) return fail(u"无法创建扩展目录。"_s);
    const auto path = filePath(obj.value(u"id").toString());
    if (!update && QFile::exists(path)) return fail(u"相同标识的扩展已存在，请重新预览。"_s);
    QSaveFile f(path);
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (data.size() > manifestLimit || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        return fail(u"无法保存扩展，请检查目录权限与文件大小。"_s);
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
            return fail(u"未能更新扩展设置。"_s);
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
    if (!QFile::remove(filePath(id))) return fail(u"无法移除此扩展。"_s);
    refresh();
    return true;
}

QVariantMap LocalExtensions::execute(QObject *session, const QString &command)
{
    const auto respond = [](const QString &message, bool done = false) -> QVariantMap {
        return {{u"message"_s, message}, {u"done"_s, done}};
    };
    auto *reader = qobject_cast<ReaderEngine *>(session);
    if (!reader || !reader->hasBook() || reader->pdfPasswordRequired()) return respond(u"请先打开图书。"_s);
    const auto obj = m_plugins.value(command.section(u'/', 0, 0));
    bool ok = false;
    const int row = command.section(u'/', 1).toInt(&ok);
    const auto actions = obj.value(u"actions").toArray();
    if (!ok || row < 0 || row >= actions.size() || !obj.value(u"enabled").toBool(false)) return respond(u"此操作已停用。"_s);
    const auto a = actions.at(row).toObject();
    const auto type = a.value(u"type").toString();
    const auto selection = reader->hasSelection() && !reader->selectedIsImage() ? reader->selectedText().trimmed() : QString();
    if (requiresSelection(a) && selection.isEmpty()) return respond(u"请在正文中选择文字后再使用此操作。"_s);
    if (type == u"style") {
        if (reader->fixedLayout()) return respond(u"样式只用于可重排的图书。"_s);
        reader->toggleExtensionStyle(command, a.value(u"css").toString());
        return respond(reader->extensionStyle().isEmpty() ? u"已移除临时样式"_s : u"已应用临时样式，再执行一次可还原"_s, true);
    }
    if (type == u"glossary") {
        const auto entries = a.value(u"entries").toObject();
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (it.key().compare(selection, Qt::CaseInsensitive) == 0) return respond(it.key() + u"\n\n"_s + it.value().toString());
        return respond(u"这个扩展未收录所选词语。"_s);
    }
    const auto pattern = a.value(u"template").toString();
    QVariantMap fields = m_library->getBook(reader->bookId());
    if (pattern.contains(u"{{year}}") || pattern.contains(u"{{doi}}") || pattern.contains(u"{{journal}}")) {
        const auto info = LibraryStore::readingSnapshot(reader->bookId()).value(u"citation").toObject().toVariantMap();
        for (auto it = info.cbegin(); it != info.cend(); ++it) fields.insert(it.key(), it.value());
    }
    QVariantMap vars{
        {u"selection"_s, selection}, {u"quote"_s, QString(selection).replace(u"\n"_s, u"\n> "_s)},
        {u"page"_s, reader->selectionPage() + 1}, {u"chapter"_s, reader->selectionChapterTitle()},
        {u"date"_s, QDate::currentDate().toString(Qt::ISODate)}
    };
    for (const auto &key : {u"title"_s,u"author"_s,u"isbn"_s,u"publisher"_s,u"doi"_s,u"year"_s,u"journal"_s})
        vars.insert(key, fields.value(key));
    const auto text = expand(pattern, vars);
    if (!pattern.isEmpty() && text.isEmpty()) return respond(u"模板结果为空或过长。"_s);
    if (type == u"show") return respond(text);
    if (type == u"copy") {
        auto *clipboard = QGuiApplication::clipboard();
        if (!clipboard) return respond(u"系统剪贴板不可用。"_s);
        clipboard->setText(text);
        return respond(u"已复制到剪贴板"_s, true);
    }
    if (type == u"export") {
        const auto path = LibraryStore::uniqueFilePath(LibraryStore::exportDir(), reader->title().left(48) + u"-摘录.md"_s);
        QSaveFile file(path);
        const auto data = text.toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) return respond(u"无法写入导出目录。"_s);
        emit m_library->fileCreated(u"已导出摘录"_s, path);
        return respond({}, true);
    }
    if (type == u"note" || type == u"underline" || type == u"highlight") {
        QString color = a.value(u"color").toString();
        if (color != u"green" && color != u"blue" && color != u"pink") color = u"yellow"_s;
        if (reader->addAnnotationFromSelection(type, color, text).isEmpty()) return respond(u"标注未保存。"_s);
        return respond(u"已保存标注"_s, true);
    }
    return respond(u"不支持此扩展操作。"_s);
}
} // namespace mread
