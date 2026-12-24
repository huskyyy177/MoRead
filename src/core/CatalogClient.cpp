#include "CatalogClient.h"
#include "BookData.h"
#include "LibraryModel.h"
#include "TextUtils.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>
#include <algorithm>

namespace mread {
namespace {
bool sameOrigin(const QUrl &a, const QUrl &b)
{
    return a.scheme() == b.scheme() && a.host() == b.host()
        && a.port(a.scheme() == QStringLiteral("https") ? 443 : 80) == b.port(b.scheme() == QStringLiteral("https") ? 443 : 80);
}
bool validAddress(const QUrl &address)
{
    return address.isValid() && !address.host().isEmpty() && address.userInfo().isEmpty()
        && (address.scheme() == QStringLiteral("https") || address.scheme() == QStringLiteral("http"));
}
QUrl fileAt(QUrl folder, const QString &name)
{
    QString path = folder.path();
    if (!path.endsWith(QLatin1Char('/'))) path += QLatin1Char('/');
    folder.setPath(path + name);
    return folder;
}
QString recordName(const QJsonObject &book)
{
    const auto title = LibraryStore::safeFileName(book.value(QStringLiteral("title")).toString());
    return title + QLatin1Char('.') + book.value(QStringLiteral("format")).toString() + QStringLiteral(".moread.json");
}
}

CatalogClient::CatalogClient(LibraryModel *library) : QObject(library), m_library(library)
{
    connect(library, &LibraryModel::importFinished, this, [this](const QVariantMap &) {
        if (!m_importing) return;
        m_importing = false;
        m_download.reset();
        emit changed();
    });
}

CatalogClient::~CatalogClient()
{
    if (m_reply) { m_reply->disconnect(this); m_reply->abort(); }
}

bool CatalogClient::busy() const { return bool(m_reply) || m_importing; }

void CatalogClient::message(const QString &text)
{
    m_status = text;
    emit changed();
}

QStringList CatalogClient::sources() const
{
    return QSettings().value(QStringLiteral("catalog/endpoints")).toStringList();
}

void CatalogClient::remember(const QString &address, bool keep)
{
    const QUrl url(address.trimmed());
    if (!validAddress(url) || url.hasQuery() || url.hasFragment()) {
        message(QStringLiteral("仅能收藏不含凭据、参数和片段的 HTTP 或 HTTPS 地址"));
        return;
    }
    auto list = sources();
    list.removeAll(url.toString());
    if (keep) list.prepend(url.toString());
    QSettings().setValue(QStringLiteral("catalog/endpoints"), list.mid(0, 40));
    message(keep ? QStringLiteral("已保存地址") : QStringLiteral("已移除地址"));
}

void CatalogClient::clearReview()
{
    m_id.clear();
    m_syncUrl = QUrl();
    m_review.clear();
    m_etag.clear();
    m_remote = {};
    m_local = {};
}

void CatalogClient::cancel()
{
    if (!m_reply) return;
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply.clear();
    m_output.reset();
    if (!m_importing) m_download.reset();
    message(QStringLiteral("已取消请求"));
}

void CatalogClient::reset()
{
    cancel();
    clearReview();
    m_auth.fill(0);
    m_auth.clear();
    m_manager.clearAccessCache();
    m_history.clear();
    m_url = QUrl();
    m_origin = QUrl();
    m_items.clear();
    message({});
}

bool CatalogClient::configure(const QString &address, const QString &user, const QString &password, bool dav)
{
    if (busy() || m_library->busy()) return false;
    reset();
    const QUrl url(address.trimmed());
    if (!validAddress(url)) {
        message(QStringLiteral("请输入完整的 HTTP 或 HTTPS 地址，账号请单独填写"));
        return false;
    }
    const bool local = url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("127.0.0.1")
                       || url.host() == QStringLiteral("::1");
    if ((dav || !user.isEmpty() || !password.isEmpty()) && url.scheme() != QStringLiteral("https") && !local) {
        message(QStringLiteral("WebDAV 和账号登录需使用 HTTPS（本机回环地址除外）"));
        return false;
    }
    if (user.contains(QLatin1Char(':')) || (user.isEmpty() && !password.isEmpty())) {
        message(QStringLiteral("请填写有效账号，账号中不能有冒号"));
        return false;
    }
    if (!user.isEmpty()) m_auth = "Basic " + (user.toUtf8() + ':' + password.toUtf8()).toBase64();
    m_origin = url;
    m_webdav = dav;
    return true;
}

void CatalogClient::request(const QByteArray &verb, const QUrl &url, const QByteArray &data, Handler done,
                            const QString &uploadFile, bool download, int redirects)
{
    if (busy() || !validAddress(url) || (m_origin.scheme() == QStringLiteral("https") && url.scheme() != m_origin.scheme())
        || (m_webdav && !sameOrigin(m_origin, url))) {
        if (download && !busy()) { m_output.reset(); m_download.reset(); }
        message(QStringLiteral("地址无效、跨站 WebDAV 或连接降级，已停止请求"));
        return;
    }
    QNetworkRequest req(url);
    req.setTransferTimeout(30000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setRawHeader("User-Agent", "MoRead/1.2");
    if (!m_auth.isEmpty() && sameOrigin(m_origin, url)) req.setRawHeader("Authorization", m_auth);
    if (verb == "PROPFIND") {
        req.setRawHeader("Depth", "1");
        req.setRawHeader("Content-Type","application/xml; charset=utf-8");
    } else if (verb == "PUT") {
        req.setRawHeader("Content-Type", uploadFile.isEmpty() ? "application/json; charset=utf-8" : "application/octet-stream");
        if (m_etag.isEmpty()) req.setRawHeader("If-None-Match", "*");
        else req.setRawHeader("If-Match", m_etag);
    } else if (!download) {
        req.setRawHeader("Accept", "application/opds+json, application/atom+xml, application/json, application/xml");
    }
    QNetworkReply *reply;
    if (!uploadFile.isEmpty()) {
        auto source = std::make_unique<QFile>(uploadFile);
        if (!source->open(QIODevice::ReadOnly)) { message(QStringLiteral("无法打开本地图书")); return; }
        reply = m_manager.put(req, source.get());
        source.release()->setParent(reply);
    } else if (verb == "PUT") reply = m_manager.put(req, data);
    else if (verb == "GET") reply = m_manager.get(req);
    else reply = m_manager.sendCustomRequest(req, verb, data);
    m_reply = reply;
    auto buffer = std::make_shared<QByteArray>();
    auto failure = std::make_shared<QString>();
    const auto consume = [this, reply, buffer, failure, download] {
        if (reply != m_reply || !failure->isEmpty() || !reply->isOpen()) return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto block = reply->readAll();
        if (status < 200 || status >= 300) return;
        if (download) {
            if (!m_output || m_output->pos() + block.size() > 2LL * 1024 * 1024 * 1024)
                *failure = QStringLiteral("下载超过 2 GB 上限");
            else if (m_output->write(block) != block.size())
                *failure = QStringLiteral("临时目录空间不足或不可写");
        } else if (buffer->size() + block.size() > 24 * 1024 * 1024) *failure = QStringLiteral("目录或阅读记录超过 24 MiB 上限");
        else *buffer += block;
        if (!failure->isEmpty() && !reply->isFinished()) reply->abort();
    };
    reply->setReadBufferSize(512 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, consume);
    auto progress = [this, verb](qint64 current, qint64 total) {
        if (current < 1) return;
        message((verb == "PUT" ? QStringLiteral("已上传 ") : QStringLiteral("已接收 ")) + formatBytes(current)
                + (total > 0 ? QStringLiteral(" / ") + formatBytes(total) : QString()));
    };
    if (download) connect(reply, &QNetworkReply::downloadProgress, this, progress);
    else if (!uploadFile.isEmpty()) connect(reply, &QNetworkReply::uploadProgress, this, progress);
    connect(reply, &QNetworkReply::finished, this, [this, reply, consume, failure, done, buffer, download, verb, url, redirects] {
        reply->deleteLater();
        if (m_reply != reply) return;
        consume();
        m_reply.clear();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (verb == "GET" && status >= 300 && status < 400 && m_syncUrl.isEmpty() && !redirect.isEmpty() && redirects < 5) {
            const auto next = url.resolved(redirect);
            if (sameOrigin(next, url) && validAddress(next)) {
                request("GET", next, {}, done, {}, download, redirects + 1);
                return;
            }
        }
        const bool absent = status == 404 && verb == "GET" && !m_syncUrl.isEmpty() && !download;
        if (!failure->isEmpty() || (!absent && (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300))) {
            m_output.reset();
            m_download.reset();
            if (!failure->isEmpty()) message(*failure);
            else if (status == 412) { clearReview(); message(QStringLiteral("远端文件已存在或已更改，未覆盖。请重新读取。")); }
            else if (status == 401 || status == 403) message(QStringLiteral("服务器拒绝访问，请检查账号、授权与目录权限"));
            else if (!redirect.isEmpty()) message(QStringLiteral("服务器返回重定向，请输入目标服务器的完整地址"));
            else message(QStringLiteral("请求失败 %1 · %2").arg(status).arg(reply->errorString()));
            return;
        }
        if (download && m_output) {
            const auto mime = reply->header(QNetworkRequest::ContentTypeHeader).toString().section(QLatin1Char(';'), 0, 0).trimmed().toLower();
            const bool html = mime == QStringLiteral("text/html") || mime == QStringLiteral("application/xhtml+xml");
            if ((html && formatFromExtension(QFileInfo(m_output->fileName()).suffix()) != BookFormat::Html)
                || mime == QStringLiteral("application/json") || mime == QStringLiteral("application/problem+json")) {
                m_output.reset();
                m_download.reset();
                message(QStringLiteral("服务器返回了网页或接口信息，请检查登录和下载权限"));
                return;
            }
        }
        if (download && (!m_output || m_output->pos() < 1 || !m_output->commit())) {
            m_output.reset();
            m_download.reset();
            message(QStringLiteral("服务器返回空文件或下载未能保存"));
            return;
        }
        m_output.reset();
        done(*buffer, status, reply->rawHeader("ETag"), reply->url());
        emit changed();
    });
    message(verb == "PUT" ? QStringLiteral("正在上传…") : QStringLiteral("正在连接…"));
}

void CatalogClient::browse(const QString &address, const QString &user, const QString &password, bool dav)
{
    if (!configure(address, user, password, dav)) return;
    if (dav && !m_origin.path().endsWith(QLatin1Char('/'))) m_origin.setPath(m_origin.path() + QLatin1Char('/'));
    browseUrl(m_origin, false);
}

void CatalogClient::browseUrl(const QUrl &url, bool push)
{
    const QByteArray propfind = R"(<?xml version="1.0" encoding="utf-8"?><d:propfind xmlns:d="DAV:"><d:prop><d:resourcetype/><d:displayname/><d:getcontenttype/><d:getcontentlength/></d:prop></d:propfind>)";
    request(m_webdav ? "PROPFIND" : "GET", url, m_webdav ? propfind : QByteArray(),
            [this, push](const QByteArray &data, int, const QByteArray &, const QUrl &url) {
        QString error;
        auto found = parseCatalog(data, url, m_webdav, &error);
        if (!error.isEmpty()) { message(error); return; }
        if (push && !m_url.isEmpty()) m_history.append(m_url);
        else if (!push && !m_history.isEmpty() && m_history.last() == url) m_history.removeLast();
        m_url = url;
        m_items = found;
        message(m_items.isEmpty() ? QStringLiteral("此目录没有可导入的图书或子目录")
                                  : QStringLiteral("%1 个可用条目").arg(m_items.size()));
    });
}

void CatalogClient::goBack()
{
    if (!busy() && !m_history.isEmpty()) browseUrl(m_history.last(), false);
}

void CatalogClient::visit(int row, const QString &term)
{
    if (busy() || m_library->busy() || row < 0 || row >= m_items.size()) return;
    const auto entry = m_items.at(row).toMap();
    auto href = entry.value(QStringLiteral("href")).toString();
    const auto action = entry.value(QStringLiteral("action")).toString();
    if (action == QStringLiteral("search")) {
        if (term.trimmed().isEmpty()) { message(QStringLiteral("请输入检索词")); return; }
        href.replace(QStringLiteral("MOREAD_SEARCH"), QString::fromLatin1(QUrl::toPercentEncoding(term.trimmed())));
    }
    const QUrl url(href);
    if (!validAddress(url)) return;
    if (action != QStringLiteral("download")) { browseUrl(url, true); return; }
    const auto ext = entry.value(QStringLiteral("format")).toString();
    if (formatFromExtension(ext) == BookFormat::Unknown) return;
    auto title = LibraryStore::safeFileName(entry.value(QStringLiteral("title")).toString());
    if (!title.endsWith(QLatin1Char('.') + ext, Qt::CaseInsensitive)) title += QLatin1Char('.') + ext;
    m_download = std::make_unique<QTemporaryDir>();
    if (!m_download->isValid()) { message(QStringLiteral("无法创建图书下载目录")); return; }
    const QString file = m_download->filePath(title);
    m_output = std::make_unique<QSaveFile>(file);
    if (!m_output->open(QIODevice::WriteOnly)) { m_output.reset(); message(QStringLiteral("无法创建图书文件")); return; }
    request("GET", url, {}, [this, file](const QByteArray &, int, const QByteArray &, const QUrl &) {
        m_importing = true;
        if (!m_library->startImport({QUrl::fromLocalFile(file)}, false, false)) {
            m_importing = false;
            m_download.reset();
            message(QStringLiteral("未能启动图书导入"));
            return;
        }
        emit importing();
    }, {}, true);
}

void CatalogClient::uploadBook(const QString &id, const QString &folder, const QString &user, const QString &password)
{
    if (!configure(folder, user, password, true)) return;
    const auto book = m_library->getBook(id);
    const auto path = book.value(QStringLiteral("filePath")).toString();
    if (!QFileInfo(path).isFile()) { message(QStringLiteral("图书文件不存在")); return; }
    const auto name = LibraryStore::safeFileName(book.value(QStringLiteral("title")).toString()) + QLatin1Char('.') + QFileInfo(path).suffix();
    request("PUT", fileAt(m_origin, name), {}, [this](const QByteArray &, int, const QByteArray &, const QUrl &) {
        message(QStringLiteral("已上传图书文件"));
    }, path);
}

QJsonObject CatalogClient::combine(const QJsonObject &local, const QJsonObject &remote, const QString &progress, QString *error)
{
    error->clear();
    QJsonObject result = local;
    if (remote.isEmpty()) return result;
    for (const auto name : {"schema", "format", "title", "bytes"}) {
        const auto key = QString::fromLatin1(name);
        if (!local.contains(key) || local.value(key) != remote.value(key)) {
            *error = QStringLiteral("远端记录与本书的标题、格式、大小或版本不一致，已停止合并");
            return {};
        }
    }
    const auto position = QStringLiteral("position");
    const auto from = remote.value(position).toObject();
    const auto to = local.value(position).toObject();
    const auto fraction = from.value(QStringLiteral("fraction")).toDouble(-1);
    const auto ratio = from.value(QStringLiteral("progress")).toDouble(-1);
    const int chapter = from.value(QStringLiteral("chapter")).toInt(-1);
    if (ratio < 0 || ratio > 1 || fraction < 0 || fraction > 1 || chapter < 0 || chapter > 10000000
        || from.value(QStringLiteral("opened")).toInteger(-1) < 0
        || !remote.value(QStringLiteral("annotations")).isArray() || !remote.value(QStringLiteral("bookmarks")).isArray()) {
        *error = QStringLiteral("远端阅读记录不完整");
        return {};
    }
    if (progress == QStringLiteral("remote") || (progress == QStringLiteral("latest")
        && from.value(QStringLiteral("opened")).toInteger() > to.value(QStringLiteral("opened")).toInteger()))
        result.insert(position, from);
    auto marks = local.value(QStringLiteral("bookmarks")).toArray();
    QMap<QByteArray, bool> existing;
    for (const auto &v : marks) existing.insert(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact), true);
    for (const auto &v : remote.value(QStringLiteral("bookmarks")).toArray()) {
        const auto mark = v.toObject();
        const auto progress = mark.value(QStringLiteral("ratio")).toDouble(-1);
        if (mark.value(QStringLiteral("chapter")).toInt(-1) < 0 || progress < 0 || progress > 1) {
            *error = QStringLiteral("远端书签格式错误");
            return {};
        }
        const auto content = QJsonDocument(mark).toJson(QJsonDocument::Compact);
        if (!existing.contains(content)) {
            existing.insert(content, true);
            marks.append(v);
        }
    }
    result.insert(QStringLiteral("bookmarks"), marks);

    auto notes = local.value(QStringLiteral("annotations")).toArray();
    const auto noteBody = [](QJsonObject note) {
        note.remove(QStringLiteral("id"));
        return QJsonDocument(note).toJson(QJsonDocument::Compact);
    };
    existing.clear();
    QMap<QString, QJsonObject> byId;
    for (const auto &note : notes) {
        byId.insert(note.toObject().value(QStringLiteral("id")).toString(), note.toObject());
        existing.insert(noteBody(note.toObject()), true);
    }
    for (const auto &v : remote.value(QStringLiteral("annotations")).toArray()) {
        auto note = v.toObject();
        const auto id = note.value(QStringLiteral("id")).toString();
        const auto type = note.value(QStringLiteral("type")).toString();
        if (id.isEmpty() || id.size() > 128 || id.contains(QLatin1Char('/')) || id.contains(QChar::Null)
            || (type != QStringLiteral("note") && type != QStringLiteral("highlight") && type != QStringLiteral("ink")
                && type != QStringLiteral("underline")) || note.value(QStringLiteral("length")).toInt(-1) < 0
            || note.value(QStringLiteral("pos")).toInt(-1) < 0 || note.value(QStringLiteral("chapter")).toInt(-1) < 0
            || note.value(QStringLiteral("pos")).toInteger() + qint64(note.value(QStringLiteral("length")).toInt()) > 1000000000) {
            *error = QStringLiteral("远端标注格式错误");
            return {};
        }
        // A conflict copy may come back with another device's row id.
        const auto content = noteBody(note);
        if (existing.contains(content)) continue;
        existing.insert(content, true);
        if (byId.contains(id))
            note.insert(QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces));
        byId.insert(note.value(QStringLiteral("id")).toString(), note);
        notes.append(note);
    }
    result.insert(QStringLiteral("annotations"), notes);
    auto margin = local.value(QStringLiteral("margin")).toObject();
    const auto other = remote.value(QStringLiteral("margin")).toObject();
    auto text = margin.value(QStringLiteral("text")).toString();
    const auto addition = other.value(QStringLiteral("text")).toString();
    if (!addition.isEmpty() && text != addition) {
        const auto divider = QStringLiteral("\n\n——\n\n");
        auto paragraphs = text.split(divider, Qt::SkipEmptyParts);
        for (const auto &entry : addition.split(divider, Qt::SkipEmptyParts))
            if (!paragraphs.contains(entry)) paragraphs.append(entry);
        margin.insert(QStringLiteral("text"), paragraphs.join(divider));
    }
    auto strokes = margin.value(QStringLiteral("strokes")).toArray();
    for (const auto &v : other.value(QStringLiteral("strokes")).toArray())
        if (v.isObject() && !strokes.contains(v)) strokes.append(v);
    if (!strokes.isEmpty()) margin.insert(QStringLiteral("strokes"), strokes);
    result.insert(QStringLiteral("margin"), margin);
    auto citation = local.value(QStringLiteral("citation")).toObject();
    const auto extra = remote.value(QStringLiteral("citation")).toObject();
    for (const auto name : {"year", "doi", "journal", "volume", "issue", "pages", "url"}) {
        const QString key = QString::fromLatin1(name);
        if (citation.value(key).toString().isEmpty() && extra.value(key).isString())
            citation.insert(key, extra.value(key).toString().left(1024));
    }
    result.insert(QStringLiteral("citation"), citation);
    return result;
}

