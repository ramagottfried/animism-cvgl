# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

`animism-cvgl` (aka `cvgl`) is a C++20 real-time computer-vision-driven visual/audio performance
engine. A camera (webcam, DeckLink capture card, or video file) feeds frames into an OpenCV
analysis pipeline; the resulting geometry/analysis data drives an OpenGL scene and is exposed to
a LuaJIT scripting layer that runs "cues" (show scenes). Cues send OSC control messages out to
SuperCollider for audio synthesis and can receive OSC/MIDI/keyboard input live.

## Git

The active branch is `master`, not `main` — despite `main` being the GitHub default branch and
what tools generally assume. `origin/main` is drastically out of date relative to local `master`
(stale by years' worth of work as of 2026-08); the two have not yet been reconciled, so **do not
push or merge `master` into `main` without asking** — this needs a deliberate decision on how to
reconcile them, not an automatic push. A worktree created with the default `fresh` `baseRef`
branches from `origin/<default-branch>` (i.e. `origin/main`), which silently lands you on that
stale tree for this repo — after `EnterWorktree`, check `git log --oneline -3` looks like current
`master`, and if not, `git reset --hard master` before doing anything else.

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
luajit servers/tests/lua/test_cue_args.lua    # cue args vs proj/*/synth_controls.lua (static)
./tests/sc/run.sh                             # headless sclang; boots a real scsynth per file
```

`test_cue_args.lua` reads the cue *source*, so unlike the runtime check in `lib.sc` it also sees
code that has not run — a block behind `if nil and ...`, say. Literal tables only: a dynamically
built `args`, or a `def` in a variable, is skipped silently. Any mismatch fails; there is no allowlist,
because an argument the server discards is a bug whether or not the block it sits in currently runs.
It also reports an advisory `unset` count for phrase params a spawn leaves reading the null buffer —
advisory, not a failure, because a param can legitimately be driven later by `/n_set`, which a source
scan cannot see.

`tests/sc/` measures server-side assumptions (buffer semantics, `IndexInBetween` scan range, whether
`/b_setn` tears) so claims about SuperCollider rest on measurement rather than reasoning. It has
**three** outcomes, not two: `HAZARD` asserts a defect live in *our* code is still present — read
those as red — and a hazard that stops holding becomes a `FAIL`. Once a fix lands, its assertions
move to `~ok` and are reworded as the constraint the fix exists for; SuperCollider behaving as
specified is never a hazard, however inconvenient. The suite is currently green, so any `HAZARD` is
news. See `tests/sc/README.md`.

### Do not collapse per-instrument choices into one global

**The most common way to get this project's SC layer wrong is to "simplify" N independent
configurations into one shared default.** It looks like good factoring and it is the opposite:
this is a performance system where instruments deliberately differ, and a single global quietly
removes the axis the design exists to provide. It has been introduced and reverted twice in the
panning work alone — first a project-wide `~panWrapper` that fixed one panning *method* for
every synth, then `~nOuts` standing in for what is really *several* speaker arrays.

The shape to keep:

- **A SynthDef names its own panning method** (`~panLib.vbap(...)` vs `~panLib.linear(...)`).
  There is no dispatcher and no wrapper. One voice can be VBAP'd across the house ring while
  another plays a stereo pair.
- **A SynthDef names its own speaker array** — `~speakers[\main]`, `~speakers[\house]`,
  `~speakers[\subs]` — passed explicitly as an argument. Arrays differ in channel count, layout
  and channel order (subs are not the mains), so there is no single "the" output width.
  `~nOuts` is only the main array's width; it is not a global answer to "how many channels".
- **The boot script owns the venue, not the artistic choice.** `~speakers` describes the room;
  which array and which method a piece uses lives with the piece.

Before adding any global that a second call site might want to differ on, ask whether it is a
*venue* fact (fine, name it in `~speakers`) or an *instrument* choice (must stay at the call
site). When in doubt, pass it as an argument — an explicit argument at four call sites is
cheaper than an abstraction that has to be torn out.

### sclang traps that silently produce wrong results

sclang is not Python and does not fail like Python. Every one of these was hit for real
while building the panning work, and most of them cost a full test cycle each because they
produce a *plausible wrong answer* or *no output at all* rather than an error.

- **There is NO operator precedence. Binary operators evaluate strictly left to right.**
  `a < b * 0.1` parses as `(a < b) * 0.1` → `true * 0.1` → "Message '*' not understood".
  Parenthesize every arithmetic sub-expression inside a comparison: `a < (b * 0.1)`.
  Likewise `1 + 2 * 3` is `9`. This is the single most dangerous difference from other
  languages, because in a boolean context it often still *runs*.
- **`var` must precede every other statement in its scope, and `( ... )` is grouping, not
  scope.** Only `{ }` opens a scope. A file-level `( var x = 1; ... )` after any statement
  makes sclang discard the **whole file silently** — no error, no output, exit 0. Inside a
  routine, use `{ var x; ... }.value` for a local block, never `( ... )`.
- **Adjacent string literals do not concatenate.** `"a" "b"` is a syntax error; use `++`.
  And `.format` binds to the nearest literal, so parenthesize: `("a" ++ "b").format(x)`.
- **`\%` in a format string is an escaped literal `%`, not a backslash plus a substitution.**
  Writing `"~sends[\\%] is % wide".format(name, chans)` silently drops one substitution and
  **shifts every argument after it by one**, so the message names the wrong values and still
  reads plausibly. To print a Symbol as `\name`, glue the backslash to the *value*:
  `"~sends[%] is % wide".format("\\" ++ name, chans)`.
- **An exception caught deep inside an argument can discard the pending call.** With
  `~ok.(name, tryHelper.({ thing.that.throws }).contains("x"))`, sclang evaluates the
  condition correctly, `try` catches correctly — and then **`~ok` is never called at all**.
  Nothing prints and nothing fails; a test suite just gets shorter. Measured: it happens once
  the throw is two Event-dispatch frames deep, not at one, which is why it hides until a
  library grows a level. **Sequence, never nest:** assign the try's result to a variable, then
  assert on the variable. `tests/sc/lib/harness.scd`'s `~report` takes an expected assertion
  count to catch a recurrence — pass it in any file that asserts on thrown errors.
- **Integer vs Float matters for iteration.** `(n / 10)` yields a Float, and `Float:do`
  does not exist — the routine dies mid-way with no useful message. Use `.asInteger`.
- **`Object:functionPerformList` is why Event-of-functions libraries work.** Calling
  `~lib.thing` on an Event runs a stored Function with the Event as first arg (`self`), but
  returns a stored non-Function as-is. So `~panLib.methods[key]` (indexing) and
  `~panLib.method(...)` (calling) behave differently on purpose — index with `[]` when you
  want the value, not a call.
- **`.key` on an Event only reaches the key if no real method has that name** — a method
  always wins. `~speakers.pair` returns `[~speakers, nil]` because `Object:pair` exists, and
  the failure surfaces later and elsewhere as `Primitive '_BasicAt' failed`. Same trap as
  `Event:stop` shadowing `~synthWatcher.stop`. **Read data out of an Event with `[\key]`**;
  reserve `.name` for Event-of-functions dispatch, where the call is the point.
  The flip side: dispatch libraries (`~panLib`, `~seqLib`, `~serverFramework`) can only *have*
  methods whose names are not already methods — `~panLib.value` or `~panLib.sum` would never
  reach the stored function. Check a candidate name before using it:
  `().respondsTo(\yourName)` — true means it is shadowed and unusable via dot access.
  Measured as taken: `order`, `pair`, `size`, `sum`, `value`, `play`, `stop`, `next`, `free`,
  `keys`, `at`. Free: `encode`, `decode`, `matrix`, `kernel`, and every current `~panLib`
  method. **`order` matters for the ambisonics work** — HOA order must be `cfg[\order]`, never
  `cfg.order`.
- **A file argument to `sclang` runs and exits; piping to stdin does not.** `echo ... |
  sclang` closes stdin immediately and sclang quits before the class library is even
  compiled ("Exiting sclang (ctrl-D)"), printing nothing. Use `sclang file.scd < /dev/null`
  as `tests/sc/run.sh` does, or a fifo like `sclang-run.sh`. There is **no `-e` flag** —
  `sclang -e '...'` is "unrecognised option". Everything goes through a file.
- **A `~` name inside a STRING is not a reference.** Auditing which globals a file needs by
  grepping for `~foo` over-reports badly: `ServerFramework.scd`'s help banner contains the
  literal text `"does the device have ~nOuts outs?"`, which made `~nOuts` look like a library
  dependency when nothing outside the boot script reads it. Strip `//`, `/* */` **and
  double-quoted strings** before believing such a scan.
- **A non-local return (`^`) inside a Function stored in an Event is not a tool to reach for.**
  These libraries are Events of Functions; `^` there does not mean "return from this method".
  Assign to a variable and let the last expression be the result. Hit twice in one session.
- **`.wait` only exists inside a Routine.** A REPL-facing helper that needs to wait (ramp a
  gain, then free a node) must wrap its body in `fork`, which also means it returns a Routine
  rather than the thing it made — `~switchDecoder` parks its result in `~decoderNodes`.
- **`0.exit` is the only reliable way to end a headless run**, and it must be reached — an
  exception inside a `fork` kills the routine silently and the process then hangs until the
  harness timeout, which looks identical to a crash.
- **A trailing decimal point is not a valid sclang float.** `0.` is legal in Python and C and
  makes sclang reject the *entire file* with `syntax error, unexpected ','` pointing at a line
  that looks fine. It matters because generators produce it: numpy's
  `format_float_positional(0.0)` is `"0."` unless told `trim='0'`, and a decoder matrix for a
  symmetric array is full of exact zeros. Anything writing `.scd` from another language needs
  a test that no emitted number ends in `.` — `python/tests/test_export.py` has one.
- **In `ServerFramework.scd`, settings are resolved at CALL time, and that is load-bearing.**
  Every `~` helper there is a Function for this reason. Writing `~venueDir = ~venueDir ??
  { ~libPath +/+ "../venue" }` at file scope instead evaluates against a `~libPath` that is
  still nil in any context loading the framework directly — `tests/sc/test_sends.scd` does
  exactly that — and takes the whole file down. If a default depends on another setting, wrap
  it: `~venuePath = { ~venueDir ?? { ~libPath +/+ "../venue" } }`.

### Making the SC loop faster

SC development is slow here mostly because the default loop is "edit, boot a server, wait,
read a wall of text". Most of that is avoidable. In rough order of payoff:

- **Syntax-check without booting anything.** `File.readAllString(path).compile` returns nil for
  a file sclang would otherwise discard *silently*, and it takes ~2 s for the whole library.
  Measured on what it does and does not catch:

  | catches | misses |
  |---|---|
  | `var` after a statement (the silent-discard trap) | nested `/* /* */` — compiles the truncated remainder |
  | unbalanced parens | undefined `~globals` (runtime, not parse) |
  | a trailing decimal point (`0.` — see below) | anything semantic |
  | **undefined classes**, i.e. a missing quark path | |

  That last one is worth the trick on its own: a missing `-l config.yaml` shows up in seconds
  as `REJECTED` rather than as a confusing failure inside a booted test.
- **Most of PanLib needs no server at all.** `positionsOf`, `dimOf`, `chansOf`, `nHarm`,
  `directionsOf`, `decodeMatrix`, `loadMatrix` and every error path are pure language. A probe
  that loads `PanLib.scd` and prints is a ~3 s round trip; only *audio* placement needs
  `s.waitForBoot`. Split probes accordingly rather than booting to check an error message.
- **Write a scratch probe before editing the suite.** `tests/sc/probe_*.scd` are deliberately
  not `test_*` so `run.sh` skips them. Measuring first, then writing the assertion with the
  number already in hand, is faster than iterating a test that boots each time.
- **Always run a probe under a timeout**: `perl -e 'alarm 120; exec @ARGV' sclang ...`. macOS
  has no `timeout`, and a `fork` that dies takes the process with it into a hang that looks
  exactly like a slow boot.
- **A stray `scsynth`/`sclang` from a killed run poisons the next one.** Symptom seen: every
  suite reports `0 failed` and `run.sh` still exits 1, or a file hangs far past its own
  timeout. `pgrep -l sclang scsynth` before believing an intermittent failure; an
  individually-passing file that fails in the batch is almost always this, not the file.
- **`~report`'s expected count is a real assertion.** Getting it wrong reads as a failure of
  the suite. Run once, take the printed count, then set it — do not try to count by eye.
- **The harness `~eq` is numeric** (it subtracts and takes a tolerance), so comparing Symbols
  with it fails while printing two identical-looking values. Use `~ok.(name, a == b, ...)`.

### Measuring the server without fooling yourself

Hard-won on the VBAP work, where a wrong measurement produced a confident, committed, and
completely wrong "this UGen is broken" — twice. Every one of these is cheap; skipping them cost
most of a session.

- **Validate the instrument in the same run, through the same code path, before trusting one
  number it produces.** Not once, in another file, against a different signal. One probe here
  used `RunningMax` and reported `0.0` for a plain `SinOsc`; another read the right values for a
  constant `DC` array and zeros for everything real. Start the file with a known-answer
  assertion — that is what section 0 of `test_vbap.scd` and `test_pan_methods.scd` is for.
- **A dead scsynth does not stop the readings.** An `OSCFunc` holds its last value, so after the
  server exits the numbers keep arriving and keep looking plausible. A whole "A vs B" comparison
  got written up here from a B block that never ran. Assert `s.serverRunning` beside each
  reading, and give each variant its own sclang process — `run.sh` already does that per file,
  which is why VBAP lives in its own `test_vbap.scd`.
- **Comparing two renders? The source must be deterministic.** Each render is its own synth,
  so `PinkNoise`/`WhiteNoise` is a different realisation every call and an A/B comparison
  measures its variance rather than the thing under test. A pink-noise RMS over 0.25 s swings
  ~18% here — enough to "prove" a filter does something when it is provably unity. Use a fixed
  oscillator or `DC`, and pick a frequency where the effect actually lives.
- **Prefer a measurement with fewer moving parts.** `RecordBuf` on the graph's own output needs
  no buses, no `In.ar`, no node order; reading output buses got the answer wrong here more than
  once. Getting `A2K`/`SendReply`/`Amplitude` right is a second thing that can be broken.
- **When a source-reading and a measurement disagree, neither wins by default.** A real
  10-vs-6 buffer-layout bug was found in sc3-plugins, and then used to explain a silence it did
  not cause. The test that should have settled it — the minimal one-set case — failed and was
  filed as an "unexplained residual" instead of as the disconfirmation it was.
- **Weigh the prior.** "A widely used feature has been broken for seven years" should raise
  suspicion of the harness long before it becomes a conclusion. Reproduce interactively in the
  IDE before writing any claim of that shape into a doc.
- **Node order decides what a meter sees, and this server's default group is not group 1.**
  The boot script's server takes `clientID` 1, so its default group is `67108865`, which sits
  *before* group 1 in the node tree — and voices live in group `~voiceGroupID` (1500) *inside*
  group 1. A meter added with `Synth.tail(nil, ...)` therefore runs **before** every voice and
  reads a cleared bus: silence that looks exactly like broken audio. Add meters with
  `Synth(name, [], 1, \addToTail)`. Confirm with `m.queryAllNodes(true)` when a reading is
  suspiciously zero.

## Code style

- `.clang-format`: Allman braces, 2-space indent, 100 column limit, LLVM base style. Run
  `clang-format` before committing C++ changes if you have it available.

## Documentation

**Updating the docs is part of the change, not a follow-up.** A behavior change lands with its
documentation or it is not done. Which files depends on what changed:

- `CHANGELOG.md` — project-wide, not Lua-only. Anything Lua-facing (`lua-lib/lib/` signatures, cue
  `update` sources, engine globals), and equally anything that changes how the app runs or how you
  run it: shutdown and startup behavior, config keys, build targets, the launch script, tooling.
  This is where rationale and before/after examples go (the commit message points at it).
- `ARCHITECTURE.md` — engine behavior, threading, dispatch, the cue contract. Check the component
  summaries in §2 as well as the section you edited; they go stale quietly.
- `CLAUDE.md` — only when the *summary* here is now wrong or incomplete, not for every detail.
- `docs/*-plan.md` — mark the status when a plan lands, and note where the build diverged from it.
- `lua-lib/cvgl_annotations.lua` **and** `.luarc.json` — new Lua globals need both: the annotation
  for types, and `diagnostics.globals` for the linter. One without the other still warns.

When a fact appears in more than one file, grep for the old wording before finishing — a stale
source list or shortcut table in a second file is the usual way these drift.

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
- `SuperColliderManager` — owns SC node/buffer ID pools, exposed to Lua via FFI (`sc:nextID()`,
  `sc:poolBufferFor()`, …). Reclamation is driven by `/n_end` from scsynth, so a `doneAction: 2`
  synth releases its ID and buffers when it ends. Three things to get right, detail in
  `ARCHITECTURE.md` §2g: the Janitor is a *fallback for a lost `/n_end`* and does **not** send
  `/n_free`, so it cannot rescue a stuck synth; `poolBufferFor` (owned pre-allocated slot) is what
  cue code uses, `allocBuffer` (fresh bufnum, async `/b_alloc`) only for buffers over 128 frames;
  and a node that will never exist server-side gets no `/n_end`, so an abandoned spawn must call
  `sc:releaseNode(id)` or leak — persistent nodes especially, being untracked by the Janitor.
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
`"osc"`, `"timer"` for precise musical timing independent of frame rate, `"key"` and `"mouse"` for
key/click presses and releases). `cueTime` resets per-cue, `pieceTime` is monotonic since app start.
`set-cue-order.lua` in a project dir lists cue names by index and is itself hot-reloadable. The old
`engine/`/`cues/` folders under `lua-lib/` are deprecated — the cue manager is embedded in C++ now
(`LuaShowRunner`), and cues live in `proj/`.

