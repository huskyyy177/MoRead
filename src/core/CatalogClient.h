#pragma once
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTemporaryDir>
#include <QVariantMap>
#include <functional>
#include <memory>

class QNetworkReply;
class QSaveFile;
namespace mread {
class LibraryModel;

class CatalogClient final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString location READ location NOTIFY changed)
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(QVariantMap review READ review NOTIFY changed)
    Q_PROPERTY(bool canBack READ canBack NOTIFY changed)
    Q_PROPERTY(QStringList sources READ sources NOTIFY changed)
public:
    explicit CatalogClient(LibraryModel *library);
    ~CatalogClient() override;
    QString status() const { return m_status; }
    QString location() const { return m_url.toString(); }
    QVariantList items() const { return m_items; }
    QVariantMap review() const { return m_review; }
    bool canBack() const { return !m_history.isEmpty(); }
    bool busy() const;
    QStringList sources() const;
    Q_INVOKABLE void browse(const QString &address, const QString &user, const QString &password, bool dav);
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void visit(int row, const QString &term);
    Q_INVOKABLE void inspect(const QString &id, const QString &folder, const QString &user, const QString &password);
    Q_INVOKABLE void merge(bool upload, const QString &position);
    Q_INVOKABLE void uploadBook(const QString &id, const QString &folder, const QString &user, const QString &password);
    Q_INVOKABLE void remember(const QString &address, bool keep);
    Q_INVOKABLE void reset();
    Q_INVOKABLE void cancel();
    static QVariantList parseCatalog(const QByteArray &body, const QUrl &base, bool dav, QString *error);
    static QJsonObject combine(const QJsonObject &local, const QJsonObject &remote, const QString &progress, QString *error);
signals:
    void changed();
    void importing();
private:
    using Handler = std::function<void(const QByteArray &, int, const QByteArray &, const QUrl &)>;
    void request(const QByteArray &verb, const QUrl &url, const QByteArray &data, Handler done,
                 const QString &uploadFile = {}, bool download = false, int redirects = 0);
    bool configure(const QString &address, const QString &user, const QString &password, bool dav);
    void browseUrl(const QUrl &url, bool push);
    void message(const QString &text);
    void clearReview();
    LibraryModel *m_library;
    QNetworkAccessManager m_manager;
    QPointer<QNetworkReply> m_reply;
    QString m_status;
    QUrl m_url, m_origin, m_syncUrl;
    QByteArray m_auth, m_etag;
    QList<QUrl> m_history;
    QVariantList m_items;
    QVariantMap m_review;
    QJsonObject m_local, m_remote;
    QString m_id;
    bool m_webdav = false;
    bool m_importing = false;
    std::unique_ptr<QTemporaryDir> m_download;
    std::unique_ptr<QSaveFile> m_output;
};
} // namespace mread
