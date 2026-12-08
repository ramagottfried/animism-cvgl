# lua_core health check (2026-10-24)

A read-only review of `servers/lua_core/` and the parts of `src/` it drives (UDP server, show
runner, SC manager). Nothing was built or run, and nothing has been changed yet: every item
below is a finding, not a decision. Line numbers are as of commit `4661a41`.

Status key: **open** (agreed worth fixing, not started), **study** (needs investigation before
deciding), **intentional?** (may be by design, confirm before touching).

## Priority: UDP listen loop error handling — open

`src/udp/cvglUDPServer.cpp`, `cvglUDPServer::loop()` (~line 560):

- **`select()` returning -1 counts as "readable".** `if (select(...))` is true for -1, for
  example `EINTR` when a signal lands on the listener thread. The loop then calls a *blocking*
  `recvfrom` with nothing queued. `close()` sets `m_closing` and `join()`s, but the thread is
  stuck in `recvfrom` until some packet arrives. So shutdown hangs until a stray packet arrives
  or the second Ctrl-C force-quits. That second Ctrl-C bypasses the graceful path, so the
  voice-group free and `/notify 0` never happen.
- **A `recvfrom` error becomes a huge length.** `size_t read = recvfrom(...)` turns -1 into
  `SIZE_MAX`, which is non-zero, and gets passed to `MapOSC::inputOSC(read, buf.data())`. That is
  an out-of-bounds read of a `m_max_buf_size` buffer. The result should be `ssize_t`; check it
  `> 0` and handle `< 0` with `errno`.
- **`m_closing` is a plain `bool`** (`include/cvglUDPServer.hpp:93`), written by the closing
  thread and read by the loop. It needs to be `std::atomic<bool>`. Today it works because the
  compiler happens not to hoist the read.
- **`timeout` is set once, outside the loop.** On macOS `select` leaves it alone, but Linux
  writes back the time remaining. After the first timeout it reads 0, and the loop busy-spins.
  Reset it every iteration. Also worth reconsidering whether a 1 ms poll is needed at all.

## Possibly intentional — confirm before changing

### 1. A camera that fails to open stalls the first-frame wait

`CameraFactory::createProviders` adds a camera even when `hasCamera()` is false. A movie that
fails to load gets a `nullptr` placeholder. `init()` sees no working camera and prints
"Headless/Dummy Mode". But `draw()` decides headless-ness with `m_camera_providers.empty()`
(`cvgl_lua_MainProcess.cpp:779`, `:790`). That is not what `init()` tested, so the first-frame
wait never ends. The result: a black window, no GUI, and no `"frame"` ticks. Timer, MIDI and OSC
cues still run. Placeholders keep camera indices stable for `/use/camera`, which may be the
point; if so, only the headless test in `draw()` disagrees.

### 2. Shutdown frees the voice group before the spawners stop

`stop()` (`:489`) calls `freeVoiceGroup()` and `/notify 0` first, then stops the cameras, the
CV, UDP and the GUI. The show runner's timer thread (stopped only in `~CueRunner`, at member
destruction), MIDI callbacks and any in-flight analysis jobs can still tick cues after the
`/g_deepFree`. A voice spawned in that gap outlives the app. The order may be deliberate, so
that the free goes out while the socket and the SC manager are certainly alive.

## Thread safety — study

- **`setMainParams` is called from many threads with no lock.** The callers: the UDP thread
  (`receivedBundle`), the timer and MIDI threads (via `sendOSCBundle`), the analysis pool
  (`processMapping`) and the camera thread (pending CV settings, `processFrame`). Its handlers
  write `m_draw_frame`/`m_draw_black` (plain bools), camera flip, video-player state and
  `cvglScene` parameters while the GL thread reads them. `cvglScene` locks only its Lua geometry
  (`m_lua_geometry_lock`). The comment at `:707` assumes "thread-safe or non-critical". To find
  out: which setters touch containers, strings or GL state rather than scalars.
- **`SuperColliderManager::freeVoiceGroup` reads `m_clearGroupIDs` without `managerMutex`**,
  while the UDP thread may still be processing a `/sc/reset`.
- `processFrame`'s `static int drop_count` is shared across camera threads (log throttle only).

## Headless mode

With no cameras at all, `m_new_frame` is never set, so the block at `draw()` `:814` never runs.
`applyLuaGeometry()` is never called (Lua-drawn geometry does not appear), and the GUI's OSC
bundle is never swapped in, so the inspector stays empty.

## Config robustness — open

- `ConfigLoader::load` catches only `json::parse_error`. A wrong-typed value (for example
  `"keyboard": 1`, `"cue_order_file": null`, or a non-string in `package_paths`) throws
  `type_error` uncaught, and the app dies in `std::terminate` with no useful message.
- `CameraFactory` reads `cam_config["id"]` / `["path"]` on a `const json`, which is undefined
  behaviour when the key is missing. Use `.at()` or `.value()` with a clear error instead.
- `rebasePath` resolves into the project folder for any path *containing* `"cues"`, not just the
  cue directory.
- `/use/camera` has no bounds check. An out-of-range ID matches no camera, so the display
  freezes on its last frame.

## Cleanup — open

- `m_gui.init()` is called twice (`:163`, `:165`). It's harmless (`cvglGUI::init` ignores repeat
  calls), but it's a leftover.
- ~~`sendOSCBundle` prints `[DEBUG] Routing to sclang ...` and `[DEBUG] sent bundle?` on every
  `/sclang/` message.~~ Removed 2026-11-15 when the body moved to `cue_app::sendCueOutput`.
