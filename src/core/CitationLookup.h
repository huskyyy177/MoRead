#pragma once
#include <QNetworkAccessManager>
#include <QPointer>
#include <QVariantList>

namespace mread {

class CitationLookup final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QVariantList results READ results NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
public:
    explicit CitationLookup(QObject *parent = nullptr);
    bool busy() const { return !m_pending.isNull(); }
    QVariantList results() const { return m_results; }
    QString message() const { return m_message; }
    static QString findDoi(const QString &text);
    static QVariantList parse(const QByteArray &input, const QString &expected = {});
    Q_INVOKABLE void query(const QString &value, bool byTitle);
    Q_INVOKABLE void cancel();
signals:
    void changed();
private:
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_pending;
    QVariantList m_results;
    QString m_message;
};
} // namespace mread
