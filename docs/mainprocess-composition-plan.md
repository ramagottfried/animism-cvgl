# `cvgl_lua_MainProcess`: composition instead of double inheritance

Status: **stages 1, 3 and 4 landed 2026-11-16, as written; stage 2 landed in part (see its "As
built" note), its remainder done in stage 3**; stage 5b **paused 2026-11-21** with a draft design and no decision (see "Step 5b draft design"). Stages 1 to 4 are specified to be implemented as
written; stage 5 has a decision outstanding and must not be started before it is made.

Line numbers refer to commit `74f23ff`.

## What is wrong today

`cvgl_lua_MainProcess` is declared `class cvgl_lua_MainProcess : public cvglCV, public cvglUDPServer`.
It *is* the CV engine and *is* the UDP server, and it also owns the window, the scene, the GUI,
the cue runner and the SuperCollider manager. Three consequences:

1. **The bases call into the app through virtual functions**, so reading `cvglCV.cpp` does not
   tell you what happens to an analysis result, and reading the app does not tell you which thread
   calls `processMapping`. The hooks are `cvglCV::geometryToGL` / `processMapping`
   (`src/cv/cvglCV.cpp:167,176,184,185`) and `cvglUDPServer::receivedBundle`
   (`src/udp/cvglUDPServer.cpp:595`).
2. **The app reaches into the CV engine's protected state**: `m_frame_back` under `m_frame_lock`
   (`cvgl_lua_MainProcess.cpp:508-509`), `m_processors` and both thread pools in its destructor
   (`:429-442`), `m_resize` (`:248-255`, `:692`).
3. **Two mutexes sit in the app that belong elsewhere or nowhere.** `m_cv_lock` guards the CV
   engine's own preprocess step from outside it. `m_osc_lock` duplicates a lock the cue runner
   already holds (stage 4).

`LuaCliProcess` has the same shape in miniature: it inherits `cvglUDPServer` and carries its own
`m_osc_lock`.

## Target shape

```cpp
class cvgl_lua_MainProcess          // no base classes
{
  ...
private:
  cvglUDPServer m_udp;              // declared first: destroyed last, as the bases are today
  cvglCV        m_cv;
  ...
};
```

- `cvglCV` reports results through two callbacks its owner sets.
- `cvglUDPServer` reports a received bundle through one callback its owner sets.
- `cvglCV` owns the whole "take a camera frame" step, including the try-lock that drops a frame
  while the previous one is still in preprocess. `m_cv_lock` and `m_frame_lock` both become
  private to it.
- `m_osc_lock` is deleted from both apps.

Every thread that enters the app is then visible in one place, the callbacks wired in `init()`.

## Stages

One commit per stage. Each builds `lua_core`, `lua_cli` and `cvgl_tests`, runs
`cd build && ./cvgl_tests` (check the exit code), and lands with a `CHANGELOG.md` entry.
`ARCHITECTURE.md` §2 and §3 change at stage 3 (the "derived from `cvglUDPServer`" sentence on
line 38 and the three-locks description in §3) and at stage 4.

Do not launch `lua_core` or `lua_cli` to test: they reset the voice group on a live SuperCollider
server. Report what was built and tested and ask for a run.

Stages 1 to 4 are move-only: no reformatting of surrounding code, no renames beyond those listed.

### Stage 1: `cvglCV::processFrame` owns the frame gate

Add to `cvglCV` (public):

```cpp
// Preprocesses `frame`, stores it as the next display frame and, if `analyze`, queues analysis.
// Returns false without doing anything when the previous frame is still in preprocess: only one
// frame is taken at a time and the others are dropped, never queued.
bool processFrame(cv::UMat frame, std::chrono::system_clock::time_point timestamp, bool analyze);

// Stops and joins the analysis threads. Call after the cameras have stopped and before anything
// the result callbacks touch is destroyed.
void shutdownWorkers();

std::atomic<float> &resizeFactor() { return m_resize; }
```

- `cvglCV::processFrame`'s body is `cvgl_lua_MainProcess.cpp:499-518` moved verbatim (the try-lock, the
  `preprocess` call, the back-buffer write under `m_frame_lock`, `signalFrameReady()`,
  `triggerAnalysis`). The mutex moves with it and becomes a private `cvglCV` member named
  `m_process_lock`.
