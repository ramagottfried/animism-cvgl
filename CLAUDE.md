# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

`animism-cvgl` (aka `cvgl`) is a C++20 real-time computer-vision-driven visual/audio performance
engine. A camera (webcam, DeckLink capture card, or video file) feeds frames into an OpenCV
analysis pipeline; the resulting geometry/analysis data drives an OpenGL scene and is exposed to
a LuaJIT scripting layer that runs "cues" (show scenes). Cues send OSC control messages out to
SuperCollider for audio synthesis and can receive OSC/MIDI/keyboard input live.

## Build

CMake + Ninja/Make, requires `glfw3`, `OpenGL`, `OpenCV`, `Eigen3`, `luajit` (via pkg-config,
typically Homebrew on macOS), `RtMidi` and `efsw` (fetched/vendored), and ImGui (fetched).

```bash
cmake -B build          # first time / after adding new source files (GLOB_RECURSE needs a re-run)
cmake --build build -j  # incremental build (VS Code task: "Build Active")
```

Debug/Release side-by-side builds:
```bash
mkdir -p build-debug && cd build-debug && cmake -DCMAKE_BUILD_TYPE=Debug .. && cmake --build . --target lua_core -j
mkdir -p build-release && cd build-release && cmake -DCMAKE_BUILD_TYPE=Release .. && cmake --build . --target lua_core -j
```

Key CMake targets:
- `lua_core` — the actual product: the Lua-driven server (`servers/lua_core/`). This is what gets built/run day to day.
- `cvgl_tests` — the test binary (`servers/tests/test_main.cpp`), statically linked against `libcvgl`.
- `midi_probe`, `camera_probe` — hardware discovery CLI tools (see below).
- `cvgl`, `zhdk`, `basic_app` — legacy hardcoded (non-Lua) servers, gated behind `-DBUILD_LEGACY_APPS=ON` (off by default). Treat as reference/archive, not active development targets.

Build options: `-DWITH_BLACKMAGIC=ON/OFF` (DeckLink SDK support, on by default, forced off on macOS... actually forced off only for CUDA; Blackmagic SDK path is expected at `../Blackmagic DeckLink SDK 12.4` relative to the repo), `-DWITH_CUDA=ON/OFF` (off on macOS).

Shaders in `src/shaders/` are embedded into a generated `include/EmbeddedShaders.h` via
`scripts/generate_embedded_shaders.sh`, run automatically as a CMake custom command whenever a
shader file changes — no manual step needed, but if you add a *new* shader file, re-run `cmake -B build` so the glob picks it up.

New `.cpp` files under `src/` are picked up by `GLOB_RECURSE` but CMake must be re-run
(`cmake -B build`) to detect them; new CV processors additionally need an explicit
`list(APPEND CORE_SOURCES ...)` entry in `CMakeLists.txt` (see the block listing
`src/cv/processors/*.cpp`).

## Running

```bash
./launch_animism.sh [project-name]   # defaults to "sc-dev"; finds build/lua_core (or build/Release, etc.)
                                       # and proj/<project-name>/config.json (or a *_config.json), then execs it
```
Or run the binary directly with an explicit config: `./build/lua_core path/to/config.json`.

Hardware discovery (device IDs/names change across machines/reboots — always re-probe rather than guessing):
```bash
./build/midi_probe     # lists MIDI input device names -> copy exact string into config.json "ui.midi"
./build/camera_probe   # lists camera indices/resolutions -> use numeric index in config.json "cameras[].id"
```

## Tests

Single test binary, not a test framework — `servers/tests/test_main.cpp` is a `main()` that calls a
fixed list of `test_*()` functions and ANDs their bool results together. There's no filter flag for
running a single test; to run one in isolation, comment out the others in the `all_tests_passed &= ...`
list at the bottom of `main()`, or invoke the function from a scratch `main` locally.

