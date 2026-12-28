#pragma once
#include <QNetworkAccessManager>
#include <QPointer>
#include <QVariantMap>

class QProcess;
namespace mread {

// Only one explicit request per reader pane. A change of selection, service
// or permissions invalidates every pending callback, even for identical text.
class TranslationClient final : public QObject
{
    Q_OBJECT
public:
    explicit TranslationClient(QObject *parent = nullptr);
    ~TranslationClient() override;
    static bool localAvailable();
    void start(const QString &query, const QVariantMap &preferences);
    void cancel();
    static QStringList segments(const QString &query);
    static QString parse(const QString &service, const QByteArray &body, QString *error);
    static QString serviceName(const QString &service);
signals:
    void progress(const QString &message);
    void finished(const QString &text, const QString &status, bool success);
private:
    void next();
    void local();
    void launchLocal();
    QPointer<QProcess> m_worker;
    void fail(const QString &message, bool mayRetry = true);
    QNetworkAccessManager m_manager;
    QPointer<QNetworkReply> m_reply;
    QStringList m_services, m_parts, m_translated, m_failures;
    QString m_url;
    int m_timeout = 10000;
    bool m_toEnglish = false;
};
} // namespace mread
