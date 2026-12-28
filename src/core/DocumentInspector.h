#pragma once

#include <QImage>
#include <QMap>
#include <QObject>
#include <QThread>
#include <QVariantMap>
#include <stop_token>

namespace mread {

class ReaderEngine;
class ResearchDesk;
struct WordLayer;

// One private, disposable inspection session per reader. A file chosen on
// the shelf is not opened by BookLoader, catalogued, indexed or copied.
class DocumentInspector final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QObject *research READ research CONSTANT)
    Q_PROPERTY(bool ocrAvailable READ ocrAvailable CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QVariantMap report READ report NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap page READ page NOTIFY pageChanged)
    Q_PROPERTY(QVariantMap comparison READ comparison NOTIFY pageChanged)
    Q_PROPERTY(QVariantMap visualSummary READ visualSummary NOTIFY visualChanged)
    Q_PROPERTY(QVariantMap inkSummary READ inkSummary NOTIFY inkChanged)
    Q_PROPERTY(bool confirmedOnly READ confirmedOnly WRITE setConfirmedOnly NOTIFY visualChanged)
    Q_PROPERTY(bool canUseBody READ canUseBody NOTIFY visualChanged)
    Q_PROPERTY(QVariantMap differences READ differences NOTIFY differencesChanged)
    Q_PROPERTY(QVariantMap pair READ pair NOTIFY pairChanged)
    Q_PROPERTY(QString revisionName READ revisionName NOTIFY differencesChanged)
    Q_PROPERTY(QString image READ image NOTIFY pageChanged)
    Q_PROPERTY(QString revealedImage READ revealedImage NOTIFY pageChanged)
    Q_PROPERTY(bool attached READ attached NOTIFY changed)
public:
    explicit DocumentInspector(ReaderEngine *reader);
    ~DocumentInspector() override;
    bool available() const;
    QObject *research() const;
    Q_INVOKABLE bool prepareResearch();
    bool ocrAvailable() const;
    bool busy() const { return m_busy; }
    int progress() const { return m_progress; }
    bool attached() const { return m_attached; }
    QString message() const { return m_message; }
    QString fileName() const;
    QVariantMap report() const { return m_report; }
    QVariantMap page() const { return m_page; }
    QVariantMap comparison() const { return m_comparison; }
    QVariantMap visualSummary() const { return m_visualSummary; }
    QVariantMap inkSummary() const { return m_inkSummary; }
    bool confirmedOnly() const { return m_confirmedOnly; }
    void setConfirmedOnly(bool enabled);
    bool canUseBody() const;
    QVariantMap differences() const { return m_differences; }
    QVariantMap pair() const { return m_pair; }
    QString revisionName() const;
    QString image() const { return m_image; }
    QString revealedImage() const { return m_revealed; }

    Q_INVOKABLE bool inspectCurrent();
    Q_INVOKABLE bool inspectFile(const QString &source);
    Q_INVOKABLE bool unlock(const QString &password, const QString &certificate = {});
    Q_INVOKABLE bool showPage(int number, const QString &plate = {});
    Q_INVOKABLE bool magnifyObject(int index, int part = -1);
    Q_INVOKABLE bool setProof(const QString &path, int intent, int limit, const QString &plate, bool reset);
    Q_INVOKABLE bool toggleLayer(int index);
    Q_INVOKABLE bool measureInks();
    Q_INVOKABLE bool compareVisible();
    Q_INVOKABLE bool compareAll();
    Q_INVOKABLE bool comparePdf(const QString &revision);
    Q_INVOKABLE bool showDifference(int index);
    Q_INVOKABLE bool saveDifferences(const QString &target);
    Q_INVOKABLE void closeDifferences();
    Q_INVOKABLE bool saveReport(const QString &target, bool includeMetadata = false);
    Q_INVOKABLE bool exportFiltered(const QString &target);
    Q_INVOKABLE bool exportReadingCopy(const QString &target,const QString &kind);
    Q_INVOKABLE bool prepareCopy();
    Q_INVOKABLE bool exportEditedCopy(const QString &target,const QString &kind,const QVariantMap &edits);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
    static QVariantMap compare(const QVariantList &objects, const WordLayer &visible);
    static void filterVisualRisks(QVariantMap &comparison, const QVariantList &objects,
                                  const QVariantList &alerts, bool truncated);
signals:
    void changed();
    void reportChanged();
    void pageChanged();
    void detailReady(int page, int index, int part, const QString &pixels);
    void visualChanged();
    void copyReady(const QVariantList &units);
    void copySaved();
    void differencesChanged();
    void pairChanged();
    void inkChanged();
private:
    struct Context;
    struct Result;
    bool start(const QString &source, const QString &password, const QString &certificate, bool attached);
    bool request(const QString &op, int page = -1, const QString &argument = {}, const QString &password = {},
                 const QVariantList &toggled = {}, const QVariantMap &edits = {},
                 const QString &profilePath = {}, const QVariantMap &proof = {});
    bool fail(const QString &reason);
    bool unchanged() const;
    QString destination(const QString &text, const QString &extension) const;
    void finish(const QString &op, const Result &result);
    void clearPage();
    void finishInks(const Result &result);
    bool startVisual(bool all);
    void nextVisual();
    void finishVisual(const QString &message);
    void refreshVisual();
    QVariantList confirmedSelection() const;
    bool differenceJob(int index);
    bool revisionUnchanged() const;
    ReaderEngine *m_reader;
    ResearchDesk *m_research;
    void clearSource();
    QThread m_thread;
    Context *m_context = nullptr;
    std::stop_source m_stop, m_sessionStop;
    bool m_busy = false, m_attached = false, m_inference = false;
    quint64 m_serial = 0;
    int m_progress = 0;
    QString m_message, m_source, m_certificate;
    qint64 m_size = 0, m_modified = 0;
    QVariantMap m_report, m_page, m_comparison;
    QVariantMap m_inkSummary;
    QVariantList m_inkPages;
    bool m_measuring=false,m_stopInks=false;
    QMap<int,QVariantMap> m_visual;
    QVariantMap m_visualSummary;
    QList<int> m_visualQueue;
    int m_visualTotal=0;
    bool m_confirmedOnly=false;
    QVariantMap m_differences,m_pair;
    QString m_revision;
    qint64 m_revisionSize=0,m_revisionModified=0;
    bool m_comparing=false;
    QImage m_pixels;
    QString m_image, m_revealed;
};

} // namespace mread
