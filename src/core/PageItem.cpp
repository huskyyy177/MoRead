#include "PageItem.h"
#include "ReaderEngine.h"

#include <QEasingCurve>
#include <QPainter>
#include <QQuickWindow>
#include <QPicture>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <cmath>
#include <utility>

namespace mread {

PageItem::PageItem(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(QQuickItem::ItemHasContents, true);
    setClip(true);
    m_anim.setDuration(300);
    m_anim.setStartValue(0.0);
    m_anim.setEndValue(1.0);
    m_anim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_progress = v.toReal();
        update();
    });
    connect(&m_anim, &QVariantAnimation::finished, this, [this]() { finishAnimation(); });
}

void PageItem::setEngine(ReaderEngine *engine)
{
    if (m_engine == engine)
        return;
    if (m_engine)
        m_engine->disconnect(this);
    dropFrames();
    m_engine = engine;
    if (m_engine) {
        connect(m_engine, &ReaderEngine::currentPageChanged, this, &PageItem::onCurrentPageChanged);
        connect(m_engine, &ReaderEngine::bookChanged, this, &PageItem::onBookChanged);
        connect(m_engine, &ReaderEngine::presentationChanged, this, &PageItem::onPresentationChanged);
        // Re-pagination (font/theme/dual/viewport) may shift the current page by
        // one; that is a reflow, not a page turn, and must not slide.
        auto markLayoutChange = [this]() {
            m_layoutChangeTimer.restart();
            invalidateCache();
        };
        connect(m_engine, &ReaderEngine::settingsChanged, this, markLayoutChange);
        connect(m_engine, &ReaderEngine::viewChanged, this, markLayoutChange);
        connect(m_engine, &ReaderEngine::totalPagesChanged, this, markLayoutChange);
        connect(m_engine, &ReaderEngine::zoomChanged, this, [this]() { invalidateCache(); });
        connect(m_engine, &ReaderEngine::selectionChanged, this, [this]() { invalidateCache(); });
        connect(m_engine, &ReaderEngine::annotationsChanged, this, [this]() { invalidateCache(); });
        connect(m_engine, &ReaderEngine::inkChanged, this, [this]() {
            // While a stroke is in progress, keep the cached base page and only redraw
            // the in-progress stroke on top (see ReaderEngine::paintActiveInk).
            if (m_engine && m_engine->inkActive() && !m_animating) {
                polish();
            } else {
                invalidateCache();
            }
        });
        connect(m_engine, &ReaderEngine::penModeChanged, this, [this]() { invalidateCache(); });
        m_displayedPage = m_engine->currentPage();
        pushSize();
    }
    emit engineChanged();
    invalidateCache();
}

void PageItem::invalidateCache()
{
    m_cacheValid = false;
    if (isVisible()) polish();
    else update();
}

void PageItem::pushSize()
{
    if (!m_engine || width() < 60.0 || height() < 60.0)
        return;
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    m_engine->setViewSize(width(), height(), dpr);
}

void PageItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        finishAnimation();
        invalidateCache();
        pushSize();
    }
}

void PageItem::finishAnimation()
{
    if (!m_animating)
        return;
    m_animating = false;
    m_displayedPage = m_toPage;
    m_previous = {};
    if (!m_cacheValid) polish();
    update();
}

void PageItem::onBookChanged()
{
    dropFrames();
    if (m_engine) {
        m_displayedPage = m_engine->currentPage();
        pushSize();
    }
    invalidateCache();
}

void PageItem::onPresentationChanged()
{
    invalidateCache();
}

