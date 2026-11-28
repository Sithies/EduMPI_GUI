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
const QColor kLupeFrame(0xf5, 0x9e, 0x0b); // the magnifier's range, also its funnel in QML
const QColor kBeyondEnd(0x9c, 0xa3, 0xaf);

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
                emit rangeChanged(); // the trace length may have changed
                update();
            }
        });
    }
    m_cache = {};
    emit modelChanged();
    emit rangeChanged();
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

void TraceRunStripItem::setLupeFromNs(qint64 ns)
{
    if (ns == m_lupeFrom)
        return;
    m_lupeFrom = ns;
    emit lupeChanged();
    update();
}

void TraceRunStripItem::setLupeToNs(qint64 ns)
{
    if (ns == m_lupeTo)
        return;
    m_lupeTo = ns;
    emit lupeChanged();
    update();
}

void TraceRunStripItem::setZoomable(bool on)
{
    if (on == m_zoomable)
        return;
    m_zoomable = on;
    if (!on)
        m_rangeFrom = m_rangeTo = 0;
    m_cache = {};
    emit zoomableChanged();
    emit rangeChanged();
    update();
}

qint64 TraceRunStripItem::traceLength() const
{
    return m_model ? m_model->traceLengthNs() : 0;
}

qint64 TraceRunStripItem::rangeFromNs() const
{
    return m_zoomable && m_rangeTo > m_rangeFrom ? m_rangeFrom : 0;
}

qint64 TraceRunStripItem::rangeToNs() const
{
    return m_zoomable && m_rangeTo > m_rangeFrom ? m_rangeTo : traceLength();
}

void TraceRunStripItem::setRange(qint64 from, qint64 to)
{
    const qint64 len = traceLength();
    if (len <= 0)
        return;
    qint64 span = std::clamp<qint64>(to - from, std::min(kMinRangeNs, len), len);
    from = std::clamp<qint64>(from, 0, len - span);
    if (span >= len) {
        from = 0;
        span = 0; // whole run
    }
    const qint64 newTo = span > 0 ? from + span : 0;
    if (from == m_rangeFrom && newTo == m_rangeTo)
        return;
    m_rangeFrom = span > 0 ? from : 0;
    m_rangeTo = newTo;
    m_cache = {};
    emit rangeChanged();
    update();
}

void TraceRunStripItem::zoomAt(qreal x, double factor)
{
    if (!m_zoomable || width() <= 0 || !(factor > 0))
        return;
    const qint64 a = rangeFromNs();
    const qint64 b = rangeToNs();
    const double frac = std::clamp<double>(x / width(), 0, 1);
    const double pivot = double(a) + frac * double(b - a);
    const double span = double(b - a) * factor;
    setRange(qint64(std::llround(pivot - frac * span)), qint64(std::llround(pivot + (1 - frac) * span)));
}

void TraceRunStripItem::panBy(qreal dx)
{
    if (!m_zoomable || width() <= 0)
        return;
    const qint64 a = rangeFromNs();
    const qint64 b = rangeToNs();
    const qint64 shift = qint64(std::llround(dx / width() * double(b - a)));
    setRange(a + shift, b + shift);
}

void TraceRunStripItem::centerOn(qint64 ns)
{
    if (!m_zoomable || m_rangeTo <= m_rangeFrom)
        return;
    const qint64 span = m_rangeTo - m_rangeFrom;
    setRange(ns - span / 2, ns - span / 2 + span);
}

void TraceRunStripItem::showWholeRun()
{
    m_rangeFrom = m_rangeTo = 0;
    m_cache = {};
    emit rangeChanged();
    update();
}

qint64 TraceRunStripItem::nsAt(qreal x) const
{
    const qint64 a = rangeFromNs();
    const qint64 b = rangeToNs();
    if (b <= a || width() <= 0)
        return a;
    return std::clamp<qint64>(a + qint64(std::llround(x / width() * double(b - a))), a, b);
}

qreal TraceRunStripItem::xOf(qint64 ns) const
{
    const qint64 a = rangeFromNs();
    const qint64 b = rangeToNs();
    return b > a ? qreal(double(ns - a) / double(b - a) * width()) : 0;
}

qreal TraceRunStripItem::lupeX0() const
{
    const qreal x0 = xOf(m_lupeFrom);
    const qreal x1 = xOf(m_lupeTo);
    return x1 - x0 >= kMinLupePx ? x0 : (x0 + x1) / 2 - kMinLupePx / 2.0;
}