Keyboard/mouse specifics (detail in `ARCHITECTURE.md` §7d and §8a): keys claimed for cue navigation
by `lua-lib/keyboard/keyboard_map.lua`, and the window's `Cmd` chords, are **eaten** and never reach
a cue — both claimed sets are printed once at boot, so check that output before wondering why a
binding never fires. Cursor *position* is not an event: it is polled via the `mouseX()`/`mouseY()`
globals (normalized 0-1 over the **window**, not the screen) from whatever tick you like, while only
clicks dispatch as `"mouse"`. On a `"timer"` tick `event` is empty, so read position from the poll
there, not from `/mouse/*`.

Shared Lua utilities live in `lua-lib/lib/` (easing, vector, random, `Sequencer.lua` for
time-based event sequences, `sc.lua` for SuperCollider helpers, etc.); input device mappings live
in `lua-lib/keyboard/` and `lua-lib/midi/`. Runnable, engine-free usage examples are in
`lua-lib/lib/examples/`, and `CHANGELOG.md` records API changes to these modules — check it
before relying on a signature, since several have changed in breaking ways.

Two `Sequencer` conventions: event keys beginning with `_` are metadata (`_dur`, `_ease`) and
everything else is your payload; and a `Sequencer` is data while a `Cursor` (`seq:cursor{...}`) is
a playhead over it, so one sequence can feed several readers independently.

