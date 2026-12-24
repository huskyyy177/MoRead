#include "ReaderEngine.h"
#include <cmath>

namespace mread {

void ReaderEngine::setRightToLeftPages(bool value)
{
    if (!m_book || m_rtlPages == value) return;
    if (m_inkActive) clearInkState();
    m_rtlPages = value;
    persistBookSettings();
    emit viewChanged();
    emit presentationChanged();
}

void ReaderEngine::setStripMode(bool value)
{
    if (!comic() || value == m_stripMode) return;
    auto position = currentLocation();
    if (m_inkActive) clearInkState();
    clearSelection();
    m_stripMode = value;
    m_continuous = false;
    m_fitWidth = false;
    m_fitHeight = false;
    m_fixedZoom = 1.0;
    m_panX = m_panY = m_scrollOffset = 0.0;
    position.panFraction.reset();
    position.scrollOffset = 0.0;
    m_anchor = position;
    if (m_geometryValid) setViewSize(m_stageSize.width(), m_stageSize.height(), m_dpr);
    persistBookSettings();
    m_scrollSaveTimer.start();
    emit settingsChanged();
    emit viewChanged();
    emit zoomChanged();
    emit presentationChanged();
}

qreal ReaderEngine::stripPageHeight(int page) const
{
    qreal w = 0.0, h = 0.0;
    if (!fixedPageSize(page, &w, &h) || w <= 0.0 || h <= 0.0)
        return qMax(1.0, m_stageSize.height());
    return qMax(1.0, m_stageSize.width() * m_fixedZoom * h / w);
}

QList<QPair<int, QRectF>> ReaderEngine::stripTiles() const
{
    QList<QPair<int, QRectF>> result;
    if (!stripMode() || m_totalPages <= 0 || !m_geometryValid) return result;
    const qreal width = m_stageSize.width() * m_fixedZoom;
    const qreal x = (m_stageSize.width() - width) * 0.5 + m_panX;
    qreal top = -m_scrollOffset * stripPageHeight(m_currentPage);
    for (int page = m_currentPage; page < m_totalPages && top < m_stageSize.height(); ++page) {
        const qreal height = stripPageHeight(page);
        result.append({page, QRectF(x, top, width, height)});
        top += height;
    }
    return result;
}

QRectF ReaderEngine::stripPageRect(int page) const
{
    if (page < m_currentPage) return {};
    for (const auto &tile : stripTiles())
        if (tile.first == page) return tile.second;
    return {};
}

qreal ReaderEngine::restoredScroll(qreal offset) const
{
    if (stripMode()) {
        qreal end = 1.0;
        if (m_geometryValid && m_currentPage == m_totalPages - 1)
            end = qMax(0.0, 1.0 - m_stageSize.height() / stripPageHeight(m_currentPage));
        return qBound(0.0, offset, end);
    }
    return m_currentPage + spreadStep() < m_totalPages && !canPan() ? offset : 0.0;
}

void ReaderEngine::scrollStrip(qreal pixels)
{
    if (!std::isfinite(pixels) || !m_geometryValid || !m_totalPages) return;
    int page = m_currentPage;
    qreal height = stripPageHeight(page);
    qreal y = m_scrollOffset * height + pixels;
    while (y < 0 && page > 0) {
        height = stripPageHeight(--page);
        y += height;
    }
    while (y >= height && page < m_totalPages - 1) {
        y -= height;
        height = stripPageHeight(++page);
    }
    const qreal limit = page == m_totalPages - 1 ? qMax(0.0, height - m_stageSize.height()) : height;
    const qreal offset = qBound(0.0, y, limit) / height;
    if (page == m_currentPage && qAbs(offset - m_scrollOffset) < 1e-10) return;
    m_scrolling = true;
    if (page == m_currentPage) {
        m_scrollOffset = offset;
        emit presentationChanged();
        emit inkStateChanged();
        emit readingScrolled();
    } else {
        Locator loc = buildLocator(page, -1, {}, progressAt(page), page);
        loc.scrollOffset = offset;
        loc.panFraction = panFraction();
        updateCurrentFromGlobal(page, false, false, loc);
    }
    m_scrolling = false;
    m_scrollSaveTimer.start();
}

} // namespace mread
