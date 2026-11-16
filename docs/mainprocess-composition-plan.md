# `cvgl_lua_MainProcess`: composition instead of double inheritance

Status: **stages 1 and 3 landed 2026-11-16, as written; stage 2 landed in part (see its "As
built" note), its remainder done in stage 3**; stages 4 and 5 not started (design 2026-11-15). Stages 1 to 4 are specified to be implemented as
written; stage 5 has a decision outstanding and must not be started before it is made.

Line numbers refer to commit `74f23ff`.

## What is wrong today

`cvgl_lua_MainProcess` is declared `class cvgl_lua_MainProcess : public cvglCV, public cvglUDPServer`.
It *is* the CV engine and *is* the UDP server, and it also owns the window, the scene, the GUI,
the cue runner and the SuperCollider manager. Three consequences:

1. **The bases call into the app through virtual functions**, so reading `cvglCV.cpp` does not
   tell you what happens to an analysis result, and reading the app does not tell you which thread
   calls `processMapping`. The hooks are `cvglCV::processGeometry` / `processMapping`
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

### Stage 1: `cvglCV::submitFrame` owns the frame gate

Add to `cvglCV` (public):

```cpp
// Preprocesses `frame`, stores it as the next display frame and, if `analyze`, queues analysis.
// Returns false without doing anything when the previous frame is still in preprocess: only one
// frame is taken at a time and the others are dropped, never queued.
bool submitFrame(cv::UMat frame, std::chrono::system_clock::time_point timestamp, bool analyze);

// Stops and joins the analysis threads. Call after the cameras have stopped and before anything
// the result callbacks touch is destroyed.
void shutdownWorkers();

std::atomic<float> &resizeFactor() { return m_resize; }
```

- `submitFrame`'s body is `cvgl_lua_MainProcess.cpp:499-518` moved verbatim (the try-lock, the
  `preprocess` call, the back-buffer write under `m_frame_lock`, `signalFrameReady()`,
  `triggerAnalysis`). The mutex moves with it and becomes a private `cvglCV` member named
  `m_submit_lock`.
- `processFrame` keeps the camera-id test, the timestamp, the pending-CV-settings block and the
  "Frame dropped" log, and becomes
  `if (m_cv.submitFrame(...)) m_new_frame = true; else <log>`.
  At this stage the call is still `cvglCV::submitFrame(...)` on `this`.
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
mutex on both sides; `/model/path` (`ProcessorTextureSynthesis`) is the one unguarded.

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
still virtual; stage 3 deletes it together with `cvglCV::processGeometry` / `processMapping`, and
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
  hides the pair behind `submitFrame` instead.
- **Moving `/analysis/resize` into `cvglCV::getParameters`.** It would be the tidier home, but it
  moves the control from the GUI's "Main" section to "CV Analysis", a visible change in a
  move-only stage. `resizeFactor()` keeps it where it is.
- **Holding `m_osc_lock` and documenting it.** It serialises two cue-runner entry points that
  already serialise themselves, and it gives a false impression that `setMainParams` is guarded.