### SuperCollider integration (see `ARCHITECTURE.md` §9)

The `.scd` library lives *outside this repo* at `~/Documents/SuperCollider/`; `proj/sc-dev/` holds
only project-specific parts (`start_sc_server.scd` and friends). It is run by hand in sclang, never
built by CMake, and the server is started manually — so either boot order has to work. Sequencing is
split on purpose: `SeqLib` owns micro-timing on the server, Lua owns macro-shape and event dispatch.
Rationale in `ARCHITECTURE.md` §9, analysis in `docs/sc-sequencing-plan.md`, server-side behavior
measured in `tests/sc/`.

Rules when writing cue code:

- **Go through `lib.sc`.** `sc_lib.spawn(output, { def = "...", args = {...} })` handles node IDs,
  Janitor registration, ordered address prefixes and pooled buffers. Hand-written `/sc/NN/s_new` and
  `/b_setn` bypass the pool and its async-alloc protection. The SynthDef key is **`def`**, not
  `name`. Bind the module as `sc_lib` — the global `sc` is the FFI manager it calls into.
- **Breakpoint envelopes go through `sc_lib.env`**, never hand-written `fooTimeBuf`/`fooValBuf`
  pairs — an unterminated x table silently plays the previous buffer occupant's envelope:
  ```lua
  args = { freqEnv = sc_lib.env{ x = {0.0, 0.5}, y = {12500, 100} } }  -- -> freqTimeBuf/ValBuf
  ```
  `x`/`y` are `lib.vector`-metatabled arrays (`e.y = e.y * 0.8` works); beyond that only `:expand`,
  `:resample(n, ease)` and `:reverse()` — anything richer belongs in `lib.Sequencer`.
