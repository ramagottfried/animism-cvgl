# Keyboard + Mouse as Cue Inputs

Plan for giving cues real access to keyboard and mouse, alongside the existing `"midi"`/`"osc"`/
`"frame"`/`"timer"` sources into `cue.update()`.

**Status: landed 2026-08-08.** All four items below are implemented; see the CHANGELOG entry for the
resulting API. Where the build diverged from the plan, the bullet says so inline (*As built:*). Two
things the plan did not anticipate at all:

- **The window's own shortcuts had to be claimed too**, and eaten exactly as `keyboard_map.lua`'s
  keys are -- otherwise they would fire both the app action and a cue event. They are now all `Cmd`
  chords so the bare letters stay available to cues, and live in one `kAppShortcuts` table that both
  the claim test and the boot print read from.
- **The inspector takes precedence while it wants input** (`cvglGUI::wantsKeyboard/wantsMouse`).
  ImGui installs its own GLFW callbacks and chains to ours, so without a guard, clicking a slider or
  typing a value into a drag field would also fire a cue event.

## Context: why, and why not just use SC

- `MouseX.kr`/`MouseY.kr` already give continuous mouse data to SC for free (`scsynth` polls the OS
  cursor directly, per-control-block, with `lag` since raw polling is jittery). That's fine for
  sclang-side patches but doesn't help mapping logic written in Lua, and it silently breaks for a
  headless/remote `scsynth`.
- Keyboard has no SC-side equivalent to reach for -- there is no free lunch to skip.
- Verdict: keyboard and CV/mocap-scale data justify this on their own (SC has nothing comparable
  for keys; CV data is too large/structured to shuttle through OSC by hand). Mouse rides along
  cheaply on the same infrastructure -- its value is staying in one language for the mapping logic,
  not the size of the data.
- Cost check: keyboard/click events are discrete and human-paced, nowhere near MIDI CC volume,
  which the same `driveCueTick` path already handles fine today. Continuous mouse position is kept
  out of the event path entirely (see below) so its cost is independent of how fast the mouse moves.

## Design

**Mirror the existing MIDI pattern, don't invent a new one.** `LuaShowRunner::processMidiMessage`
(`src/lua/LuaShowRunner.cpp:245`) already does exactly this shape: parse the raw input into a
`MapOSC` (the same address->value bundle real OSC messages use), snapshot `AnalysisData`, call
`driveCueTick(event, data, output, "midi")`. Keyboard and mouse-click become siblings of this.

### 1. Keyboard -- discrete event, press + release

- `LuaShowRunner::processKeyPress` (`LuaShowRunner.cpp:175`) currently only fires on `GLFW_PRESS`
  and only recognizes the 4 reserved actions from `keyboard_map.lua` (`cue`, `cue_next`, `cue_prev`,
  `reload_cue`), returning `false` for anything else -- which is then dropped on the floor.
- Build a `MapOSC` (`/key/code`, `/key/name`, `/key/mods`, `/key/state`) and call
  `driveCueTick(event, data, output, "key")`, same body shape as `processMidiMessage`.
  *As built:* `processKeyPress` kept its signature and does the reserved actions only; the new
  `isReservedKey` answers "claimed?" and the new `keyToLua` does the dispatch, with `onKey` choosing
  between them. Splitting the question from the action is what lets a reserved key be eaten on
  release too, without re-running the action.
- `cvgl_lua_MainProcess::onKey` (`cvgl_lua_MainProcess.cpp:880`) currently only calls into the show
  runner on `GLFW_PRESS`; extend to also forward `GLFW_RELEASE`. Deliberately skip `GLFW_REPEAT` --
  not meaningful trigger data, and forwarding it would be the one way this could turn into a flood.
- **A key is either eaten by the reserved-action map, or reaches the cue -- never both.** This falls
  out of the control flow for free (a reserved key returns before the event-dispatch branch runs),
  and it has to be this way: a reserved key triggers `loadCue()`, tearing down the current cue, so
  forwarding that same press into the cue being replaced wouldn't mean anything.