void PageItem::onCurrentPageChanged()
{
    if (!m_engine)
        return;
    const int newPage = m_engine->currentPage();
    const bool afterRelayout = m_layoutChangeTimer.isValid() && m_layoutChangeTimer.elapsed() < 180;
    if (!isVisible() || m_engine->loading() || m_engine->scrolling() || newPage == m_displayedPage || afterRelayout) {
        if (m_animating) {
            m_anim.stop();
            m_animating = false;
            m_previous = {};
        }
        m_displayedPage = newPage;
        invalidateCache();
        return;
    }
    if (m_animating) {
        // Complete the previous transition instantly before starting the next one.
        m_anim.stop();
        m_animating = false;
        m_displayedPage = m_toPage;
        m_previous = {};
    }
    const int step = m_engine->spreadStep();
    const int delta = newPage - m_displayedPage;
    if (m_engine->pageAnimation() && !m_engine->stripMode() && std::abs(delta) == step) {
        startTurn(m_displayedPage, newPage, (delta > 0) != m_engine->rightToLeftPages() ? 1 : -1);
    } else {
        m_displayedPage = newPage;
        invalidateCache();
    }
}

void PageItem::startTurn(int from, int to, int direction)
{
    if (m_anim.state() == QAbstractAnimation::Running)
        m_anim.stop();
    m_progress = 0;
    m_previous = std::move(m_page);
    m_page = {};
    m_animating = !m_previous.layers.isEmpty();
    m_fromPage = from;
    m_toPage = to;
    m_direction = direction;
    m_anim.setDuration(300);
    if (m_animating) m_anim.start();
    else m_displayedPage = m_toPage;
    invalidateCache();
}

void PageItem::dropFrames()
{
    m_anim.stop();
    m_animating = false;
    m_previous = {};
    m_page = {};
    m_background = {};
    m_handwriting = {};
    m_cacheValid = false;
    if (m_engine) m_displayedPage = m_engine->currentPage();
}

void PageItem::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickItem::itemChange(change, data);
    if (change == ItemVisibleHasChanged && !data.boolValue) {
        dropFrames();
        update();
    } else if (change == ItemDevicePixelRatioHasChanged || change == ItemVisibleHasChanged
               || (change == ItemSceneChange && data.window)) {
        pushSize();
        invalidateCache();
    }
}

namespace {
void hints(QPainter &p)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
}

template <class Paint>
void raster(PageLayers &out, const QRectF &rect, qreal dpr, Paint draw)
{
    if (rect.isEmpty()) return;
    const auto pixels = QTransform::fromScale(dpr, dpr).mapRect(rect).toAlignedRect();
    const QRectF aligned(pixels.x() / dpr, pixels.y() / dpr, pixels.width() / dpr, pixels.height() / dpr);
    QImage bitmap(pixels.size(), QImage::Format_ARGB32_Premultiplied);
    if (bitmap.isNull()) return;
    bitmap.setDevicePixelRatio(dpr);
    bitmap.fill(Qt::transparent);
    QPainter painter(&bitmap);
    hints(painter);
    painter.translate(-aligned.topLeft());
    draw(painter);
    painter.end();
    bitmap.setDevicePixelRatio(1);
    appendImage(out, bitmap, PageLayer::allocate(), bitmap.rect(), aligned, rect);
}

template <class Paint>
void overlay(PageLayers &out, const QRectF &stage, qreal dpr, Paint draw)
{
    QPicture recording;
    QPainter recorder(&recording);
    hints(recorder);
    draw(recorder);
    recorder.end();
    auto area = recording.boundingRect();
    if (area.isEmpty()) return;
    // Keep only the screen area touched by the live pen or annotation layer.
    const auto bounds = QRectF(area.adjusted(-3, -3, 3, 3)).intersected(stage);
    raster(out, bounds, dpr, [&](QPainter &p) {
        p.scale(qreal(recording.logicalDpiX()) / p.device()->logicalDpiX(),
                qreal(recording.logicalDpiY()) / p.device()->logicalDpiY());
        p.drawPicture(QPointF(), recording);
    });
}

