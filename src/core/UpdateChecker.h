#pragma once

#include <QObject>
#include <QPointer>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

namespace mread {

// A release is identified only by its numeric tag. Neither the browser
// destination nor an executable path is ever accepted from a release body.
struct ReleaseInfo {
    QString version;
    QString notes;
    QString published;
    QUrl page;
    QUrl windowsPackage;
    bool newer = false;

    static ReleaseInfo parse(const QByteArray &json, const QString &installed);
    static ReleaseInfo fromTagUrl(const QUrl &url, const QString &installed);
};

class UpdateChecker final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString version READ version NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(QString published READ published NOTIFY changed)
    Q_PROPERTY(bool hasDownload READ hasDownload NOTIFY changed)

public:
    explicit UpdateChecker(QObject *parent = nullptr);
    QString currentVersion() const;
    QString state() const { return m_state; }
    QString message() const { return m_message; }
    QString version() const { return m_release.version; }
    QString notes() const { return m_release.notes; }
    QString published() const { return m_release.published; }
    bool hasDownload() const { return m_release.newer && !m_release.windowsPackage.isEmpty(); }
    Q_INVOKABLE void check();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool openRelease() const;
    Q_INVOKABLE bool openDownload() const;

signals:
    void changed();

private:
    void request(bool useWeb);
    void complete(QNetworkReply *reply, bool useWeb);
    void setState(const QString &state, const QString &message);

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_request;
    ReleaseInfo m_release;
    QString m_state = QStringLiteral("idle");
    QString m_message;
};

} // namespace mread