- **Never pass `group_id = 1`.** `spawn` defaults to `sc:voiceGroup()`; group 1 holds the boot
  script's persistent fx and is not the app's to clear.
- **Panning is chosen in the boot script, not per synth.** `lib/PanLib.scd` holds the methods
  (`linear`, `ring`/`ringGains` over `PanAz`, `vbap`/`vbapGains`, the `hoa` ambisonics namespace, and the `widen`
  sub-signal helper) but no dispatcher and **no project-wide wrapper**: each SynthDef names the
  method it wants in its own file, so one instrument can be VBAP'd across the room while another
  stays on a stereo line, on a different array. The boot script's PANNING block holds the
  *venue* — the named `~speakers` configs — not the choice of method or array.
  All four defs now pan: cues can send `pan` (`bufPlayer`), a `pan` phrase family incl. `panEnv`
  (`noiseSynth`, `sineSlider`, `granubuf`), and `width` (`sineSlider`). Positions are
  channel-index units, so `0.5` is centre only on a 2-channel array. `vbap` takes degrees and is
  the only method handling unevenly spaced speakers; it needs a `~speakers` config carrying
  positions. Every method also has an `xGains` form returning the gain array instead of the
  signal — `granubuf` needs it for per-grain `amps:`; prefer the signal form elsewhere.
  `docs/panning-plan.md` is the working document: what landed, the VBAP buffer hazard, and the
  ambisonics design. **Build its speaker buffer with `~panLib.makeVbapBuffer`, never `VBAPSpeakerArray`'s
  own `loadToBuffer`** — the latter's 2D layout crashes scsynth (sc3-plugins writes 10 floats
  per speaker set where the UGen reads 6; details in `PanLib.scd`). Verified end to end in
  `tests/sc/test_vbap.scd`.