qreal TraceRunStripItem::lupeX1() const
{
    const qreal x0 = xOf(m_lupeFrom);
    const qreal x1 = xOf(m_lupeTo);
    return x1 - x0 >= kMinLupePx ? x1 : (x0 + x1) / 2 + kMinLupePx / 2.0;
}

bool TraceRunStripItem::onViewFrame(qreal x) const
{
    const qint64 len = traceLength();
    if (m_viewEnd <= m_viewStart || (m_viewStart <= 0 && m_viewEnd >= len))
        return false;
    const qreal x0 = xOf(m_viewStart);
    const qreal x1 = xOf(m_viewEnd);
    // Grabbable with a few pixels of slack (the frame may be thinner than a finger).
    return x >= x0 - 3 && x <= std::max(x1, x0 + 6) + 3;
}

qint64 TraceRunStripItem::seekNsAt(qreal x) const
{
    return std::min(nsAt(x), std::max<qint64>(0, traceLength() - 1));
}

void TraceRunStripItem::pressAt(qreal x)
{
    if (traceLength() <= 0)
        return;
    m_pressX = m_lastX = x;
    if (onViewFrame(x)) {
        m_drag = Drag::View;
        m_dragOffset = nsAt(x) - m_viewStart;
        return;
    }
    if (m_zoomable) {
        m_drag = Drag::PendingSeek; // a click seeks, a drag pans
        return;
    }
    m_drag = Drag::Seek;
    emit seekRequested(seekNsAt(x));
}

void TraceRunStripItem::dragTo(qreal x)
{
    const qint64 len = traceLength();
    if (len <= 0)
        return;
    if (m_drag == Drag::PendingSeek && std::abs(x - m_pressX) > 3)
        m_drag = Drag::Pan;
    if (m_drag == Drag::Seek) {
        emit seekRequested(seekNsAt(x));
    } else if (m_drag == Drag::Pan) {
        panBy(m_lastX - x);
    } else if (m_drag == Drag::View) {
        const qint64 span = std::clamp<qint64>(m_viewEnd - m_viewStart, 1, len);
        const qint64 start = std::clamp<qint64>(nsAt(x) - m_dragOffset, 0, len - span);
        if (start != m_viewStart)
            emit viewMoved(start, start + span);
    }
    m_lastX = x;
}

void TraceRunStripItem::release()
{
    if (m_drag == Drag::PendingSeek)
        emit seekRequested(seekNsAt(m_pressX));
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
    const qreal x = event->position().x();
    setHover(nsAt(x));
    setCursor(onViewFrame(x) ? Qt::OpenHandCursor : Qt::PointingHandCursor);
}

void TraceRunStripItem::hoverLeaveEvent(QHoverEvent *)
{
    setHover(-1);
}