- `processFrame` keeps the camera-id test, the timestamp, the pending-CV-settings block and the
  "Frame dropped" log, and becomes
  `if (m_cv.processFrame(...)) m_new_frame = true; else <log>`.
  At this stage the call is still `cvglCV::processFrame(...)` on `this`.
- `shutdownWorkers` is the destructor block at `:429-442` moved verbatim.
- `/analysis/resize` (`:248-255`) and `updateFromAnalysis` (`:692`) use `resizeFactor()`.
- One ordering change, accepted: `m_new_frame = true` is now set after analysis is queued, not
  before `signalFrameReady()`. The GL thread reads it once per draw, so the worst case is the same
  one-draw delay it already has.

After this stage the app no longer names `m_frame_lock`, `m_frame_back`, `m_processors` or either
thread pool.

### Stage 2: `cvglUDPServer` reports through a callback

```cpp
// Called on the listener thread for every bundle received. Set before start().
void setReceiveCallback(std::function<void(MapOSC &)> callback);
```

- `src/udp/cvglUDPServer.cpp:595` calls the callback if set.
- `virtual void receivedBundle(MapOSC &)`: see decision D1 for what happens to it.
- `cvgl_lua_MainProcess` and `LuaCliProcess` call `setReceiveCallback` in `init()` before
  `start()`, each passing a lambda that calls its existing `receivedBundle`, which stops being an
  override. They still inherit at this stage.

As built (2026-11-16): the last bullet cannot be done while the apps still inherit. A method
named `receivedBundle` with that signature overrides the base virtual whether or not it says
`override`, so the listener would dispatch straight to it and the callback would never run. Stage 2
therefore lands only the `cvglUDPServer` half; the two `setReceiveCallback` calls move to stage 3,
where the base is gone and the apps' `receivedBundle` keeps its name as an ordinary method. Set the
callback immediately before `start()` (`cvgl_lua_MainProcess.cpp` end of `init()`,
`LuaCliProcess.cpp` end of `init()`).

The legacy servers did not build before this stage (`cvglObject` has no `getSize`/`getVertex`,
in `servers/{zhdk,animism}/cues/MirrorTriangles.hpp`), so "compile unchanged" under D1 means "no
new errors", checked by comparing the error list before and after.

### Stage 3: the two bases become members

`cvglCV` gains:

```cpp
// Called on an analysis thread with each frame's contour geometry. Fast path, for display.
void setGeometryCallback(std::function<void(AnalysisData &)> callback);
// Called on an analysis thread after tracking, with the same frame's data. For Lua and OSC.
void setMappingCallback(std::function<void(AnalysisData)> callback);
```

- The four call sites in `src/cv/cvglCV.cpp:167-185` call the callbacks if set.
- `cvgl_lua_MainProcess` drops both base classes and holds `m_udp` then `m_cv` as its **first**
  two members, in that order. Member destruction runs in reverse declaration order, so they are
  destroyed last, which is what the base classes are today. The explicit destructor keeps its
  order: stop cameras, then `m_cv.shutdownWorkers()`.
- Every `cvglCV::x(...)` in the app becomes `m_cv.x(...)`, every `cvglUDPServer::x(...)` becomes
  `m_udp.x(...)`, and the four `cue_app::` calls pass `m_udp` where they pass `*this`
  (`:54`, `:55`, `:580`). `m_gui.setCV(this)` (`:125`) becomes `m_gui.setCV(&m_cv)`.
- `cvgl_lua_MainProcess::getParameters()` is no longer an override of anything. Rename it
  `mainParameters()`; `initMainParamHandlers` (`:268-269`) registers `mainParameters()` and
  `m_cv.getParameters()`.
- `stop()` loses `override`; it calls `m_cv.stop()` and `m_udp.close()`.
- `LuaCliProcess` drops its base and holds `cvglUDPServer m_udp` as its first member.
- Members `cvglCV` exposes as public data (`m_frame_back`, `m_frame_front`, `m_mask_frame`,
  `m_lock`) are not used by the app after stage 1. Make them private if nothing else in `src/`
  reads them; if something does, leave them and list the readers in the commit report.