```bash
cmake --build build --target cvgl_tests -j
cd build && ./cvgl_tests     # must run from build/ so relative paths (test_config.json, fixtures/, lua-lib/) resolve
```
The test binary depends on `test_config.json`, `fixtures/`, `servers/tests/lua/`, and `lua-lib/`
being copied next to it — CMake `POST_BUILD` steps handle this automatically on every build.

`test_cv_camera_atomics` / `test_video_player_atomics` are hardware/local-file dependent and are
commented out of the default run in `main()`; the video test also has a hardcoded local file path
that needs editing to use.

Two other suites are standalone and are **not** run by `cvgl_tests`:

```bash
luajit servers/tests/lua/test_sequencer.lua   # lib.Sequencer
luajit servers/tests/lua/test_sc_env.lua      # lib.sc envelopes + buffer pooling (stubs `sc`)
./tests/sc/run.sh                             # headless sclang; boots a real scsynth per file
```

`tests/sc/` measures server-side assumptions (buffer semantics, `IndexInBetween` scan range, whether
`/b_setn` tears) so claims about SuperCollider rest on measurement rather than reasoning. It has
**three** outcomes, not two: `HAZARD` asserts a defect live in *our* code is still present — read
those as red — and a hazard that stops holding becomes a `FAIL`. Once a fix lands, its assertions
move to `~ok` and are reworded as the constraint the fix exists for; SuperCollider behaving as
specified is never a hazard, however inconvenient. The suite is currently green, so any `HAZARD` is
news. See `tests/sc/README.md`.

## Code style

- `.clang-format`: Allman braces, 2-space indent, 100 column limit, LLVM base style. Run
  `clang-format` before committing C++ changes if you have it available.

## Commit messages

Keep them short — a conventional-commit subject line plus at most a few lines of body. Rationale,
migration notes, and before/after examples belong in `CHANGELOG.md` (or the relevant doc),
not in `git log`; the commit should point at them rather than repeat them.

Do not add `Co-Authored-By:` trailers.

## Architecture

Read `ARCHITECTURE.md` for the full picture (component responsibilities, threading model, data
flow diagrams for parameter discovery / rendering / OSC dispatch, and the cue system). Summary of
what matters most when making changes:

### Layering
- **`libcvgl`** (built from all of `src/`) is the reusable engine core — rendering, CV, Lua/FFI
  bridge, SuperCollider management, MIDI/OSC/keyboard input, camera drivers.
- **`servers/lua_core/`** is the one actively-developed application: owns the window/main loop
  (`cvgl_lua_MainProcess`) and wires config → cameras → `LuaShowRunner`.
- **`servers/{animism,zhdk,basic}/`** are legacy hardcoded C++ show implementations (pre-Lua
  architecture), excluded from the default build. Useful only as historical reference for how a
  show used to be wired directly in C++ instead of via cues.
- **`proj/<name>/`** directories are show configurations — not source code. Each has a
  `config.json`, `set-cue-order.lua`, and cue `.lua` files. This is where day-to-day show-building
  happens, as opposed to engine (`src/`/`include/`) changes.

### Core objects (see `ARCHITECTURE.md` §1-2 for full detail)
- `LuaShowRunner` — the engine: drives the cue lifecycle (`driveCueTick`), hot-reloads cue files
  via `efsw` filesystem watching, and routes MIDI/OSC/keyboard/timer events into the currently
  loaded cue's `update()`.
- `cvglScene` — owns all `Drawable`s, `ShaderSpec`s, and shader programs; single source of truth
  for renderable world state.
- `cvglRenderer` — stateless: iterates drawables and delegates all shader-specific uniform setup
  to the object's `ShaderSpec`. Never gains shader-specific knowledge itself.
- `ShaderSpec` hierarchy (`include/StandardShaderSpecs.hpp`) — one "expert" class per shader
  program, owning its uniform names/types and advertising OSC-controllable parameters via
  `getParameterDefs()`. Adding a new shader = adding a new `ShaderSpec` subclass + registering it
  in `cvglScene::defineShaderSpecs` + registering a `Drawable` in `cvglScene::init` — nothing else
  needs to change (`MainProcess`/`Renderer`/OSC dispatch auto-discover it).
