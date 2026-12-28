#pragma once
#include <QImage>
#include <QVariantMap>
#include <memory>
#include <functional>
#include <stop_token>

namespace mread {

// Bounded JSON records and a separate, length-checked plane of raw pixels.
// One AppContainer per source. Companion handles require a broker decision
// for each request during the opening handshake.
// The I/O event loop stays on its own thread even for thread-pool rendering.
class ReadChannel final {
public:
    static constexpr int maxRequest=4<<20, maxReply=24<<20, maxPlane=128<<20;
    ReadChannel();
    ~ReadChannel();
    ReadChannel(const ReadChannel &)=delete;
    ReadChannel &operator=(const ReadChannel &)=delete;
    using Companion=std::function<QString(const QString &kind,const QString &name)>;
    using Progress=std::function<void(int)>;
    QVariantMap start(const QString &source, QVariantMap request,const Companion &grant={},
                      const std::stop_token &cancel={},const Progress &progress={});
    // An empty identity only probes for a supported public-key security handler.
    QVariantMap startRecipient(const QString &source,const QString &identity={},const QString &password={},
                               const std::stop_token &cancel={});
    // Only host-selected, fresh staging names can receive a generated PDF.
    void receivePdf(int index,const QString &staging,qint64 &remaining,const std::stop_token &cancel={}) const;
    QVariantMap call(const QVariantMap &request, QByteArray *payload=nullptr) const;
    QImage image(const QVariantMap &request, QSize expected={}) const;
    static QImage pixels(const QVariantMap &reply,const QByteArray &bytes,QSize expected={});
    bool healthy() const;
private:
    struct Io;
    struct State;
    std::unique_ptr<State> d;
};

} // namespace mread
