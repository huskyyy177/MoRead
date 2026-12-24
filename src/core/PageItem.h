#pragma once

#include "ReaderEngine.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QVariantAnimation>

namespace mread {

class PageItem : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(mread::ReaderEngine *engine READ engine WRITE setEngine NOTIFY engineChanged)

public:
    explicit PageItem(QQuickItem *parent = nullptr);

    ReaderEngine *engine() const { return m_engine; }
    void setEngine(ReaderEngine *engine);

    void updatePolish() override;
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

signals:
    void engineChanged();

private slots:
    void onCurrentPageChanged();
    void onBookChanged();
    void onPresentationChanged();

private:
    void pushSize();
    void startTurn(int from, int to, int direction);
    void finishAnimation();
    void invalidateCache();
    void dropFrames();

    QPointer<ReaderEngine> m_engine;
    int m_displayedPage = 0;
    bool m_animating = false;
    int m_fromPage = 0;
    int m_toPage = 0;
    int m_direction = 1;
    QVariantAnimation m_anim;
    QElapsedTimer m_layoutChangeTimer;

    // The render thread only consumes immutable images and geometry. Page
    // decoding, layout and access to reader QObjects stay on the GUI thread.
    struct Frame {
        PageLayers layers;
        quint64 revision = 0;
    };
    Frame m_background, m_page, m_previous, m_handwriting;
    QString m_backgroundTheme;
    qreal m_progress = 0;
    QSizeF m_cacheSize;
    qreal m_cacheDpr = 1.0;
    bool m_cacheValid = false;
};

} // namespace mread
