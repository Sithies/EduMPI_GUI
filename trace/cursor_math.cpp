#include "cursor_math.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace trace {

namespace {

qint64 safeAdd(qint64 a, qint64 b)
{
    return b > 0 && a > std::numeric_limits<qint64>::max() - b ? std::numeric_limits<qint64>::max() : a + b;
}

} // namespace

qint64 clampCursor(qint64 t, qint64 len)
{
    return std::clamp<qint64>(t, 0, std::max<qint64>(0, len - 1));
}

NsRange cursorWindow(qint64 t, qint64 step, qint64 len)
{
    t = clampCursor(t, len);
    return {t, std::max(t, std::min(safeAdd(t, std::max<qint64>(1, step)), std::max<qint64>(0, len)))};
}

bool isLastWindow(qint64 t, qint64 step, qint64 len)
{
    return safeAdd(clampCursor(t, len), std::max<qint64>(1, step)) >= len;
}

qint64 stepForward(qint64 t, qint64 step, qint64 len)
{
    t = clampCursor(t, len);
    return isLastWindow(t, step, len) ? t : t + std::max<qint64>(1, step);
}

qint64 stepBack(qint64 t, qint64 step)
{
    return std::max<qint64>(0, t - std::max<qint64>(1, step));
}

qint64 lastWindowStart(qint64 step, qint64 len)
{
    return clampCursor(len - std::max<qint64>(1, step), len);
}

NsRange followView(qint64 viewFrom, qint64 viewTo, qint64 t, qint64 step, qint64 len, double leadFraction)
{
    const NsRange w = cursorWindow(t, step, len);
    const qint64 span = viewTo - viewFrom;
    if (span <= 0 || len <= 0)
        return {viewFrom, viewTo};
    if (w.fromNs >= viewFrom && w.toNs <= viewTo)
        return {viewFrom, viewTo};
    const qint64 windowLen = w.toNs - w.fromNs;
    qint64 start = windowLen >= span ? w.fromNs
                                     : w.fromNs - qint64(std::llround(std::clamp(leadFraction, 0.0, 1.0) * double(span)));
    // Keep the whole window inside after the flip (lead too large for a long window).
    if (windowLen < span)
        start = std::max(start, w.toNs - span);
    start = std::clamp<qint64>(start, 0, std::max<qint64>(0, len - span));
    return {start, start + span};
}

NsRange lupeRange(qint64 t, qint64 step, qint64 len, int stepsBefore, int stepsAfter)
{
    step = std::max<qint64>(1, step);
    const double before = double(step) * std::max(0, stepsBefore);
    const double after = double(step) * std::max(1, stepsAfter);
    const qint64 span = std::max<qint64>(1000, qint64(std::min(before + after, 9.0e18)));
    qint64 from = clampCursor(t, len) - qint64(before);
    if (len > 0 && span < len)
        from = std::clamp<qint64>(from, 0, len - span);
    else
        from = std::max<qint64>(0, std::min<qint64>(from, 0));
    return {from, safeAdd(from, span)};
}

NsRange prefetchRange(qint64 t, qint64 step, qint64 len, qint64 maxWindow)
{
    step = std::max<qint64>(1, step);
    t = clampCursor(t, len);
    qint64 look = maxWindow > 0 ? maxWindow : (step > std::numeric_limits<qint64>::max() / 1000 ? std::numeric_limits<qint64>::max() : step * 1000);
    look = std::max(look, step);
    return {t, std::max(t, std::min(safeAdd(t, look), std::max<qint64>(0, len)))};
}

} // namespace trace