// One group per paper/background/ink plane. Texture handles never leave the
// scene graph thread. An unchanged image can move or be clipped without upload.
class Plane final : public QSGTransformNode
{
    struct Entry {
        QSGNode *node;
        quint64 serial;
        int fragment;
    };
    QSGOpacityNode *opacity = new QSGOpacityNode;
    QList<Entry> entries;
public:
    quint64 revision = 0;
    Plane() { appendChildNode(opacity); }

    void place(qreal x, qreal alpha)
    {
        QMatrix4x4 mat;
        mat.translate(float(x), 0);
        if (mat != matrix()) setMatrix(mat);
        if (!qFuzzyCompare(opacity->opacity(), alpha)) opacity->setOpacity(alpha);
    }

    void sync(QQuickWindow *window, const PageLayers &layers, quint64 version)
    {
        if (revision == version) return;
        QList<Entry> next;
        next.reserve(layers.size());
        for (const auto &part : layers) {
            if (part.target.isEmpty()) continue;
            QSGNode *node = nullptr;
            for (auto &old : entries) {
                if (old.node && old.serial == part.serial && old.fragment == part.fragment) {
                    node = std::exchange(old.node, nullptr);
                    break;
                }
            }
            if (part.serial) {
                auto *image = static_cast<QSGImageNode *>(node);
                if (!image) {
                    auto *texture = window->createTextureFromImage(part.crop.isEmpty() ? part.bitmap : part.bitmap.copy(part.crop));
                    if (!texture) continue;
                    image = window->createImageNode();
                    if (!image) { delete texture; continue; }
                    image->setOwnsTexture(true);
                    image->setTexture(texture);
                    image->setFiltering(QSGTexture::Linear);
                    node = image;
                }
                image->setRect(part.target);
                image->setSourceRect(part.source);
            } else {
                auto *base = static_cast<QSGRectangleNode *>(node);
                if (!base) base = window->createRectangleNode();
                if (!base) continue;
                base->setRect(part.target);
                base->setColor(part.fill);
                node = base;
            }
            next.append({node, part.serial, part.fragment});
        }
        for (const auto &old : std::as_const(entries)) {
            if (!old.node) continue;
            opacity->removeChildNode(old.node);
            delete old.node;
        }
        QSGNode *before = opacity->firstChild();
        for (const auto &item : std::as_const(next)) {
            if (item.node == before) {
                before = before->nextSibling();
                continue;
            }
            if (item.node->parent()) opacity->removeChildNode(item.node);
            if (before) opacity->insertChildNodeBefore(item.node, before);
            else opacity->appendChildNode(item.node);
        }
        entries = std::move(next);
        revision = version;
    }
};

class ReadingScene final : public QSGNode
{
public:
    Plane *background = new Plane;
    Plane *previous = new Plane;
    Plane *page = new Plane;
    Plane *ink = new Plane;
    ReadingScene()
    {
        appendChildNode(background);
        appendChildNode(previous);
        appendChildNode(page);
        appendChildNode(ink);
    }
    void beginTurn()
    {
        // The current group is already on the GPU. Keep it as the outgoing
        // spread and use the empty plane for the new page.
        removeChildNode(previous);
        insertChildNodeBefore(previous, ink);
        std::swap(previous, page);
    }
};
}