void CatalogClient::inspect(const QString &id, const QString &folder, const QString &user, const QString &password)
{
    if (!configure(folder, user, password, true)) return;
    m_local = LibraryStore::readingSnapshot(id);
    if (m_local.isEmpty()) { message(QStringLiteral("当前书库未找到这本书")); return; }
    m_id = id;
    m_syncUrl = fileAt(m_origin, recordName(m_local));
    request("GET", m_syncUrl, {}, [this](const QByteArray &data, int status, const QByteArray &etag, const QUrl &) {
        const bool exists = status != 404;
        m_etag = exists ? etag.trimmed() : QByteArray();
        m_remote = exists ? QJsonDocument::fromJson(data).object() : QJsonObject();
        QString error;
        const auto result = combine(m_local, m_remote, QStringLiteral("latest"), &error);
        if ((exists && m_remote.isEmpty()) || result.isEmpty()) {
            clearReview();
            message(error.isEmpty() ? QStringLiteral("远端文件不是有效的阅读记录") : error);
            return;
        }
        auto summary = [](const QJsonObject &book, const QJsonObject &positionOf) {
            const auto pos = positionOf.value(QStringLiteral("position")).toObject();
            return QStringLiteral("%1% · %2 个书签 · %3 条标注")
                   .arg(qRound(pos.value(QStringLiteral("progress")).toDouble() * 100))
                   .arg(book.value(QStringLiteral("bookmarks")).toArray().size())
                   .arg(book.value(QStringLiteral("annotations")).toArray().size());
        };
        const bool write = !exists || (m_etag.startsWith('"') && m_etag.endsWith('"'));
        m_review = {{QStringLiteral("exists"), exists}, {QStringLiteral("writable"), write},
                    {QStringLiteral("bookId"), m_id}, {QStringLiteral("target"), m_syncUrl.toDisplayString(QUrl::RemoveQuery)},
                    {QStringLiteral("local"), summary(m_local, m_local)},
                    {QStringLiteral("remote"), exists ? summary(m_remote, m_remote) : QStringLiteral("尚未建立记录")},
                    {QStringLiteral("merged"), summary(result, result)},
                    {QStringLiteral("withLocalPosition"), summary(result, m_local)},
                    {QStringLiteral("withRemotePosition"), summary(result, exists ? m_remote : m_local)}};
        message(!write ? QStringLiteral("服务器没有提供版本标识，只能合并到本机") : QStringLiteral("已读取，尚未修改任何记录"));
    });
}

