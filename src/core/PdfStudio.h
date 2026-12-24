#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>
#include <QTemporaryDir>
#include <memory>

namespace mread {
// A session belongs to exactly one reader tab. The process is created on
// demand and never receives a password in its command line or environment.
class PdfStudio final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(bool active READ active NOTIFY statusChanged)
    Q_PROPERTY(QString message READ message NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap state READ state NOTIFY snapshotChanged)
    Q_PROPERTY(QString image READ image NOTIFY snapshotChanged)
public:
    explicit PdfStudio(QObject *parent = nullptr);
    ~PdfStudio() override;
    bool available() const;
    bool busy() const { return m_busy; }
    bool active() const { return m_worker != nullptr; }
    QVariantMap state() const { return m_view; }
    QString image() const { return m_image; }
    QString message() const { return m_message; }
    void start(const QString &source, const QString &password, int pages, int page, bool trusted);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void send(const QVariantMap &request);
    Q_INVOKABLE void save(const QString &target);
signals:
    void statusChanged();
    void snapshotChanged();
    void saved(const QString &target);
private:
    void request(const QVariantMap &args);
    void receive();
    void fail(const QString &message, bool fatal = false);
    bool current() const;
    QString snapshotAsset(const QString &name);
    std::unique_ptr<QProcess> m_worker;
    std::unique_ptr<QTemporaryDir> m_assets;
    std::shared_ptr<QTemporaryDir> m_stage;
    QTimer m_timer;
    QVariantMap m_view;
    QByteArray m_input;
    QString m_source, m_password, m_target, m_message, m_image;
    qint64 m_size = 0, m_time = 0, m_assetSize = 0;
    int m_pages = 0;
    bool m_busy = false;
};

// Used only for a new, private staging file. No partially written document
// ever replaces an existing destination.
QString publishPdfCopy(const QString &source, const QString &password, int pages,
                       const QString &staged, const QString &destination);
QString pdfCopyName(const QString &source, const QString &url);
} // namespace mread
