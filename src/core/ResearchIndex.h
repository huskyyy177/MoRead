#pragma once
#include <QVariantMap>
#include <functional>
#include <memory>
#include <stop_token>

namespace mread {

class ResearchIndex final {
public:
    struct Passage {
        int page=-1,index=-1;
        QString text;
        bool heading=false;
        int document=0;
        QVariantMap fields() const;
    };
    using Progress=std::function<void(int)>;
    static bool available();
    static QString runtime();
    static bool answerAvailable();
    ResearchIndex();
    ~ResearchIndex();
    void load(const QVariantList &source, const std::stop_token &stop);
    QVariantMap overview(const std::stop_token &stop) const;
    QVariantMap bibliography(const std::stop_token &stop) const;
    QVariantList search(const QString &query,const QString &mode,const std::stop_token &stop,const Progress &progress);
    QList<Passage> passages;
private:
    struct Embeddings;
    std::unique_ptr<Embeddings> vectors;
};
} // namespace mread
