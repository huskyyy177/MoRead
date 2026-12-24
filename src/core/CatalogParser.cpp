#include "CatalogClient.h"
#include "BookData.h"
#include "HtmlConverter.h"
#include "TextUtils.h"

#include <QDomDocument>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace mread {
namespace {
QString fileType(const QUrl &url, QString mime)
{
    mime = mime.section(QLatin1Char(';'), 0, 0).trimmed().toLower();
    const auto suffix = QFileInfo(url.path()).suffix().toLower();
    if (formatFromExtension(suffix) != BookFormat::Unknown) return suffix;
    static const QMap<QString, QString> types{
        {QStringLiteral("application/pdf"), QStringLiteral("pdf")},
        {QStringLiteral("application/epub+zip"), QStringLiteral("epub")},
        {QStringLiteral("application/x-mobipocket-ebook"), QStringLiteral("mobi")},
        {QStringLiteral("application/vnd.amazon.ebook"), QStringLiteral("azw3")},
        {QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document"), QStringLiteral("docx")},
        {QStringLiteral("text/plain"), QStringLiteral("txt")},
        {QStringLiteral("text/markdown"), QStringLiteral("md")},
        {QStringLiteral("application/vnd.comicbook+zip"), QStringLiteral("cbz")},
        {QStringLiteral("application/vnd.comicbook-rar"), QStringLiteral("cbr")},
        {QStringLiteral("application/oxps"), QStringLiteral("oxps")},
        {QStringLiteral("image/vnd.djvu"), QStringLiteral("djvu")}
    };
    return types.value(mime);
}
QString languageText(QJsonValue v)
{
    if (v.isString()) return v.toString();
    if (v.isArray()) {
        QStringList result;
        for (const auto &part : v.toArray()) result.append(languageText(part));
        return result.join(QStringLiteral(" / "));
    }
    const auto obj = v.toObject();
    for (const auto key : {"name","zh-CN","zh","en"})
        if (obj.contains(QString::fromLatin1(key))) return languageText(obj.value(QString::fromLatin1(key)));
    return obj.isEmpty() ? QString() : obj.constBegin().value().toString();
}
QDomElement child(const QDomElement &parent, const QString &name)
{
    for (auto node = parent.firstChildElement(); !node.isNull(); node = node.nextSiblingElement())
        if (localTagName(node.tagName()).toLower() == name) return node;
    return {};
}
}

QVariantList CatalogClient::parseCatalog(const QByteArray &body, const QUrl &base, bool dav, QString *error)
{
    error->clear();
    QVariantList list;
    auto add = [&](QString title, QString detail, QString href, const QString &mime, const QString &rel, bool folder) {
        if (list.size() >= 5000 || href.isEmpty()) return;
        const bool search = rel == QStringLiteral("search") && (href.contains(QStringLiteral("{searchTerms}"))
                      || href.contains(QStringLiteral("{?query}")) || href.contains(QStringLiteral("{?searchTerms}")));
        if (search) {
            href.replace(QStringLiteral("{?query}"), QStringLiteral("?query=MOREAD_SEARCH"));
            href.replace(QStringLiteral("{?searchTerms}"), QStringLiteral("?searchTerms=MOREAD_SEARCH"));
            href.replace(QStringLiteral("{searchTerms}"), QStringLiteral("MOREAD_SEARCH"));
        } else if (href.contains(QLatin1Char('{'))) return;
        const auto url = base.resolved(QUrl(href));
        if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
            || (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http"))) return;
        const auto ext = fileType(url, mime);
        const bool acquisition = rel.contains(QStringLiteral("opds-spec.org/acquisition")) || rel == QStringLiteral("download");
        const bool next = rel == QStringLiteral("next");
        const bool navigation = folder || next || rel == QStringLiteral("up")
            || (rel != QStringLiteral("self") && (mime.contains(QStringLiteral("atom+xml")) || mime.contains(QStringLiteral("opds+json"))));
        if (!search && !(acquisition && !ext.isEmpty()) && !navigation) return;
        if (next) title = QStringLiteral("下一页");
        if (rel == QStringLiteral("up")) title = QStringLiteral("上级目录");
        if (search) title = QStringLiteral("在此目录检索");
        if (title.isEmpty()) title = url.fileName();
        if (title.isEmpty()) title = url.host();
        const auto action = search ? QStringLiteral("search") : acquisition && !ext.isEmpty()
                              ? QStringLiteral("download") : QStringLiteral("browse");
        list.append(QVariantMap{{QStringLiteral("title"), title.simplified().left(256)},
                                {QStringLiteral("detail"), detail.simplified().left(512)},
                                {QStringLiteral("href"), url.toString(QUrl::FullyEncoded)},
                                {QStringLiteral("origin"), url.host()},
                                {QStringLiteral("format"), ext},
                                {QStringLiteral("action"), action}});
    };
    if (body.trimmed().startsWith('{') && !dav) {
        const auto root = QJsonDocument::fromJson(body).object();
        if (root.isEmpty()) { *error = QStringLiteral("无法解析 OPDS 2 目录"); return {}; }
        const auto link = [&](const QJsonObject &obj, QString title, QString author, bool navigation) {
            const auto v = obj.value(QStringLiteral("rel"));
            QString rel = v.toString();
            if (v.isArray()) {
                for (const auto &key : v.toArray())
                    if (key.toString().contains(QStringLiteral("acquisition")) || key.toString() == QStringLiteral("next")
                        || key.toString() == QStringLiteral("search")) { rel = key.toString(); break; }
            }
            if (title.isEmpty()) title = languageText(obj.value(QStringLiteral("title")));
            add(title, author, obj.value(QStringLiteral("href")).toString(), obj.value(QStringLiteral("type")).toString(), rel, navigation);
        };
        auto sections = root.value(QStringLiteral("groups")).toArray();
        sections.prepend(root);
        for (const auto &item : sections) {
            const auto section = item.toObject();
            for (const auto &entry : section.value(QStringLiteral("navigation")).toArray()) link(entry.toObject(), {}, {}, true);
            for (const auto &entry : section.value(QStringLiteral("publications")).toArray()) {
                const auto p = entry.toObject(), meta = p.value(QStringLiteral("metadata")).toObject();
                for (const auto &v : p.value(QStringLiteral("links")).toArray())
                    link(v.toObject(), languageText(meta.value(QStringLiteral("title"))), languageText(meta.value(QStringLiteral("author"))), false);
            }
            for (const auto &entry : section.value(QStringLiteral("links")).toArray()) link(entry.toObject(), {}, {}, false);
        }
    } else {
        QDomDocument doc;
        if (body.contains("<!DOCTYPE") || !doc.setContent(body)) {
            *error = QStringLiteral("服务器未返回可读的目录文档");
            return {};
        }
        const auto root = doc.documentElement();
        const auto rootName = localTagName(root.tagName()).toLower();
        if (rootName != (dav ? QStringLiteral("multistatus") : QStringLiteral("feed"))) {
            *error = dav ? QStringLiteral("请输入 WebDAV 文件夹地址") : QStringLiteral("请输入 OPDS 目录地址");
            return {};
        }
        for (auto e = root.firstChildElement(); !e.isNull(); e = e.nextSiblingElement()) {
            const auto tag = localTagName(e.tagName()).toLower();
            if (dav && tag == QStringLiteral("response")) {
                const auto href = child(e, QStringLiteral("href")).text().trimmed();
                const auto url = base.resolved(QUrl(href));
                if (url.adjusted(QUrl::StripTrailingSlash) == base.adjusted(QUrl::StripTrailingSlash)) continue;
                const auto props = child(child(e, QStringLiteral("propstat")), QStringLiteral("prop"));
                const auto folder = !child(child(props, QStringLiteral("resourcetype")), QStringLiteral("collection")).isNull();
                auto title = child(props, QStringLiteral("displayname")).text();
                if (title.isEmpty()) title = url.adjusted(QUrl::StripTrailingSlash).fileName();
                if (title.endsWith(QStringLiteral(".moread.json"), Qt::CaseInsensitive)) continue;
                const auto length = child(props, QStringLiteral("getcontentlength")).text().toLongLong();
                add(title, length > 0 ? formatBytes(length) : QString(), href, child(props, QStringLiteral("getcontenttype")).text(),
                    folder ? QString() : QStringLiteral("download"), folder);
            } else if (!dav && (tag == QStringLiteral("entry") || tag == QStringLiteral("link"))) {
                const auto title = child(e, QStringLiteral("title")).text();
                const auto author = child(child(e, QStringLiteral("author")), QStringLiteral("name")).text();
                for (auto link = tag == QStringLiteral("link") ? e : e.firstChildElement(); !link.isNull();
                     link = tag == QStringLiteral("link") ? QDomElement() : link.nextSiblingElement()) {
                    if (localTagName(link.tagName()).toLower() != QStringLiteral("link")) continue;
                    add(title.isEmpty() ? link.attribute(QStringLiteral("title")) : title, author, link.attribute(QStringLiteral("href")),
                        link.attribute(QStringLiteral("type")), link.attribute(QStringLiteral("rel")), false);
                }
            }
        }
    }
    return list;
}
} // namespace mread
