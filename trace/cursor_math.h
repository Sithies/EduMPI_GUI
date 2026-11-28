#pragma once

#include <QtGlobal>

// Pure helpers of the trace time bar: the shared time cursor t and its window [t, t + step),
// cut off at the trace end. All times are nanoseconds from trace start; len = trace length.

namespace trace {

struct NsRange {
    qint64 fromNs = 0;
    qint64 toNs = 0;
    bool operator==(const NsRange &o) const { return fromNs == o.fromNs && toNs == o.toNs; }
};

// t clamped into [0, len - 1] (0 for an empty trace): every window starts inside the trace.
qint64 clampCursor(qint64 t, qint64 len);
// [t, min(t + step, len)); step < 1 counts as 1.
NsRange cursorWindow(qint64 t, qint64 step, qint64 len);
// The window of t reaches the trace end: stepping forward / playback stop here.
bool isLastWindow(qint64 t, qint64 step, qint64 len);
// t + step, or t unchanged in the last window.
qint64 stepForward(qint64 t, qint64 step, qint64 len);
// max(0, t - step).
qint64 stepBack(qint64 t, qint64 step);
// Start of the last whole window: max(0, len - step).
qint64 lastWindowStart(qint64 step, qint64 len);

// View range that keeps the cursor window visible, size kept: unchanged while the window lies
// inside [viewFrom, viewTo); else a page flip that puts t at leadFraction of the view (the
// window's start if it is wider than the view), clamped into [0, len].
NsRange followView(qint64 viewFrom, qint64 viewTo, qint64 t, qint64 step, qint64 len,
                   double leadFraction = 0.1);

// Range of the magnifier around t: stepsBefore steps before t to stepsAfter steps after it
// (at least 1 µs long), shifted into [0, len] where possible.
NsRange lupeRange(qint64 t, qint64 step, qint64 len, int stepsBefore, int stepsAfter);

// Range to load in detail for playback from t: [t, t + lookahead), lookahead = maxWindow (0 =
// no limit: 1000 steps), at least one step, cut off at len.
NsRange prefetchRange(qint64 t, qint64 step, qint64 len, qint64 maxWindow);

} // namespace trace
