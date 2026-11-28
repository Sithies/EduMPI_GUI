#include "trace_cursor_controller.h"

#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <cmath>

#include "cursor_math.h"
#include "trace_timeline_model.h"

TraceCursorController::TraceCursorController(QObject *parent) : QObject(parent)
{
    connect(&m_timer, &QTimer::timeout, this, &TraceCursorController::tick);
    m_requestClock.invalidate();
    m_waitClock.invalidate();
    m_pendingClock.invalidate();
}

void TraceCursorController::setState(QObject *state)
{
    if (state == m_state)
        return;
    if (m_state)
        disconnect(m_state, nullptr, this, nullptr);
    m_state = state;
    if (m_state) {
        // traceState is plain QML: connect by the notify signals' names.
        connect(m_state, SIGNAL(cursorNsChanged()), this, SLOT(onStateCursorChanged()));
        connect(m_state, SIGNAL(stepNsChanged()), this, SLOT(onStateCursorChanged()));
        connect(m_state, SIGNAL(playingChanged()), this, SLOT(onStatePlayingChanged()));
        connect(m_state, SIGNAL(stepsPerSecondChanged()), this, SLOT(onStateSpeedChanged()));
    }
    emit stateChanged();
    updateTimer();
    emit cursorMoved();
}

QObject *TraceCursorController::model() const
{
    return m_model;
}

