#pragma once
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QThread>
#include <functional>
#include <memory>
#include <stop_token>
class QDir;

namespace mread {
class PdfOrganizer final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool validationAvailable READ validationAvailable CONSTANT)
    Q_PROPERTY(bool nativeAvailable READ nativeAvailable CONSTANT)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
public:
    struct Request {
        QString source, target, operation, pages;
        QStringList files;
        int group = 1, dpi = 180, turn = 0;
        QVariantList redactions;
        QString profile = QStringLiteral("1b");
        bool imagePixels = false;
        bool embedBaseFonts = false;
    };

    explicit PdfOrganizer(QObject *parent = nullptr);
    ~PdfOrganizer() override;
    bool busy() const { return m_thread != nullptr; }
    QString message() const { return m_message; }
    int progress() const { return m_progress; }
    static bool validationAvailable();
    static bool nativeAvailable();
    static QList<int> pageOrder(const QString &value, int count);
    static int prepareParts(const Request &args,const QStringList &sources,const QDir &stage,
                            const std::stop_token &stop,const std::function<void(int)> &notify);
    static QString produce(const Request &args, const std::stop_token &stop = {},
                           const std::function<void(int)> &notify = {});
    void start(const Request &args);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
signals:
    void changed();
    void created(const QString &path);
private:
    QThread *m_thread = nullptr;
    std::stop_source m_stop;
    QString m_message;
    int m_progress = 0;
};
} // namespace mread
