#include "trace_time_bar_items.h"

#include <QCursor>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>

#include "timeline_view_math.h"
#include "trace_timeline_model.h"

using trace::Category;
using trace::kCategoryCount;

namespace {

// Same colours as TraceTimelineItem / TraceOverviewItem, index = Category.
const QColor kCategoryColors[kCategoryCount] = {
    QColor(0xc9, 0xce, 0xd3), // Compute
    QColor(0x4c, 0xaf, 0x50), // Send
    QColor(0xd9, 0x53, 0x4f), // Recv
    QColor(0x3b, 0x82, 0xf6), // Collective
    QColor(0x6b, 0x72, 0x80), // OtherMpi
    QColor(0xe0, 0xb8, 0x4a), // Wait
};
// Same as the timeline's cursor (red line, green tint).
const QColor kCursorLine(0xff, 0x00, 0x00);
const QColor kCursorArea(0x00, 0xff, 0x00, 0x50);
const QColor kFrame(0x11, 0x18, 0x27);
const QColor kOutsideView(0x00, 0x00, 0x00, 0x38);
const QColor kGrid(0x11, 0x18, 0x27, 0x50);
const QColor kHover(0x11, 0x18, 0x27, 0xa0);

// Stack order of the magnifier, bottom up: MPI states first so they stand out, Compute on top.
constexpr std::array<Category, kCategoryCount> kStackOrder = {
    Category::Wait, Category::Recv, Category::Send, Category::Collective, Category::OtherMpi, Category::Compute};

void drawCursor(QPainter *p, qreal x0, qreal x1, qreal h, qreal w)
{
    const qreal a = std::max<qreal>(0, x0);
    const qreal b = std::min<qreal>(w, std::max(x1, x0 + 2)); // at least 2 px wide
    if (b > a)
        p->fillRect(QRectF(a, 0, b - a, h), kCursorArea);
    if (x0 >= -1 && x0 <= w)
        p->fillRect(QRectF(std::min(x0, w - 2), 0, 2, h), kCursorLine);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// TraceRunStripItem

TraceRunStripItem::TraceRunStripItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    setOpaquePainting(true);
}

QObject *TraceRunStripItem::model() const
{
    return m_model;
}

void TraceRunStripItem::setModel(QObject *model)
{
    auto *m = qobject_cast<TraceTimelineModel *>(model);
    if (m == m_model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = m;
    if (m_model) {
        connect(m_model, &TraceTimelineModel::changed, this, [this] {
            // Only a new overview changes the strip (detail windows do not).
            const auto o = m_model ? m_model->overview() : nullptr;
            if (o.get() != m_cacheStore) {
                m_cache = {};
                update();
            }
        });
    }
    m_cache = {};
    emit modelChanged();
    update();
}

void TraceRunStripItem::setViewStartNs(qint64 ns)
{
    if (ns == m_viewStart)
        return;
    m_viewStart = ns;
    emit viewChanged();
    update();
}

void TraceRunStripItem::setViewEndNs(qint64 ns)
{
    if (ns == m_viewEnd)
        return;
    m_viewEnd = ns;
    emit viewChanged();
    update();
}

void TraceRunStripItem::setCursorNs(qint64 ns)
{
    if (ns == m_cursor)
        return;
    m_cursor = ns;
    emit cursorChanged();
    update();
}

void TraceRunStripItem::setCursorWidthNs(qint64 ns)
{
    ns = std::max<qint64>(0, ns);
    if (ns == m_cursorWidth)
        return;
    m_cursorWidth = ns;
    emit cursorChanged();
    update();
}

qint64 TraceRunStripItem::traceLength() const
{
    return m_model ? m_model->traceLengthNs() : 0;
}

qint64 TraceRunStripItem::nsAt(qreal x) const
{
    const qint64 len = traceLength();
    if (len <= 0 || width() <= 0)
        return 0;
    return std::clamp<qint64>(qint64(std::llround(x / width() * double(len))), 0, len);
}

qreal TraceRunStripItem::xOf(qint64 ns) const
{
    const qint64 len = traceLength();
    return len > 0 ? qreal(double(ns) / double(len) * width()) : 0;
}

void TraceRunStripItem::pressAt(qreal x)
{
    const qint64 len = traceLength();
    if (len <= 0)
        return;
    const qreal x0 = xOf(m_viewStart);
    const qreal x1 = xOf(m_viewEnd);
    const bool partial = m_viewEnd > m_viewStart && (m_viewStart > 0 || m_viewEnd < len);
    // The frame is grabbable with a few pixels of slack (it may be thinner than a finger).
    if (partial && x >= x0 - 3 && x <= std::max(x1, x0 + 6) + 3) {
        m_drag = Drag::View;
        m_dragOffset = nsAt(x) - m_viewStart;
        return;
    }
    m_drag = Drag::Seek;
    emit seekRequested(std::min(nsAt(x), std::max<qint64>(0, len - 1)));
}

void TraceRunStripItem::dragTo(qreal x)
{
    const qint64 len = traceLength();
    if (len <= 0)
        return;
    if (m_drag == Drag::Seek) {
        emit seekRequested(std::min(nsAt(x), std::max<qint64>(0, len - 1)));
    } else if (m_drag == Drag::View) {
        const qint64 span = std::clamp<qint64>(m_viewEnd - m_viewStart, 1, len);
        const qint64 start = std::clamp<qint64>(nsAt(x) - m_dragOffset, 0, len - span);
        if (start != m_viewStart)
            emit viewMoved(start, start + span);
    }
}

void TraceRunStripItem::release()
{
    m_drag = Drag::None;
}

void TraceRunStripItem::mousePressEvent(QMouseEvent *event)
{
    pressAt(event->position().x());
    event->accept();
}

void TraceRunStripItem::mouseMoveEvent(QMouseEvent *event)
{
    dragTo(event->position().x());
    setHover(nsAt(event->position().x()));
    event->accept();
}

void TraceRunStripItem::mouseReleaseEvent(QMouseEvent *event)
{
    release();
    event->accept();
}

void TraceRunStripItem::hoverMoveEvent(QHoverEvent *event)
{
    setHover(nsAt(event->position().x()));
    const qreal x = event->position().x();
    const bool onFrame = m_viewEnd > m_viewStart && x >= xOf(m_viewStart) - 3
        && x <= std::max(xOf(m_viewEnd), xOf(m_viewStart) + 6) + 3
        && (m_viewStart > 0 || m_viewEnd < traceLength());
    setCursor(onFrame ? Qt::OpenHandCursor : Qt::PointingHandCursor);
}

void TraceRunStripItem::hoverLeaveEvent(QHoverEvent *)
{
    setHover(-1);
}

void TraceRunStripItem::setHover(qint64 ns)
{
    if (ns == m_hover)
        return;
    m_hover = ns;
    emit hoverChanged();
    update();
}

void TraceRunStripItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        m_cache = {};
}

void TraceRunStripItem::rebuildCache()
{
    const int w = int(width());
    const int h = int(height());
    const auto overview = m_model ? m_model->overview() : nullptr;
    m_cacheStore = overview.get();
    m_cache = QImage(std::max(1, w), std::max(1, h), QImage::Format_RGB32);
    m_cache.fill(kCategoryColors[int(Category::Compute)]);
    if (!overview || w <= 0 || h <= 0)
        return;
    const trace::Pyramid &p = overview->pyramid;
    if (p.levels <= 0 || p.data.isEmpty())
        return;
    // All ranks combined per column from level 0: summed category shares, Compute = rest; the
    // largest wins (ties go to the MPI category). Built once per overview and size.
    const int bins = p.binsPerLevel[0];
    const QVector<QVector<quint16>> &level = p.data[0];
    QPainter painter(&m_cache);
    for (int x = 0; x < w; ++x) {
        const int b0 = std::min(bins - 1, int(double(x) * bins / w));
        const int b1 = std::max(b0 + 1, std::min(bins, int(std::ceil(double(x + 1) * bins / w))));
        double share[kCategoryCount] = {};
        double total = 0;
        for (const QVector<quint16> &row : level) {
            if (row.size() < bins * kCategoryCount)
                continue;
            for (int b = b0; b < b1; ++b) {
                const quint16 *v = row.constData() + b * kCategoryCount;
                for (int c = 1; c < kCategoryCount; ++c)
                    share[c] += v[c];
                total += 65535;
            }
        }
        double mpi = 0;
        for (int c = 1; c < kCategoryCount; ++c)
            mpi += share[c];
        share[0] = std::max(0.0, total - mpi);
        int cat = 0;
        for (int c = 1; c < kCategoryCount; ++c)
            if (share[c] >= share[cat])
                cat = c;
        // MPI share as bar height, so busy and quiet phases differ at a glance.
        const double mpiShare = total > 0 ? std::clamp(mpi / total, 0.0, 1.0) : 0;
        const int barH = cat == 0 ? h : std::max(int(std::ceil(h * 0.35)), int(std::lround(h * (0.35 + 0.65 * mpiShare))));
        if (cat != 0)
            painter.fillRect(QRect(x, h - barH, 1, barH), kCategoryColors[cat]);
    }
}

void TraceRunStripItem::paint(QPainter *painter)
{
    const qreal w = width();
    const qreal h = height();
    if (m_cache.isNull() || m_cache.width() != int(w) || m_cache.height() != int(h))
        rebuildCache();
    painter->drawImage(0, 0, m_cache);
    const qint64 len = traceLength();
    if (len <= 0)
        return;

    // Outside the timeline's view dimmed, the view framed.
    if (m_viewEnd > m_viewStart) {
        const qreal x0 = xOf(std::clamp<qint64>(m_viewStart, 0, len));
        const qreal x1 = std::max(x0 + 2, xOf(std::clamp<qint64>(m_viewEnd, 0, len)));
        painter->fillRect(QRectF(0, 0, x0, h), kOutsideView);
        painter->fillRect(QRectF(x1, 0, w - x1, h), kOutsideView);
        painter->setPen(QPen(kFrame, 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(x0 + 1, 1, std::max<qreal>(0, x1 - x0 - 2), h - 2));
    }
    if (m_cursor >= 0)
        drawCursor(painter, xOf(m_cursor), xOf(std::min(len, m_cursor + m_cursorWidth)), h, w);
    if (m_hover >= 0)
        painter->fillRect(QRectF(xOf(m_hover), 0, 1, h), kHover);
}

// ---------------------------------------------------------------------------------------------
// TraceLupeItem

TraceLupeItem::TraceLupeItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    setOpaquePainting(true);
    setCursor(Qt::PointingHandCursor);
}

QObject *TraceLupeItem::model() const
{
    return m_model;
}

void TraceLupeItem::setModel(QObject *model)
{
    auto *m = qobject_cast<TraceTimelineModel *>(model);
    if (m == m_model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = m;
    if (m_model)
        connect(m_model, &TraceTimelineModel::changed, this, &TraceLupeItem::invalidate);
    emit modelChanged();
    invalidate();
}

void TraceLupeItem::setFromNs(qint64 ns)
{
    if (ns == m_from)
        return;
    m_from = ns;
    emit rangeChanged();
    invalidate();
}

void TraceLupeItem::setToNs(qint64 ns)
{
    if (ns == m_to)
        return;
    m_to = ns;
    emit rangeChanged();
    invalidate();
}

void TraceLupeItem::setCursorNs(qint64 ns)
{
    if (ns == m_cursor)
        return;
    m_cursor = ns;
    emit cursorChanged();
    update(); // grid and cursor are drawn over the cache
}

void TraceLupeItem::setCursorWidthNs(qint64 ns)
{
    ns = std::max<qint64>(0, ns);
    if (ns == m_cursorWidth)
        return;
    m_cursorWidth = ns;
    emit cursorChanged();
    update();
}

void TraceLupeItem::setSelectedRank(int rank)
{
    if (rank == m_selectedRank)
        return;
    m_selectedRank = rank;
    emit selectedRankChanged();
    invalidate();
}

void TraceLupeItem::invalidate()
{
    m_cacheValid = false;
    update();
}

qint64 TraceLupeItem::nsAt(qreal x) const
{
    if (m_to <= m_from || width() <= 0)
        return m_from;
    return m_from + qint64(std::llround(std::clamp<qreal>(x / width(), 0, 1) * double(m_to - m_from)));
}

qreal TraceLupeItem::xOf(qint64 ns) const
{
    if (m_to <= m_from)
        return 0;
    return qreal(double(ns - m_from) / double(m_to - m_from) * width());
}

qint64 TraceLupeItem::snappedNsAt(qreal x) const
{
    const qint64 ns = nsAt(x);
    const qint64 len = m_model ? m_model->traceLengthNs() : 0;
    qint64 best = ns;
    qreal bestDx = kSnapPx + 0.5;
    if (m_model) {
        for (bool forward : {true, false}) {
            // The event at ns itself counts too: look from just before / after it.
            const qint64 e = m_model->adjacentEventNs(forward ? ns - 1 : ns + 1, m_selectedRank, forward);
            if (e < 0)
                continue;
            const qreal dx = std::abs(xOf(e) - x);
            if (dx < bestDx) {
                bestDx = dx;
                best = e;
            }
        }
    }
    return len > 0 ? std::clamp<qint64>(best, 0, len - 1) : std::max<qint64>(0, best);
}

void TraceLupeItem::clickAt(qreal x)
{
    if (m_to <= m_from)
        return;
    emit seekRequested(snappedNsAt(x));
}

void TraceLupeItem::mousePressEvent(QMouseEvent *event)
{
    clickAt(event->position().x());
    event->accept();
}

void TraceLupeItem::mouseMoveEvent(QMouseEvent *event)
{
    // Dragging scrubs (no snapping, it would make the cursor jump).
    setHover(nsAt(event->position().x()));
    if (m_to > m_from) {
        const qint64 len = m_model ? m_model->traceLengthNs() : 0;
        const qint64 ns = nsAt(event->position().x());
        emit seekRequested(len > 0 ? std::clamp<qint64>(ns, 0, len - 1) : ns);
    }
    event->accept();
}

void TraceLupeItem::hoverMoveEvent(QHoverEvent *event)
{
    setHover(nsAt(event->position().x()));
}

void TraceLupeItem::hoverLeaveEvent(QHoverEvent *)
{
    setHover(-1);
}

void TraceLupeItem::wheelEvent(QWheelEvent *event)
{
    m_wheelAccu += event->angleDelta().y();
    const int steps = m_wheelAccu / 120;
    if (steps != 0) {
        m_wheelAccu -= steps * 120;
        emit zoomRequested(steps);
    }
    event->accept();
}

void TraceLupeItem::setHover(qint64 ns)
{
    if (ns == m_hover)
        return;
    m_hover = ns;
    emit hoverChanged();
    update();
}

void TraceLupeItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        invalidate();
}

void TraceLupeItem::rebuildCache()
{
    const int w = std::max(1, int(width()));
    const int h = std::max(1, int(height()));
    m_cache = QImage(w, h, QImage::Format_RGB32);
    m_cache.fill(QColor(0xf3, 0xf4, 0xf6));
    m_cacheValid = true;
    const auto overview = m_model ? m_model->overview() : nullptr;
    bool exact = false;
    if (overview && m_to > m_from && !overview->rows.isEmpty()) {
        const auto detail = m_model->detail();
        exact = overview->complete || m_model->covers(m_from, m_to);
        const int rows = int(overview->rows.size());
        // Per column the number of ranks in each category.
        QVector<std::array<int, kCategoryCount>> counts(w);
        for (auto &c : counts)
            c.fill(0);
        QVector<trace::ColumnSample> selected;
        for (int r = 0; r < rows; ++r) {
            const QVector<trace::ColumnSample> s = trace::sampleRow(*overview, detail.get(), r, m_from, m_to, w);
            for (int x = 0; x < s.size() && x < w; ++x)
                ++counts[x][int(s[x].category)];
            if (overview->rows[r].rank == m_selectedRank)
                selected = s;
        }
        const int band = selected.isEmpty() ? 0 : kRankBandPx + 1;
        const int stackH = h - band;
        QPainter p(&m_cache);
        for (int x = 0; x < w; ++x) {
            qreal y = stackH;
            int done = 0;
            for (Category c : kStackOrder) {
                const int n = counts[x][int(c)];
                if (n == 0)
                    continue;
                done += n;
                // Cumulative rounding: the stack always ends exactly at the top.
                const qreal top = stackH - qreal(stackH) * done / rows;
                p.fillRect(QRectF(x, top, 1, y - top), kCategoryColors[int(c)]);
                y = top;
            }
            if (!selected.isEmpty() && x < selected.size())
                p.fillRect(QRect(x, 0, 1, kRankBandPx), kCategoryColors[int(selected[x].category)]);
        }
        if (band > 0)
            p.fillRect(QRect(0, kRankBandPx, w, 1), Qt::white);
    }
    if (exact != m_exact) {
        m_exact = exact;
        emit exactChanged();
    }
}

void TraceLupeItem::paint(QPainter *painter)
{
    if (!m_cacheValid || m_cache.width() != std::max(1, int(width())) || m_cache.height() != std::max(1, int(height())))
        rebuildCache();
    painter->drawImage(0, 0, m_cache);
    const qreal w = width();
    const qreal h = height();
    if (m_to <= m_from)
        return;
    // Step grid t + k * step where the steps are at least 4 px apart.
    if (m_cursor >= 0 && m_cursorWidth > 0) {
        const double px = double(m_cursorWidth) / double(m_to - m_from) * w;
        if (px >= 4) {
            const qint64 k0 = -((m_cursor - m_from) / m_cursorWidth) - 1;
            for (qint64 k = k0;; ++k) {
                const double t = double(m_cursor) + double(k) * double(m_cursorWidth);
                const qreal x = qreal((t - double(m_from)) / double(m_to - m_from) * w);
                if (x > w)
                    break;
                if (x >= 0)
                    painter->fillRect(QRectF(x, 0, 1, h), kGrid);
            }
        }
    }
    if (m_cursor >= 0) {
        const qint64 len = m_model ? m_model->traceLengthNs() : 0;
        const qint64 end = len > 0 ? std::min(len, m_cursor + m_cursorWidth) : m_cursor + m_cursorWidth;
        drawCursor(painter, xOf(m_cursor), xOf(end), h, w);
    }
    if (m_hover >= 0)
        painter->fillRect(QRectF(xOf(m_hover), 0, 1, h), kHover);
}
