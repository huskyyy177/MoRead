#include "core/UiText.h"
#include "TranslationClient.h"
#include "InferenceQueue.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QTimer>

namespace mread {

TranslationClient::TranslationClient(QObject *parent) : QObject(parent) {}

TranslationClient::~TranslationClient() { cancel(); }

static QString runtimePath() { return QCoreApplication::applicationDirPath() + QStringLiteral("/translation"); }
static QString workerPath()
{
#ifdef Q_OS_WIN
    return runtimePath() + QStringLiteral("/moread_translate.exe");
#else
    return runtimePath() + QStringLiteral("/moread_translate");
#endif
}

bool TranslationClient::localAvailable()
{
    if (!QFileInfo(workerPath()).isExecutable()) return false;
    for (const auto &pair : {QStringLiteral("/en_zh/"), QStringLiteral("/zh_en/")}) {
        const auto dir = runtimePath() + pair;
        for (const auto &part : {QStringLiteral("model/model.bin"), QStringLiteral("sentencepiece.model"),
                                 QStringLiteral("model/shared_vocabulary.json"), QStringLiteral("model/config.json")})
            if (!QFileInfo(dir + part).isFile()) return false;
    }
    return true;
}

void TranslationClient::local()
{
    if (!localAvailable()) return fail(uiTr("缺少本机模型，请使用带 translation 目录的完整安装包"), false);
    emit progress(uiTr("等待本机翻译…"));
    InferenceQueue::shared().schedule(this, InferenceQueue::Interactive, [this] { launchLocal(); });
}

void TranslationClient::launchLocal()
{
    auto *worker = new QProcess(this);
    m_worker = worker;
    m_translated.clear();
    worker->setWorkingDirectory(runtimePath());
    worker->setProgram(workerPath());
    worker->setArguments({m_toEnglish ? QStringLiteral("zh_en") : QStringLiteral("en_zh")});
    connect(worker, &QProcess::readyReadStandardOutput, this, [this,worker] {
        if (m_worker != worker) return;
        if (worker->bytesAvailable() > (192 << 10)) { worker->kill(); return; }
        while (worker->canReadLine()) {
            const auto line = QString::fromUtf8(worker->readLine()).trimmed();
            if (line.isEmpty() || m_translated.size() >= m_parts.size()) { worker->kill(); return; }
            m_translated.append(line);
        }
        if (m_parts.size() > 1)
            emit progress(uiTr("本机翻译 · 已完成 %1 / %2 段").arg(m_translated.size()).arg(m_parts.size()));
    });
    connect(worker, &QProcess::errorOccurred, this, [this, worker](QProcess::ProcessError error) {
        if (m_worker != worker || error != QProcess::FailedToStart) return;
        m_worker.clear();
        InferenceQueue::shared().release(this);
        worker->deleteLater();
        fail(uiTr("无法启动翻译组件，请检查安装目录"), false);
    });
    connect(worker, &QProcess::finished, this, [this, worker](int code, QProcess::ExitStatus status) {
        worker->deleteLater();
        if (m_worker != worker) return;
        m_worker.clear();
        InferenceQueue::shared().release(this);
        if (code != 0 || status != QProcess::NormalExit || m_translated.size() != m_parts.size()
            || !worker->readAllStandardOutput().isEmpty())
            return fail(worker->property("expired").toBool() ? uiTr("本机翻译超时，请缩短选区")
                         : uiTr("本机模型未能完成翻译（%1）").arg(code), false);
        const auto name = m_failures.isEmpty() ? (m_toEnglish ? uiTr("本机翻译 · 英语") : uiTr("本机翻译 · 简体中文"))
                                                : uiTr("在线服务不可用 · 已用本机翻译");
        auto result = m_translated.join(m_toEnglish ? QStringLiteral(" ") : QString()).simplified();
        if (result == m_parts.join(QString()).simplified())
            return fail(uiTr("译文与原文相同，请检查语言方向或选择其他文字"), false);
        if (!m_toEnglish) {
            result.replace(QRegularExpression(QStringLiteral("(?<=[\\p{Han}]),\\s*")), QStringLiteral("，"));
            result.replace(QRegularExpression(QStringLiteral("(?<=[\\p{Han}])\\.(?=\\s|$|[\\p{Han}])")), QStringLiteral("。"));
        }
        emit finished(result, name, true);
    });
    QTimer::singleShot(120000, worker, [worker] {
        if (worker->state() == QProcess::Running) { worker->setProperty("expired", true); worker->kill(); }
    });
    worker->start();
    if (!m_worker) return;
    for (const auto &part : std::as_const(m_parts))
        worker->write(part.simplified().toUtf8() + '\n');
    worker->closeWriteChannel();
    emit progress(uiTr("本机翻译中 · OPUS-MT"));
}

QString TranslationClient::serviceName(const QString &service)
{
    if (service == u"local") return uiTr("本机翻译");
    if (service == u"libre") return QStringLiteral("LibreTranslate");
    if (service == u"google") return QStringLiteral("Google");
    if (service == u"memory") return QStringLiteral("MyMemory");
    return QStringLiteral("Google / MyMemory");
}

QStringList TranslationClient::segments(const QString &query)
{
    // MyMemory limits the input to 500 UTF-8 bytes, not characters.
    // Avoid breaking words, combining characters and surrogate pairs.
    QTextBoundaryFinder cursor(QTextBoundaryFinder::Grapheme, query);
    QStringList parts;
    qsizetype first = 0, at = 0, stop = 0, sentence = 0, bytes = 0;
    const QString punctuation = QStringLiteral(".!?;。！？；\n");
    while (at < query.size()) {
        const auto end = cursor.toNextBoundary();
        if (end <= at) return {};
        bytes += QStringView(query).sliced(at, end - at).toUtf8().size();
        if (bytes > 480) {
            if (first == at) return {};
            const auto cut = sentence > first + (at - first) / 2 ? sentence : stop > first ? stop : at;
            parts.append(query.mid(first, cut - first));
            first = at = stop = sentence = cut;
            cursor.setPosition(at);
            bytes = 0;
            continue;
        }
        if (query.at(at).isSpace()) stop = end;
        if (punctuation.contains(query.at(at))) sentence = end;
        at = end;
    }
    if (at > first) parts.append(query.mid(first));
    return parts;
}

QString TranslationClient::parse(const QString &service, const QByteArray &body, QString *error)
{
    error->clear();
    const auto json = QJsonDocument::fromJson(body);
    const auto obj = json.object();
    QString out;
    if (service == u"google") {
        const auto first = json.array();
        if (!first.isEmpty()) {
            for (const auto &row : first.at(0).toArray()) {
                const auto arr = row.toArray();
                if (!arr.isEmpty()) out += arr.at(0).toString();
            }
        }
    } else if (service == u"libre") {
        out = obj.value(u"translatedText").toString();
        if (obj.contains(u"error")) *error = uiTr("自建服务拒绝请求，请检查语言模型和服务配置");
    } else {
        const int status = obj.value(u"responseStatus").toVariant().toInt();
        out = obj.value(u"responseData").toObject().value(u"translatedText").toString();
        if (status == 429 || obj.value(u"quotaFinished").toBool() ||
            out.startsWith(QStringLiteral("MYMEMORY WARNING"), Qt::CaseInsensitive))
            *error = uiTr("今日额度已用完");
        else if (status != 200) *error = uiTr("服务未返回可用译文");
        out.replace(QStringLiteral("&quot;"), QStringLiteral("\"")).replace(QStringLiteral("&#39;"), QStringLiteral("'"))
           .replace(QStringLiteral("&lt;"), QStringLiteral("<")).replace(QStringLiteral("&gt;"), QStringLiteral(">"))
           .replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    }
    if (out.trimmed().isEmpty() && error->isEmpty()) *error = uiTr("返回的译文为空或格式异常");
    if (out.size() > 16384) *error = uiTr("返回内容过大");
    return error->isEmpty() ? out.trimmed() : QString();
}

void TranslationClient::cancel()
{
    InferenceQueue::shared().release(this);
    if (auto *worker = m_worker.data()) {
        m_worker.clear();
        worker->disconnect(this);
        connect(worker, &QProcess::finished, worker, &QObject::deleteLater);
        worker->kill();
        if (worker->state() == QProcess::NotRunning) worker->deleteLater();
    }
    auto *r = m_reply.data();
    m_reply.clear();
    if (r) {
        r->disconnect(this);
        if (r->isRunning()) r->abort();
        r->deleteLater();
    }
    m_services.clear();
    m_parts.clear();
    m_translated.clear();
    m_failures.clear();
}

void TranslationClient::start(const QString &query, const QVariantMap &preferences)
{
    cancel();
    m_parts = query.size() <= 4096 ? segments(query.simplified()) : QStringList();
    if (m_parts.isEmpty()) {
        emit finished(uiTr("无法分割选区，请缩短后再试。"), uiTr("选区无效"), false);
        return;
    }
    const auto service = preferences.value(QStringLiteral("translationService"), QStringLiteral("auto")).toString();
    if (service == u"auto") m_services = {QStringLiteral("google"), QStringLiteral("memory")};
    else m_services.append(service);
    if (service == u"auto" && localAvailable()) m_services.append(QStringLiteral("local"));
    m_url = preferences.value(QStringLiteral("translationUrl")).toString();
    m_timeout = 1000 * qBound(4, preferences.value(QStringLiteral("translationTimeout"), 10).toInt(), 45);
    const auto target = preferences.value(QStringLiteral("translationDirection"), QStringLiteral("auto")).toString();
    // Shared punctuation such as the ideographic full stop belongs to
    // several script extensions. Only actual kana and hangul change direction.
    int han = 0, latin = 0, other = 0;
    for (const auto c : query) {
        switch (c.script()) {
        case QChar::Script_Han: ++han; break;
        case QChar::Script_Latin: ++latin; break;
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
        case QChar::Script_Hangul: ++other; break;
        default: break;
        }
    }
    m_toEnglish = target == u"en" || (target == u"auto" && han > 0 && han * 5 >= latin && other == 0);
    next();
}

void TranslationClient::fail(const QString &message, bool mayRetry)
{
    if (m_services.isEmpty()) return;
    m_failures << serviceName(m_services.takeFirst()) + QStringLiteral(" · ") + message;
    if (mayRetry && !m_services.isEmpty()) {
        next();
        return;
    }
    QString detail = m_failures.join(QLatin1Char('\n'));
    if (!m_translated.isEmpty())
        detail.prepend(uiTr("已译 %1 / %2 段\n%3\n\n").arg(m_translated.size()).arg(m_parts.size())
                       .arg(m_translated.join(QLatin1Char('\n'))));
    emit finished(detail + uiTr("\n可切换翻译服务或稍后重试。"), uiTr("翻译未完成"), false);
}

void TranslationClient::next()
{
    const auto service = m_services.first();
    if (service == u"local") return local();
    const auto part = m_parts.at(m_translated.size());
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(part));
    QUrl url;
    QByteArray body;
    if (service == u"libre") {
        url = QUrl(m_url);
        body = QJsonDocument(QJsonObject{
            {QStringLiteral("q"), part}, {QStringLiteral("source"), QStringLiteral("auto")},
            {QStringLiteral("target"), m_toEnglish ? QStringLiteral("en") : QStringLiteral("zh")},
            {QStringLiteral("format"), QStringLiteral("text")}}).toJson(QJsonDocument::Compact);
    } else if (service == u"google") {
        url = QUrl(QStringLiteral("https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl=")
                   + (m_toEnglish ? QStringLiteral("en") : QStringLiteral("zh-CN")) + QStringLiteral("&dt=t&q=") + encoded);
    } else {
        url = QUrl(QStringLiteral("https://api.mymemory.translated.net/get?langpair=")
                   + (m_toEnglish ? QStringLiteral("zh-CN%7Cen") : QStringLiteral("en%7Czh-CN")) + QStringLiteral("&q=") + encoded);
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(m_timeout);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("User-Agent", "MoRead/" + QCoreApplication::applicationVersion().toLatin1());
    if (!body.isEmpty()) request.setRawHeader("Content-Type", "application/json");
    auto *r = body.isEmpty() ? m_manager.get(request) : m_manager.post(request, body);
    m_reply = r;
    connect(r, &QNetworkReply::readyRead, this, [r] {
        if (r->bytesAvailable() > 1048576) {
            r->setProperty("oversize", true);
            r->abort();
        }
    });
    QTimer::singleShot(m_timeout, r, [r] { if (r->isRunning()) r->abort(); });
    connect(r, &QNetworkReply::finished, this, [this, r, service] {
        r->deleteLater();
        if (m_reply != r) return;
        m_reply.clear();
        const int http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 429) return fail(uiTr("请求过多或额度已用完（429）"));
        if (http == 401 || http == 403) return fail(uiTr("服务拒绝访问（%1）").arg(http));
        if (http >= 300 && http < 400) return fail(uiTr("地址发生了重定向，未转发选区"));
        if (http >= 400) return fail(uiTr("服务错误（HTTP %1）").arg(http));
        if (r->property("oversize").toBool()) return fail(uiTr("响应超出限制"));
        switch (r->error()) {
        case QNetworkReply::NoError: break;
        case QNetworkReply::TimeoutError:
        case QNetworkReply::OperationCanceledError: return fail(uiTr("连接超时"));
        case QNetworkReply::SslHandshakeFailedError: return fail(uiTr("无法建立安全连接，请检查系统时间和证书"));
        case QNetworkReply::HostNotFoundError: return fail(uiTr("无法解析服务地址"));
        case QNetworkReply::ProxyConnectionRefusedError:
        case QNetworkReply::ProxyAuthenticationRequiredError: return fail(uiTr("系统代理拒绝连接"));
        default: return fail(uiTr("无法连接服务（%1）").arg(int(r->error())));
        }
        QString error;
        const auto value = parse(service, r->readAll(), &error);
        if (!error.isEmpty()) return fail(error);
        if (value.simplified() == m_parts.at(m_translated.size()).simplified() && value.contains(QRegularExpression(QStringLiteral("[\\p{L}]"))))
            return fail(uiTr("服务原样返回了选区"));
        m_translated.append(value);
        if (m_translated.size() < m_parts.size()) return next();
        const auto result = m_translated.join(m_toEnglish ? QStringLiteral(" ") : QString());
        const auto status = serviceName(service) + (m_toEnglish ? uiTr(" · 英语") : uiTr(" · 简体中文"))
            + (m_failures.isEmpty() ? QString() : uiTr(" · 已切换服务"));
        emit finished(result, status, true);
    });
    emit progress(uiTr("%1 · 翻译中 %2 / %3").arg(serviceName(service)).arg(m_translated.size() + 1).arg(m_parts.size()));
}
} // namespace mread
