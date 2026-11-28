# Trace time bar: changes to the shared trace base

Branch `feature/trace-timebar` (from `27da5b0`). Three commits touch code the 3D view
(`feature/trace-3d`) shares; everything else is new and only used by the time bar.

## 1. Activity depth instead of the 64-call look back (`75f2b3f`)

- `trace::Activity` has a new last field `quint8 depth` (default `kActivityDepthUnknown` = 255).
  It fits the struct's padding: `sizeof(Activity)` stays 40, memory estimates are unchanged.
- `TimelineBuilder::finish()` sets it via `computeActivityDepths(RankRow &)`
  (timeline_store.h/.cpp): number of earlier activities still running at the start.
- `activityAt` (hit test) and `adjacentEventNs` scan back until the first activity of depth 0
  instead of at most 64 (`kNestScan`, `kOpenLookback` are gone). A call holding more than 64
  nested calls no longer loses its end or its hit.
- Hand-built stores (tests) keep depth 255 and are scanned without the early stop.
- To pull in: aggregate initialisation `Activity{start, end, wait, firstLink, linkCount, fn, cat}`
  keeps compiling (depth gets its default). Nothing to change in callers.

## 2. One `timeClicked` per click, at the start of the bar (`51fdc5b`)

- `TraceTimelineItem::clickAt` first determines the activity (or computation gap) under the
  point, then emits `timeClicked(ns, rank)` **once**: `ns` = start of that bar; the time under the
  pointer only where there is no bar (node header, below the last row, no detail loaded).
  Then `barClicked(details)` as before.
- `TraceTimeline.qml`: `cursorNs` is set only in `onTimeClicked`; `onBarClicked` no longer
  writes it (it still sets `lastBar` and `selectedMessage`). A click writes `cursorNs` once,
  so the 3D view reacts once.
- To pull in: whoever listens to `timeClicked` now gets the bar's start, not the pointer time.
  A click on a computation gap also puts `t` exactly at the gap's start.

## 3. Time bar (`02dfa76`), no change to existing interfaces

- `traceState` fields are unchanged (`cursorNs`, `stepNs`, `playing`, `stepsPerSecond`,
  `selectedRank`, `selectedMessage`, `viewStartNs/viewEndNs`, `viewRequested`). The time bar
  reads and writes them; the 3D view keeps reading `cursorNs` / `stepNs`.
- Cursor window = `[t, min(t + step, traceLength))`; `t` is clamped into `[0, traceLength - 1]`;
  stepping forward / playback stop in the last window.
- In windowed mode, while the Trace Timeline view is not shown, the time bar requests the
  detail for the cursor window itself (`requestDetail(t, t + maxDetailWindowNs)`), so
  `model.covers(t, t + step)` becomes true for the 3D view; playback waits until it is.
- Trace_Analysis.qml: Bottom_Bar is hidden wherever the window has a timeline; the database
  3D/2D/Matrix views follow the cursor window via `showTraceWindow` (coalesced). When the new
  3D view reads `cursorNs` directly, that bridge can be limited to 2D/Matrix.
- `TraceOverviewBar.qml` / `TraceOverviewItem` stay in the tree but are no longer loaded.