### Stage 4: delete `m_osc_lock`

`m_osc_lock` is taken in two places in `lua_core` (`receivedBundle`, `:449`, whole body; around
`frameDataToLua` in `processMapping`, `:590`) and one in `lua_cli` (`LuaCliProcess.cpp:82`).

It protects nothing that is not already protected:

- `CueRunner::oscToLua` and `CueRunner::frameDataToLua` each take `m_luaLock` themselves
  (`src/lua/CueRunner.cpp:415`, `:442`), as do the key, mouse, MIDI and timer entry points, which
  never took `m_osc_lock`.
- `SuperColliderManager` has its own mutex; `cvglGUI::addOSCLog` takes `m_log_mutex`.
- `setMainParams` is called without `m_osc_lock` from `sendOSCBundle` and `processFrame`, so the
  lock never made it safe (that is stage 5).
- `receivedBundle` runs only on the single listener thread, so it never contends with itself.

Delete the member and the three lock statements. Before committing, confirm the first bullet by
reading the two functions: the lock must cover the whole Lua section of each. If it does not,
stop and report instead of deleting.

## Stage 5: parameter writes from many threads (decision outstanding)

This is the real threading fault and the stages above only make it visible.
`setMainParams` runs a parameter's setter on whichever thread delivered the message: the UDP
listener (`receivedBundle`), the camera thread (pending CV settings, `processFrame`), an analysis
thread (`processMapping`), and the timer, MIDI and GL threads (any cue output, via
`sendOSCBundle`). The setters write the scene's shader parameters, `m_draw_frame` /
`m_draw_black`, camera flip and video-player state, which the GL thread reads with no lock. It has
not been observed to crash. `docs/lua-core-health-check.md` ("Thread safety") lists it as unstudied.

**Step 5a, an audit, can be done now and changes no code.** For every `Parameter` registered in
`initMainParamHandlers` (`:264`), record what its setter writes and classify it:

| class | meaning | hazard |
|---|---|---|
| A | a `std::atomic` | none |
| B | a plain scalar (`bool`, `float`, `int`, a `glm::vec4`) | torn read at worst; one stale frame |
| C | a container, `std::string`, or anything that allocates | a real race, can crash |
| D | an OpenGL call or GL-owned object | must be on the GL thread |

Sources: `cvgl_lua_MainProcess::getParameters`, `cvglCV::getParameters` and `getStrategyParams`,
each `ICVProcessor::getParameters` in `src/cv/processors/`, and `cvglScene::getParameters` with
the `ShaderSpec::bindParameters` implementations in `include/StandardShaderSpecs.hpp`. Output: a
table appended to this document, one row per parameter, with file and line for each C and D.

Step 5a was run 2026-11-16. The table is in `docs/mainprocess-param-audit.md`, a separate file
rather than appended here: 120 registrations, A=56, B=52, C=12, D=0. Eleven of the C rows take a
mutex on both sides; `/model/path` (`ProcessorTextureSynthesis`) is the one unguarded. Corrected
2026-11-21: `/model/layer*` and `setKernel` are not fully safe either; see the audit's
"Corrections" section.

**Step 5b depends on the audit.** Two candidate designs:

- *Apply on the GL thread.* `setMainParams` appends to a locked queue; `draw()` drains it before
  `takeNewFrame`. One writer thread for everything the renderer reads. Costs up to one frame of
  latency on a parameter set over OSC, and the CV parameters still have to reach the camera and
  analysis threads, which read them concurrently either way. The pending-CV-settings path
  (`processFrame` `:488-494`) applies settings on the camera thread *before* preprocess on
  purpose, to keep a new cue's settings in step with its first frame; a queue drained on the GL
  thread would break that unless CV parameters are routed separately.
- *Fix only what the audit marks C or D.* Leave scalars as they are and give each real hazard its
  own remedy (an atomic, a small lock, or a deferred apply for that one parameter). Smaller, and
  it does not touch the cue-switch timing.

The second is the likelier answer if the audit finds few C and D rows, and the first if it finds
many. Neither is to be built before the audit is read.

This stage touches the same timing as the open "overlay flashes between cues" issue in
`docs/lua-core-health-check.md`. Changing when CV settings apply without first understanding that
flash risks hiding or worsening it.

