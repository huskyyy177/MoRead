#include "core/UiText.h"
#include "CitationLookup.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>

namespace mread {
namespace {
constexpr qint64 maxSize = 2 * 1024 * 1024;

QString plain(const QJsonValue &v)
{
    QString result = v.isArray() ? v.toArray().at(0).toString() : v.toString();
    static const QRegularExpression tag(QStringLiteral("<[^>]{1,256}>"));
    return result.left(4096).remove(tag).replace(QStringLiteral("&amp;"), QStringLiteral("&"))
        .replace(QStringLiteral("&lt;"), QStringLiteral("<")).replace(QStringLiteral("&gt;"), QStringLiteral(">"))
        .replace(QStringLiteral("&quot;"), QStringLiteral("\"")).simplified().left(1024);
}
}

CitationLookup::CitationLookup(QObject *parent) : QObject(parent) {}

QString CitationLookup::findDoi(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral(R"((?<![0-9])10\.\d{4,9}/[-._;()/:a-zA-Z0-9+]{1,240})"));
    auto doi = pattern.match(text.left(40000)).captured();
    while (!doi.isEmpty() && (QStringLiteral(".,;:").contains(doi.back()) ||
           (doi.endsWith(QLatin1Char(')')) && doi.count(QLatin1Char(')')) > doi.count(QLatin1Char('('))))) doi.chop(1);
    return doi.endsWith(QLatin1Char('/')) ? QString() : doi;
}

QVariantList CitationLookup::parse(const QByteArray &input, const QString &expected)
{
    if (input.size() > maxSize) return {};
    const auto envelope = QJsonDocument::fromJson(input).object();
    if (envelope.value(u"status").toString() != u"ok") return {};
    const auto message = envelope.value(u"message").toObject();
    const auto items = expected.isEmpty() ? message.value(u"items").toArray() : QJsonArray{message};
    QVariantList result;
    for (const auto &item : items) {
        const auto work = item.toObject();
        const auto doi = work.value(u"DOI").toString();
        const auto title = plain(work.value(u"title"));
        if (doi.isEmpty() || doi != findDoi(doi) || title.isEmpty() ||
            (!expected.isEmpty() && doi.compare(expected, Qt::CaseInsensitive) != 0)) continue;
        QStringList people;
        for (const auto &person : work.value(u"author").toArray()) {
            const auto author = person.toObject();
            auto name = plain(author.value(u"name"));
            if (name.isEmpty()) name = (plain(author.value(u"given")) + QLatin1Char(' ') + plain(author.value(u"family"))).simplified();
            if (!name.isEmpty()) people.append(name);
            if (people.size() >= 64) break;
        }
        int year = 0;
        for (auto field : {"issued", "published-print", "published-online", "published"}) {
            year = work.value(QString::fromLatin1(field)).toObject().value(u"date-parts").toArray()
                .at(0).toArray().at(0).toInt();
            if (year >= 1000 && year <= 9999) break;
            year = 0;
        }
        const auto type = work.value(u"type").toString();
        QVariantMap data{{QStringLiteral("doi"), doi}, {QStringLiteral("title"), title},
                         {QStringLiteral("author"), people.join(QStringLiteral("; ")).left(1024)},
                         {QStringLiteral("year"), year ? QString::number(year) : QString()},
                         {QStringLiteral("volume"), plain(work.value(u"volume"))},
                         {QStringLiteral("issue"), plain(work.value(u"issue"))},
                         {QStringLiteral("pages"), plain(work.value(u"page"))},
                         {QStringLiteral("publisher"), plain(work.value(u"publisher"))},
                         {QStringLiteral("url"), QStringLiteral("https://doi.org/") + doi}};
        if (type == u"journal-article" || type == u"proceedings-article")
            data.insert(QStringLiteral("journal"), plain(work.value(u"container-title")));
        result.append(data);
        if (result.size() == 5) break;
    }
    return result;
}

void CitationLookup::cancel()
{
    if (auto *reply = m_pending.data()) {
        m_pending.clear();
        reply->abort();
        reply->deleteLater();
    }
    m_results.clear();
    m_message.clear();
    emit changed();
}

void CitationLookup::query(const QString &value, bool byTitle)
{
    cancel();
    const auto doi = byTitle ? QString() : findDoi(value);
    const auto title = value.simplified();
    QUrl url(QStringLiteral("https://api.crossref.org/works"));
    if (byTitle) {
        if (title.size() < 3 || title.size() > 320) {
            m_message = uiTr("请输入 3 到 320 个字符的题名");
            emit changed();
            return;
        }
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("query.title"), QString::fromLatin1(QUrl::toPercentEncoding(title)));
        query.addQueryItem(QStringLiteral("rows"), QStringLiteral("5"));
        url.setQuery(query);
    } else {
        if (doi.isEmpty()) {
            m_message = uiTr("请填写有效的 DOI，也可以按题名检索");
            emit changed();
            return;
        }
        url = QUrl::fromEncoded(url.toEncoded() + '/' + QUrl::toPercentEncoding(doi));
    }
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MoRead/") + QCoreApplication::applicationVersion());
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    auto *reply = m_network.get(request);
    m_pending = reply;
    reply->setReadBufferSize(maxSize + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > maxSize) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, doi] {
        reply->deleteLater();
        if (m_pending != reply) return;
        m_pending.clear();
        const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError && code == 200)
            m_results = parse(reply->readAll(), doi);
        if (!m_results.isEmpty()) m_message = uiTr("请选择匹配的文献，核对后再保存");
        else if (code == 404 || (code == 200 && reply->error() == QNetworkReply::NoError))
            m_message = uiTr("Crossref 未找到匹配的文献");
        else m_message = uiTr("Crossref 请求失败或超时，请稍后重试");
        emit changed();
    });
    QTimer::singleShot(12000, reply, [reply] { if (!reply->isFinished()) reply->abort(); });
    m_message = uiTr("正在查询 Crossref…");
    emit changed();
}
} // namespace mread