- **A def declares what it produced and what it produced it FOR.** Every SynthDef ends with an
  offer Event rather than a bare signal, and each `~sends` destination takes the offer matching
  what it `accepts` — `\mono`/`\stereo` (unrendered taps, which is what the fx inputs want;
  `\stereo` prefers a real pair and falls back to duplicating the mono one) or the name
  of a `~speakers` array / `~ambi` bus:
  ```supercollider
  ~synthOutputWrapper.value(( mono: sig,
      main: ~panLib.linear(sig, panSig, ~speakers[\main]) ));
  ```
  The array name **is** the type, so a signal rendered for one array can never reach another's
  buses just because the widths agree; an offer nothing accepts, and a width that disagrees with
  its destination, both throw while the def compiles. `~serverFramework.validateSends` checks the
  whole map at boot (overlaps, hardware ranges, declared vs actual widths) and
  `proj/*/sc_send_map.lua` is **generated** from it every boot — never hand-edit it, and never
  restate a bus number that `~sends` already owns. **`bus:` is optional**: omitted, a destination
  starts where the previous one ended (deterministic, so numbers are stable across boots); given,
  it anchors that destination and re-bases everything after it. `tests/sc/test_sends.scd`.
- **Ambisonics: encode per source, decode per venue.** `~panLib.hoa.encode(sig, azi, ~ambi[\x])`
  is per-instrument like any other method (degrees, same sense as `vbap`); decoding is *not* — it
  is one persistent node per `~decoders` entry, its SynthDef generated at boot from `~ambi` +
  `~speakers`. Both configs ship **empty**, and should stay that way on a stereo rig: first order
  needs W, X and Y, so **fewer than three speakers cannot resolve azimuth at all** — a swept
  encoded voice comes out of a 2-speaker decode at an identical level either side while the
  B-format bus behind it moves correctly. ATK's kernel/matrix download warnings are irrelevant
  here (they back the FOA file-based decoders), but the **quark class path is required**: a bare
  `sclang` has no ATK, which is why `tests/sc/run.sh` passes `-l ~/Documents/SuperCollider/config.yaml`.
  `tests/sc/test_hoa.scd`.