void TraceCursorController::setModel(QObject *model)
{
    auto *m = qobject_cast<TraceTimelineModel *>(model);
    if (m == m_model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = m;
    if (m_model)
        connect(m_model, &TraceTimelineModel::changed, this, &TraceCursorController::onModelChanged);
    emit modelChanged();
    emit cursorMoved();
}

void TraceCursorController::setEventRank(int rank)
{
    rank = std::max(-1, rank);
    if (rank == m_eventRank)
        return;
    m_eventRank = rank;
    emit eventRankChanged();
}

void TraceCursorController::setLoadCursorDetail(bool on)
{
    if (on == m_loadCursorDetail)
        return;
    m_loadCursorDetail = on;
    emit loadCursorDetailChanged();
    if (on && m_model && m_model->windowed()) {
        loadAround(cursorNs());
    }
}

void TraceCursorController::setFollowView(bool on)
{
    if (on == m_followView)
        return;
    m_followView = on;
    emit followViewChanged();
    if (on)
        ensureVisible();
}

double TraceCursorController::prop(const char *name, double fallback) const
{
    if (!m_state)
        return fallback;
    bool ok = false;
    const double v = m_state->property(name).toDouble(&ok);
    return ok && std::isfinite(v) ? v : fallback;
}

qint64 TraceCursorController::cursorNs() const
{
    return qint64(std::llround(prop("cursorNs", 0)));
}

qint64 TraceCursorController::stepNs() const
{
    return std::max<qint64>(1, qint64(std::llround(prop("stepNs", 1e7))));
}

qint64 TraceCursorController::traceLengthNs() const
{
    return m_model ? m_model->traceLengthNs() : 0;
}

bool TraceCursorController::atEnd() const
{
    return traceLengthNs() <= 0 || trace::isLastWindow(cursorNs(), stepNs(), traceLengthNs());
}

bool TraceCursorController::atStart() const
{
    return cursorNs() <= 0;
}

bool TraceCursorController::coarse() const
{
    if (!m_model || !m_model->windowed())
        return false;
    const trace::NsRange r = trace::cursorWindow(cursorNs(), stepNs(), traceLengthNs());
    return !m_model->covers(r.fromNs, r.toNs);
}

void TraceCursorController::setCursor(qint64 ns)
{
    if (!m_state)
        return;
    ns = trace::clampCursor(ns, traceLengthNs());
    if (ns == cursorNs())
        return;
    m_state->setProperty("cursorNs", double(ns)); // onStateCursorChanged does the rest
}

void TraceCursorController::seek(qint64 ns)
{
    m_pendingJump = 0;
    setCursor(ns);
}

void TraceCursorController::stepForward()
{
    m_pendingJump = 0;
    setCursor(trace::stepForward(cursorNs(), stepNs(), traceLengthNs()));
    emit navigated();
}

void TraceCursorController::stepBack()
{
    m_pendingJump = 0;
    setCursor(trace::stepBack(cursorNs(), stepNs()));
    emit navigated();
}

void TraceCursorController::toStart()
{
    seek(0);
    emit navigated();
}

void TraceCursorController::toEnd()
{
    seek(trace::lastWindowStart(stepNs(), traceLengthNs()));
    emit navigated();
}

void TraceCursorController::nextEvent()
{
    jump(true);
}

void TraceCursorController::previousEvent()
{
    jump(false);
}

void TraceCursorController::jump(bool forward)
{
    if (!m_model)
        return;
    const qint64 t = cursorNs();
    const qint64 len = traceLengthNs();
    const qint64 e = m_model->adjacentEventNs(t, m_eventRank, forward);
    if (e >= 0 && e < len) {
        m_pendingJump = 0;
        setCursor(e);
        emit navigated();
        return;
    }
    if (!m_model->windowed() || m_pendingJump != 0)
        return; // complete data: there is no such event (or a jump is already waiting)
    // Not loaded: load the stretch after / before t, then jump (onModelChanged).
    const qint64 look = m_model->maxDetailWindowNs() > 0 ? m_model->maxDetailWindowNs() : 1000 * stepNs();
    const qint64 from = forward ? t : std::max<qint64>(0, t - look);
    const qint64 to = forward ? std::min(len, t + look) : std::min(len, t + 1);
    if (m_loadCursorDetail) {
        if (!requestCursorDetail(from, to))
            return; // cannot be loaded (too long, or refused before)
    } else if (m_state) {
        // The timeline loads its view: move the view onto the stretch (size kept).
        const qint64 vs = qint64(prop("viewStartNs", 0));
        const qint64 span = std::max<qint64>(1, qint64(prop("viewEndNs", 0)) - vs);
        const qint64 start = std::clamp<qint64>(forward ? t : t - span, 0, std::max<qint64>(0, len - span));
        QMetaObject::invokeMethod(m_state, "viewRequested", Q_ARG(double, double(start)),
                                  Q_ARG(double, double(start + span)));
        m_requestClock.restart();
    }
    m_pendingJump = forward ? 1 : -1;
    m_pendingClock.restart();
    setWaiting(true);
    // Also when no answer comes (a view too wide to load sends no request).
    QTimer::singleShot(2 * kRequestGraceMs, this, &TraceCursorController::checkPendingJump);
}

void TraceCursorController::togglePlay()
{
    const bool playing = prop("playing", 0) != 0;
    if (!playing && atEnd())
        seek(0); // play again from the start
    setPlaying(!playing);
}

void TraceCursorController::stop()
{
    setPlaying(false);
}

void TraceCursorController::setPlaying(bool on)
{
    if (m_state)
        m_state->setProperty("playing", on);
}

void TraceCursorController::onStatePlayingChanged()
{
    updateTimer();
    if (prop("playing", 0) == 0 && m_pendingJump == 0)
        setWaiting(false);
}

void TraceCursorController::onStateSpeedChanged()
{
    updateTimer();
}

void TraceCursorController::updateTimer()
{
    const bool playing = prop("playing", 0) != 0;
    const int sps = std::clamp(int(prop("stepsPerSecond", 5)), 1, 1000);
    m_timer.setInterval(1000 / sps);
    if (playing && !m_timer.isActive())
        m_timer.start();
    else if (!playing)
        m_timer.stop();
}

void TraceCursorController::onStateCursorChanged()
{
    ensureVisible();
    if (m_loadCursorDetail && m_model && m_model->windowed()) {
        loadAround(cursorNs());
    }
    const trace::NsRange r = trace::cursorWindow(cursorNs(), stepNs(), traceLengthNs());
    emit cursorMoved();
    emit cursorWindowChanged(r.fromNs, r.toNs);
}

void TraceCursorController::ensureVisible()
{
    if (!m_followView || !m_state || traceLengthNs() <= 0)
        return;
    const qint64 vs = qint64(prop("viewStartNs", 0));
    const qint64 ve = qint64(prop("viewEndNs", 0));
    if (ve <= vs)
        return;
    const trace::NsRange v = trace::followView(vs, ve, cursorNs(), stepNs(), traceLengthNs());
    if (v.fromNs == vs && v.toNs == ve)
        return;
    if (m_loadCursorDetail) {
        // No timeline view shown: keep its range in the state for when it comes back.
        m_state->setProperty("viewStartNs", double(v.fromNs));
        m_state->setProperty("viewEndNs", double(v.toNs));
    }
    QMetaObject::invokeMethod(m_state, "viewRequested", Q_ARG(double, double(v.fromNs)),
                              Q_ARG(double, double(v.toNs)));
    m_requestClock.restart();
}

qint64 TraceCursorController::lookBefore() const
{
    const qint64 maxWindow = m_model ? m_model->maxDetailWindowNs() : 0;
    // At most half the loadable window, so [t - before, t + step) still fits.
    return maxWindow > 0 ? std::clamp<qint64>(m_lookBeforeNs, 0, maxWindow / 2) : std::max<qint64>(0, m_lookBeforeNs);
}

void TraceCursorController::loadAround(qint64 t)
{
    if (!m_model || !m_model->windowed())
        return;
    const qint64 len = traceLengthNs();
    const trace::NsRange w = trace::cursorWindow(t, stepNs(), len);
    const qint64 from = std::max<qint64>(0, w.fromNs - lookBefore());
    if (m_model->covers(from, w.toNs))
        return;
    // From a bit before t (what the magnifier shows) on, as far as one window may reach.
    const trace::NsRange p = trace::prefetchRange(from, stepNs(), len, m_model->maxDetailWindowNs());
    requestCursorDetail(p.fromNs, std::max(p.toNs, w.toNs));
}

void TraceCursorController::setLookBeforeNs(qint64 ns)
{
    ns = std::max<qint64>(0, ns);
    if (ns == m_lookBeforeNs)
        return;
    m_lookBeforeNs = ns;
    emit lookBeforeNsChanged();
}

bool TraceCursorController::requestCursorDetail(qint64 fromNs, qint64 toNs)
{
    if (!m_model || toNs <= fromNs)
        return false;
    // A repeated request would restart the model's debounce: ask only for a new range.
    if (m_model->covers(fromNs, toNs))
        return false;
    if (!m_model->requestDetail(fromNs, toNs))
        return false;
    m_requestClock.restart();
    return true;
}

bool TraceCursorController::needsData(qint64 fromNs)
{
    if (!m_model || !m_model->windowed())
        return false;
    const qint64 len = traceLengthNs();
    const trace::NsRange r = trace::cursorWindow(fromNs, stepNs(), len);
    if (m_model->covers(r.fromNs, r.toNs) || m_model->detailOverBudget())
        return false;
    if (m_loadCursorDetail) {
        const bool fresh = m_requestClock.isValid() && m_requestClock.elapsed() < kRequestGraceMs;
        if (!m_model->loadingDetail() && !fresh)
            loadAround(fromNs);
    }
    const bool fresh = m_requestClock.isValid() && m_requestClock.elapsed() < kRequestGraceMs;
    return m_model->loadingDetail() || fresh;
}

void TraceCursorController::setWaiting(bool on)
{
    if (on == m_waiting)
        return;
    m_waiting = on;
    emit waitingChanged();
}

void TraceCursorController::tick()
{
    if (prop("playing", 0) == 0) {
        m_timer.stop();
        return;
    }
    if (atEnd()) {
        setWaiting(false);
        setPlaying(false);
        return;
    }
    const qint64 next = trace::stepForward(cursorNs(), stepNs(), traceLengthNs());
    if (needsData(next)) {
        if (!m_waiting) {
            setWaiting(true);
            m_waitClock.restart();
        }
        if (m_waitClock.elapsed() < kMaxWaitMs)
            return;
    }
    setWaiting(false);
    setCursor(next);
    emit navigated();
    if (trace::isLastWindow(next, stepNs(), traceLengthNs()))
        setPlaying(false);
}

void TraceCursorController::onModelChanged()
{
    if (m_pendingJump != 0) {
        checkPendingJump();
        return;
    }
    emit cursorMoved(); // coverage (coarse()) may have changed
}

void TraceCursorController::checkPendingJump()
{
    if (m_pendingJump != 0 && m_model) {
        if (m_model->loadingDetail() && m_pendingClock.elapsed() < kMaxWaitMs)
            return;
        const qint64 e = m_model->adjacentEventNs(cursorNs(), m_eventRank, m_pendingJump > 0);
        const bool fresh = m_requestClock.isValid() && m_requestClock.elapsed() < kRequestGraceMs;
        if (e < 0 && (fresh || m_model->loadingDetail()))
            return; // the request has not been answered yet
        m_pendingJump = 0;
        setWaiting(false);
        if (e >= 0) {
            setCursor(e);
            emit navigated();
        }
        return;
    }
    if (m_pendingJump != 0) { // model gone
        m_pendingJump = 0;
        setWaiting(false);
    }
}

int TraceCursorController::savedBarHeight(int fallback)
{
    const QSettings settings(QStringLiteral("EduMPI"), QStringLiteral("EduMPI_GUI"));
    bool ok = false;
    const int h = settings.value(QStringLiteral("trace/timeBarHeight")).toInt(&ok);
    return ok && h > 0 ? h : fallback;
}

void TraceCursorController::saveBarHeight(int height)
{
    QSettings settings(QStringLiteral("EduMPI"), QStringLiteral("EduMPI_GUI"));
    settings.setValue(QStringLiteral("trace/timeBarHeight"), height);
}
