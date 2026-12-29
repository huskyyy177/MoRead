#pragma once
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <QThreadPool>
#include <QThread>
#include <QScopeGuard>
#include <array>
#include <functional>

namespace mread {
// Independent work classes share a small pool. A class can use at most one
// worker at once, so a long book collection cannot exhaust every worker.
class ReadingTasks
{
public:
    enum Class { Search, VisiblePage, Structure, Import, Index, Prefetch, Count };
    using Task = std::function<void()>;
    ReadingTasks()
    {
        pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() - 1, 4));
        pool.setExpiryTimeout(15000);
    }
    ~ReadingTasks() { drain(); }

    void submit(Class kind, Task work)
    {
        QMutexLocker lock(&mutex);
        if (draining) return;
        // Only the most recent text in the library search box matters.
        if (kind == Search || kind == Structure) queues[kind].clear();
        queues[kind].enqueue(std::move(work));
        dispatch();
    }

    void drain()
    {
        {
            QMutexLocker lock(&mutex);
            draining = true;
            for (auto &queue : queues) queue.clear();
        }
        pool.waitForDone();
        QMutexLocker lock(&mutex);
        draining = false;
    }

private:
    void dispatch()
    {
        if (draining) return;
        for (int i = 0; i < Count && active < pool.maxThreadCount(); ++i) {
            if (running[i] || queues[i].isEmpty()) continue;
            running[i] = true;
            ++active;
            pool.start([this, i, task = queues[i].dequeue()]() mutable {
                const auto finished = qScopeGuard([&] {
                    QMutexLocker lock(&mutex);
                    --active;
                    running[i] = false;
                    dispatch();
                });
                task();
            }, Count - i);
        }
    }

    QThreadPool pool;
    QMutex mutex;
    std::array<QQueue<Task>, Count> queues;
    std::array<bool, Count> running{};
    int active = 0;
    bool draining = false;
};
} // namespace mread