### Step 5b draft design (proposed 2026-11-21, NOT approved; PAUSED)

**Status at pause (2026-11-21).** Paused because nothing here has been observed and no parameter
needs the GL thread yet (D=0). The scalar races are invisible in practice: an aligned 4-byte store
is one instruction, the worst case is a `glm` color half-updated for one frame, and nothing has
crashed. Resume when the first parameter whose setter must make a GL call is written, because
then there is a real case to design against.

The direction the discussion reached, not decided: a **hybrid** instead of the all-render queue
drafted below.
- A setter that only stores a scalar the renderer reads (uniforms, enable flags, `/video/black`)
  writes an **atomic** field at once, so timing is unchanged, which meets a strict D2. The
  reference-binding `param::` helpers refuse a non-atomic field at compile time. Hand-written
  lambda setters cannot be checked. `glm` vectors become per-component atomics.
- A setter that does anything else (a GL call, a container, an allocation, several fields that must
  change together) is tagged **per parameter** to run on the GL thread. A bundle's tagged writes
  post under one lock and drain once at the top of `draw()`. These have no zero-latency option,
  since GL calls must run on the GL thread.
- First user: the Lua shape/bezier points, deleting `m_lua_geometry_lock` and the dirty flags.
  Today `applyLuaGeometry` runs only from `takeNewFrame`, so a Lua shape waits for the next camera
  frame (verified). On the queue it would update every draw, which is a visible behaviour change
  still to be confirmed.
- With scalars atomic, `Main` needs no split, so the `/analysis/resize` move accepted below is moot.
- Rejected for now: routing *every* render parameter through the queue (the draft below). It adds
  the drain-to-read gap to every scalar write on every frame, which a strict D2 does not allow, and
  each scene parameter belongs to one drawable, so a single write gains nothing for it.

**Independent fixes, not waiting on 5b** (each small, no design decision, do them when one bites):
1. Lua shapes update only on camera frames (above).
2. The staleness hiding in `uploadFrameTextures` re-enables a `Mask` that a cue's `/mask/enable 0`
   disabled during the stale window. **Gone 2026-11-25 (C1):** the hide was deleted with the
   `Mask` drawable; see `docs/compositing-framework-plan.md`, C1 spec.
3. `setKernel` can leave a size/Mat mismatch that persists (audit, "Corrections").
4. `/model/path` and `/model/layer*` races around `loadModel`; a possible crash when switching
   models live (audit, "Corrections").

Also found and lower priority: cue-init output applied twice (below), `/track_radius`
non-atomic, `setVignette` unused.

Read at `22c9561`. Neither candidate above fits as written: the audit splits the parameters by
**which thread reads them**, and the two halves want different treatment.

**Who writes `setMainParams` today** (verified): UDP listener (`receivedBundle`); camera thread
(pending cue-init settings, `processFrame`); analysis worker (frame tick, `processMapping`); timer
and MIDI threads (`CueRunner::sendOutput`); GL thread (key/mouse ticks during `drawAndPoll`'s poll,
the no-camera frame tick at the top of `draw`, and the GUI, which calls `Parameter::set` directly).

**Render half — apply on the GL thread.** Every parameter only the GL thread reads (the whole
"Scene / Shaders" section, 49 rows, plus `/video/enable`, `/video/black`, `/video/mirror_gui`).

- `ParameterRegistry::add` takes an apply tag per section (`Caller` default, `Render`). For a
  `Render` section it stores the real setters in a render-only map and replaces each `p.set` with
  one that merges `(address, args)` into a pending `MapOSC` under a registry-owned mutex. Because
  the wrap is in the stored `Parameter`, the GUI routes with no change to its code.
- **A bundle is posted under one lock.** Wrapping setters alone would post a bundle one address at
  a time, so a drain could land halfway through it and split it — losing the whole-bundle property
  this design exists for. So `setMainParams` becomes `m_params.dispatch(bundle)`: the registry
  calls `Caller` setters directly and merges every `Render` address of the bundle into pending
  under a single lock acquisition.
- `ParameterRegistry::applyPendingRender()`, GL thread only: swap the pending bundle out under the
  lock, then call the real setters. A relaxed atomic "non-empty" flag lets an empty drain skip the
  lock.