void PageItem::updatePolish()
{
    if (!isVisible() || !window() || width() < 1 || height() < 1) return;
    const QRectF stage = boundingRect();
    const qreal dpr = window()->effectiveDevicePixelRatio();
    const auto theme = m_engine ? m_engine->theme() : QString();
    if (m_background.layers.isEmpty() || m_cacheSize != stage.size() ||
        !qFuzzyCompare(m_cacheDpr, dpr) || m_backgroundTheme != theme) {
        m_background = {};
        m_backgroundTheme = theme;
        m_cacheDpr = dpr;
        m_cacheSize = stage.size();
        raster(m_background.layers, stage, dpr, [&](QPainter &p) {
            if (m_engine) m_engine->paintStageBackground(&p, stage);
            else p.fillRect(stage, QColor(QStringLiteral("#E8E0D1")));
        });
        m_background.revision = PageLayer::allocate();
        m_cacheValid = false;
    }
    if (!m_cacheValid) {
        m_page = {};
        if (m_engine && m_engine->hasBook()) {
            const int page = m_animating ? m_toPage : m_displayedPage;
            const bool direct = m_engine->fixedLayout() && (m_engine->hasFixedText() || !m_engine->rotation())
                                && !qEnvironmentVariableIsSet("MOREAD_RASTER_PAGES");
            if (direct) {
                overlay(m_page.layers, stage, dpr, [&](QPainter &p) {
                    m_engine->paintSpread(&p, stage, page, 1, &m_page.layers);
                });
                // The Qt software image node can paint the unclipped source
                // above a zoomed viewport. Its backend has no GPU textures to
                // reuse, so composite fractional tile edges into one bounded
                // surface, retaining the native tile cache and worker queue.
                if (window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software) {
                    PageLayers frame;
                    raster(frame, stage, dpr, [&](QPainter &p) {
                        for (const auto &part : std::as_const(m_page.layers)) {
                            if (!part.serial) p.fillRect(part.target, part.fill);
                            else p.drawImage(part.target, part.bitmap, part.source.translated(part.crop.topLeft()));
                        }
                    });
                    m_page.layers.swap(frame);
                }
            } else {
                raster(m_page.layers, stage, dpr, [&](QPainter &p) { m_engine->paintSpread(&p, stage, page); });
            }
        }
        m_page.revision = PageLayer::allocate();
        m_cacheValid = true;
    }
    m_handwriting = {};
    if (m_engine && m_engine->inkActive()) {
        overlay(m_handwriting.layers, stage, dpr, [&](QPainter &p) { m_engine->paintActiveInk(&p, stage); });
        m_handwriting.revision = PageLayer::allocate();
    }
    update();
}

QSGNode *PageItem::updatePaintNode(QSGNode *node, UpdatePaintNodeData *)
{
    if (m_background.layers.isEmpty() || !isVisible() || !window()) {
        delete node;
        return nullptr;
    }
    auto *scene = node ? static_cast<ReadingScene *>(node) : new ReadingScene;
    scene->background->sync(window(), m_background.layers, m_background.revision);
    scene->ink->sync(window(), m_handwriting.layers, m_handwriting.revision);
    const auto shift = width() * m_direction;
    if (m_animating && window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software) {
        // Changing a child QSGTransformNode during a software page turn can
        // lose the parent item's translation and clip, even after the turn.
        // Composite the two cached rasters in stage coordinates instead.
        PageLayers frame;
        raster(frame, boundingRect(), m_cacheDpr, [&](QPainter &p) {
            const auto slide = [&](const Frame &f, qreal dx, qreal alpha) {
                p.setOpacity(alpha);
                for (const auto &part : f.layers)
                    p.drawImage(part.target.translated(dx, 0), part.bitmap, part.source.translated(part.crop.topLeft()));
            };
            slide(m_previous, -shift * m_progress * 0.11, 1 - m_progress * 0.92);
            slide(m_page, shift * (1 - m_progress) * 0.15, qMin(1.0, m_progress * 1.25));
        });
        scene->page->sync(window(), frame, PageLayer::allocate());
        return scene;
    }
    if (m_animating && m_previous.revision && scene->page->revision == m_previous.revision)
        scene->beginTurn();
    scene->previous->sync(window(), m_previous.layers, m_previous.revision);
    scene->page->sync(window(), m_page.layers, m_page.revision);
    if (m_animating) {
        scene->previous->place(-shift * m_progress * 0.11, 1 - m_progress * 0.92);
        scene->page->place(shift * (1 - m_progress) * 0.15, qMin(1.0, m_progress * 1.25));
    } else {
        scene->page->place(0, 1);
    }
    return scene;
}

} // namespace mread