- **A decoder can be designed outside SuperCollider.** A `~decoders` entry takes **either**
  `kind:` (ATK builds it) **or** `matrixFile:` (a matrix designed in `~/Documents/SuperCollider/python/`
  on `spaudiopy` and loaded by `~panLib.hoa.loadMatrix`) — both is an error, not a precedence
  rule. That toolkit exists for AllRAD, the standard decoder for irregular and horizontal-only
  arrays, which ATK has no equivalent for, and for the performance plots that make the choice
  visible; setup is `python/README.md`. Geometry only ever travels *out* — `~writeVenue` exports
  `~speakers`/`~ambi`/`~decoders` to `venue/venue.json` on every boot, so the room stays described
  in the boot script alone. The two libraries' ACN/N3D conventions agree to 1.8e-15 up to one
  scalar of `2*sqrt(pi)`, measured elementwise against ATK's own matrices — never re-derive this
  by reasoning; run `compare_atk.py`. `tests/sc/test_hoa_matrix.scd`.
- **A bank of decoders is auditioned live, not chosen from a plot.** `--bank` writes every
  candidate into one file; `~decoders` names it plus `matrixKey:`, and
  `~switchDecoder.(\houseDec, \epad)` swaps it with the music playing. Naming a bank with no key
  errors listing the keys. The swap rebuilds that def and respawns its node — a ~50ms dip,
  because the matrix bakes in at SynthDef build time (same as the VBAP buffer) and a playing node
  keeps its original graph. Python can read `~speakers` straight out of the boot script with
  `--from-scd`, so designing needs no SC run; it strips `//` comments first, because the shipped
  block has commented-out arrays that a regex would return as real ones.
