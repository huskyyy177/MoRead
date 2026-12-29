#include "core/UiText.h"
#include "UpdateChecker.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QVersionNumber>

namespace mread {
namespace {
const QString releases = QStringLiteral("https://github.com/huskyyy177/MoRead/releases");
const QString endpoint = QStringLiteral("https://api.github.com/repos/huskyyy177/MoRead/releases/latest");
constexpr qint64 maxMetadata = 1024 * 1024;

ReleaseInfo forTag(const QString &tag, const QString &installed)
{
    static const QRegularExpression stable(QStringLiteral(R"(\A[vV]?((?:0|[1-9]\d{0,6})\.(?:0|[1-9]\d{0,6})\.(?:0|[1-9]\d{0,6}))\z)"));
    const auto match = stable.match(tag);
    const auto current = stable.match(installed);
    if (!match.hasMatch() || !current.hasMatch()) return {};
    ReleaseInfo info;
    info.version = match.captured(1);
    info.page = QUrl(releases + QStringLiteral("/tag/") + tag);
    info.newer = QVersionNumber::fromString(info.version) > QVersionNumber::fromString(current.captured(1));
    return info;
}
} // namespace

ReleaseInfo ReleaseInfo::parse(const QByteArray &json, const QString &installed)
{
    if (json.size() > maxMetadata) return {};
    const auto data = QJsonDocument::fromJson(json).object();
    if (data.value(u"draft").toBool() || data.value(u"prerelease").toBool()) return {};
    const auto tag = data.value(u"tag_name").toString();
    auto info = forTag(tag, installed);
    if (info.version.isEmpty()) return {};
    const auto date = QDateTime::fromString(data.value(u"published_at").toString(), Qt::ISODate);
    if (date.isValid()) info.published = date.toLocalTime().date().toString(Qt::ISODate);
    info.notes = data.value(u"body").toString().trimmed();
    if (info.notes.size() > 3500) info.notes = info.notes.left(3500) + QStringLiteral("…");
#ifdef MOREAD_LITE
    const auto filename = QStringLiteral("MoRead-Lite-%1-win64.zip").arg(info.version);
#else
    const auto filename = QStringLiteral("MoRead-%1-win64.zip").arg(info.version);
#endif
    const QUrl expected(releases + QStringLiteral("/download/") + tag + QLatin1Char('/') + filename);
    const auto assets = data.value(u"assets").toArray();
    for (const auto &asset : assets) {
        const auto item = asset.toObject();
        if (item.value(u"state").toString() == QStringLiteral("uploaded") &&
            item.value(u"name").toString() == filename && item.value(u"size").toInteger() > 0 &&
            QUrl(item.value(u"browser_download_url").toString()) == expected) {
            info.windowsPackage = expected;
            break;
        }
    }
    return info;
}

ReleaseInfo ReleaseInfo::fromTagUrl(const QUrl &url, const QString &installed)
{
    // GitHub's web redirect also works when its anonymous API quota is exhausted.
    const auto info = forTag(url.fileName(), installed);
    return url == info.page ? info : ReleaseInfo{};
}

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent) {}

QString UpdateChecker::currentVersion() const
{
    return QStringLiteral(MOREAD_VERSION);
}

void UpdateChecker::setState(const QString &state, const QString &message)
{
    m_state = state;
    m_message = message;
    emit changed();
}

void UpdateChecker::check()
{
    if (m_request) return;
    if (!m_network) m_network = new QNetworkAccessManager(this);
    m_release = {};
    request(false);
    setState(QStringLiteral("checking"), uiTr("正在查询 GitHub 正式发布版本…"));
}

void UpdateChecker::cancel()
{
    if (!m_request) return;
    auto *pending = m_request.data();
    m_request.clear();
    pending->abort();
    pending->deleteLater();
    setState(QStringLiteral("idle"), {});
}

void UpdateChecker::request(bool useWeb)
{
    const QUrl url(useWeb ? releases + QStringLiteral("/latest") : endpoint);
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MoRead/") + currentVersion());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    if (!useWeb) req.setRawHeader("Accept", "application/vnd.github+json");
    auto *reply = useWeb ? m_network->head(req) : m_network->get(req);
    m_request = reply;
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > maxMetadata) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, useWeb] {
        reply->deleteLater();
        if (m_request != reply) return;
        m_request.clear();
        complete(reply, useWeb);
    });
    QTimer::singleShot(8500, reply, [reply] {
        if (!reply->isFinished()) reply->abort();
    });
}

void UpdateChecker::complete(QNetworkReply *reply, bool useWeb)
{
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!useWeb) {
        if (status == 200 && reply->error() == QNetworkReply::NoError)
            m_release = ReleaseInfo::parse(reply->readAll(), currentVersion());
        if (m_release.version.isEmpty()) {
            request(true);
            return;
        }
    } else {
        const QUrl redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (status >= 300 && status < 400 && !redirect.isEmpty()) {
            const auto target = reply->url().resolved(redirect);
            m_release = ReleaseInfo::fromTagUrl(target, currentVersion());
            if (target == QUrl(releases)) {
                setState(QStringLiteral("empty"), uiTr("暂时没有可用的正式发布版本。"));
                return;
            }
        }
        if (m_release.version.isEmpty()) {
            setState(QStringLiteral("error"), status == 403 || status == 429
                ? uiTr("GitHub 暂时限制了请求，请稍后再试或查看发布页。")
                : uiTr("未能读取最新版本。请检查网络连接，或直接查看发布页。"));
            return;
        }
    }

    if (m_release.newer) {
        setState(QStringLiteral("available"), uiTr("发现新版本 %1").arg(m_release.version));
    } else {
        setState(QStringLiteral("current"), m_release.version == currentVersion()
            ? uiTr("已是最新版本") : uiTr("当前版本比最新正式版更新"));
    }
}

bool UpdateChecker::openRelease() const
{
    return QDesktopServices::openUrl(m_release.page.isEmpty() ? QUrl(releases) : m_release.page);
}

bool UpdateChecker::openDownload() const
{
    return hasDownload() && QDesktopServices::openUrl(m_release.windowsPackage);
}

} // namespace mread
