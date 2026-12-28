#pragma once
#include "BookData.h"
#include <QThread>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <memory>
#include <stop_token>

namespace mread {
class LibraryModel;
class OcrService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool paused READ paused NOTIFY progressChanged)
    Q_PROPERTY(QStringList pendingBooks READ pendingBooks NOTIFY progressChanged)
    Q_PROPERTY(int queuedBooks READ queuedBooks NOTIFY progressChanged)
    Q_PROPERTY(bool gpuAvailable READ gpuAvailable CONSTANT)
    Q_PROPERTY(QString backend READ backend NOTIFY progressChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY progressChanged)
    Q_PROPERTY(QString status READ status NOTIFY progressChanged)
    Q_PROPERTY(QString book READ book NOTIFY progressChanged)
    Q_PROPERTY(int current READ current NOTIFY progressChanged)
    Q_PROPERTY(int count READ count NOTIFY progressChanged)
public:
    explicit OcrService(LibraryModel *owner);
    ~OcrService() override;
    bool available() const;
    bool gpuAvailable() const;
    QString backend() const { return m_backend; }
    bool paused() const { return m_paused; }
    QStringList pendingBooks() const { return m_wholeBooks.values(); }
    int queuedBooks() const { return int(m_wholeBooks.size()); }
    Q_INVOKABLE bool supports(const QString &feature) const;
    Q_INVOKABLE void setPaused(bool pause);
    void restoreQueue();
    bool busy() const { return m_running || !m_queue.isEmpty(); }
    QString status() const { return m_status; }
    QString book() const { return m_book; }
    int current() const { return m_current; }
    int count() const { return m_count; }
    Q_INVOKABLE bool scan(const QString &id, int page = -1, bool replace = false, bool automatic = false);
    Q_INVOKABLE QVariantMap stats() const;
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool clear(const QString &id = {});
    void releaseBooks(const QStringList &ids);
    bool enqueueBook(const QString &id, const QString &path, const QString &title);
    bool image(const QString &id, const QString &request, const QImage &image, const QString &mode = {});
signals:
    void progressChanged();
    void recognized(const QString &id, int page, bool text, bool automatic);
    void previewReady(const QString &request, const QString &text, const QString &error);
    void cleared(const QString &id);
    void finished();
private:
    struct Job;
    struct Result;
    struct Worker;
    LibraryModel *m_library;
    std::unique_ptr<Worker> m_worker;
    QThread m_thread;
    QObject *m_executor = nullptr;
    QTimer m_release;
    QList<std::shared_ptr<Job>> m_queue;
    std::shared_ptr<Job> m_active;
    QSet<QString> m_wholeBooks;
    bool m_running = false, m_paused = false;
    QString m_backend;
    int m_current = 0, m_count = 0, m_done = 0, m_skipped = 0, m_errors = 0;
    QString m_status, m_book, m_lastError;
    void queue(std::shared_ptr<Job> job);
    void next(bool granted = false);
    void checkpoint(const Job &job);
    void unqueue(const QString &id);
    void complete(const std::shared_ptr<Job> &job, const Result &result);
};
} // namespace mread
