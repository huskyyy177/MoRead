#pragma once
#include <QColor>
#include <QImage>
#include <QRectF>
#include <QVector>
#include <atomic>

namespace mread {

// Immutable image data prepared on the GUI thread. Serial numbers identify
// decoded images for the lifetime of the process, independent of placement.
struct PageLayer {
    QRectF target;
    QRectF source;
    QImage bitmap;
    QColor fill;
    quint64 serial = 0;
    int fragment = 0;
    QRect crop;

    static quint64 allocate()
    {
        static std::atomic<quint64> serial{1};
        return serial.fetch_add(1, std::memory_order_relaxed);
    }
};
using PageLayers = QVector<PageLayer>;

inline void appendImage(PageLayers &out, const QImage &bitmap, quint64 id, const QRectF &src,
                        const QRectF &dest, const QRectF &clip)
{
    const auto visible = dest.intersected(clip);
    if (bitmap.isNull() || visible.isEmpty() || src.isEmpty()) return;
    const auto sx = src.width() / dest.width(), sy = src.height() / dest.height();
    const auto region = QRectF(src.x() + (visible.x() - dest.x()) * sx, src.y() + (visible.y() - dest.y()) * sy,
                               visible.width() * sx, visible.height() * sy);
    if (bitmap.width() <= 4096 && bitmap.height() <= 4096) {
        out.append({visible, region, bitmap, {}, id});
        return;
    }
    // A scroll comic can be much taller than the graphics device limit.
    // Upload only intersecting source bands and leave a filter gutter.
    constexpr int side = 2048;
    const auto pixels = region.toAlignedRect().intersected(bitmap.rect());
    for (int y = pixels.top() / side * side; y <= pixels.bottom(); y += side) {
        for (int x = pixels.left() / side * side; x <= pixels.right(); x += side) {
            const QRect core = QRect(x, y, side, side).intersected(bitmap.rect());
            const QRect padded = core.adjusted(-1, -1, 1, 1).intersected(bitmap.rect());
            const QRectF part = region.intersected(core);
            if (part.isEmpty()) continue;
            const auto target = QRectF(dest.x() + (part.x() - src.x()) / sx, dest.y() + (part.y() - src.y()) / sy,
                                       part.width() / sx, part.height() / sy);
            // Defer the actual crop to the scene graph and skip it entirely
            // when the same fragment is already resident as a texture.
            PageLayer layer{target, part.translated(-padded.topLeft()), bitmap, {}, id, 1 + x / side + (y / side) * 65536};
            layer.crop = padded;
            out.append(std::move(layer));
        }
    }
}
} // namespace mread
