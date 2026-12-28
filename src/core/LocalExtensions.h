#pragma once
#include <QObject>
#include <QMap>
#include <QJsonObject>
#include <QVariantList>

namespace mread {
class LibraryModel;

// Declarative commands run entirely in the host. A manifest cannot name an
// executable, choose a file path or connect to a network service.
class LocalExtensions final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList installed READ installed NOTIFY changed)
    Q_PROPERTY(QVariantList commands READ commands NOTIFY changed)
    Q_PROPERTY(QVariantMap preview READ preview NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    explicit LocalExtensions(LibraryModel *library);
    QVariantList installed() const;
    QVariantList commands() const;
    QVariantMap preview() const;
    QString error() const { return m_error; }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool inspect(const QString &url);
    Q_INVOKABLE bool install();
    Q_INVOKABLE void discard();
    Q_INVOKABLE bool setEnabled(const QString &id, bool enabled);
    Q_INVOKABLE bool remove(const QString &id);
    Q_INVOKABLE QVariantMap execute(QObject *session, const QString &command);
    // The console SDK and app share one parser, permission model and
    // template expander. The console never creates a reader or library.
    static QString validate(const QJsonObject &obj);
    static QVariantMap describe(const QJsonObject &obj);
    static QString expandTemplate(const QString &pattern, const QVariantMap &fields);
signals:
    void changed();

private:
    bool write(const QJsonObject &obj, bool update);
    bool fail(const QString &error);
    QMap<QString, QJsonObject> m_plugins;
    QJsonObject m_pending;
    QString m_error;
    LibraryModel *m_library;
};
} // namespace mread