- ~~With `scsynth_port` set, output that is neither `/sc/` nor `/sclang/` is silently dropped.~~
  Reported once per address since 2026-11-15. The other destination would be Max or a WFS server
  and is unused today; the proposed config shape is in `docs/osc-routing-plan.md` item 1.
- `processMapping` `const_cast`s a by-value parameter for no reason.
- `main.cpp:30` still takes a config-file path as well as a folder. The launcher uses the file
  form, so this is probably live, not dead compatibility code.

## GUI (`src/ui/cvglGUI.cpp`) — study

Reported from use (2026-10-26), not yet investigated:

- **Data plots are hard to use because of a bug.** The plot display (`ImGui::PlotLines`,
  ~line 757, the `PLOT_HISTORY_SIZE` ring buffer) misbehaves in a way that makes it hard to read
  or work with. Reproduce and describe the symptom first. (Superseded 2026-11-30: the plotter was
  rebuilt on ImPlot, now in the Analysis window; see CHANGELOG.)
- **Alpha in the colour picker behaves strangely.** `ImGui::ColorEdit4` (~line 389, `Float`
  flag): something is off in how the alpha channel is handled — check whether alpha round-trips
  between the picker, the stored value and what reaches the shader/Lua.

## Overlay flashes between cues — fixed 2026-11-21

Reported from use (2026-11-15), at `0f413f2`, with a live camera: on a cue change the overlay
flashes, even when the two cues set the same CV parameters.

**Cause (measured 2026-11-21, `tzara-spaces-falling`, cues that send no CV parameters):** the
overlay went *away* and came back; no old geometry was showing. Analysis produced 35-39 contours
on every frame straight through each switch (cue load 4-43 ms, no frames dropped), and the C++
hid them for 35-100 ms because every cue change counted as stale: `geometryToGL` dropped
results while `isNewCue()`, while CV settings were pending, and for frames captured before
`getCueStartTime()`; `updateGeometryStaleness` hid anything older than the cue start. With that
blanking switched off (a temporary env switch) the gap was gone. About one frame of it was the
staleness flag being computed before `takeNewFrame` swapped in the fresh result, so the first
fresh frame after a switch was drawn as stale.

**Fix:** geometry is stale only when the CV *processor* changed, which is the one setting that
makes old geometry wrong for the new cue (other CV parameters tune the running processor;
`/analysis/resize` and `/camera/flip` are accepted as at most a one-frame glitch). `cvglCV` keeps
a processor generation, bumped by `/use/preprocess` only when the processor actually changes;
`cvglCV::processFrame` reads it before preprocessing and each result carries it as
`AnalysisData::n_processor_changes`; the GL thread treats geometry as stale iff that is not the
current generation (0, a default-constructed result, never matches: the count starts at 1). The
staleness flag is now recomputed after `takeNewFrame` takes the latest result. A generation rather
than a timestamp because settings are applied after the frame's timestamp is taken, so a time test
hides the new processor's first frame. The cue-based checks in `geometryToGL` and
`updateGeometryStaleness` are gone, and with them the per-draw `getCueStartTime()` that took
`m_luaLock` (a cue load could stall the render). When settings apply is unchanged: a cue's `init`
CV settings still reach the processor before the first frame analysed for it.

Follow-ups, fixed the same day:

- **Lua frame ticks** — `CueRunner::frameDataToLua` dropped every frame captured before the cue
  started, so a cue's `update` missed the frames in flight across any switch (also on hot reload,
  SC-reset re-entry and the first cue's release). And the drop did not reach the snapshot the
  timer/MIDI/OSC/key/mouse ticks read, so those still saw the previous cue's analysis. Now the
  same generation rule as the display: a stale frame runs no tick, and a non-frame tick reads empty
  analysis while the snapshot is stale (`CueRunner::processorChanged`, wired by `lua_core` with
  `setProcessorGeneration`; unset in `lua_cli` and the tests). Checked at read time rather than by
  emptying the snapshot when a stale frame arrives, because a switch with no frame in flight would
  leave the old processor's last frame in place until the new one's first.
  **Revisit if it causes trouble:** this is option (a) of two; (b) skips the stale frame tick only
  and leaves non-frame ticks reading the last analysis, stale or not. Chosen on reasoning, not yet
  heard against a show that switches processors mid-cue.
- **Processor read twice** — `cvglCV::processFrame` read the active processor in `preprocess` and again in
  `triggerAnalysis`, so a `/use/preprocess` from another thread (OSC, GUI, a cue's output) between
  the two analysed whatever the new processor had left over: nothing for most (they move their
  threshold out), its last threshold for TextureSynthesis (it clones). The result always carried
  the old generation, so it was discarded, but the analysis ran. Now loaded once and passed to both.
- **Dead Lua API file** — `src/lua/ffi/cvgl_api_definitions.lua` (an `ffi.cdef` sketch that
  nothing loaded, with `analysis:get_num_contours()`-style names that never existed) is deleted,
  with the unreferenced `servers/tests/lua/test_script.lua`; the test fixture and
  `proj/basic-test` cues now call the real methods (`num_contours`, `centroid_x`, ...). The fixture
  had thrown on every frame tick without failing `cvgl_tests`. Not decided: whether `cvgl_tests`
  should fail when a fixture cue throws.

Not an issue: no overlay for 2-3 s after launch. The first cue is held until scsynth answers
`/getBuffers` (2 s timeout, `SuperColliderManager::readyForFirstCueInit`), by design.
