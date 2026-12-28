#pragma once

#include <QObject>
#include <QStringList>
#include <memory>

namespace mread {
class ReaderEngine;
class PublicationView final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool supported READ supported NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QStringList chapters READ chapters NOTIFY changed)
    Q_PROPERTY(int chapter READ chapter NOTIFY changed)
    Q_PROPERTY(int leaf READ leaf NOTIFY changed)
    Q_PROPERTY(int leaves READ leaves NOTIFY changed)
    Q_PROPERTY(bool paged READ paged NOTIFY changed)
    Q_PROPERTY(bool fixed READ fixed NOTIFY changed)
    Q_PROPERTY(bool inSpine READ inSpine NOTIFY changed)
    Q_PROPERTY(bool canBack READ canBack NOTIFY changed)
    Q_PROPERTY(bool vertical READ vertical NOTIFY changed)
    Q_PROPERTY(bool readerStyle READ readerStyle WRITE setReaderStyle NOTIFY changed)
    Q_PROPERTY(double zoom READ zoom NOTIFY changed)
    Q_PROPERTY(QString selectionText READ selectionText NOTIFY interactionChanged)
    Q_PROPERTY(QString feedback READ feedback NOTIFY interactionChanged)
    Q_PROPERTY(bool linked READ linked NOTIFY interactionChanged)
    Q_PROPERTY(int painted READ painted NOTIFY interactionChanged)
public:
    explicit PublicationView(ReaderEngine *engine);
    ~PublicationView() override;
    bool supported() const;
    bool active() const;
    QString message() const;
    QStringList chapters() const;
    int chapter() const;
    int leaf() const;
    int leaves() const;
    double zoom() const;
    bool paged() const;
    bool fixed() const;
    bool inSpine() const;
    bool vertical() const;
    bool canBack() const;
    bool readerStyle() const;
    QString selectionText() const;
    QString feedback() const;
    bool linked() const;
    int painted() const;
    void setReaderStyle(bool value);
    Q_INVOKABLE void open(QObject *window, int header);
    Q_INVOKABLE void close();
    Q_INVOKABLE void jump(int index, bool last=false);
    Q_INVOKABLE void step(int direction);
    Q_INVOKABLE void seek(int leaf);
    Q_INVOKABLE void configure(bool paged,double zoom);
    Q_INVOKABLE void resize(int header=-1);
    Q_INVOKABLE void sync();
    Q_INVOKABLE bool syncExact();
    Q_INVOKABLE void followReader();
    Q_INVOKABLE bool useSelection();
    Q_INVOKABLE QString annotate(const QString &type, const QString &color, const QString &note = {});
    Q_INVOKABLE void find(const QString &query);
    Q_INVOKABLE void showResult(int index);
    Q_INVOKABLE void showAnnotation(const QString &id);
    Q_INVOKABLE void back();
signals:
    void changed();
    void loaded();
    void synced();
    void anchorChanged();
    void interactionChanged();
    void findRequested();
private:
    struct Session;
    std::shared_ptr<Session> d;
    ReaderEngine *m_reader;
    QString m_error;
    void locate(int chapter, int first, int last, bool explicitJump, bool select=false);
    bool m_com = false;
    bool applyPosition(bool exactOnly);
};
} // namespace mread