void CatalogClient::merge(bool upload, const QString &position)
{
    if (busy() || m_review.isEmpty() || (upload && !m_review.value(QStringLiteral("writable")).toBool())) return;
    QString error;
    const auto result = combine(m_local, m_remote, position, &error);
    if (result.isEmpty()) { message(error); return; }
    if (LibraryStore::readingSnapshot(m_id) != m_local) {
        clearReview();
        message(QStringLiteral("本机记录已有更改，请重新读取"));
        return;
    }
    const auto apply = [this, result, upload](const QByteArray &, int, const QByteArray &, const QUrl &) {
        const bool saved = LibraryStore::applyReadingSnapshot(m_id, m_local, result);
        clearReview();
        if (!saved) {
            message(upload ? QStringLiteral("远端已更新，本机记录变化或写入失败，请重新读取")
                           : QStringLiteral("本机记录变化或写入失败，请重新读取"));
            return;
        }
        m_library->refresh();
        emit m_library->studyChanged();
        message(upload ? QStringLiteral("本机与远端的阅读记录已合并") : QStringLiteral("已合并到本机，远端未改动"));
    };
    if (!upload) apply({}, 0, {}, {});
    else {
        const auto json = QJsonDocument(result).toJson(QJsonDocument::Compact);
        if (json.size() > 24 * 1024 * 1024) { message(QStringLiteral("阅读记录超过 24 MiB 上限")); return; }
        request("PUT", m_syncUrl, json, apply);
    }
}
} // namespace mread