- To avoid a cue author silently colliding with a reserved key (binding a performance trigger to `r`
  when `keyboard_map.lua` already claims it for `reload_cue`), print the resolved reserved-key table
  once at `loadKeyboardMap` time (`LuaShowRunner.cpp:169`) -- e.g.
  `Keyboard: 5 reserved keys (1-9=cue N, ==cue_next, -=cue_prev, r=reload_cue)`. One line at boot,
  no runtime cost, no per-keystroke spam. Mirrors the existing `synth_controls.lua` manifest
  pattern (`sc.lua` prints in green which SynthDefs it's checking against on every load) -- same
  problem shape, same fix: make the claimed set visible instead of silently swallowing collisions.
  *As built:* two lines, one per claiming layer -- `LuaShowRunner` prints the cue-nav map, and
  `MainProcess` prints the window's chords from `kAppShortcuts`. Neither layer needs to know about
  the other's map, and the window's list is generated from the same table the claim test reads, so
  the printed set cannot drift from the enforced one.

### 2. Mouse position -- poll only, no event

- SC's own answer to "how often do I check the mouse" is "as often as whoever's using it wants, with
  no event dispatch at all" (see Context above) -- reuse that answer here instead of pushing a Lua
  call on every `glfwSetCursorPosCallback` firing (which can exceed 60Hz during a fast drag for no
  reason anything is listening yet).
- Add `Utility_FFI::setMousePosition(x, y)` backed by two `static std::atomic<double>` in
  `src/lua/ffi/Utility_FFI.cpp`, plus two Lua-global functions `mouseX()`/`mouseY()` registered via
  `lua_register` in `Utility_FFI::init` (`Utility_FFI.cpp:6-9`) -- same style already used for
  `printc`, not the heavier `ffi.cdef`/metatype pattern `AnalysisData` uses (`CVAnalysis_FFI`),
  since this is two floats with no struct contract to hand-sync.
- `glfwSetCursorPosCallback` in `cvgl_lua_MainProcess.cpp`, registered at both window-setup sites
  (camera branch ~line 138, headless/dummy branch ~line 145, alongside the existing
  `glfwSetKeyCallback`). The callback only calls `Utility_FFI::setMousePosition` -- no Lua
  invocation, no `LuaShowRunner` involvement, no cost regardless of how often it fires.
- No config flag to gate this behind: capture cost is the same nothing whether or not any cue reads
  it, so there's nothing to enable/disable. "Using" mouse data is just a cue choosing to call
  `mouseX()`/`mouseY()`, at whatever cadence it wants -- every frame, every `"timer"` tick at a rate
  set in config, or opportunistically inside a keyboard/MIDI handler. `"timer"` is already this
  project's equivalent of a Max `metro` for anyone who wants banged-not-polled reads.

### 3. Mouse clicks -- discrete event, mirrors keyboard

- New `LuaShowRunner::mouseToLua(button, action, mods, nx, ny, px, py)`, structurally identical to
  `processMidiMessage`: build a `MapOSC` (`/mouse/button`, `/mouse/state`, `/mouse/x`, `/mouse/y`),
  call `driveCueTick(event, data, output, "mouse")`.
- `glfwSetMouseButtonCallback` in `cvgl_lua_MainProcess.cpp` -> new `onMouseButton` (mirrors `onKey`)
  -> `m_show_runner->mouseToLua(...)`.

### 4. Docs

- `ARCHITECTURE.md`'s source list (`"frame"`/`"midi"`/`"osc"`/`"timer"`) gains `"key"` and
  `"mouse"`; document the `/key/*`, `/mouse/*` address shapes and the `mouseX()`/`mouseY()` getters.

## Files touched

- `include/LuaShowRunner.h`, `src/lua/LuaShowRunner.cpp` -- extended `processKeyPress`, new
  `mouseToLua`, boot-time reserved-key print.
- `servers/lua_core/cvgl_lua_MainProcess.cpp` / `.hpp` -- cursor-pos + mouse-button GLFW callbacks,
  `onKey` forwards `GLFW_RELEASE`, new `onMouseButton`.
- `src/lua/ffi/Utility_FFI.cpp` / `.h` -- `setMousePosition`, `mouseX()`/`mouseY()` Lua globals.
- `ARCHITECTURE.md` -- source list + event/address documentation.
- `KeyboardParser` is unchanged -- the 4 reserved actions keep working exactly as they do today.

## Rejected / considered and dropped

- **Standalone Lua+SC console, decoupled from the cue system.** Considered early on as a way to
  prototype without the CV pipeline running. Dropped once it turned out `lua_core` already has a
  "Headless/Dummy Mode" (`cvgl_lua_MainProcess.cpp:142-147`) -- with zero cameras configured it
  still creates a window and wires the keyboard callback, just skips CV. Pointing `lua_core` at a
  camera-less `proj/` dir already gives the real `LuaShowRunner`/cue lifecycle for testing, so a
  second parallel event system would have duplicated what this plan adds to the real one instead.
- **Per-keystroke runtime warning for reserved-key collisions.** Would fire every time a reserved
  key is pressed -- noisy. Replaced with the one-time boot print (see above).
- **Continuous mouse-move as a dispatched event (`"mouse"` source firing on every movement).**
  Would work cost-wise (comparable to MIDI CC volume, which the dispatch path already handles), but
  poll already covers continuous data for free and keeps one mental model (event = discrete,
  poll = continuous) instead of two ways to get the same data.
