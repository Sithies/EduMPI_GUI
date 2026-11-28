#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

#include <memory>

class TraceTimelineModel;
namespace trace {
class TimelineStore;
}

// Strips of the trace time bar (TraceTimeBar.qml). Compiled only with EDUMPI_TRACE; QML sees
// the model as a plain QObject*.

// Whole run (or, with zoomable, a part of it [rangeFromNs, rangeToNs): wheel zooms around the
// pointer, dragging the background pans): per column the dominant category of all ranks (the
// pyramid level matching the column width, cached per range and size), the timeline's view as a
// frame, the magnifier's range [lupeFromNs, lupeToNs) as an orange frame at least kMinLupePx
// wide, and the cursor window. Dragging the view frame moves the view (viewMoved, size kept); a
// press elsewhere puts the cursor there (seekRequested) and, unless zoomable, drags it.
class TraceRunStripItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(qint64 viewStartNs READ viewStartNs WRITE setViewStartNs NOTIFY viewChanged)
    Q_PROPERTY(qint64 viewEndNs READ viewEndNs WRITE setViewEndNs NOTIFY viewChanged)
    Q_PROPERTY(qint64 cursorNs READ cursorNs WRITE setCursorNs NOTIFY cursorChanged)
    Q_PROPERTY(qint64 cursorWidthNs READ cursorWidthNs WRITE setCursorWidthNs NOTIFY cursorChanged)
    Q_PROPERTY(qint64 lupeFromNs READ lupeFromNs WRITE setLupeFromNs NOTIFY lupeChanged)
    Q_PROPERTY(qint64 lupeToNs READ lupeToNs WRITE setLupeToNs NOTIFY lupeChanged)
    // Zoom and pan the strip (off: always the whole run).
    Q_PROPERTY(bool zoomable READ zoomable WRITE setZoomable NOTIFY zoomableChanged)
    // Shown range; the whole run unless zoomable.
    Q_PROPERTY(qint64 rangeFromNs READ rangeFromNs NOTIFY rangeChanged)
    Q_PROPERTY(qint64 rangeToNs READ rangeToNs NOTIFY rangeChanged)
    // Time under the mouse while it hovers (-1 outside).
    Q_PROPERTY(qint64 hoverNs READ hoverNs NOTIFY hoverChanged)

public:
    static constexpr int kMinLupePx = 8;
    static constexpr qint64 kMinRangeNs = 1000;

    explicit TraceRunStripItem(QQuickItem *parent = nullptr);

    QObject *model() const;
    void setModel(QObject *model);
    qint64 viewStartNs() const { return m_viewStart; }
    void setViewStartNs(qint64 ns);
    qint64 viewEndNs() const { return m_viewEnd; }
    void setViewEndNs(qint64 ns);
    qint64 cursorNs() const { return m_cursor; }
    void setCursorNs(qint64 ns);
    qint64 cursorWidthNs() const { return m_cursorWidth; }
    void setCursorWidthNs(qint64 ns);
    qint64 lupeFromNs() const { return m_lupeFrom; }
    void setLupeFromNs(qint64 ns);
    qint64 lupeToNs() const { return m_lupeTo; }
    void setLupeToNs(qint64 ns);
    bool zoomable() const { return m_zoomable; }
    void setZoomable(bool on);
    qint64 rangeFromNs() const;
    qint64 rangeToNs() const;
    qint64 hoverNs() const { return m_hover; }

    Q_INVOKABLE qint64 nsAt(qreal x) const;
    Q_INVOKABLE qreal xOf(qint64 ns) const;
    // Lupe frame in item x (at least kMinLupePx wide, centred on the range).
    Q_INVOKABLE qreal lupeX0() const;
    Q_INVOKABLE qreal lupeX1() const;
    // Zoomable only: the time under x stays fixed; factor < 1 zooms in. Clamped to
    // [kMinRangeNs, trace length] and into [0, trace length].
    Q_INVOKABLE void zoomAt(qreal x, double factor);
    Q_INVOKABLE void panBy(qreal dx);
    Q_INVOKABLE void showWholeRun();
    // Zoomable: the shown range (size kept) centred on ns, clamped to the run.
    Q_INVOKABLE void centerOn(qint64 ns);
    // Press at x: inside the view frame (when it is narrower than the run) starts a view drag,
    // else seeks (zoomable: on release without movement; a drag pans). Usable without mouse
    // events (tests).
    Q_INVOKABLE void pressAt(qreal x);
    Q_INVOKABLE void dragTo(qreal x);
    Q_INVOKABLE void release();

    void paint(QPainter *painter) override;