- `SuperColliderManager` — owns SC node/buffer ID pools. Reclamation is driven by `/n_end` from
  scsynth (`processInputBundle` → `onNodeEnd`), so a synth with `doneAction: 2` releases its ID and
  linked buffers when it ends. The "Janitor" (`runJanitor`, once per frame) is only a fallback for
  a *lost* `/n_end`: past `expectedDuration` + a 500ms safety margin it runs the same local cleanup.
  It does **not** send `/n_free` — nothing server-side is killed, so it can't rescue an actually
  stuck synth, only stop the client leaking IDs and buffer reservations. The `durationMs` passed to
  `nextID` therefore just sets that fallback deadline. Exposed to Lua via FFI (`sc:nextID()`,
  `sc:poolBufferFor()`, etc.). For a node that will never exist server-side — a spawn abandoned
  because its buffers could not be resolved — no `/n_end` is ever coming, so `sc:releaseNode(id)`
  runs the same cleanup by hand. Persistent nodes need it most: they are not Janitor-tracked, so
  nothing else would ever reclaim them.
  Two buffer allocators, and they are not interchangeable: `poolBufferFor(node, argName)` hands out
  a **pre-allocated** pool slot owned by that `(node, synth arg)` pair for the node's lifetime, so
  updates rewrite it in place and it is released on `/n_end`. This is the one cue code uses.
  `allocBuffer(node)` allocates a fresh bufnum and requires the caller to send `/b_alloc`, which is
  asynchronous — only for buffers larger than a pool slot (128 frames). The pool is unusable until
  scsynth reports `/envBufMap`; it says so once, in colour, and reports `pool ready: N slots mapped`
  when the map completes.
- `IControllable` / `ParameterDef` — the pattern subsystems (`cvglScene`, `cvglCV`) implement to
  self-advertise their OSC-controllable parameters at startup, collected into one
  `unordered_map<address, setter>` for O(1) OSC dispatch.