void TraceRunStripItem::wheelEvent(QWheelEvent *event)
{
    if (!m_zoomable) {
        event->ignore();
        return;
    }
    const QPoint d = event->angleDelta();
    if (std::abs(d.x()) > std::abs(d.y())) {
        const qreal px = event->pixelDelta().x() != 0 ? event->pixelDelta().x() : d.x() / 3.0;
        panBy(-px);
    } else if (d.y() != 0) {
        zoomAt(event->position().x(), std::pow(0.85, d.y() / 120.0));
    }
    event->accept();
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
    m_cacheFrom = rangeFromNs();
    m_cacheTo = rangeToNs();
    m_cache = QImage(std::max(1, w), std::max(1, h), QImage::Format_RGB32);
    m_cache.fill(kCategoryColors[int(Category::Compute)]);
    if (!overview || w <= 0 || h <= 0 || m_cacheTo <= m_cacheFrom)
        return;
    const trace::Pyramid &p = overview->pyramid;
    if (p.levels <= 0 || p.data.isEmpty() || p.traceLengthNs <= 0)
        return;
    // Level whose bins are the widest still <= the column width (the finest if all are wider).
    const double colNs = double(m_cacheTo - m_cacheFrom) / w;
    int level = p.levels - 1;
    for (int k = 0; k < p.levels; ++k) {
        if (double(p.traceLengthNs) / p.binsPerLevel[k] <= colNs) {
            level = k;
            break;
        }
    }
    const int bins = p.binsPerLevel[level];
    const double binNs = double(p.traceLengthNs) / bins;
    const QVector<QVector<quint16>> &data = p.data[level];
    // All ranks combined per column: summed category shares, Compute = rest; the largest wins
    // (ties go to the MPI category); the MPI share sets the bar height, so busy and quiet phases
    // differ at a glance.
    QPainter painter(&m_cache);
    for (int x = 0; x < w; ++x) {
        const double t0 = double(m_cacheFrom) + x * colNs;
        const int b0 = std::clamp(int(t0 / binNs), 0, bins - 1);
        const int b1 = std::clamp(int(std::ceil((t0 + colNs) / binNs)), b0 + 1, bins);
        double share[kCategoryCount] = {};
        double total = 0;
        for (const QVector<quint16> &row : data) {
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
        const double mpiShare = total > 0 ? std::clamp(mpi / total, 0.0, 1.0) : 0;
        const int barH = std::max(int(std::ceil(h * 0.35)), int(std::lround(h * (0.35 + 0.65 * mpiShare))));
        if (cat != 0)
            painter.fillRect(QRect(x, h - barH, 1, barH), kCategoryColors[cat]);
    }
}

void TraceRunStripItem::paint(QPainter *painter)
{
    const qreal w = width();
    const qreal h = height();
    if (m_cache.isNull() || m_cache.width() != std::max(1, int(w)) || m_cache.height() != std::max(1, int(h))
        || m_cacheFrom != rangeFromNs() || m_cacheTo != rangeToNs())
        rebuildCache();
    painter->drawImage(0, 0, m_cache);
    const qint64 len = traceLength();
    if (len <= 0)
        return;

    // Outside the timeline's view dimmed, the view framed.
    if (m_viewEnd > m_viewStart) {
        const qreal x0 = std::clamp<qreal>(xOf(m_viewStart), -4, w + 4);
        const qreal x1 = std::clamp<qreal>(std::max(xOf(m_viewStart) + 2, xOf(m_viewEnd)), -4, w + 4);
        painter->fillRect(QRectF(0, 0, std::max<qreal>(0, x0), h), kOutsideView);
        painter->fillRect(QRectF(x1, 0, std::max<qreal>(0, w - x1), h), kOutsideView);
        painter->setPen(QPen(kFrame, 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(x0 + 1, 1, std::max<qreal>(0, x1 - x0 - 2), h - 2));
    }
    // Magnifier range, at least kMinLupePx wide.
    if (m_lupeTo > m_lupeFrom) {
        painter->setPen(QPen(kLupeFrame, 2));
        painter->setBrush(Qt::NoBrush);
        const qreal a = lupeX0();
        const qreal b = lupeX1();
        painter->drawRect(QRectF(a + 1, 1, std::max<qreal>(2, b - a - 2), h - 2));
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
    setCursor(Qt::OpenHandCursor);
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

bool TraceLupeItem::onMarker(qreal x) const
{
    return m_cursor >= 0 && std::abs(x - xOf(m_cursor)) <= kMarkerGrabPx;
}

qint64 TraceLupeItem::clampToTrace(qint64 ns) const
{
    const qint64 len = m_model ? m_model->traceLengthNs() : 0;
    return len > 0 ? std::clamp<qint64>(ns, 0, len - 1) : std::max<qint64>(0, ns);
}

void TraceLupeItem::pressAt(qreal x)
{
    if (m_to <= m_from)
        return;
    m_pressX = m_lastX = x;
    m_drag = onMarker(x) ? Drag::Marker : Drag::Pending;
}

void TraceLupeItem::dragTo(qreal x)
{
    if (m_to <= m_from || width() <= 0)
        return;
    if (m_drag == Drag::Pending && std::abs(x - m_pressX) > 3)
        m_drag = Drag::Pan;
    if (m_drag == Drag::Marker) {
        emit seekRequested(clampToTrace(nsAt(x)));
    } else if (m_drag == Drag::Pan) {
        const qint64 delta = qint64(std::llround((m_lastX - x) / width() * double(m_to - m_from)));
        if (delta != 0)
            emit panRequested(delta);
    }
    m_lastX = x;
}

void TraceLupeItem::release()
{
    if (m_drag == Drag::Pending)
        clickAt(m_pressX);
    m_drag = Drag::None;
}

void TraceLupeItem::mousePressEvent(QMouseEvent *event)
{
    pressAt(event->position().x());
    if (m_drag == Drag::Pan || m_drag == Drag::Pending)
        setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void TraceLupeItem::mouseMoveEvent(QMouseEvent *event)
{
    dragTo(event->position().x());
    setHover(nsAt(event->position().x()));
    event->accept();
}

void TraceLupeItem::mouseReleaseEvent(QMouseEvent *event)
{
    release();
    setCursor(onMarker(event->position().x()) ? Qt::SizeHorCursor : Qt::OpenHandCursor);
    event->accept();
}

void TraceLupeItem::hoverMoveEvent(QHoverEvent *event)
{
    const qreal x = event->position().x();
    setHover(nsAt(x));
    setCursor(onMarker(x) ? Qt::SizeHorCursor : Qt::OpenHandCursor);
}

void TraceLupeItem::hoverLeaveEvent(QHoverEvent *)
{
    setHover(-1);
}

void TraceLupeItem::wheelEvent(QWheelEvent *event)
{
    const QPoint d = event->angleDelta();
    const bool sideways = std::abs(d.x()) > std::abs(d.y()) || (event->modifiers() & Qt::ShiftModifier);
    if (sideways) {
        // Sideways swipe / tilt wheel / Shift + wheel: look before / after, t stays.
        qreal px = event->pixelDelta().x() != 0 ? event->pixelDelta().x() : d.x() / 3.0;
        if (std::abs(d.x()) <= std::abs(d.y()))
            px = d.y() / 3.0; // Shift + vertical wheel (Linux)
        if (width() > 0 && m_to > m_from) {
            const qint64 delta = qint64(std::llround(-px / width() * double(m_to - m_from)));
            if (delta != 0)
                emit panRequested(delta);
        }
        event->accept();
        return;
    }
    m_wheelAccu += d.y();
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
        // Columns [xa, xb) lie inside the loaded detail window and are drawn from raw
        // activities; the others from the pyramid (coarse), so a partly loaded range is exact
        // where it can be.
        const double span = double(m_to - m_from);
        auto tOf = [&](int x) { return m_from + qint64(std::llround(double(x) * span / w)); };
        int xa = 0;
        int xb = w;
        if (!exact) {
            xa = xb = 0;
            if (detail && !detail->complete && detail->toNs > m_from && detail->fromNs < m_to) {
                xa = std::clamp(int(std::ceil((double(detail->fromNs) - double(m_from)) * w / span)), 0, w);
                xb = std::clamp(int(std::floor((double(detail->toNs) - double(m_from)) * w / span)), xa, w);
                while (xb > xa && tOf(xb) > detail->toNs)
                    --xb;
                while (xa < xb && tOf(xa) < detail->fromNs)
                    ++xa;
            }
        }
        m_coarseFrom = xa;
        m_coarseTo = xb;
        // Per column the number of ranks in each category.
        QVector<std::array<int, kCategoryCount>> counts(w);
        for (auto &c : counts)
            c.fill(0);
        QVector<trace::ColumnSample> selected(w, trace::ColumnSample{Category::Compute, false});
        bool hasSelected = false;
        auto sampleInto = [&](int x0, int x1, const trace::TimelineStore *store) {
            if (x1 <= x0)
                return;
            for (int r = 0; r < rows; ++r) {
                const QVector<trace::ColumnSample> s =
                    trace::sampleRow(*overview, store, r, tOf(x0), tOf(x1), x1 - x0);
                for (int i = 0; i < s.size() && x0 + i < w; ++i)
                    ++counts[x0 + i][int(s[i].category)];
                if (overview->rows[r].rank == m_selectedRank) {
                    hasSelected = true;
                    for (int i = 0; i < s.size() && x0 + i < w; ++i)
                        selected[x0 + i] = s[i];
                }
            }
        };
        sampleInto(0, xa, nullptr);
        sampleInto(xa, xb, detail.get());
        sampleInto(xb, w, nullptr);
        if (!hasSelected)
            selected.clear();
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
        // Coarse columns (pyramid only) veiled a little.
        if (!exact) {
            const QColor veil(0xff, 0xff, 0xff, 0x60);
            p.fillRect(QRect(0, 0, xa, h), veil);
            p.fillRect(QRect(xb, 0, w - xb, h), veil);
        }
    } else {
        m_coarseFrom = m_coarseTo = 0;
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
    const qint64 traceLen = m_model ? m_model->traceLengthNs() : 0;
    // Beyond the trace end (range longer than the run): grey.
    if (traceLen > 0 && m_to > traceLen)
        painter->fillRect(QRectF(xOf(traceLen), 0, w - xOf(traceLen), h), kBeyondEnd);
    if (m_cursor >= 0) {
        const qint64 len = traceLen;
        const qint64 end = len > 0 ? std::min(len, m_cursor + m_cursorWidth) : m_cursor + m_cursorWidth;
        drawCursor(painter, xOf(m_cursor), xOf(end), h, w);
    }
    if (m_hover >= 0)
        painter->fillRect(QRectF(xOf(m_hover), 0, 1, h), kHover);
}