signals:
    void modelChanged();
    void viewChanged();
    void cursorChanged();
    void lupeChanged();
    void zoomableChanged();
    void rangeChanged();
    void hoverChanged();
    void seekRequested(qint64 ns);
    void viewMoved(qint64 startNs, qint64 endNs);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    qint64 traceLength() const;
    void setHover(qint64 ns);
    void rebuildCache();
    bool onViewFrame(qreal x) const;
    void setRange(qint64 from, qint64 to);
    qint64 seekNsAt(qreal x) const;

    QPointer<TraceTimelineModel> m_model;
    qint64 m_viewStart = 0;
    qint64 m_viewEnd = 0;
    qint64 m_cursor = -1;
    qint64 m_cursorWidth = 0;
    qint64 m_lupeFrom = 0;
    qint64 m_lupeTo = 0;
    bool m_zoomable = false;
    qint64 m_rangeFrom = 0; // zoomable only; m_rangeTo <= m_rangeFrom = whole run
    qint64 m_rangeTo = 0;
    qint64 m_hover = -1;
    enum class Drag { None, Seek, View, Pan, PendingSeek } m_drag = Drag::None;
    qint64 m_dragOffset = 0; // press time - view start of a view drag
    qreal m_pressX = 0;
    qreal m_lastX = 0;
    QImage m_cache;
    const void *m_cacheStore = nullptr; // overview the cache was built from
    qint64 m_cacheFrom = -1;
    qint64 m_cacheTo = -1;
};

// Magnifier around the cursor: [fromNs, toNs) with, per column, how many ranks are in which
// category (stacked, MPI categories at the bottom; raw activities where detail is loaded, else
// the finest fitting pyramid level), the selected rank's own row on top, the step grid
// t + k * step and the cursor window. A click seeks to the time under it, snapped to the
// nearest event (start / end of an MPI call) within kSnapPx; dragging the red line (within
// kMarkerGrabPx) moves t; dragging elsewhere or a sideways / Shift wheel only moves the view
// (panRequested), t stays; a vertical wheel zooms (zoomRequested).
class TraceLupeItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(qint64 fromNs READ fromNs WRITE setFromNs NOTIFY rangeChanged)
    Q_PROPERTY(qint64 toNs READ toNs WRITE setToNs NOTIFY rangeChanged)
    Q_PROPERTY(qint64 cursorNs READ cursorNs WRITE setCursorNs NOTIFY cursorChanged)
    Q_PROPERTY(qint64 cursorWidthNs READ cursorWidthNs WRITE setCursorWidthNs NOTIFY cursorChanged)
    Q_PROPERTY(int selectedRank READ selectedRank WRITE setSelectedRank NOTIFY selectedRankChanged)
    Q_PROPERTY(qint64 hoverNs READ hoverNs NOTIFY hoverChanged)
    // The range is drawn from raw activities (detail loaded), not from the pyramid.
    Q_PROPERTY(bool exact READ exact NOTIFY exactChanged)

public:
    static constexpr int kSnapPx = 6;
    static constexpr int kMarkerGrabPx = 5;
    static constexpr int kRankBandPx = 5;

    explicit TraceLupeItem(QQuickItem *parent = nullptr);

    QObject *model() const;
    void setModel(QObject *model);
    qint64 fromNs() const { return m_from; }
    void setFromNs(qint64 ns);
    qint64 toNs() const { return m_to; }
    void setToNs(qint64 ns);
    qint64 cursorNs() const { return m_cursor; }
    void setCursorNs(qint64 ns);
    qint64 cursorWidthNs() const { return m_cursorWidth; }
    void setCursorWidthNs(qint64 ns);
    int selectedRank() const { return m_selectedRank; }
    void setSelectedRank(int rank);
    qint64 hoverNs() const { return m_hover; }
    bool exact() const { return m_exact; }

    Q_INVOKABLE qint64 nsAt(qreal x) const;
    Q_INVOKABLE qreal xOf(qint64 ns) const;
    // Time a click at x seeks to (snapped, see class comment).
    Q_INVOKABLE qint64 snappedNsAt(qreal x) const;
    Q_INVOKABLE void clickAt(qreal x);
    // Mouse gesture without events (tests): press, drag, release.
    Q_INVOKABLE void pressAt(qreal x);
    Q_INVOKABLE void dragTo(qreal x);
    Q_INVOKABLE void release();

    void paint(QPainter *painter) override;

signals:
    void modelChanged();
    void rangeChanged();
    void cursorChanged();
    void selectedRankChanged();
    void hoverChanged();
    void exactChanged();
    void seekRequested(qint64 ns);
    // Wheel over the strip: steps > 0 zoom in.
    void zoomRequested(int steps);
    // Move the shown range by deltaNs (t unchanged).
    void panRequested(qint64 deltaNs);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    void setHover(qint64 ns);
    void invalidate();
    bool onMarker(qreal x) const;
    qint64 clampToTrace(qint64 ns) const;
    void rebuildCache();

    QPointer<TraceTimelineModel> m_model;
    qint64 m_from = 0;
    qint64 m_to = 0;
    qint64 m_cursor = -1;
    qint64 m_cursorWidth = 0;
    int m_selectedRank = -1;
    qint64 m_hover = -1;
    bool m_exact = false;
    int m_coarseFrom = 0; // exact columns of the last rebuild: [m_coarseFrom, m_coarseTo)
    int m_coarseTo = 0;
    int m_wheelAccu = 0;
    enum class Drag { None, Pending, Pan, Marker } m_drag = Drag::None;
    qreal m_pressX = 0;
    qreal m_lastX = 0;
    QImage m_cache;
    bool m_cacheValid = false;
};
