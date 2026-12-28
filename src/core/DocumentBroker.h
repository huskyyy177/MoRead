#pragma once
#include <QMap>
#include <QUrl>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <stop_token>

class QProcess;
namespace mread {
class PdfSandbox;

// Created, used and destroyed on a single worker thread for one publication.
// Protocol messages cannot add input paths, output names or network targets.
class DocumentBroker final {
public:
    struct Request {
        QString operation, target;
        QMap<QString,QString> files;
        QVariantMap options;
        QUrl timestampAuthority;
        qint64 expectedSize = -1;
        qint64 expectedModified = -1;
    };
    using Progress = std::function<void(int,int)>;
    DocumentBroker();
    ~DocumentBroker();
    static bool available();
    static bool acceptsAuthority(const QUrl &url);
    QVariantMap run(const Request &job, std::stop_token stop, Progress notify = {});
    void close();
private:
    std::unique_ptr<PdfSandbox> m_box;
    std::unique_ptr<QProcess> m_child;
    QString m_source;
    bool m_verifier = false;
};
} // namespace mread
