# Naming and flow cleanup (lua_core app and the frame's path)

Status: **in discussion.** What is marked **agreed** is decided; everything else is a candidate.
Everything agreed is built.
Open: Q5 (when contours update) deferred.
See Open questions.

**Built 2026-12-08 (d): "The `cvgl` prefix"** (bef49d8), as agreed: classes and their files are
unprefixed and global, free functions stay in `namespace cvgl` in unprefixed files.

**Built 2026-12-08 (c): "Where a picture sits"** (`Transform2D`), as agreed. "Nullopt when a size
is not positive" was read as the image's, the screen's or the area's (an area of zero size gave NaN
sampling maps; OSC refuses one anyway). The temporary equality check over the grid passed: every
form within 4e-7 relative, the scissor exact; `cameraToWindow` was compared relative to each
matrix's largest entry, since its own float cancellation leaves up to 6e-5 on entries near 0.

**Built 2026-12-08: Q2** (the methods cleared when read, the cue's function refs, the
`applyCVSettings()` step), as agreed. See "Cleared when read".

**Built 2026-12-08 (b): "App setup" and Q4** (`processorChanged`, the dead-code deletion,
`driveCueTick`'s steps, `m_no_color`), as agreed.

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
| `SwapBuffer::takeLatest()` | `src/utils/SwapBuffer.hpp` | moves the newest published value to `front()`; false if nothing new | **agreed: `update()`**; `front()` stays | `front()` is the double-buffer term (front = read, back = written), so it stays with `update()`. Rejected: `swapFrame()` (beside `cvglCV::swapFrameBuffers()`), `next()`, `latest()` |
| `takeNewFrame()` | `cvgl_lua_MainProcess` | swaps frame buffers, receives results + inspector bundle, rebuilds scene geometry | hand-over: **agreed `frameToGL()`** (pairs with `geometryToGL()`; rejected: `frameAnalysisThreadsToGL()` -- `Thread` is mechanism, `receiveFrame()`, `updateFrame()`, `getNextFrame()`); geometry step: **agreed `updateContours(bool new_results)`** | **agreed: option B** -- a hand-over step on a new frame, a geometry step every draw (see Option B below) |
| `ICVProcessor::takeAnalysisJob()` + `AnalysisJob` | all 8 processors | returns the threshold image and the measure function; moves buffers out | **agreed: `analysisInput()` / `AnalysisInput { threshold, stats }`** | `stats` stays: the per-contour pixel statistics, same family as `measureStats()` / `colorStats()`. Rejected: `analysisToWorkerThread()` (the processor returns, the base class queues), `forAnalysis()`, `handOverForAnalysis()`, field `measure` |

### Cleared when read (agreed)

Each hands over what is waiting, once: a second call gets nothing. `get` does not say that, so
each header comment does; comments that say "consume" (`CueRunner.hpp`, `SuperColliderManager.hpp`,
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
| `m_analysed` (a `Placement`), `analysedPlacement()` | moved to "Where a picture sits" (A agreed 2026-12-08; names proposed there) |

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
| `cvglScene::m_analysed` (a `Placement`), `analysedPlacement()` | see "Where a picture sits" (proposed: `m_analysis_on_screen`, `analysisToScreen()`) |
| `cvglCV::getCaptureFrame()` | dead, deleted (see Cleanup) |

Rejected: `analyzedFrame()` family, `getProcessDisplay()`, `setAnalyzedCamera()`.

**Placement**: settled by "Where a picture sits" below (`Placement` and `place()` go).

### Where a picture sits: `Transform2D` (A agreed 2026-12-08)

**Agreed in chat: A**, one map type for both stages (camera -> screen, screen -> window), named
**`Transform2D`**. Also agreed in chat: the setting `SourceView` -> `Placement`, `analysisToScreen()`,
the type's and builders' names, the file name, and two members per source for one render ("per
render" below). The whole section is agreed.

Why: every map in `include/ScreenFit.hpp` is the same kind, an axis-aligned scale plus offset (a
flip is a negative scale), written in different conventions. `place()` fits the camera picture
into an area of the screen and stores the result five ways (`transform`, `screen_to_image`,
`to_screen`, `bounds`, `scissor`); `fitRect` repeats its Fit arithmetic for the screen -> window
stage; `cursorToScreen` is that stage's inverse rebuilt by hand; `cameraToWindow` chains the two
stages through five convention matrices (`P A Sm R F`).

The type, in `src/gl/Transform2D.hpp` (agreed; replaces `ScreenFit.hpp`):

```cpp
// An axis-aligned map from one 2D space to another, Y down in both: q = p * scale + offset.
// A flip is a negative scale.
struct Transform2D
{
  glm::vec2 scale{1.0f};
  glm::vec2 offset{0.0f};
  glm::vec2 apply(glm::vec2 p) const;
  Transform2D then(Transform2D next) const; // this map, then next
  Transform2D inverse() const;              // scale must be non-zero
  glm::mat3 matrix() const;       // the same map as a 2D affine matrix
  glm::mat4 ndcMatrix() const;    // the same map between the two spaces' NDC (Y up): a vertex
                                  // shader's transform_matrix
  glm::mat3 sampleMatrix() const; // destination GL texcoords (bottom-left) -> source 0-1
                                  // (top-left): what a shader reading the source applies
};
```

Built from rects, in the same file (agreed):

| name | replaces |
|---|---|
| `fitRect(picture, area, fit)`: the whole picture scaled uniformly into the rect `area`, centred, Fit or Fill; a rect in `area`'s units. A zero size in either gives (0, 0, 0, 0) | `fitRect(screen, area)` (Fit only, area at the origin) and `place()`'s own fit |
| `cameraToScreen(image, screen, area, fit)` -> `std::optional<Transform2D>`, camera 0-1 -> screen 0-1; nullopt when a size is not positive | `place()`; nullopt is `placed = false` |
| `screenToWindow(region, screen, window, flip)` -> `std::optional<Transform2D>`, screen 0-1 -> window units (the units `window` is given in): through `regionPixels(region)`, the flip inside the region, then `fitRect` in the window; nullopt when the region has no rect in the window | `regionInWindow`, and the window halves of `cursorToScreen` / `cameraToWindow` |
| `visibleBounds(toScreen, area)`: the part of the source that `area` shows, in source 0-1, clamped: (min.xy, max.xy) | `Placement::bounds` |
| `regionPixels(region, screen)` unchanged; the scissor is `regionPixels` of the area clamped to 0..1 | `Placement::scissor` |
| `Fit` unchanged | |

Deleted: `Placement`, `place()`, `regionInWindow`, `cursorToScreen`, `cameraToWindow`.

The readers:

- **cvglScene, the setting.** `SourceView { fit, area }` -> **`Placement`**: with the struct gone
  the word is free, `m_placement_lock` already names it, and ARCHITECTURE.md and
  `cvgl_annotations.lua` already call `/video/<n>/fit` + `/area` "the placement". Ends the clash
  with `cvglViews::viewOf` (two `viewOf`s today). `m_views` -> `m_placements`, `viewOf(id)` ->
  `placementOf(id)`.
- **cvglScene, per render (agreed 2026-12-08: two members per source, no new type).** At the top
  of `render`, each source's placement is read once (one `placementOf` call, as now) and gives two
  members: `std::optional<Transform2D> m_analysis_to_screen` and `glm::vec4 m_analysis_area` (this
  render's copy of the area); `std::vector<std::optional<Transform2D>> m_camera_to_screen` and
  `std::vector<glm::vec4> m_camera_areas`, by camera id. The copy is why: OSC can change the area
  mid-render, and every reader in one render must see the area its transform was made from. `fit`
  is used only to build, so not kept. Replaces `m_analysed` and `m_camera_placements`. Feedback,
  motion, cv masks and `cameraRef` take `sampleMatrix()` and `visibleBounds(to_screen, area)`;
  `.placed` checks become `!m_analysis_to_screen` (etc.); `m_vel_to_screen` is
  diag(scale.x, -scale.y) when there is a transform, the identity otherwise (as now).
  `analysedPlacement()` -> `analysisToScreen()`, returning `const std::optional<Transform2D> &`.
- **cvglRenderer.** `draw()` loses its `Placement` parameter; `RenderContext` gains
  `std::optional<Transform2D> cameraToScreen` and `glm::ivec4 cameraScissor`. A camera-space
  drawable is skipped when there is no transform, gets `ndcMatrix()` as `transform_matrix`, and the
  scissor as now.
- **MainProcess.** `setCameraToScreen(analysisToScreen().value_or(Transform2D{}))`. GUI overlay:
  `analysisToScreen().value_or({}).then(screenToWindow(...).value_or({})).matrix()`. Cursor:
  `screenToWindow(...)->inverse().apply(cursor)`, (0, 0) when nullopt (as now).
- **Utility_FFI.** `setCameraToScreen(const Transform2D &)`; Lua's `cameraToScreen(x, y)` unchanged.
- **cvglViews blit, `capToWorkArea`.** `fitRect(size, {0, 0, w, h}, Fit::Fit)`. The blit's edge
  swap for a flip stays: it moves a rect, not points.

Behaviour: none intended. Known differences: the scissor rounds through `regionPixels` (double)
rather than `place()`'s float `lround`, so it can differ by one pixel at an exact half; with an
empty window the GUI overlay's matrix is the identity rather than collapsing to (0, 0) (nothing
shows either way). Matrices equal up to float rounding.

Verification, a build step, not committed: keep the old `ScreenFit.hpp` functions beside the new
ones while building; add a temporary check that the new forms agree with `transform`,
`screen_to_image`, `to_screen`, `bounds`, `scissor`, `cursorToScreen` and `cameraToWindow` over a
grid (image aspects wider and taller than the screen, areas inside and past the screen's edge, Fit
and Fill, every `Flip`, several window sizes), to 1e-5 and the scissor to +-1; run it; then delete
the old functions and the check. `test_screen_fit` is rewritten against the new API with its
current expected values.

Docs: ARCHITECTURE.md (Placements (S2), the renderer's `draw` and `transform_matrix`, the
`cvglRenderer::draw(...)` flow line), CHANGELOG, the `Utility_FFI.hpp` comment. Other plan docs that
mention `Placement` stay as written.

Noticed, not proposed: `m_analysis_to_screen` is built from the analysis frame's size,
`m_camera_to_screen[analysis camera]` from that camera's slot size. In 0-1 they are equal whenever
the two aspects match, so the analysis one may be redundant. Not checked.

Spelling sweep, open: "analysed" also appears in comments across src/,
`lua-lib/cvgl_annotations.lua` and docs; colour/behaviour/normalis- in several files.

**`Flip` moved in (agreed in chat 2026-12-08).** A flip is a transform (a negative scale), so
`include/Flip.hpp` folds into `Transform2D.hpp` and is deleted; `AppConfig.hpp` and
`cvglCameraBase.hpp` include `Transform2D.hpp`. New `flipMap(Flip)`: the flip as a map of 0-1 onto
itself, replacing `screenToWindow`'s inline `turn`. The camera's `cv::flip` and the view blit stay
on `flipsX`/`flipsY` (neither takes a map). Turned down: keeping `Flip.hpp` separate for include
weight (both includers already pull in json/OpenCV); the name `Transform2D::turn(flip)`.
`docs/output-plan.md` S5 still names `Flip.hpp`, as written.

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

### The `cvgl` prefix (A agreed 2026-12-08)

**Agreed in chat: A.** Classes and their files drop the `cvgl` prefix and stay in the global
namespace, as the newer half already does (`CueRunner`, `Drawable`, `ShaderSpec`, `SwapBuffer`,
`Transform2D`). **Also agreed in chat: free functions stay in `namespace cvgl`.** Their files drop
the prefix too (`cvglConversions` -> `Conversions`), since `cvgl::` at each call site already says
whose they are. The rule: a class is global and unprefixed; a free function is in `cvgl`.

Why A: the code had already moved. Counted by the year each `include/` header was first added:
2021, 23 prefixed and 4 not; 2025, 5 and 14; 2026, 5 and 12.

Why the free functions keep the namespace: their names clash outside it. `cvgl::round(double)`
returns `int32_t` and C's global `::round(double)` returns `double`; functions cannot differ only
in return type, so a global `round` does not compile. `convexHull`, `isContourConvex` and
`convexityDefects` are modified copies of OpenCV's, same names and arguments, called from
`ICVProcessor.cpp` under `using namespace cv;`, where an unqualified call would be ambiguous.
`scale`, `clip`, `wrap`, `sum`, `mtof` are generic. No such clash is known for the unprefixed
class names (reasoned, not compiled); their risk is vague names (`Object`, `Context`, `Vertex`),
which the name table settles.

**Also agreed in chat:** `cvgl` stays where it names the project rather than a class:
`libcvgl`, `cvgl_tests`, `cvgl_annotations.lua`, the Lua metatable keys (`"cvgl.AnalysisData"`,
`"cvgl.MapOSC"`, `"cvgl.SuperColliderManager"`).

Deleted with the rename: `ConfigLoader.hpp`'s forward declaration `namespace cvgl { class
CameraProvider; }` (no such class exists; `ConfigLoader` itself is global), and `using namespace
cvgl;` in `cvgl_lua_MainProcess.cpp` (nothing in the file uses it, by grep; the build confirms).

Order: (1) delete the dead classes; (2) a name table for the names that need a real name, picked
in chat; (3) the mechanical rename (`git mv`, then `cmake -B build`); (4) the diff audited.
`ARCHITECTURE.md` and `CLAUDE.md` follow the rename; `CHANGELOG.md` and the other plan docs stay as
written.

Dead in the live tree (`src/`, `include/`, `servers/lua_core/`, `servers/tests/`), by `git grep`:
`cvglVAO` (no user anywhere), `cvglCues`, `cvglMixer`, `cvglRandom`, `cvglLookupFigure` (used only
by each other, the legacy servers and `backup/`), `cvglProfile` (an unused include in
`cvgl_lua_MainProcess.hpp`, otherwise legacy only). About 730 lines, all compiled into `libcvgl` by
`GLOB_RECURSE`. Their only users were `servers/{animism,zhdk,basic}` and `backup/` (154 tracked
files, already not building). **Agreed in chat: B**, delete those too, after tagging the last
commit that has them: tag `legacy-servers` (`f2c5c3c`). **Then agreed in chat, same day: keep the
cues in the tree**, as reference for porting animism soon: `legacy-cues/`, with the dead classes
they use and the shaders they loaded that `shader-lib/` no longer has (its `README.md`). So
`cvglCues`, `cvglMixer`, `cvglRandom`, `cvglLookupFigure` and `cvglProfile` left `libcvgl` for
`legacy-cues/lib/`; `cvglVAO` was deleted. **The rename skips `legacy-cues/`**: it keeps the names
as of the tag. Also agreed: `delabella` deleted (a second Delaunay triangulator nothing ever
called); `delaunator.hpp` kept, header-only, for a Delaunay mesh some day. **Built 2026-12-08 (e).**

#### Name table (agreed in chat 2026-12-08)

The plain prefix drop, no decision needed (no type, function or macro of the new name exists in the live
tree, and none is in OpenCV/std/GLFW/ImGui/Eigen/glad): `Scene`, `Shader`, `Renderer`, `Framebuffer`,
`FlowTargets`, `Texture`, `Recorder`, `UDPServer`, `CameraBase`, `CVCamera` (config type `"cv"`),
`DeckLinkCamera`, `VideoPlayer` (config type `"movie"`), `ContourGeometryExtractor`. Files only:
`AnalysisData.{hpp,cpp}` (the struct is already unprefixed), `ThreadPool.hpp` (the class is already
`ThreadPool`; fixes the `Thead` spelling), and the `namespace cvgl` files `Conversions`, `ConvexHull`,
`HelperFunctions`.

| now (files using it) | proposed | alternatives | why |
|---|---|---|---|
| `cvglCV` (10) | **`CVPipeline`** | `Analysis`; `CV` | preprocess, then the active processor, then tracking, then the geometry and mapping callbacks. Keeps the "CV" of its `/cv/*` parameters and `ICVProcessor`. `Analysis` would be a third thing called analysis (the cue's `analysis` argument is `AnalysisData`; the GUI's Analysis window), and `m_analysis.analysisFrame()` stutters. `Analyzer` brings back analysed/analyzed. Bare `CV` says nothing |
| `cvglContext` (7) | **`GLWindow`** | `GLContext` | it creates the GLFW window and loads GL into it (`setupWindow`, `getWindow`, `shouldClose`); `Views` uses it as view 0's window. The tests open a hidden one for a context, which is still a GL window. Bare `Context` would be shadowed by `cvglGUI::Context` inside the GUI. (`GLContext` is the pick if `Views` becomes `OutputWindows`, so that there are not two window classes) |
| `cvglObjectBase` (9) | **`Mesh`** | | the code already says mesh: `Drawable::mesh`, `ShaderSpec::createMesh()`, `enabledMesh<>` |
| `cvglStandardObject` (6) | **`FillMesh`** | `StandardMesh`; `TriangleMesh` | everything it builds is filled: earcut polygons, circles, quad lines, the full-screen quad. Pairs with `LineMesh` as fill and stroke. "Standard" says nothing; `LineMesh` is triangles too |
| `cvglLineObject` (4) | **`LineMesh`** | | lines extruded in the vertex shader from prev/current/next |
| `cvglObject`, `cvglVertex` | **delete** | | no instance anywhere. Their only users are `cvglConversions` functions with no caller: 8 of its names (`pointMatToVertex`, `rotatedRectToVertex`, `linePointsToPolygon`, `pointsToPolygonLineVertex`, `pointMatToPolygonLineVertex`, `pointMatToXYBundle`, `matToVector`, `getNormal`) go with them; `getRGBA` and `toNDC` stay. Also takes the private `cvglPoint`/`cvglPolygon` aliases, the only names that would have met `cv::Point` |
| `cvglScreen` (6) | **`Screen`** | `ScreenTarget` | "screen" is already this project's word for the one picture the piece renders (`mouseX()` over the screen, `cameraToScreen`, `screenAspect`); views show regions of it |
| `cvglViews` (6) | **`Views`**, tried first | `OutputWindows`; `ScreenWindows`; `Windows`; `RenderDst` | what it holds is the output windows (one per `screen.views` entry, each showing a region of the screen) and the loop's pacing; `Views` matches the config and the nested `View`, but did not say "windows" on first reading. `OutputWindows` is the change if it keeps reading vaguely (~6 files); "output" because the GUI's Analysis window is its own and not one of them, so bare `Windows` would claim it. `RenderDst`: nothing renders into it (the Scene renders into the `Screen`; this copies the result into each window), and "destination" is the OSC word (`osc_destinations`), "target" the render word (`m_targets`). Not part of `Screen` because `Screen` is a plain render target the Scene, the recorder and the tests use with no window, made only once the first window's context exists |
| `cvglGUI` (5) | **`GUI`** | `Inspector` | both ImGui windows, the inspector and the analysis window, so `Inspector` is half of it. Acronym in capitals like `UDPServer`, `MapOSC` |
| `cvgl_lua_MainProcess`, `cvgl_lua_main.cpp` | **`LuaCoreProcess`**, `lua_core_main.cpp` | `App` | pairs with `lua_cli`'s `LuaCliProcess` and `lua_cli_main.cpp`, and the target name. `App` pairs with `AppConfig`/`AppStatus` but leaves the cli one unmatched |
| `cvgl_handleShutdownSignal` | **`handleShutdownSignal`**, file-local | | |

A lowercase `gl` prefix (`glContext`) was raised and is not proposed. glad defines every GL function
as a macro (`#define glShaderSource glad_glShaderSource`), so `gl…` is the one place where a clash is
a macro rewrite. None exists today for the names above, but neighbours do (`glFramebufferTexture2D`,
`glVertexAttrib*`, `glShaderSource`). At a call site `glScreen.bind(); glBindFramebuffer(...)` does not
say which is ours, and as a scheme it is a prefix again on half the classes. `GL` as a capitalised word
where it is what distinguishes the thing (`GLWindow`) has neither problem.

The four `.h` headers become `.hpp` with their new names (`Mesh`, `FillMesh`, `LineMesh`,
`ContourGeometryExtractor`), as every other header here is. Goes in the rename: one-line `.cpp` files that only include their header (`src/gl/cvglVertex.cpp`,
`src/utils/cvglThreadPool.cpp`); comments naming `cvglDotsObject`/`cvglDefectsObject` (never existed);
`// #include "cvglMainProcess.hpp"` in `cvglCV.cpp`; the two commented-out `cvglThreadlog.txt` blocks
in `cvglUDPServer.cpp`; `cvgl_rotatingCalipers` in a comment (it is `cvgl::rotatingCalipers`). Stays:
the `cvgl_test*` temp-file names and window title in `test_main.cpp` (the project's name).

**Built 2026-12-08 (f).** As the table, plus: `normalized`/`direction`/`normal` in `Conversions.cpp`,
file-local helpers of the deleted functions, went with them; `Conversions.hpp` includes
`<opencv2/core.hpp>` itself (it had it through `cvglObject.hpp`). `src/gl/cvglFramebuffer.cpp` and
`src/gl/cvglTexture.cpp`, include-only like the other two, deleted too (agreed in chat).

### Headers beside their sources (B agreed 2026-12-08)

**Agreed in chat: B.** Every libcvgl header leaves `include/` for the `src/` folder of its `.cpp`.
`src/` is the one include root, and every include of a libcvgl header names its folder from there
(`#include "gl/Scene.hpp"`), from the same folder too. Why: one folder per area holds both halves,
which is easier to study; `include/` was flat (62 of its 64 headers at the top) while `src/` was
already grouped. The usual reason for a separate `include/`, installing public headers for outside
users, does not apply: libcvgl has no `install()`, and everything that uses it is in this repo.
Jumping between a header and its source works either way; the gain is in reading a folder.

**Also agreed in chat:** the ten `.h` headers become `.hpp` in the same pass, which rewrites the
same include lines. Checked first: none is `extern "C"`, included from C or Objective-C, named in
CMake, or vendored (`OSC_readwriter.h` is ours).

Headers with no `.cpp` (agreed in chat):

| Folder | Headers |
|---|---|
| `src/gl/` | Drawable, DrawCommand, Framebuffer, Screen, Texture, ShaderSpec, StandardShaderSpecs, Transform2D, Recording |
| `src/cv/` | CvTexSet, NewestAnalysisGate |
| `src/osc/` | OscRouting |
| `src/utils/` | ThreadPool, SwapBuffer, AppConfig |
| `src/params/` (new) | IControllable (`Parameter`, `IControllable`, `ParameterRegistry`), ParameterHelpers: Scene, CVPipeline, the processors, GUI and OSC dispatch all use them, so no one area owns them |
| `servers/lua_core/` | BuildStamp: its `.cpp` is generated into lua_core and lua_cli, not libcvgl; included bare, like the app's own headers |
| `extern/include/` | `nlohmann/json.hpp`, `mapbox/earcut.hpp`, `delaunator/delaunator.hpp`, a SYSTEM include root, included as `<nlohmann/json.hpp>` (upstream's spelling) |

`extern/include/` rather than `extern/` itself (as first proposed): `extern/` also holds `efsw/` and
`glad-files/`, whose folders would become include paths too.

Docs (agreed in chat): ARCHITECTURE.md, CLAUDE.md and the plans in progress (this one,
`compositing-framework-plan.md`) take the new paths. The CHANGELOG and landed plans keep `include/`
as written, as they keep the old `cvgl` names.

**Built 2026-12-08 (g).** As the table: 65 moves (the 64 in `include/` plus `OSC_readwriter`), 236
include lines in 97 files, each file naming the same headers as before. All targets build, DeckLink
included; `./tests/run_cvgl_tests.sh` passed. Prose that records a search over `include/` at the
time it was made keeps the name.

**Agreed in chat after (g):** two of the header-only files move again, and four folders become one.

- `CvTexSet.hpp` merges into `cv/AnalysisData.hpp` (`CvTexMap` and `CvTexSet`, unchanged). Every
  file using either already included `AnalysisData.hpp` (Scene, CVPipeline, ICVProcessor,
  LuaCoreProcess, the tests), so no include is added; that header already holds what one CV frame
  hands on (`AnalysisData`, `AnalysisResults`), and the texes are its image half. This departs from
  the separate file in `compositing-framework-plan.md` C1, which keeps its text as a record.
- `NewestAnalysisGate` -> **`NewestGate`**, in `src/utils/NewestGate.hpp` beside `SwapBuffer` and
  `ThreadPool`. It is a generic template (the tests run it on `int`), so "Analysis" overstated it;
  CVPipeline's `m_tracking` is still its one production user. Test: `test_newest_gate`.
- **`src/io/`** replaces `input/`, `midi/`, `osc/` and `udp/`: KeyboardParser, MidiManager,
  MidiParser, MapOSC, OscRouting, UDPServer, OscFileWriter, every way a message enters or leaves.
  `input/` held KeyboardParser alone, while MidiParser does the same job (a Lua mapping turns device
  events into cue events; CueRunner uses both). Named `io`, not `input`, because MIDI output is
  coming and OSC/UDP already go both ways.
- `OSC_readwriter` -> **`OscFileWriter`** (`io/OscFileWriter.hpp`): it only writes (`openFile`,
  `writeOSC`, appending each message up to a size limit). Nothing calls it today; kept because
  writing an OSC stream to a file is wanted, and a deleted file has to be remembered to be found.
  Rename again if it gains reading.

### Shared code out of `servers/` (agreed 2026-12-08, (i))

**Agreed in chat:** `servers/` keeps only what one program alone uses. Code two programs use (the
tests count) moves into libcvgl. Before this, lua_core, lua_cli and cvgl_tests each compiled the same
`servers/lua_core/*.cpp` files by path and put that folder on their include path.

| To | Files | Why there |
|---|---|---|
| `src/app/` (new) | ConfigLoader, AppStatus, CueAppSetup, BuildStamp.hpp | setup both apps share |
| `src/camera/` | CameraFactory | builds libcvgl's camera classes from config, and uses nothing else |
| `src/lua/` | OscTypes (renamed OscAutocomplete), SettingsDump | both write the parameter registry as Lua text: the editor's OSC address list, and a settings block to paste into a cue's `init` |

`servers/lua_core/` keeps `lua_core_main`, `LuaCoreProcess` and `config.json`; `servers/lua_cli/` is
unchanged.

- BuildStamp.hpp: this replaces the (g) table's `servers/lua_core/` row. libcvgl now holds the
  declaration but not the definition: the generated `.cpp` is still compiled into lua_core and
  lua_cli only, so any other caller of `buildStamp()` fails at link time, naming it.
- OscAutocomplete and SettingsDump keep namespace `cue_app`, which so spans `src/app/` and `src/lua/`
  (`src/lua/ffi/` already does not match folder to namespace).
- **OscTypes -> OscAutocomplete** (agreed in chat): `cue_app::formatOscAutocomplete`, test
  `test_osc_autocomplete`. In OSC "types" reads as type tags (i, f, s); the `OscAddress` alias it
  writes lets any string pass, so editor completion is its only use. The file it writes keeps its
  name, `osc_types.lua`, beside the SC side's `synth_types.lua`.
- The moved files' first-line `// in servers/lua_core/...` comments are dropped; no `src/` file has
  one.
- `scripts/write_build_stamp.cmake` writes `#include "app/BuildStamp.hpp"` into the generated
  `.cpp`.

**Built 2026-12-08 (i).** 13 files moved (OscTypes renamed on the way), 24 include lines in 14
files. All targets build; `./tests/run_cvgl_tests.sh` passed.

## Decided against

- Shared code out of `servers/` (i): names for OscTypes: `OscAddressTypes` (names the means, LuaLS
  types, not the one use), keeping `OscTypes`, or `OscAddresses` with the output file renamed
  `osc_addresses.lua` (loses the pairing with `synth_types.lua`; the nvim script and annotations
  change, and every project's old `osc_types.lua` must be deleted or LuaLS sees the alias twice).
  OscTypes and SettingsDump in `src/params/` beside the `IControllable` they read (first proposed;
  they produce Lua, and `params/` would hold `cue_app` code), or in `src/app/` to match their
  namespace. BuildStamp.hpp kept in `servers/lua_core/` (lua_cli would keep that folder on its
  include path for one header). **Parked, not rejected:** a
  `generated/` folder in each project for `osc_types.lua`, `synth_types.lua`, `synth_controls.lua`
  and `sc_send_map.lua`. It is a project-layout change across both repos (the SC boot script's
  writers, `lib.sc` loading two of them by module name, the nvim script's upward search), so it is
  its own topic.

- After (g): CvTexSet split by owner (`CvTexMap` into `ICVProcessor.hpp`, `CvTexSet` into
  `CVPipeline.hpp`: Scene would include the processor interface for one alias, GL depending on the
  CV processors), or kept as its own file. The gate folded into `CVPipeline.hpp` (hides a reusable
  template in a large class header), or one threading header for `SwapBuffer`, `ThreadPool` and the
  gate (three unrelated tools in one file). For `src/io/`: `input/` with MIDI only (MIDI output is
  coming, and OSC/UDP are both directions), `input/` renamed `keyboard/` (still one file), leaving
  `input/` with only KeyboardParser. Deleting `OSC_readwriter` as unused (wanted; history is not a
  place anyone looks). Subfolders in `io/` (`osc/`, `midi/`, `keyboard/`): not yet, 13 files read
  as one listing and `keyboard/` would hold one class again; revisit when MIDI output lands.

- Where headers live (2026-12-08). A: headers beside their `.cpp`, every `src/` folder on the include
  path, bare includes kept (no include line changes, but header names become one namespace across
  12 folders, where a second header of the same name hides the first, and an include no longer says
  where its file is). C: keep `include/`, with `src/`'s folders mirrored in it (the public/private
  split serves a library with outside users; libcvgl has none, so two trees for nothing). D: leave
  it. For `IControllable`/`ParameterHelpers`: `src/ui/` beside GUI, or `src/utils/`.

- The `cvgl` prefix (2026-12-08), B: every class into `namespace cvgl` (touches every file for a
  clash never seen). C: keep the prefix and add it to the unprefixed half (against two years'
  direction). Also deleting `namespace cvgl`: `round` and the three OpenCV copies would need new
  names, to remove a namespace that prevents real clashes.
- The legacy servers (2026-12-08): A, put back as they were (two near-identical copies of the
  cues, under a `servers/` folder that does not build); C, deleted with only the tag and a note
  (the cues are needed at hand for the port).
- Where a picture sits (2026-12-08), B: rename only (`Placement` -> `ScreenPlacement`, the window
  half -> `ScreenInWindow.hpp`): the two names rhyme and the jobs stay duplicated (two fits, a
  hand-converted `cameraToWindow`). Type names: `ScreenPlacement` / `ScreenInfo` (B's; `Info` says
  nothing), `ScreenTransform` ("screen" is wrong for `screenToWindow`, and not an end of
  `cameraToWindow`), `FrameTransform` ("frame" is a camera frame here, about 700 identifiers),
  `SpaceTransform` (offered as the alternative, not chosen). Per render: a record type holding the
  transform and the area copy (`OnScreen`, `ThisRender`): a third word next to `Placement` and
  `Transform2D`, for a pair two plain members say; readers reading the live placement's area (no
  copy): an OSC change mid-render could pair a new area with the old transform, and every read
  takes the lock.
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