- **Drain at each read site, not once per frame**: after the no-camera tick and before
  `takeNewFrame`/`updateGeometryStaleness`, before the `m_draw_black` check, and immediately before
  `m_scene->render`. A drain on an empty queue costs one atomic load. One drain at the top would
  delay a write landing during `takeNewFrame`/`uploadFrameTextures` by a frame. Those are probably
  most of the draw work, but that is unmeasured.
- Pending writes **coalesce per address** (`MapOSC::merge` overwrites), so the queue is bounded by
  the number of addresses, whatever the OSC rate. Only the last value per frame could be seen
  anyway. That makes a Trigger meaningless in a `Render` section: `add` refuses one at startup (none
  exist today).
- `Main` is registered as two `add("Main", ...)` calls, one per tag. The GUI already merges
  same-named sections. The visible cost is that `/analysis/resize` moves below the three display
  rows in the panel (accepted 2026-11-21).
- Falls out: `cvglScene::m_lua_geometry_lock` becomes dead, since writer and reader are both on the
  GL thread, so delete it. The audit's open question about `m_drawables` being looked up off-thread
  goes away too. Setters stop running after the GL loop ends: a late post sits in the pending bundle
  and dies with the registry.

**CV half — stays on the writer's thread, no queue.** Readers are the camera and analysis threads.
A GL-thread queue cannot serve them, and a camera-side queue drained at `cvglCV::processFrame` would delay a
write landing mid-preprocess by a whole camera frame, which is a real regression. The cue-switch
path (pending settings applied before preprocess) is untouched, so its ordering is unchanged
**by construction**. Instead, fix each hazard where it is:

1. `/model/path` (unguarded string). A small `m_path_lock` guards `m_model_path_pending` and
   `m_model_path`. `loadModel` reads the ONNX file into locals and swaps `m_net`,
   `m_layer_names`, `m_layer_name` and `m_layer_index` in under `m_net_mutex`. **This corrects the
   audit:** rows 2 and 3 (`/model/layer*`) are *not* fully guarded, because the setters read
   `m_layer_names` under `m_net_mutex` while `loadModel` writes it outside the lock.
2. `setKernel` (Basic, DenseFlow, Difference). Do the compare, store and regenerate all under
   `m_mutex`, and have the reader take the sizes inside the same lock. **A second correction to the
   audit:** two concurrent setters can leave size=5 with the size-3 Mat, and the "unchanged" early
   return then refuses a repeated 5. That mismatch persists until a different value arrives.
3. `/track_radius`: `std::atomic<double>` in `cvglCV` and `ICVProcessor`.

Left as they are, deliberately: the `/gauss/sigma` sigma/ksize pair (one frame of a valid
combination); bundle atomicity on the CV side (it would cost a camera frame of latency).

**Measurement (D2).** Writes from other threads are asynchronous to the draw loop, so what a frame
shows is "the latest value as of the moment it is sampled". Today that moment is the read (the
`setupUniforms` call); under this design it is the drain before it. **The added latency is
therefore the gap from drain to read, on every frame**, a fixed sampling shift rather than an
occasional dropped frame. It is not zero, so it is a regression under a strict reading of D2. Each
scene parameter belongs to exactly one drawable, so a single-parameter write gains nothing in
exchange; only multi-drawable bundles do. Step 1 of implementation is temporary instrumentation in
`draw()`: per frame, the drain-to-read gap for each drain point, and the render's CPU time. The
user runs it on a busy cue and reports the distribution; that number decides between this design
and the atomics fallback. No other path's timing changes. Optional: a ThreadSanitizer build of
`lua_core`, run before and after, as the reliability evidence.

**Tests:** a headless `cvgl_tests` case on `ParameterRegistry`. A `Render` write is not applied
until the drain. A `Caller` write is applied immediately. Writes to one address coalesce. A Trigger
in a `Render` section is refused.

**Considered, not proposed:**
- *Relaxed atomics in place for every render field.* Zero timing change, and nothing today needs a
  queue (D=0). Every `ShaderSpec` field must be atomic; the reference-binding `param::` helpers
  could refuse a plain field at compile time, but a hand-written lambda setter could not be
  checked. `glm` vectors become per-component atomics, which can show a one-frame component mix as
  today. A render pass can still mix two bundles. Under review 2026-11-21 as the likelier answer
  under a strict D2.
