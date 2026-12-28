#pragma once
#include <QObject>
#include <QVariantMap>
#include <stop_token>

class QThread;
namespace mread {
class ReaderEngine;

// One cancellable job per reader. The worker receives only the current book
// and explicitly selected, read-only public validation material.
class PdfTrust final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QVariantMap report READ report NOTIFY changed)
public:
    explicit PdfTrust(ReaderEngine *reader);
    ~PdfTrust() override;
    bool available() const;
    bool busy() const { return m_thread != nullptr; }
    int progress() const { return m_progress; }
    QString message() const { return m_message; }
    QVariantMap report() const { return m_report; }
    Q_INVOKABLE bool verify(const QString &roots, const QVariantMap &evidence = {});
    Q_INVOKABLE bool renew(const QString &target, const QString &authority, const QString &roots,
                           const QVariantMap &evidence);
    Q_INVOKABLE bool saveReport(const QString &target);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
signals:
    void changed();
    void created(const QString &path);
private:
    bool start(bool stamp, const QString &target, const QString &authority, const QString &roots,
               const QVariantMap &evidence);
    bool fail(const QString &message);
    ReaderEngine *m_reader;
    QThread *m_thread = nullptr;
    std::stop_source m_stop;
    quint64 m_serial = 0;
    int m_progress = 0;
    QString m_message;
    QStringList m_inputs;
    QVariantMap m_report;
};
} // namespace mread
