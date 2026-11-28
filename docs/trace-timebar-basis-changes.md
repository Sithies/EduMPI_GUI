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

## 4. Detail windows kept around t, loaded in the background (shared data source)

Separate commit, can be reverted on its own. `Trace_Data_Source` only; the model, its
signals and `TimelineSnapshot` are unchanged.

- Every answered detail window stays in memory (`m_cache`). A request a kept window covers is
  answered at once (no read); `showTraceWindow` uses kept windows too.
- After each request, blocks of half a detail window (`maxDetailWindowNs / 2`, one every quarter
  window) are read in the background outward from the request: same block, after, before,
  2 after, 2 before, … with `kPrefetchWorkers` (2) reads in parallel on their own threads
  (a detail read is single-threaded, so two blocks load in about the time of one).
- Memory: kept windows + the room reserved for running reads stay under
  `budget − overview − budget/4` (one demand build). When full, windows farther from the
  request than the block to load are dropped; nearer ones are never dropped for farther ones.
  The budget itself (memory_budget.cpp) is unchanged.
- A request inside a block being loaded waits for it; any other request cancels the
  background reads first (they would only compete), is read as before, then the background
  loading restarts around it. Blocks too dense for their reserve halve the block length
  (down to 1/16 window), then are skipped.
- Measured (8 GB trace, 1024 ranks, budget 4 GB, 3 s between moves, `tools/bench_trace_detail`):
  10 moves 27.0 s → 15.1 s; step right / back / left 1.9–3.0 s → 0.01–0.4 s; far jumps
  unchanged (2–4 s). With a small budget (overview using most of it) it behaves as before.