- *Per-frame drain only.* Simpler, but it adds the draw work to the window (see above).
- *Attaching frame-tick writes to that frame's `AnalysisResults`.* That would give exact
  geometry/param sync, but geometry is published *before* the tick runs (`triggerAnalysis`), so it
  would delay the geometry.

**Found while reading, outside 5b (pre-existing, for decision):**
- Cue-init output is applied **twice**: `callCueInit` merges it into the pending CV settings *and*
  leaves it in the tick's output, which `sendOutput` applies at once. Values are idempotent, but a
  Trigger in `init` (`/track/reset`) fires twice.
- The staleness hiding in `uploadFrameTextures` writes the same `Mask` enabled flag as
  `/mask/enable`. A cue's `/mask/enable 0` sent while the geometry is stale is undone when it turns
  fresh. The fix is a separate hidden-for-staleness flag. **Gone 2026-11-25 (C1):** the hide and
  the `Mask` drawable were deleted; the `cvimage` layers that replace it are never hidden.
- `cvgl_lua_MainProcess::setVignette` has no callers.

## Decisions needed

**D1. The legacy servers.** `servers/animism`, `servers/zhdk` and `servers/basic` also inherit
`cvglCV` and `cvglUDPServer` and override the three virtual hooks. They are built only with
`-DBUILD_LEGACY_APPS=ON` (off by default) and are kept as reference until ported.

- *(a) Keep the virtuals, with default bodies that call the callback.* The legacy servers go on
  overriding them and compile unchanged; the Lua apps use the callbacks. Cost: two ways to
  receive a result exist until the legacy servers are ported or deleted, in six lines.
- *(b) Remove the virtuals.* One mechanism. The legacy servers stop compiling until each is given
  three `set...Callback` calls in its `init`, about ten lines per server, untestable without
  their hardware.

**Decided 2026-11-16: (b), remove the virtuals** (first answered (a), then changed the same day).
The legacy servers already fail to build with 89 errors unrelated to these hooks, so keeping the
virtuals kept nothing compiling. Their source stays in the repo as reference for porting, the
shader effects in particular. Stage 2 landed under (a), so `cvglUDPServer::receivedBundle` is
still virtual; stage 3 deletes it together with `cvglCV::geometryToGL` / `processMapping`, and
the call sites call the callbacks directly.

Recommended: (a), because the legacy classes were said to stay until ported, and the cost is
confined to two headers. Whichever is chosen, whoever implements stage 2 should first check
whether `-DBUILD_LEGACY_APPS=ON` builds at all before the change, so that an existing failure is
not attributed to it.

**D2. Stage 5's direction**, after the audit. Open. Stated 2026-11-16: the goal is the fastest and most
reliable system possible, since this is for real-time performance; the leaning is towards
improving rather than only patching the one hazard, but **no timing regression is acceptable**.
Any 5b design therefore has to show, with a measurement, that parameter latency and the
cue-switch settings-before-first-frame ordering are no worse than today.

**D3. A shared base class for `lua_core` and `lua_cli`: not decided.** `CueAppSetup`
(2026-11-15) shares the startup code as free functions in `cue_app`, chosen during implementation
because a base class would have added a third base to a class whose problem was having two. That
was not a discussed decision. Once stage 3 removes both bases the objection no longer holds, so
it can be reconsidered then; there is no objection to keeping them separate either.

## Decided against

- **Moving `cvglCV`'s frame pair onto `SwapBuffer`.** Its back buffer is written in place under
  `m_frame_lock` and swapped on a flag, a different shape from `SwapBuffer`'s publish/take. Stage 1
  hides the pair behind `cvglCV::processFrame` instead.
- **Moving `/analysis/resize` into `cvglCV::getParameters`.** It would be the tidier home, but it
  moves the control from the GUI's "Main" section to "CV Analysis", a visible change in a
  move-only stage. `resizeFactor()` keeps it where it is.
- **Holding `m_osc_lock` and documenting it.** It serialises two cue-runner entry points that
  already serialise themselves, and it gives a false impression that `setMainParams` is guarded.
