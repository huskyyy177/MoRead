#pragma once
#include <QCoreApplication>
#include <QPointer>
#include <QQueue>
#include <QTimer>
#include <array>
#include <functional>
#include <stop_token>

namespace mread {
// Runs on the application thread. A slot represents an entire bounded CPU
// inference (one OCR page or one explicit translation). Only weights remain
// resident between slots. A pending request can be promoted by its owner.
class InferenceQueue final {
public:
    enum Priority { Interactive, Visible, Background };
    using Start = std::function<void()>;

    static InferenceQueue &shared()
    {
        static InferenceQueue queue;
        return queue;
    }

    void schedule(QObject *owner, Priority priority, Start start)
    {
        if (priority != Background) speculation.request_stop();
        remove(owner);
        queues[priority].append({owner, std::move(start)});
        dispatch();
    }

    // The page in flight is always allowed to finish. Speculative work
    // shares a separate cancellation channel with its scheduler slot.
    std::stop_source beginPrefetch(QObject *owner)
    {
        std::stop_source ticket;
        if (active != owner || !queues[Interactive].isEmpty() || !queues[Visible].isEmpty())
            ticket.request_stop();
        else speculation = ticket;
        return ticket;
    }

    void release(QObject *owner)
    {
        remove(owner);
        if (active == owner) {
            speculation.request_stop();
            speculation = std::stop_source(std::nostopstate);
            active.clear();
        }
        dispatch();
    }

private:
    struct Work { QPointer<QObject> owner; Start start; };
    std::array<QList<Work>, 3> queues;
    QPointer<QObject> active;
    std::stop_source speculation{std::nostopstate};
    bool posted = false;
    void remove(QObject *owner)
    {
        for (auto &q : queues) q.removeIf([owner](const Work &w) { return !w.owner || w.owner == owner; });
    }
    void dispatch()
    {
        if (active || posted || (!queues[0].size() && !queues[1].size() && !queues[2].size())) return;
        posted = true;
        QTimer::singleShot(0, QCoreApplication::instance(), [this] {
            posted = false;
            if (active) return;
            for (auto &q : queues) while (!q.isEmpty()) {
                auto w = q.takeFirst();
                if (!w.owner) continue;
                active = w.owner;
                w.start();
                return;
            }
        });
    }
};
} // namespace mread
