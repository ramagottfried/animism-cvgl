# Naming and flow cleanup (lua_core app and the frame's path)

Status: **in discussion.** What is marked **agreed** is decided; everything else is a candidate.
Open: `m_analysed`, until the Placement question is settled; Q5 (when contours update) deferred.
See Open questions.

**Built 2026-12-08: Q2** (the methods cleared when read, the cue's function refs, the
`applyCVSettings()` step), as agreed. See "Cleared when read".

**Built 2026-12-08 (b): "App setup" and Q4** (`processorChanged`, the dead-code deletion,
`driveCueTick`'s steps, `m_no_color`), as agreed. Not built: `m_analysed` (Placement is open).

**Built 2026-12-07: everything marked agreed** (the frame path, counters, the analysis frame and
camera, the cleanup list). Agreed after the build: `frameToGL()` returns
`IsNew { camera_frame, results, inspector_bundle }`, local `is_new` (draw() needs all three, now
that `m_inspector_fresh` is a local); the queue-full `4` is `cvglCV::kMaxQueuedFrames`;
`cvglCV::submitFrame` -> `processFrame` (`m_submit_lock` -> `m_process_lock`,
`m_prev_submit_time` -> `m_prev_frame_time`). Names the build had to pick, not agreed here: the
one place a `FrameStamp` is written onto a result is `cvglCV::stampResult` (private static).
`measureShapes()` / `track()` are public, as `analysisThread()` was. `setThreadPools()` keeps its
name with one pool. Not built: everything still a candidate or open below.

Goal: the code people read first should read in plain words, in the order things happen.
Scope: `servers/lua_core/`, the path one camera frame takes to the cue, and (Q4, A) `CueRunner`;
`cvglScene` for spelling only. Q2's renames reach `CueRunner`, `SuperColliderManager` and
`PlotStore`, as renames only.

## Voice

- No `take`, no `wanted` in names.
- A name says what happens, not the mechanism (`Staleness`, `Job`, `Thread`, `process`).
- `process` is in voice: `processFrame` is the original name (the threads hand frames in to be
  processed) and stays. Not in voice: `keep` / `kept` (e.g. `KeptFrame`).
- US English: `analyzed`, not `analysed`.
- Not in voice: `consume` (`process` or `doX` instead). A method that hands over what is waiting
  and clears it is a `get` (Q2).
- `Fn`, not `Function`, in names (`refCueFn`, `m_cueUpdateFnRef`).

## Names

### Moving data to the reader's side

| now | where | what it does | candidates | notes |
|---|---|---|---|---|
| `SwapBuffer::takeLatest()` | `include/SwapBuffer.hpp` | moves the newest published value to `front()`; false if nothing new | **agreed: `update()`**; `front()` stays | `front()` is the double-buffer term (front = read, back = written), so it stays with `update()`. Rejected: `swapFrame()` (beside `cvglCV::swapFrameBuffers()`), `next()`, `latest()` |
| `takeNewFrame()` | `cvgl_lua_MainProcess` | swaps frame buffers, receives results + inspector bundle, rebuilds scene geometry | hand-over: **agreed `frameToGL()`** (pairs with `geometryToGL()`; rejected: `frameAnalysisThreadsToGL()` -- `Thread` is mechanism, `receiveFrame()`, `updateFrame()`, `getNextFrame()`); geometry step: **agreed `updateContours(bool new_results)`** | **agreed: option B** -- a hand-over step on a new frame, a geometry step every draw (see Option B below) |
| `ICVProcessor::takeAnalysisJob()` + `AnalysisJob` | all 8 processors | returns the threshold image and the measure function; moves buffers out | **agreed: `analysisInput()` / `AnalysisInput { threshold, stats }`** | `stats` stays: the per-contour pixel statistics, same family as `measureStats()` / `colorStats()`. Rejected: `analysisToWorkerThread()` (the processor returns, the base class queues), `forAnalysis()`, `handOverForAnalysis()`, field `measure` |

### Cleared when read (agreed)

Each hands over what is waiting, once: a second call gets nothing. `get` does not say that, so
each header comment does; comments that say "consume" (`CueRunner.h`, `SuperColliderManager.hpp`,
the `processFrame` block) say "get" / "clear" instead.

| now | where | agreed | notes |
|---|---|---|---|
| `PlotStore::takeNewGroup()` | `src/ui/PlotStore.cpp` | **`getNewGroup()`** | returns yes/no, not the group |
| `SuperColliderManager::takeCueReloadAfterReset()` | `src/sc/` | **`getCueReload()`** | yes/no; false until the server can take spawns (pool mapped, or 2 s), so no `IfReady` |
| `CueRunner::consumePendingCVSettings()` | `src/lua/` | **`getPendingCVSettings()`** | pairs with `hasPendingCVSettings()`, which stays |
| the block in `processFrame` that reads the init generation, applies the pending settings (`setMainParams`) and marks them applied | `cvgl_lua_MainProcess` | **`applyCVSettings()`**, a step of `processFrame` | |

The steps of `CueRunner::driveCueTick` (file reload, reload after an SC reset, holding the first
init) are named under "CueRunner" (Q4).

### The cue's function refs (agreed)

| now | where | agreed | notes |
|---|---|---|---|
| lambda `takeFunction` | `CueRunner::loadCue` | **`refCueFn`** | looks up the cue's `update`/`init`/`close` and keeps a registry ref to each |
| `m_cueUpdateFunctionRef`, `m_cueInitFunctionRef`, `m_cueCloseFunctionRef` | `CueRunner` | **`m_cueUpdateFnRef`, `m_cueInitFnRef`, `m_cueCloseFnRef`** | matches the `updateFnRef` / `initFnRef` / `closeFnRef` parameters in the same file |

### App setup (agreed 2026-12-08)

The `/anim/*` status object and the setup functions that make and connect it
(`servers/lua_core/CueAppSetup.hpp`).

| now | agreed | notes |
|---|---|---|
| `StatusSender` (`StatusSender.{hpp,cpp}`) | **`AppStatus`** (`AppStatus.{hpp,cpp}`) | keeps the last state of each kind for the `/anim/query` snapshot, so not only a sender; pairs with `AppConfig` and `docs/app-status-protocol.md`. `m_status` and the `send…` methods stay |
| `createStatusSender()` | **`newAppStatus()`** | `new` is the codebase's factory word (`newCameraFrame`, `newPool`, `newWorld`) |
| `createCueRunner()` | **`newCueRunner()`** | its sibling in the same header |
| `wireStatus()` | **`connectAppStatus()`** | hooks cue loads to the status, and sends the startup cue list and MIDI state; names what `newAppStatus()` made |

### CueRunner (Q4, agreed 2026-12-08)

| now | agreed |
|---|---|
| `CueRunner::isStale(data)` | **`processorChanged(data)`**: the name of the `cvglCV` check it wraps (see Counters) |
| `CueRunner::getTableColor()`, `getTablePoints()` | **deleted**: no callers |
| `driveCueTick`'s steps 1 (file reload), 1b (re-enter after an SC boot), 1c (hold the first cue) | **`reloadIfChanged()`, `reenterIfSCBooted()`, `holdFirstCue()`** (true while it holds), private methods; `driveCueTick` calls them in order. `m_firstInitReleased` stays |
| `loadCue` (about seven unnamed steps) | later, not in this pass |

### cvglScene (Q4: spelling only)

The `render()` / `plan()` flow is out: it belongs to `docs/compositing-framework-plan.md`. The
texture `consumer` names stay (the producer/consumer design term).

| now | agreed |
|---|---|
| `m_no_colour` | **`m_no_color`** |
| `m_analysed` (a `Placement`), `analysedPlacement()` | open: left until the Placement question is settled (2026-12-08). Candidate from "The analysis frame and camera" (`analyzed*` rejected there): `m_analysis_placement`, `analysisPlacement()` |

### Wanted

| now | where | candidates |
|---|---|---|
| local `wanted` | `cvglRecorder.cpp:175` | `requested` (matches `m_request`) |
| `m_queryTreeWanted`, `queryTreeWanted()`, `sendQueryTreeIfWanted()` | `SuperColliderManager` | `...Due`, `...Requested` |

### The frame's path, in order

| now | what it does | candidates |
|---|---|---|
| `processFrame` | camera callback: holds each in-use camera's frame, applies the cue's CV settings, submits | **stays** (original name). Rejected: `onCameraFrame`, `receiveCameraFrame`. Its first step: **agreed `cacheCameraFrame()`**, struct `KeptFrame` -> `CachedFrame` (rejected: store/hold/save). Also **agreed: `applyCVSettings()`** (see "Cleared when read"). Open: split the rest into its steps? |
| `cvglCV::submitFrame` | preprocess, back buffer, start analysis | **agreed: `processFrame`** (its body was `processFrame`'s until 2026-11-16, when `cvglCV` stopped being a base class). Rejected: `process`, `preprocessFrame`, `addFrame` |
| `cvglCV::triggerAnalysis` + `ICVProcessor::analyzeAsync` | drop if the queue is full; get the processor's input; queue contours + stats; stamp; geometry, then tracking | **agreed: merge into `cvglCV::analyzeFrame`**, one task per frame (see "The analysis hand-off, merged") |
| `ICVProcessor::analyzeContour` | finds all contours, hull, defects | **agreed: `analyzeContours`** (plural; keeps the original verb). Rejected: `findContours` (OpenCV's name) |
| `processGeometry` | publishes the result to the GL thread (nothing processed) | **agreed: `geometryToGL()`** (counterpart of `frameToGL()`); `setGeometryCallback` stays. Rejected: `publishGeometry()` |
| `ICVProcessor::analysisThread` | measures each contour's shape (focus, areas, solidity, extent, rotated rect, moments, centroids), then tracks | **agreed: split into `measureShapes(data)` + `track(data)`**; `cvglCV::runTracking` calls both. Rejected: `measureAndTrack` |
| `processMapping` | runs the cue's frame tick, sends its output, publishes the inspector bundle | **stays** (original name) |
| `sendOSCBundle` | applies app params AND sends cue output | split, or `handleCueOutput` |
| `receivedBundle` | incoming OSC | `onOscIn` |
| `updateGeometryStaleness` + `m_geometry_is_stale` | compares the result's processor generation with the current one | **agreed: drop both**; `updateContours` asks `m_cv.processorChanged()` (see Counters) |
| generation / epoch counters | see "Counters" below | agreed: `...Count` names |
| `m_show_runner` | the `CueRunner` | `m_cues`, `m_cue_runner` |

Comments: "fast path" / "slow path" in the old `triggerAnalysis` go; the merged code names its steps.

### Cleanup (agreed)

- Dead, delete: `cvgl_lua_MainProcess::analysisToGL(const AnalysisResults&)` (declared, never
  defined; left over from the legacy apps); `cvglCV::getCaptureFrame()` (no callers; its comment
  says the camera thread writes into the back buffer, which nothing does); the commented-out
  `analyzeContour` declaration in `include/cvglCV.hpp`.
- `cvglCV::signalFrameReady()` becomes private: only `submitFrame` calls it.
- `processed_display_frame` (local in `processFrame`, parameter of `submitFrame`) -> `frame`. It is
  the raw camera frame, not a processed one; the local copy in `processFrame` is a header copy that
  does nothing and goes.
- `m_inspector_fresh` becomes a local: it is set and cleared within one `draw()`. Its comment
  ("stays set until drawInspector has seen it, since a draw can come with no new frame taken")
  describes something it never does.
- The `4` in the queue-full check gets a name.
- `displayTextures()` stays, though its partner `getDisplayFrame()` becomes `analysisFrame()`.

### Noted, not proposed: where shape measuring runs

`measureShapes` reads only this frame's data; only `track` needs the previous frame. Today both run
behind the tracking gate (one frame at a time, newest wins). Moving measuring onto the worker would
shorten the serial part under load, but frames the gate then skips would be measured for nothing,
and frames in flight would share the contour pool. No clear win without profiling; the GL drawing
does not need it (the geometry extractor reads only `analyzeContours`' fields). Left as is.

## Flow

`draw()` does nine things, few of them drawing: settings autosave, the no-camera cue tick,
waiting for the first frame, receiving the frame, Lua geometry, texture upload, render,
recording, GUI build. Candidate: `run()` reads as the steps, `draw()` holds only rendering.

```
run():  pollEvents; saveSettings; noCameraTick; waitForFirstFrame; frameToGL; updateContours;
        render; record; buildGui; present
```

(Not agreed; step names are placeholders.)

## Open questions

1. ~~**Stale mask between frames.**~~ Answered by option B: a processor change hides the contours
   at the next draw.
2. ~~`consume`: in or out?~~ Answered 2026-12-08: out. The three methods cleared when read
   become `get…`; see "Cleared when read".
3. ~~`process*`: rename all three?~~ Answered: `processFrame` and `processMapping` stay;
   `processGeometry` -> `geometryToGL()`.
4. ~~Scope: `CueRunner` and `cvglScene` later, or not at all?~~ Answered 2026-12-08: A, "for
   now". `CueRunner` in (one rename, dead code, `driveCueTick`'s steps; `loadCue` later);
   `cvglScene` for spelling only. See "CueRunner" and "cvglScene".
5. **When contours update.** The hand-over takes results only when a new camera frame arrives.
   The picture is swapped in at submit, BEFORE the worker analyzes it, so the hand-over gets that
   frame's results only if the worker finished before the next draw; otherwise the previous
   frame's. Contours can therefore sit one camera frame behind the picture (how often: not
   measured; results carry `frame_time`, so logging it against `analysisFrameTime()` each draw
   measures it). Candidate: take results and the inspector bundle every draw, since
   `updateContours` already runs every draw; lag is then at most one draw. Holding the picture
   until its results arrive would keep them in step exactly, at the cost of picture latency.
   - **Also: geometry can arrive out of order.** Up to four workers analyze in parallel and each
     publishes its geometry when done; `SwapBuffer::publish` keeps whichever came last, so a
     slower older frame can replace a newer one and the contours step back a frame. True today;
     the gate orders tracking and the cue tick, not geometry. Candidate: publish only a result
     newer (by `seq`) than the last one published.
   - Rides on this: dropping `m_new_frame` (it duplicates cvglCV's
     `m_frame_ready_to_swap`; the hand-over could call `swapFrameBuffers()` every draw and use its
     return).
   - **Deferred 2026-12-07, not a regression.** Both halves predate the frame-path build: results
     gated on `m_new_frame` since `d10c75c` (2025-11), parallel geometry publishes since
     `analyzeAsync` ran on the 4-thread pool. `f2c2772` widened it only to passthrough: its result
     used to be published on the camera thread under the lock (in order, there at the hand-over)
     and now comes from the pool. It has no contours, so nothing visible changes; the one case is
     a late passthrough result after a switch to a processor, whose old change count marks the new
     contours outdated until the next result. The newer-only publish covers it.

## Noted, not in this plan

`stop()` calls `m_cv.stop()` only after `freeVoiceGroup()`, `/notify 0` and `/anim/bye`, so a
frame tick in that window can still spawn a voice nothing frees, or send after bye. Moving
`m_cv.stop()` first closes the frame path; the timer, OSC and MIDI ticks are not checked.

`cvglCV::kMaxQueuedFrames` (4) is "one per thread" only because it matches `ThreadPool(4)` in
`cvglCV::cvglCV`, a separate literal. One named thread count used in both places would keep them
together.

### Counters (agreed)

Values (members, fields, locals) take an `n_` prefix; methods, and the function member that acts as
one, take `Count`. Each file keeps its own member case (`CueRunner` is camelCase).

| now | counts | new |
|---|---|---|
| `cvglCV::m_processor_generation` | processor changes (`selectProcessor`) | `m_n_processor_changes` |
| `cvglCV::processorGeneration()` | | `processorChangeCount()` |
| `AnalysisData::processor_generation` | the above, stamped at submit | `n_processor_changes` |
| `CueRunner::setProcessorGeneration()` | is handed a function that reads the count | **agreed: `setProcessorChangedFn()`**, handed the check instead of the count |
| `CueRunner::m_processorGeneration` | that function | **agreed: `m_processorChangedFn`** |
| `cvglCV::m_track_epoch` | tracking restarts (processor change or `/cv/track/reset`) | `m_n_tracking_restarts` |
| `AnalysisData::track_epoch` | the above, stamped at submit | `n_tracking_restarts` |
| `cvglCV::m_tracked_epoch` | restarts as of the last frame tracked | `m_n_tracking_restarts_applied` |
| `CueRunner::m_lastTrackEpoch` | restarts as of the last frame the cue ran | `m_nTrackingRestartsSeen` |
| locals `generation`, `epoch` (`submitFrame`, `triggerAnalysis`) | | `n_processor_changes`, `n_tracking_restarts` |

Agreed: a helper in cvglCV, true when the processor has changed since the result was made, and
nobody outside cvglCV compares counts. **Agreed: `processorChanged(const AnalysisData&)`.**
It answers yes exactly when both callers act (skip, clear), so neither negates it.
`updateContours()` keeps a bool, not a count: whether the contours it shows are outdated.

```
outdated = m_cv.processorChanged(results)
if (new_results || outdated != m_contours_outdated)   // clear if outdated, else rebuild
  ...; m_contours_outdated = outdated
```

`CueRunner` is handed the same check: **agreed `setProcessorChangedFn()`, member
`m_processorChangedFn`**; `isStale` becomes `m_processorChangedFn && m_processorChangedFn(data)`.

**`Fn` vs `Callback` (agreed).** A stored function that is ASKED something and returns an answer
is `...Fn`; one that is TOLD something happened is `...Callback` (`setGeometryCallback`,
`setMappingCallback`, `setStatusCallback`, `setProcessFrameCallback`). `processorChangeCount()` keeps one caller outside
cvglCV: the no-camera tick in `draw()`, which stamps its empty data current (a cue can select a
processor with no camera, and its ticks must not then read as stale).
Also touches: `servers/tests/test_main.cpp` (`test_cv_track_epoch` -> `test_cv_tracking_restarts`),
`ARCHITECTURE.md`, `CHANGELOG.md`, `CLAUDE.md` (CV threading summary: "tracking epoch"), the plan
docs that name them.

### The analysis frame and camera (agreed: "analysis")

The "display frame" is the analysis camera's RAW frame (preprocess takes it `const`), swapped in
with the textures and analysis made from it. Not the processor's output, so not `getProcessDisplay`.
"analysis" also sidesteps analysed/analyzed.

| now | new |
|---|---|
| `cvglCV::getDisplayFrame()`, `displayFrameTime()`, `displayFrameCamera()` | `analysisFrame()`, `analysisFrameTime()`, `analysisFrameCamera()` |
| `cvglScene::setDisplayFrame()` | `setAnalysisFrame()` |
| `m_display_frame_pending` (main process) | `m_analysis_frame_pending` |
| `cvglScene::setAnalysedSource(camera_id, size)` | `setAnalysisCamera(camera_id, size)` |
| `cvglScene::m_analysed_camera`, `m_analysed_size` | `m_analysis_camera`, `m_analysis_size` |
| `m_use_camera_id` (main process; what `/video/source` sets) | `m_analysis_camera_id` (candidate) |
| `cvglScene::m_analysed` (a `Placement`), `analysedPlacement()` | `m_analysis_placement`, `analysisPlacement()` -- pending the Placement question |
| `cvglCV::getCaptureFrame()` | dead, deleted (see Cleanup) |

Rejected: `analyzedFrame()` family, `getProcessDisplay()`, `setAnalyzedCamera()`.

**Placement, open.** `Placement` (`include/ScreenFit.hpp`) is where one image sits on the screen,
made by `place(image, screen, area, fit)`, held in the forms its readers need: `transform`
(contour vertices), `screen_to_image` (shaders reading textures), `bounds` (visible part under
Fill), `scissor`, `to_screen` (cursor, `setCameraToScreen`), `placed`. One per camera view.

Spelling sweep, open: "analysed" also appears in comments across src/, include/,
`lua-lib/cvgl_annotations.lua` and docs; colour/behaviour/normalis- in several files.

### The analysis hand-off, merged (agreed)

cvglCV does all the queueing; the processor only provides `analysisInput()` and `analyzeContours()`.
`analyzeAsync()` and `ICVProcessor::m_main_pool` go (`setThreadPools` keeps the contour pool). The
five values passed loose (timestamp, processor change count, restart count, interval, aspect)
become one struct, stamped in one place. Both stay `protected`, with `friend class cvglCV` (agreed):
`analysisInput()` moves the processor's buffers out, so the compiler keeps it to the one caller.

**One task per frame (agreed).** `analyzeFrame` queues one task for every frame, passthrough
included. The task analyzes if there is a processor (otherwise it uses empty data), stamps the
result, then calls `processResult`, which publishes the geometry and offers the result to the
tracking gate on the same thread:

```
analyzeFrame(stamp, proc):
  if shutting down, or queue full: drop
  input = proc ? proc->analysisInput() : {}
  if (proc && input.threshold.empty()) return        // as today: no result for this frame
  enqueue([...]{
    data = proc ? proc->analyzeContours(input.threshold, ...) : AnalysisData{}
    if (input.stats) input.stats(data)
    stamp(data)
    processResult(seq, proc, data)                   // geometryToGL, then tracking
  })
```

Behaviour changes, all intended:
- The passthrough frame tick moves from the camera thread to a pool thread, where it already runs
  whenever a processor is selected. A slow tick in passthrough no longer holds up the camera
  thread (and with it the picture's rate).
- With a processor, tracking runs straight after analysis instead of re-queueing behind work
  already waiting, so frames should reach the cue sooner under load (expected, not measured).
- Passthrough frames fall under the queue-full drop; harmless, since in passthrough nothing else
  fills the queue.

The re-queue predates the tracking gate (an early `incremental` commit: "to allow the current
thread to return to the pool"); since the gate (2026-12-04) a worker that finds tracking busy
already leaves its result and returns, so the re-queue only reordered work. The camera-thread
tick in passthrough also predates the gate. When building: check whether any `cvglCV` test
assumes the passthrough tick runs on the submitting thread.

**Agreed names:** `cvglCV::analyzeFrame(const FrameStamp &, ICVProcessor *)`; struct `FrameStamp`
(the facts stamped onto the result); `processResult(data)` (geometryToGL, then tracking; used by
the passthrough path and the worker). Rejected: `processAnalysis()`, `startAnalysis()`,
`FrameInfo`, `SubmittedFrame`, `resultToGLAndTracking()`, `sendOn()`.

### Option B, the geometry step (agreed)

- The hand-over (`frameToGL()`) runs on a new camera frame, as now:
  frame buffers, `m_analysis_results.update()`, `m_inspector_bundle.update()`, plus the
  display-frame lines now in `draw()`. Whether results should instead be taken every draw is open
  ("When contours update").
- The geometry step runs every draw and acts only when something changed: new results this draw,
  or the shown contours became outdated (processor changed). One bool (`m_contours_outdated`)
  replaces `m_geometry_is_stale`; `updateGeometryStaleness()` goes. It never rebuilds every draw
  when nothing changed.
- Lua geometry is untouched: it lives in static drawables, which `clearDynamic()` skips.
- **Agreed name: `updateContours(bool new_results)`.** Rejected: `updateGeometry()` (taken by
  `cvglScene::updateGeometry(name, polygons, ...)`), `updateGeometryStatus()`, `showCurrentGeometry()`.

## Decided against

- Analysis hand-off, (a) track at once on whichever thread made the result: kept the passthrough
  tick on the camera thread. (b) Always re-queue tracking: kept the processor path's extra hop and
  its wait behind queued analysis. Chose one task per frame.
- `updateContours` remembering a count (`m_n_processor_changes_shown`): it would compare counts
  outside cvglCV; a bool says the same thing.
- `m_n_tracked_restarts`: one syllable from `m_n_tracking_restarts`, in the same class, and
  compared with it.
- `analysisInput()` made public: would need its draining contract in a comment instead of being
  enforced.
- Renaming the cue-init counters (`cueInitGeneration`, `m_initGeneration`, `m_appliedInitGeneration`,
  `m_baselineGeneration`): a separate subsystem (settings dump), left out of this sweep.
- Names for the processor check: `fromCurrentProcessor()` and `setFromCurrentProcessorFn()`
  ("from" misreads as "set X from the current processor"); `processorChangedSince()` ("Since"
  reads badly); `setProcessorCheck()` / `setProcessorCheckFn()` (does not say what it checks);
  `useProcessorChangeCount()` (CueRunner no longer gets the count); `madeByCurrentProcessor()`
  (longer, and both callers would negate it); `isStale` as the shared name (`Staleness` is a
  mechanism word, see Voice).
- `HandedOver` / `handed` for what `frameToGL()` returns (picked during the build): not in voice.
  Also offered: `Arrived`, `NewThisDraw`, `Updates` (three "update"s within a few lines of
  draw()), `Status` (sits beside `m_status`, the `/anim` `AppStatus`), `NewStatus` (reads as
  "the new status").
- `kMaxWaitingFrames` (picked during the build): not in voice. Also offered: `kMaxFrameQueue`
  (suggests a frame queue of its own; it is the pool's task queue), `kFrameQueueLimit`,
  `kMaxFramesInLine`.
- `cvglCV::submitFrame` (named 2026-11-16, composition plan stage 1): not in voice. Bare
  `process`: every processor already has `process(input, output)`, which `preprocess` calls.
  `preprocessFrame`: names only the first step, next to `preprocess()`. `addFrame`: says nothing
  about what happens.
- Verbs for the methods cleared when read (Q2): `take` and `consume` (not in voice); `pop` ("not
  great"); `release` (`pop` was preferred over it); `collect` (says no more than `get`); `next`
  (`get` chosen instead; `next` reads as a question about the future on the two yes/no ones, and
  was already rejected for `SwapBuffer`); `process` with the work passed in
  as a callback (a callback at three places with one caller each). A bare noun or question
  (`pendingCVSettings()`, `newGroupAdded()`, `cueNeedsReload()`): the method empties what it
  holds, so it needs a verb.
- `getCueFunction` for the lambda: `refCueFn` chosen (it returns nothing, so `get` would suggest a
  return value). `refCueFunction`: `Fn` preferred.
- App setup names (2026-12-08): `StatusSender` (the object keeps state, it does not only send);
  `create…` for the two factories (`new` is the factory word here); `connectStatus` (shorter, but
  does not name what `newAppStatus()` made); `cuesToStatus` (it also sends MIDI state); splitting
  `wireStatus` into a hook and a startup send (two calls at both call sites); `AnimStatus` ("anim"
  also reads as animation, and pairs with nothing).
- Q4 scope, B: `loadCue` and the scene's `render()` / `plan()` flow now (`render`/`plan` belong to
  the compositing plan; `loadCue` later). C: neither, the spelling and dead code as one-offs.
- `m_analyzed` / `analyzedPlacement()` for `m_analysed` (offered as "spelling only" in Q4 A): the
  analysis section already rejected the `analyzed*` family.
- `driveCueTick` step names (2026-12-08): `reloadOnSave()` / `reloadIfSaved()` (the watcher also
  fires when SC regenerates `synth_controls.lua`, which nobody saves); `reloadAfterSCReset()` (the
  log already says "SC booted: re-entering"); `firstCueReady()` (a question name, but it also starts
  `cueTime` when it lets go); keeping the steps inline with plain comments (the function still
  would not read in plain words). `m_firstInitReleased` -> `m_firstCueStarted`: offered, not taken up.