- **Speaker positions use IRCAM Spat's names**, in `~speakers`, in `venue.json` and in the
  generated matrix files: `channels` plus exactly one of `azim` / `ad` / `aed` / `xy` / `xyz`,
  flat and interleaved, degrees and metres. Azimuth 0 is ahead, positive counter-clockwise (90
  is LEFT); cartesian is x front, y left, z up. **Everything is 3D** — elevation and z are zero
  unless set, there is no `dim:` key, and VBAP's ring-vs-dome choice is derived (`~panLib.dimOf`)
  so it cannot contradict the positions. Read a layout with `~panLib.positionsOf(cfg, name)`,
  which returns `[azimuth, elevation, distance]` triples whichever key was written, so nothing
  branches on the spelling. Signed and unsigned azimuths are interchangeable and may be mixed
  (`-135` == `225`, measured to 1e-16 on both sides); `xy`/`xyz` return ±180 because that is
  `atan2`, so compare modulo 360. `channels` disagreeing with the position count throws at boot,
  in either direction, naming both.
- **scsynth does NOT refuse more output channels than the device has.** Measured at 2, 8 and 64
  on a 2-channel output, all booting cleanly — it allocates buses the hardware never reads, which
  is what makes an 8-channel piece workable at a stereo desk. So `~nOuts = 8` is safe anywhere;
  `~serverFramework.checkOutputChannels` warns which channels are inaudible. `validateSends`
  covers the other half and *throws* if a `~speakers` destination runs past
  `numOutputBusChannels`. Do not repeat the guess that a wide `~nOuts` blocks the boot — it does
  not.