### CV threading model (see `ARCHITECTURE.md` §3)
CV analysis runs off the camera/main thread on a `ThreadPool` to hit 1080p@60fps. Three locks:
`m_cv_lock` (try_to_lock gatekeeper — only one camera's frame processed at a time, others
dropped), `m_frame_lock` (front/back buffer swap for tear-free display), `m_analysis_lock`
(protects `AnalysisData` when a worker thread's result comes back). Buffers are `std::move`d into
the worker (zero-copy) except in `ProcessorDifference`, which needs the previous frame's data and
so explicitly `clone()`s — don't "optimize" that clone away without understanding why it's there.

CV processors (`src/cv/processors/`, `ICVProcessor` base) are the pluggable analysis strategies
(`ProcessorBasic`, `ProcessorCanny`, `ProcessorDifference`, `ProcessorDenseFlow`,
`ProcessorGraphSeg`, `ProcessorSEEDS`, `ProcessorTextureEnergy`, `ProcessorTextureSynthesis`).
`ProcessorTextureSynthesis` runs a MobileNetV3 ONNX model (`models/mobilenet_v3_features.onnx`,
exported via `scripts/export_mobilenet.py`) for texture/channel-based segmentation.

### C++ ↔ Lua FFI bridge (`src/lua/ffi/`)
LuaJIT FFI, not a binding-generator: each `*_FFI.cpp`/`.h` pair (`CVAnalysis_FFI`, `MapOSC_FFI`,
`SuperColliderManager_FFI`, `Utility_FFI`) hand-declares a C struct layout via `ffi.cdef` and
attaches an `ffi.metatype` with OO-style methods on the Lua side
(`src/lua/ffi/cvgl_api_definitions.lua` shows the pattern for `AnalysisData`). When changing a C++
struct that's exposed this way, the Lua-side `ffi.cdef` layout must be updated to match by hand —
there's no code generation keeping them in sync.

### Cue system (see `ARCHITECTURE.md` §6-7)
Cues are plain Lua tables with `init(outputBundle, stateBundle, pieceTime)` and
`update(event, analysis, output, state, cueTime, pieceTime, source)` functions, hot-reloaded on
file change. `source` tells you why `update` fired (`"frame"` ~60fps visual updates, `"midi"`,
`"osc"`, `"timer"` for precise musical timing independent of frame rate). `cueTime` resets per-cue,
`pieceTime` is monotonic since app start. `set-cue-order.lua` in a project dir lists cue names by
index and is itself hot-reloadable. The old `engine/`/`cues/` folders under `lua-lib/` are
deprecated — the cue manager is embedded in C++ now (`LuaShowRunner`), and cues live in `proj/`.

Shared Lua utilities live in `lua-lib/lib/` (easing, vector, random, `Sequencer.lua` for
time-based event sequences, `sc.lua` for SuperCollider helpers, etc.); input device mappings live
in `lua-lib/keyboard/` and `lua-lib/midi/`. Runnable, engine-free usage examples are in
`lua-lib/lib/examples/`, and `CHANGELOG.md` records API changes to these modules — check it
before relying on a signature, since several have changed in breaking ways.

Two `Sequencer` conventions: event keys beginning with `_` are metadata (`_dur`, `_ease`) and
everything else is your payload; and a `Sequencer` is data while a `Cursor` (`seq:cursor{...}`) is
a playhead over it, so one sequence can feed several readers independently.

### SuperCollider integration

**Where the `.scd` files live.** The reusable library is *outside this repo*, at
`~/Documents/SuperCollider/`:

- `lib/SeqLib.scd` — the sequencing UGen library (see below)
- `lib/ServerFramework.scd` — generic server plumbing: server creation, the envelope buffer pool
  (`makeEnvBufPool`), sample loading, CmdPeriod
- `lib/PanLib.scd`, `lib/SampleManager/`
- `synths/` — `granubuf.scd`, `sineSlider.scd`, `bufPlayer.scd`, `reverb.scd`

`proj/sc-dev/` holds only the project-specific parts: `start_sc_server.scd` (boot script — sets
ports/buses/sample path, loads the library and synths), `perc_envs.scd`, `synth-test.scd`,
`quick_cmds.scd`. `proj/sc-dev/backup/` is an old monolithic snapshot (`SeqSynths.scd`,
`SeqLib.scd`) kept as reference — **not** the live code.

**Gotcha: `osc.send_port` must match `NetAddr.langPort`, which moves.** sclang takes the next free
port from 57120, so a second instance (the VS Code extension alongside the IDE, say) lands on 57121,
a third on 57122. `config.json` hardcodes one number, so with several instances running the app can
be talking to a *different* sclang than the one you are typing into -- `/getBuffers` goes
unanswered, the envelope buffer pool never maps, and there is no sound. The boot script prints the
real value ("Ready -- sclang port: N"); check it against `osc.send_port`, and quit stray instances.

These are edited/executed in SuperCollider (`sclang`) by hand, not compiled by CMake, and the
server is **started manually**. The app therefore has to tolerate either boot order; it does, and
prints `Envelope buffer pool ready: N slots mapped` once the handshake completes.

**Sequencing happens in two places, deliberately.** `SeqLib` runs phrases on the server at sample
rate: `makePhasorDriver` produces a normalized 0–1 phase from `Phasor.ar`/`Sweep.ar`, and each
parameter is a breakpoint envelope read via `IndexInBetween.ar(xBuf, phase)` → `IndexL.ar(yBuf, i)`
(`granubuf` runs ten off one phase). So Lua ships a whole *phrase* as buffers in one `s_new` and the
server owns micro-timing; Lua owns macro-shape and event dispatch, updating offsets from CV
analysis at frame rate. Client-side latency scheduling (OSC timetags) is deliberately not used —
the material is video-synced, so nothing is known ahead of time. See `docs/sc-sequencing-plan.md`.

`SeqLib` also ships an unused demand-rate engine (`makeDriver`/`makeParam`, `TDuty`/`Dbufrd`); no
synth references it, and the decision was to generate variation in Lua instead.
Cue-side Lua sends OSC `s_new`/`n_set`/buffer messages shaped to match whatever SynthDefs are
currently loaded there, so changes to a `.scd` SynthDef's arguments must stay in sync with the Lua
cue code that triggers it.

Send those messages through `lib.sc` rather than by hand: `sc_lib.spawn(output, { def = "...",
args = {...} })` handles node IDs, Janitor registration, ordered OSC address prefixes, and pooled
buffers for table-valued args. Hand-written `/sc/NN/s_new` and `/b_setn` bypass the buffer pool and
its async-alloc protection. The SynthDef key is `def`, not `name`. Bind the module as `sc_lib` —
the global `sc` is the C++/FFI manager the module itself calls into, so shadowing it breaks things.

**Voices go in the voice group, never group 1.** `spawn` defaults `group_id` to `sc:voiceGroup()`
(`config.json` `osc.voice_group`, default 1500), a group the app owns exclusively at the head of
group 1. Group 1 is shared with the boot script's persistent fx synths, and `reset()` clears the
app's group at *startup* — pointed at group 1 (as it was) that deleted the reverb on every launch,
showing up as silence one launch after the quit that appeared to cause it. The boot script creates
the group after its own `m.freeAll` and sends `/sc/reset` **last**; sending it first resyncs the app
against a server that is about to be wiped. Measured in `tests/sc/test_group_topology.scd`.

The group is also freed on a clean quit, so persistent voices (a `granubuf` with `loop = 1` has no
`doneAction`) don't outlive the app. A missing group is repaired only at startup; if it disappears
mid-session (a hand-run `m.freeAll` in `quick_cmds.scd` is the way that happens) every spawn fails
and the app says so in red rather than re-creating it — that state means something removed the
group and wants looking at. Nothing frees the previous cue's voices on a **cue change** —
deliberate, so a transition can overlap, but worth knowing when a cue seems to keep sounding.

`spawn_persistent` / `set_persistent` / `kill` resolve a string key through `sc:persistentID(key,
false)`, which answers `{-1, false}` for an unknown key — it is the **id** that says "not found",
not the second return, which is `false` either way. A cue whose `update` spawns on note-on and
updates on sustain will legitimately hit unknown keys after a cue change, since it never saw the
note-on for contours already being tracked; `lib.sc` reports those once per key rather than per
frame, and sends nothing.

**Breakpoint envelopes must go through `sc_lib.env`**, never as hand-written `fooTimeBuf` /
`fooValBuf` pairs:

```lua
args = { freqEnv = sc_lib.env{ x = {0.0, 0.5}, y = {12500, 100} } }  -- expands to freqTimeBuf/ValBuf
```

Two reasons, both measured (`tests/sc/`, analysis in `docs/sc-sequencing-plan.md`). `IndexInBetween`
sizes its scan from a buffer's *allocated* length (128 frames), not from how many values `/b_setn`
wrote, so an x table that stops short of phase 1.0 reads whatever the slot held before — silently
playing the previous occupant's envelope. And x/y must reach the server in one bundle or a swap can
be read as new-x-against-old-y. `env` appends the terminator on expansion (not construction, so
manipulating `x` can't invalidate it) and emits both halves together. `x`/`y` are plain
`lib.vector`-metatabled arrays, so `e.y = e.y * 0.8` works; only `:expand`, `:resample(n, ease)` and
`:reverse()` exist beyond that — anything richer belongs in `lib.Sequencer`.

All buffer writes funnel through `M.resolve_args(output, node_id, args)`. Add new spawn/set paths
there rather than pooling buffers directly, or termination and ownership get bypassed.

