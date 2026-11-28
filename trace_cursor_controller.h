#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class TraceTimelineModel;

// Moves the shared time cursor of the trace window: steps, event jumps, playback. The state is
// the window's traceState (plain QML object): cursorNs, stepNs, playing, stepsPerSecond,
// viewStartNs / viewEndNs and the signal viewRequested(start, end) are read and written there,
// so traceState stays the only source of truth for the trace views.
//
// The cursor window is [t, t + step), cut off at the trace end; stepping forward and playback
// stop in the last window. In windowed mode playback waits (waiting = true) while the data of
// the next window is being loaded, so every step is shown with detail where it can be loaded.
// Compiled only with EDUMPI_TRACE; QML sees the model and the state as plain QObject*.
class TraceCursorController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *state READ state WRITE setState NOTIFY stateChanged)
    Q_PROPERTY(QObject *model READ model WRITE setModel NOTIFY modelChanged)
    // Rank whose events the jumps use; -1 = all ranks.
    Q_PROPERTY(int eventRank READ eventRank WRITE setEventRank NOTIFY eventRankChanged)
    // The controller itself loads detail for the cursor window (no timeline view is shown that
    // would load its own range).
    Q_PROPERTY(bool loadCursorDetail READ loadCursorDetail WRITE setLoadCursorDetail NOTIFY loadCursorDetailChanged)
    // The timeline view follows the cursor window (page flip when it leaves the view).
    Q_PROPERTY(bool followView READ followView WRITE setFollowView NOTIFY followViewChanged)
    // How far before t the loaded detail should reach (the magnifier's part before t).
    Q_PROPERTY(qint64 lookBeforeNs READ lookBeforeNs WRITE setLookBeforeNs NOTIFY lookBeforeNsChanged)
    Q_PROPERTY(bool waiting READ waiting NOTIFY waitingChanged)
    // The cursor window reaches the trace end.
    Q_PROPERTY(bool atEnd READ atEnd NOTIFY cursorMoved)
    Q_PROPERTY(bool atStart READ atStart NOTIFY cursorMoved)

public:
    // Longest wait for the next window's data before playback goes on with what is loaded.
    static constexpr int kMaxWaitMs = 15000;
    // A detail request is debounced by the model; wait at least this long after asking.
    static constexpr int kRequestGraceMs = 400;

    explicit TraceCursorController(QObject *parent = nullptr);

    QObject *state() const { return m_state; }
    void setState(QObject *state);
    QObject *model() const;
    void setModel(QObject *model);
    int eventRank() const { return m_eventRank; }
    void setEventRank(int rank);
    bool loadCursorDetail() const { return m_loadCursorDetail; }
    void setLoadCursorDetail(bool on);
    bool followView() const { return m_followView; }
    void setFollowView(bool on);
    bool waiting() const { return m_waiting; }
    qint64 lookBeforeNs() const { return m_lookBeforeNs; }
    void setLookBeforeNs(qint64 ns);
    bool atEnd() const;
    bool atStart() const;

    qint64 cursorNs() const;
    qint64 stepNs() const;
    qint64 traceLengthNs() const;

    Q_INVOKABLE void seek(qint64 ns);
    Q_INVOKABLE void stepForward();
    Q_INVOKABLE void stepBack();
    Q_INVOKABLE void toStart();
    Q_INVOKABLE void toEnd();
    // Nearest event (start or end of an MPI call, incl. the end that completes a receive) after /
    // before t of eventRank. Where it is not loaded yet the jump is done once the data is there.
    Q_INVOKABLE void nextEvent();
    Q_INVOKABLE void previousEvent();
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void stop();
    // The step's data is not loaded in detail (coarse overview only).
    Q_INVOKABLE bool coarse() const;
    // Height of the time bar the user dragged it to (QSettings EduMPI/EduMPI_GUI, as the memory
    // budget); fallback while none is stored.
    Q_INVOKABLE static int savedBarHeight(int fallback);
    Q_INVOKABLE static void saveBarHeight(int height);

signals:
    void stateChanged();
    void modelChanged();
    void eventRankChanged();
    void loadCursorDetailChanged();
    void followViewChanged();
    void waitingChanged();
    void lookBeforeNsChanged();
    void cursorMoved();
    // t was moved by a step, an event jump, playback or start / end (not by seek()).
    void navigated();
    // The cursor window [fromNs, toNs) after every move.
    void cursorWindowChanged(qint64 fromNs, qint64 toNs);

private slots:
    void onStateCursorChanged();
    void onStatePlayingChanged();
    void onStateSpeedChanged();
    void onModelChanged();
    void tick();
    void checkPendingJump();

private:
    void setCursor(qint64 ns);
    void jump(bool forward);
    // True while the data of [from, from + step) is still to come (and asks for it).
    bool needsData(qint64 fromNs);
    void setWaiting(bool on);
    void setPlaying(bool on);
    void updateTimer();
    void ensureVisible();
    bool requestCursorDetail(qint64 fromNs, qint64 toNs);
    // Loads [t - lookBefore, ...) in detail unless the cursor window and the part before are loaded.
    void loadAround(qint64 t);
    qint64 lookBefore() const;
    double prop(const char *name, double fallback) const;

    QPointer<QObject> m_state;
    QPointer<TraceTimelineModel> m_model;
    int m_eventRank = -1;
    bool m_loadCursorDetail = false;
    bool m_followView = true;
    bool m_waiting = false;
    qint64 m_lookBeforeNs = 0;
    QTimer m_timer;
    QElapsedTimer m_waitClock;
    QElapsedTimer m_requestClock; // since the last detail request or view flip
    // Jump asked while its data was not loaded: 0 none, 1 forward, -1 backward.
    int m_pendingJump = 0;
    QElapsedTimer m_pendingClock;
};