- **A cue owns its persistent voices.** Nothing is freed on a cue change (deliberate, so transitions
  can overlap), and a `loop = 1` voice has no `doneAction` — `sc_lib.kill` it or it runs until the
  app quits.
- **New spawn/set paths go through `M.resolve_args(output, node_id, args)`**, or envelope
  termination and buffer ownership get bypassed.
- **Argument names are checked against the server.** `proj/<name>/synth_controls.lua` is generated
  on every SC boot from the loaded SynthDefs; `spawn`/`spawn_persistent` warn once per `(def, arg)`
  for anything the synth does not have — scsynth ignores such arguments silently. Regenerate after
  editing a SynthDef with `~reloadSynths.(); ~writeControls.();` — or just save the file, since
  `~bootServer` starts a watcher that does both (`~autoWatchSynths = false` opts out;
  `~synthWatcher.unwatch` stops a running one — *not* `.stop`, which `Event:stop` silently shadows;
  a def that fails to compile is reported as `NOT reloaded`). The
  boot script prints these and the other `~` helpers on every boot; `~help.()` reprints. Never edit
  the manifest by hand.
  The manifest is read when `lib.sc` loads, i.e. **once per cue load** (cues clear
  `package.loaded["lib.sc"]`) — and regenerating it *is* a cue reload, because `synth_controls.lua`
  is a `.lua` file in the watched cue directory, so `~writeControls.()` picks itself up with no
  further step. `sc.lua` prints in green which defs it is checking against each time it loads; no
  green line means checking is not running. Note the reload resets `cueTime` and re-runs `cue.init`,
  same as any cue edit.
- **An argument you never sent is an active value.** A phrase param whose `<name>ValBuf` is unset
  reads buffer 0, the zeroed null buffer, so it collapses to `<name>Offset`'s default — a hard zero
  when that is 0 too, which into a rate input is silence or a frozen sample. `auxAmpBuf` unset is
  worse: every send amplitude reads 0 and the synth is routed nowhere. `spawn` warns for both
  unconditional cases; `sc_lib.describe(params)` — same table you pass `spawn` — prints where every
  param's value comes from and counts the silent ones. A bare `sc_lib.describe("myDef")` shows what
  the defaults alone would do, which is how to read a SynthDef you have just written.

Check `CHANGELOG.md` before relying on a `lib.sc` signature; several have changed in breaking ways.

