#pragma once
#include "ResearchIndex.h"
#include <QObject>
#include <QThread>
#include <QTimer>
#include <QFileInfo>
#include <memory>
#include <stop_token>

#ifdef Q_OS_WIN
struct IStream;
#endif

namespace mread {
class ResearchDesk final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool semanticAvailable READ semanticAvailable CONSTANT)
    Q_PROPERTY(bool answerAvailable READ answerAvailable CONSTANT)
    Q_PROPERTY(bool translationAvailable READ translationAvailable CONSTANT)
    Q_PROPERTY(bool bookExportAvailable READ bookExportAvailable CONSTANT)
    Q_PROPERTY(bool speechAvailable READ speechAvailable CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(int reviewCount READ reviewCount NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
    Q_PROPERTY(QString task READ task NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString query READ query NOTIFY resultsChanged)
    Q_PROPERTY(QString answer READ answer NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap overview READ overview NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList documents READ documents NOTIFY resultsChanged)
    Q_PROPERTY(bool kept READ kept NOTIFY resultsChanged)
    Q_PROPERTY(bool combined READ combined NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap topics READ topics NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap comparison READ comparison NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap spoken READ spoken NOTIFY speechChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY speechChanged)
    Q_PROPERTY(bool speaking READ speaking NOTIFY speechChanged)
public:
    explicit ResearchDesk(QObject *parent);
    ~ResearchDesk() override;
    void load(const QString &source,bool pdf,const QVariantList &units,int reviewCount=0,bool strict=false);
    void leaveSource(const QString &next={},bool switching=false);
    bool semanticAvailable() const { return ResearchIndex::available(); }
    bool answerAvailable() const { return ResearchIndex::answerAvailable(); }
    bool translationAvailable() const;
    bool bookExportAvailable() const;
    bool speechAvailable() const;
    bool busy() const { return !m_task.isEmpty(); }
    int reviewCount() const;
    int progress() const { return m_progress; }
    QString task() const { return m_task; }
    QString message() const { return m_message; }
    QString query() const { return m_query; }
    QString answer() const { return m_answer; }
    QVariantList results() const { return m_results; }
    QVariantList sources() const { return m_sources; }
    QVariantMap overview() const { return m_overview; }
    QVariantList documents() const;
    bool kept() const { return m_keep; }
    bool combined() const { return bool(m_group) && !m_topics.isEmpty(); }
    QVariantMap topics() const { return combined() ? m_topics : m_overview; }
    QVariantMap comparison() const { return m_comparison; }
    Q_INVOKABLE bool comparePassages(int original,int revision);
    Q_INVOKABLE bool saveComparison(const QString &target);
    Q_INVOKABLE bool keepCurrent(bool keep);
    Q_INVOKABLE bool forgetDocument(int number);
    Q_INVOKABLE bool combine(bool enabled);
    Q_INVOKABLE QVariantMap context(int document,int id) const;
    QVariantMap spoken() const { return m_spoken; }
    bool speaking() const { return m_timer.isActive(); }
    bool paused() const { return m_paused; }
    Q_INVOKABLE bool search(const QString &query,const QString &mode);
    Q_INVOKABLE bool ask(const QVariantList &indices,bool reviewed=false);
    Q_INVOKABLE bool translate(const QString &target,bool toEnglish);
    Q_INVOKABLE bool saveReferences(const QString &target);
    Q_INVOKABLE QVariantMap passage(int number) const;
    Q_INVOKABLE bool speak(int number,int speed);
#ifdef Q_OS_WIN
    // Optional native PCM output. No path, markup or device is chosen by a document.
    bool speakToStream(int number,int speed,IStream *destination);
#endif
    Q_INVOKABLE void pauseSpeech();
    Q_INVOKABLE void stopSpeech();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
signals:
    void changed();
    void resultsChanged();
    void speechChanged();
private:
    struct Speech;
    struct Result;
    struct Volume {
        QString path;
        qint64 size,modified;
        bool pdf,strict;
        int review;
        QList<ResearchIndex::Passage> passages;
        bool valid() const;
    };
    using Action=std::function<void(Result &,const std::stop_token &,const ResearchIndex::Progress &)>;
    bool start(const QString &task,Action action);
    bool fail(const QString &text);
    bool current() const;
    bool validGroup() const;
    void clearGroup();
    QString destination(const QString &target,const QString &suffix) const;
    bool readNext();
    void tick();
    QString m_source,m_task,m_message,m_query,m_answer;
    QVariantList m_results,m_sources;
    QVariantMap m_overview,m_spoken;
    qint64 m_length=0,m_modified=0;
    quint64 m_serial=0;
    bool m_pdf=false,m_paused=false;
    bool m_keep=false,m_strict=false;
    int m_progress=0,m_speaking=-1,m_reviewCount=0;
    std::shared_ptr<ResearchIndex> m_index;
    QList<Volume> m_kept;
    std::shared_ptr<ResearchIndex> m_group;
    QVariantMap m_topics,m_comparison;
    std::unique_ptr<Speech> m_speech;
    QTimer m_timer;
    std::stop_source m_stop;
    QThread *m_thread=nullptr;
};
} // namespace mread
