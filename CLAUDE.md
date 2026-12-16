# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

`animism-cvgl` (aka `cvgl`) is a C++20 real-time computer-vision-driven visual/audio performance
engine. A camera (webcam, DeckLink capture card, or video file) feeds frames into an OpenCV
analysis pipeline; the resulting geometry/analysis data drives an OpenGL scene and is exposed to
a LuaJIT scripting layer that runs "cues" (show scenes). Cues send OSC control messages out to
SuperCollider for audio synthesis and can receive OSC/MIDI/keyboard input live.

## This project is pre-release: do not add backward compatibility unasked

There are no external users and no stable API to preserve yet. Dual-support code (old-and-new
naming conventions living side by side, a shim, a fallback path for a format nothing still
produces) is scope the task didn't ask for, and it costs a second revision when it turns out
nothing needed it — measured on 2026-08-14, where a `lua-lib/lib/sc.lua` naming migration first
grew a per-def dual-convention lookup so an old and a new suffix style could coexist, then had to
be reverted once the last def was migrated and nothing needed the old style at all. Prefer changing
everything over to the new shape in one pass, migrating every remaining call site rather than
leaving some on the old convention "for now." If a genuine compatibility need shows up (an external
consumer, a format still in the wild, a partial migration that has to ship before the rest is
ready), say so in one or two sentences and wait rather than building it preemptively.

### When existing code is in the way, ASK whether to break it

The corollary, and the more expensive half. On finding that some existing mechanism blocks a
clean change, **stop and ask whether that mechanism can be changed or deleted** — do not
reason your way to a workaround that preserves it. Almost everything here is proof-of-concept:
it exists because it was written, not because it was agreed, and much of it has never been
approved at all. "This is load-bearing" is a claim about the code as it happens to be, never a
reason on its own.

Measured on 2026-08-15: implementing `docs/direct-render-method-design.md`, the `\placed`
offer key turned out to block dropping `\placed` — `~renderSlot` reads the method off the
`~renders` entry, so granubuf could not route through `\direct`. That produced a long
write-up arguing the doc was wrong and `\placed` had to stay, plus code, tests and docs
built around keeping it. The answer was "I never approved `\placed` in the first place" —
change it. One question would have replaced all of it.

The shape to follow: name the blocker in a sentence, say what breaking it would cost (which
files move, what has to be re-tested), and wait. Prefer changing everything to the new shape
over threading a path around the old one.

## Git

The one branch is `main` (it was `master` until 2026-12-14, when it replaced a years-stale
`origin/main`). The GitHub repo is **public**: push only when asked. A worktree created with the
default `fresh` `baseRef` branches from `origin/main`, which lags local `main` by whatever is
unpushed — after `EnterWorktree`, check `git log --oneline -3` matches local `main`, and if not,
`git reset --hard main` before doing anything else.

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
- `lua_cli` — windowless `lua_core` for SC work: same cues/MIDI/OSC/timer, stdin REPL (`<int>`/`c <name>`/`n`/`p`/`r`/`l`, `.<key>` for a cue's key bindings, `/address args` as a received OSC message, `h`, else Lua; Ctrl-C quits, `q` is Lua). `lua_core` runs the same console (`cue_app::CueConsole`) when started from a terminal. Usage `docs/lua-cli.md`, design `docs/lua-cli-plan.md`.
- `midi_probe`, `camera_probe` — hardware discovery CLI tools (see below); `camera_probe` is macOS only.

Recording (`/anim/record`, Cmd+R) needs the `ffmpeg` binary on `PATH` at runtime (macOS, VideoToolbox encoders); Homebrew's OpenCV already depends on the `ffmpeg` formula, which installs it. The build does not.

Build options: `-DWITH_BLACKMAGIC=ON/OFF` (DeckLink support, on by default; the SDK is not in the repo
and is looked for at `DECKLINK_SDK_ROOT`, default `../Blackmagic DeckLink SDK 12.4`; not found, CMake
warns and builds without it), `-DWITH_CUDA=ON/OFF` (off on macOS).

Shaders are not built: every one is read at boot from the folders `paths.shaders` lists (default
`["shader-lib/"]`, resolved like other config paths), so a new or edited shader file needs no CMake
step. `shader-lib/engine/` holds the built-ins' files and the operations' prelude; a `.fs` directly
in a listed folder, with an ISF-shaped header, is a user operation in `/gl/chain`. Any of them
recompiles on save while the app runs (a changed operation header needs a restart). Format and
rules: `docs/compositing-framework-plan.md`, G4 spec.

`paths.models` lists the folders of model descriptions (default `["models/"]`, resolved like `paths.shaders`);
the network files they name are fetched once with `python3 scripts/fetch_models.py`.

New `.cpp` files under `src/` are picked up by `GLOB_RECURSE` but CMake must be re-run
(`cmake -B build`) to detect them. That covers CV processors too (`src/cv/processors/*.cpp`);
there is no separate list to add them to.

## Running

```bash
./launch_animism.sh [project-name|folder]   # defaults to "sc-dev"; finds build/lua_core (or build/Release, etc.)
                                       # and proj/<project-name>/config.json (or a *_config.json), then execs it
```
Cmd+R (or `/anim/record`) records the screen to `<project>/recordings/<date-time>.mov`; the `record` config block picks the codec (`prores` or `h264`) and rate.
`CVGL_BIN=lua_cli rlwrap ./launch_animism.sh [project-name]` runs the windowless REPL build instead.
Or run the binary directly with an explicit config: `./build/lua_core path/to/config.json`.

The launcher also accepts a project folder anywhere on disk (an argument containing `/` or naming an
existing directory), e.g. `./launch_animism.sh ~/Documents/my-project`, and exports `ANIMISM_ROOT`
(the repo root). `ConfigLoader::rebasePath` resolves relative config paths in this order: (1) project
folder, (2) project folder's `../..` (repo root for `proj/<name>`), (3) `$ANIMISM_ROOT` (so
`lua-lib/...` finds the repo's source lua-lib for external projects), (4) cwd (`build/`). Steps 3 and 4
print a `[ConfigLoader]` line when they resolve a path.

`bin/animism-dev <project-name|folder>` opens the tmux workspace (nvim + claude in the project
folder, an app strip in the repo) for a project, resolved the same way; `--cpp` roots nvim and
claude in the repo for engine work instead, with the project in nvim's second tab (session
`<name>-cpp`). `bin/` is for typed commands and is meant to be on `PATH`.

Both apps print `[build] <target> <hash>[+dirty], built <time>` as their first line. The stamp is
rewritten on every `cmake --build` (so `lua_core` and `lua_cli` always relink), which makes the
time "the binary matches the source as of then".

Not done: a compile-time default (target_compile_definitions ANIMISM_SOURCE_DIR="${PROJECT_SOURCE_DIR}" on lua_core and lua_cli) so rebasePath finds the repo even when the binary is run directly without the launcher. Skipped because the launcher is the entry point and sets ANIMISM_ROOT.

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
./tests/run_cvgl_tests.sh    # runs build/cvgl_tests from build/ (relative fixture paths), 300 s timeout,
                             # prints a summary; full log in build/cvgl_tests.log
```
**Run it exactly as `./tests/run_cvgl_tests.sh`, from the repo root** — no pipe, no redirect, no `cd ... &&`
in front. That call text is what the Bash sandbox's `excludedCommands` entry matches; any other shape
stays sandboxed, and there `cvgl_tests` stops at once with a `FAILED` line giving this command (its GL
tests would hang: no window server).
The test binary depends on `test_config.json`, `fixtures/`, `servers/tests/lua/`, and `lua-lib/`
being copied next to it — CMake `POST_BUILD` steps handle this automatically on every build.

`test_gl_feedback` opens a **hidden** GLFW window and reads GL targets back; with no display (e.g.
over SSH) it prints `SKIP` and passes — but inside Claude Code's Bash sandbox it hangs instead, which
is why the runner script above exists, and why `cvgl_tests` refuses to start when `SANDBOX_RUNTIME`
(set by the sandbox, absent outside it) is in its environment.

`test_cv_camera_atomics` / `test_video_player_atomics` are hardware/local-file dependent and are
commented out of the default run in `main()`; the video test also has a hardcoded local file path
that needs editing to use.

Two other suites are standalone and are **not** run by `cvgl_tests`:

```bash
luajit servers/tests/lua/test_sequence.lua    # lib.Sequence
luajit servers/tests/lua/test_tracker.lua     # lib.Tracker
luajit servers/tests/lua/test_physics.lua    # lib.physics
luajit servers/tests/lua/test_sc_lib.lua    # lib.sc: Phrase, buffer pooling, chains (stubs `sc`)
luajit servers/tests/lua/test_gl_patch.lua    # lib.gl: the GL patch (its own `gl_settings`)
luajit servers/tests/lua/test_cue_args.lua    # cue args vs proj/*/synth_controls.lua (static)
./tests/sc/run.sh                             # this repo's 12 tests/sc tests, through the SC repo's harness; boots a real scsynth per file
./tests/sc/parse.sh <file.scd> ...            # does it parse? no server, a few seconds (the SC repo's test/parse.sh)
```

The two `tests/sc/` scripts are thin wrappers: the harness lives in the SuperCollider repo's
`test/` (`$SC_ROOT`, default `~/Documents/SuperCollider`), as do the tests for its framework
(panning, sends, receives, ambisonics, sample watching), run there with `./test/run.sh`.

**Call the two `tests/sc/` scripts bare too**, from the repo root: `./tests/sc/run.sh test_x`,
never `./tests/sc/run.sh test_x 2>&1 | tail`. sclang cannot start inside the Bash sandbox, and its
exclusion matches only the bare call, as with `./tests/run_cvgl_tests.sh`. Both already filter
their output.

**Use `luajit`, not `lua`, for those three.** The engine's scripting layer *is* LuaJIT, and the
library targets it — so LuaJIT-isms are legitimate, not portability bugs. Substituting a plain
`lua` 5.2+ binary makes suites die partway through on things like the global `unpack`
(`Sequence:repeatN`), which reads as a library fault when it is only the wrong interpreter.
`lua-lib/lib/examples/*.lua` are runnable the same way and have the same requirement.

`test_cue_args.lua` reads the cue *source*, so unlike the runtime check in `lib.sc` it also sees
code that has not run — a block behind `if nil and ...`, say. It reads `spawn`/`chain` literals and
`d.<def>(name, args, opts)` stages (`lib.sc.defs`), d.phrase's spec extras included. Literal tables
only: a dynamically built `args`, or a `def` in a variable, is skipped silently. It checks against the
manifest as last generated, so a FAIL naming a renamed control usually means boot SC to regenerate
`synth_controls.lua`, not a cue bug. Any mismatch fails; there is no allowlist,
because an argument the server discards is a bug whether or not the block it sits in currently runs.
It also reports an advisory `unset` count for phrase params a spawn leaves reading the null buffer —
advisory, not a failure, because a param can legitimately be driven later by `/n_set`, which a source
scan cannot see.

`tests/sc/` measures server-side assumptions this repo's messages rely on (buffer semantics, `IndexInBetween` scan range, whether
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

- **Every instrument names its own panning method and its own speaker array** — one voice can be
  VBAP'd across the house ring while another plays a stereo pair. What changed in the 2026-08-13
  routing work is only *where that is written down*: a pan-body `~synthDefs` entry per geometry and a
  `render:` stage in the boot script's `~nodes` (or a cue's chain), rather than a panning call inside
  the shared def file. **This is still per-instrument**; the chain names its pan body per voice.
  A project-wide wrapper fixing one method for every synth remains the thing to refuse.
- **Arrays differ in channel count, layout and channel order** (subs are not the mains), so there
  is no single "the" output width. `~nOuts` is only the main array's width; it is not a global
  answer to "how many channels".
- **The boot script owns the venue AND the routing; the SynthDef owns neither.** `~speakers`
  describes the room, `~sends` the buses, `~nodes`/chains which instrument reaches which of them and
  how. A def offers a source and a position and names nothing.

Before adding any global that a second call site might want to differ on, ask whether it is a
*venue* fact (fine, name it in `~speakers`) or an *instrument* choice (must stay at the call
site). When in doubt, pass it as an argument — an explicit argument at four call sites is
cheaper than an abstraction that has to be torn out.

### sclang traps that silently produce wrong results

**This list is duplicated knowledge by nature** — sclang traps are not specific to this repo,
and the SuperCollider repo's own `CLAUDE.md` carries some of the same facts (plus `var`
placement, nested block comments, and Event-key shadowing) because that is where `lib/` and
`synths/` are edited. When you change an entry here, grep the other file for the old wording.
Anything about `lib/ServerFramework.scd` or `lib/Speakers.scd` specifically belongs *there*, not
here; this section is for sclang itself.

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
  assert on the variable. The SuperCollider repo's `test/lib/harness.scd` has a `~report` that takes an expected assertion
  count to catch a recurrence — pass it in any file that asserts on thrown errors.
- **Integer vs Float matters for iteration.** `(n / 10)` yields a Float, and `Float:do`
  does not exist — the routine dies mid-way with no useful message. Use `.asInteger`.
- **`Object:functionPerformList` is why Event-of-functions libraries work.** Calling
  `~lib.thing` on an Event runs a stored Function with the Event as first arg (`self`), but
  returns a stored non-Function as-is. So `~hoaLib[\key]` (indexing) and
  `~hoaLib.nHarm(...)` (calling) behave differently on purpose — index with `[]` when you
  want the value, not a call.
- **`.key` on an Event only reaches the key if no real method has that name** — a method
  always wins. `~speakers.pair` returns `[~speakers, nil]` because `Object:pair` exists, and
  the failure surfaces later and elsewhere as `Primitive '_BasicAt' failed`. Same trap as
  `Event:stop` shadowing `~bodyWatcher.stop`, and `Event:keys` shadowing a `keys:` entry the
  watcher briefly had (it returned the watcher Event's own eleven key names and the thing simply
  never fired). **Read data out of an Event with `[\key]`**;
  reserve `.name` for Event-of-functions dispatch, where the call is the point.
  The flip side: dispatch libraries (`~speakerLib`, `~hoaLib`, `~serverFramework`) can only *have*
  methods whose names are not already methods — `~speakerLib.value` or `~speakerLib.sum` would never
  reach the stored function. Check a candidate name before using it:
  `().respondsTo(\yourName)` — true means it is shadowed and unusable via dot access.
  Measured as taken: `order`, `pair`, `size`, `sum`, `value`, `play`, `stop`, `next`, `free`,
  `keys`, `at`. Free: `encode`, `decode`, `matrix`, `kernel`, and every current `~speakerLib`
  method. **`order` matters for the ambisonics work** — HOA order must be `cfg[\order]`, never
  `cfg.order`.
- **A file argument to `sclang` runs and exits; piping to stdin does not.** `echo ... |
  sclang` closes stdin immediately and sclang quits before the class library is even
  compiled ("Exiting sclang (ctrl-D)"), printing nothing. Use `sclang file.scd < /dev/null`
  as the SuperCollider repo's `test/run.sh` does, or a fifo like `sclang-run.sh`. There is **no `-e` flag** —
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
  rather than the thing it made — `~switchDecoder` takes an `onDone` for that reason, and its respawn keeps the node in `~nodeSynths`.
- **`0.exit` is the only reliable way to end a headless run**, and it must be reached — an
  exception inside a `fork` kills the routine silently and the process then hangs until the
  harness timeout, which looks identical to a crash.
- **`Array:includes` is IDENTITY-based.** Two equal-but-distinct Strings compare `false`, so
  `["reverb"].includes("reverb")` built from separate literals is `false`. Symbol comparisons are
  safe because Symbols are interned, which is why this stays hidden until something returns Strings
  — a test comparing names, say. Use `indexOfEqual`. Measured.
- **`Buffer.alloc` is asynchronous, so `alloc`-then-`fill` can silently leave zeros.** The `/b_fill`
  lands on a buffer the server has not created yet and is dropped; the buffer reads as all zeros
  with no error anywhere. `Buffer.sendCollection(server, values)` does both in one message. This
  bit the buffer whose entire job was to hold non-zero defaults, and only a test that read the
  contents back caught it.
- **`SynthDef` DROPS every UGen nothing consumes.** A def body that only *returns* a signal builds
  with those UGens gone, which matters whenever a test asserts on a def's STRUCTURE rather than its
  sound: counting `Index` UGens to check whether a gain was applied reads 0 for the applied and the
  unapplied case alike, and passes for the wrong reason. Wrap the body in an `Out.ar` before
  inspecting `def.children` — `tests/sc/test_chain.scd`'s `countIndex` says so at the call site.
  Measured.
- **A trailing decimal point is not a valid sclang float.** `0.` is legal in Python and C and
  makes sclang reject the *entire file* with `syntax error, unexpected ','` pointing at a line
  that looks fine. It matters because generators produce it: numpy's
  `format_float_positional(0.0)` is `"0."` unless told `trim='0'`, and a decoder matrix for a
  symmetric array is full of exact zeros. Anything writing `.scd` from another language needs
  a test that no emitted number ends in `.` — `python/tests/test_export.py` has one.

### Working on the SC suite faster

The general sclang speed-ups live where sclang does — **the SuperCollider repo's `CLAUDE.md`,
under "Checking a file parses, without booting anything"**: the `.compile` pre-flight check,
with what it was measured to catch and miss, and the `perl -e 'alarm N'` timeout wrapper that
every headless probe needs. Read that first; neither is repeated here. From this repo the check
is `./tests/sc/parse.sh <file.scd> ...`: it passes the class-path config, applies the timeout, and
checks a synth body only up to its `// ==== dev ====` line.

What is specific to the harness, which lives in the SuperCollider repo (`test/`, `test/run.sh`, `test/lib/harness.scd`; `tests/sc/run.sh` here wraps it):

- **Probe before you assert.** `tests/sc/probe_*.scd` are deliberately not `test_*`, so
  `run.sh` skips them. Measuring first and then writing the assertion with the number already
  in hand beats iterating a test that boots a server every time.
- **A stray `scsynth`/`sclang` from a killed run poisons the next one.** Symptom: every suite
  reports `0 failed` and `run.sh` still exits 1, or one file hangs far past its own timeout.
  Check `pgrep -l sclang scsynth` before investigating the file — a test that passes alone and
  fails in the batch is almost always this.
- **`~report`'s expected count is a real assertion**, and getting it wrong reads as a suite
  failure. Run once, take the printed count, then set it; do not count by eye.
- **`~eq` is numeric** — it subtracts and applies a tolerance — so comparing Symbols with it
  fails while printing two identical-looking values. Use `~ok.(name, a == b, ...)`.
- **Most of `Speakers.scd` and `Hoa.scd` (`~speakerLib`, `~hoaLib`) needs no server**, so a suite that only checks config validation or error
  messages should not call `s.waitForBoot` at all. Detail in the SuperCollider repo.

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

## Working with plans

**The plan display takes over the console, hiding the message printed immediately before it.**
So anything that needs reading — a caveat, an open question, a "note that I changed X" — has to go
somewhere the plan does not cover it, not in the sentence just before `ExitPlanMode`. Put it in the
plan file itself, or say it a turn earlier.

**Do not display a plan until it is asked for.** Design discussions here run long and change
direction; presenting a plan mid-discussion interrupts it and buries the reply. Keep revising the
plan file quietly and wait to be asked.

**A finished plan doc records what was rejected, not only what was chosen.** These discussions
discard a lot on the way — naming, whole mechanisms, options that turned out to cost more than they
bought. Without a "decided against" section the next session re-proposes them, and the reasoning has
to be rebuilt from scratch. `docs/sc-routing-plan.md` has one.

**The plan is the SPEC, and the code is what has to move.** When the two disagree, change the code.
Editing a plan doc so it matches what was built destroys the only record of what was actually
agreed — and it is an easy mistake to make while writing up "what landed", because the two edits
look the same from inside. Notes about a stage as built are for the reasoning and the measurements;
they are not a place to legitimise a departure.

**Do not change the config API without asking, however obviously better it looks.** Every block in
`~speakers` / `~sends` / `~synthDefs` / `~nodes` / `~hardware` was designed before it
was implemented. An improvement noticed mid-implementation is a proposal, not a decision: raise it,
in one or two sentences, and wait. Three separate departures had to be unwound in the routing work
— a whole invented config block among them — and each cost more to remove than asking would have.

**A `~decided against~` row is only as good as the discussion behind it.** Two rows in
`docs/sc-routing-plan.md` turned out to be inventions written during implementation, and they then
read as authority for exactly the departures they were rationalising. If a row cannot be traced to
a discussion, treat it as suspect rather than as settled.

**Then start the implementation in a fresh session**, reading the plan doc rather than the
discussion. A long design thread is mostly superseded turns, and every later turn pays to re-read
them. Commit the finished work first, so the new session sees a clean tree and can read the history.

## The two boot scripts

`proj/sc-dev/start_sc_server.scd` is the one that runs; `~/Documents/SuperCollider/start_sc_server_example.scd`
is the template. They carry the same blocks in the same order and differ only in commentary:

- **The project script stays terse.** Short block markers, no rationale. It is read while working,
  by someone who already knows what the blocks are.
- **The example is documentation.** Comments explain *use and function* — what a key does, what a
  value means, what a caller gets. No changelog entries, no "measured", no "this was wrong once",
  no stage or deferred-fix references. It reads as a tutorial, not as a record of how it got here.

Reasoning and measurements belong in `docs/*-plan.md` and `CHANGELOG.md`, which is where a reader
looking for *why* will go.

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
  bridge, SuperCollider management, MIDI/OSC/keyboard input, camera drivers, and the app setup
  `lua_core` and `lua_cli` share (`src/app/`: config loading, `CueAppSetup`, `AppStatus`). Each
  header sits beside its `.cpp` (header-only ones in the same area's folder; `src/params/` holds the
  parameter system), and `src/` is the include root: `#include "gl/scene/Scene.hpp"`, folder always named. `src/gl/`
  itself holds the GL toolkit (shaders, textures, framebuffers, meshes, `Renderer`); `gl/scene/`
  holds `Scene` and its parts, `gl/window/` the windows, views and recording.
  Vendored single headers are in `extern/include/` (`<nlohmann/json.hpp>`).
- **`servers/`** holds only what one program alone uses: its `main`, its process class, and
  `lua_core`'s default `config.json`. Anything two programs use (the tests count) goes in `src/`.
  **`servers/lua_core/`** is the one actively-developed application: owns the window/main loop
  (`LuaCoreProcess`) and wires config → cameras → `CueRunner`.
- **`legacy-cues/`** holds the C++ cues of the pieces from before Lua cues (animism, its zhdk
  version, acker, plastisphere), with the engine classes and shaders they used that the engine no
  longer has. Not built; kept as reference for porting animism to Lua cues. Its `README.md` says
  what is where. The rest of the legacy C++ servers (`servers/{animism,zhdk,basic}/`, `backup/`)
  was deleted 2026-12-08; tag **`legacy-servers`** keeps the whole tree as it was.
- **`proj/<name>/`** directories are show configurations — not source code. Each has a
  `config.json`, `set-cue-order.lua`, and cue `.lua` files. This is where day-to-day show-building
  happens, as opposed to engine (`src/`) changes.

### Core objects (see `ARCHITECTURE.md` §1-2 for full detail)
- `CueRunner` — the engine: drives the cue lifecycle (`driveCueTick`), hot-reloads cue files
  via `efsw` filesystem watching, and routes MIDI/OSC/keyboard/timer events into the currently
  loaded cue's `update()`.
- `Scene` — owns all `Drawable`s and the `/gl/chain` compositing; single source of truth for
  renderable world state. Its parts are classes of their own in `gl/scene/`: `ShaderLibrary` (the
  `ShaderSpec`s, shader files, reload on save), `UserOperations`, `FlowField`, `Sources` (camera and
  CV textures, placements).
- `Renderer` — stateless: iterates drawables and delegates all shader-specific uniform setup
  to the object's `ShaderSpec`. Never gains shader-specific knowledge itself.
- `ShaderSpec` hierarchy (`src/gl/scene/StandardShaderSpecs.hpp`) — one "expert" class per shader
  program, owning its uniform names/types and advertising OSC-controllable parameters via
  `bindParameters()`. Adding a new built-in shader = its files in `shader-lib/engine/` + a new
  `ShaderSpec` subclass naming them (`vertexFile()`/`fragmentFile()`) + registering it in
  `ShaderLibrary::defineShaderSpecs` + registering a `Drawable` in `Scene::init` — nothing else
  needs to change (`MainProcess`/`Renderer`/OSC dispatch auto-discover it). A fullscreen effect
  that reads texes needs none of that: it is a user operation, only a `.fs` file in `shader-lib/`
  (or a project's own shader folder), its parameters from its header.
- `SuperColliderManager` — owns SC node/buffer ID pools, exposed to Lua via FFI (`sc:nextID()`,
  `sc:poolBufferFor()`, …). Reclamation is driven by `/n_end` from scsynth, so a `doneAction: 2`
  synth releases its ID and buffers when it ends. Three things to get right, detail in
  `ARCHITECTURE.md` §2g: the leak sweep (`/status` poll, then `/g_queryTree` once the server is small) is a *fallback for a lost
  `/n_end`* and does **not** send `/n_free`, so it cannot rescue a stuck synth; `poolBufferFor` (owned pre-allocated slot) is what
  cue code uses, `allocBuffer` (fresh bufnum, async `/b_alloc`) only for buffers over 128 frames;
  and a node that will never exist server-side gets no `/n_end`, so an abandoned spawn must call
  `sc:releaseNode(id)` or leak, because the sweep runs only when the server is nearly empty.
- `IControllable` / `Parameter` — the pattern subsystems (`Scene`, `CVPipeline`, processors)
  implement to self-advertise their OSC-controllable parameters. Write one with a `param::` call
  (`src/params/ParameterHelpers.hpp`). They are collected once at startup into a `ParameterRegistry`
  that OSC dispatch (`apply`, one bundle at a time: resets, then settings, then actions), the ImGui panel and the printed API listing all read. At boot `lua_core` also writes the project's `osc_types.lua` (an `OscAddress` alias for editor completion) from it, and `gl_types.lua` (the GL patch's calls and settings, made by `lib.gl`; `docs/gl-patch-completion-plan.md`), each only when the text changed.

### CV threading model (see `ARCHITECTURE.md` §3)
CV analysis runs off the camera/main thread on a `ThreadPool` to hit 1080p@60fps. Three locks (plus `m_select_lock`, which makes a frame's processor change count, tracking restart count and processors one consistent triple):
`m_process_lock` (private to `CVPipeline::processFrame`; try_to_lock gatekeeper — only one camera's frame processed at a time, others
dropped), `m_frame_lock` (front/back buffer swap for tear-free display), a `SwapBuffer`
(`src/utils/SwapBuffer.hpp`; hands a worker thread's results to the GL thread). Tracking and the cue's
"frame" tick go through a `NewestGate` (`src/utils/NewestGate.hpp`): one at a time, in
frame order, newest wins (a cue may skip frames under load, never see them out of order). Buffers are `std::move`d into
the worker (zero-copy) except in `ProcessorDifference`, which needs the previous frame's data and
so explicitly `clone()`s — don't "optimize" that clone away without understanding why it's there.

CV processors (`src/cv/processors/`, `ICVProcessor` base) are the pluggable analysis strategies
(`ProcessorBasic`, `ProcessorCanny`, `ProcessorDifference`, `ProcessorDenseFlow`,
`ProcessorGraphSeg`, `ProcessorSEEDS`, `ProcessorTextureEnergy`, `ProcessorTextureSynthesis`).
`ProcessorTextureSynthesis` runs a MobileNetV3 ONNX model (`models/mobilenet_v3_features.onnx`,
exported via `scripts/export_mobilenet.py`) for texture/channel-based segmentation, through a
`ModelRunner` (`src/cv/models/`): the network, its lock and `<prefix>/path` reload, which every
model in `docs/ml-models-plan.md` will share.
A `models/<name>.json` description of an image kind makes a `ProcessorImageModel` (a segmentation mask
as a stat layer named `<name>`, selected in `/cv/process` by that name); one of a points kind
(`movenet`, `mediapipe_hand`) makes a `PointsModel` (people with 17 points, hands with 21, read by
`analysis:num_instances("movenet")` and the rest), selected in `/cv/models` and run on a thread of
its own. The kinds (`image`, `movenet`, `mediapipe_hand`) are one table in
`src/cv/models/ModelKinds.cpp`; `docs/adding-a-model.md` says how to add one. Network files are
fetched by `scripts/fetch_models.py`, not committed.
A processor only makes images: the one contours are found in, and the layers their pixel stats are
measured over. `/cv/process` lists the ones to run (`"basic denseflow"`): the first finds the
contours, every one's layers are measured over them. `ContourSet` (`src/cv/ContourSet.hpp`) finds, measures and tracks the contours.

### C++ ↔ Lua bridge (`src/lua/ffi/`)
Despite the folder name, this is the **Lua C API, not LuaJIT FFI** — there is no `ffi.cdef`
anywhere. `CVAnalysis_FFI`, `MapOSC_FFI` and `SuperColliderManager_FFI` each register a metatable
(`luaL_newmetatable`, e.g. `"cvgl.AnalysisData"`) whose `__index` is a table of C functions; the
object reaches Lua as userdata holding a pointer to the C++ object, so a method reads the live struct
and nothing on the Lua side mirrors its layout. `Utility_FFI` registers plain globals (`printc`,
`mouseX`, `ntom`, ...). Exposing a new field means a C function plus a row in that file's method
table — e.g. `analysis:num_contours()`, `analysis:centroid_x(i)` (1-based) — and an entry in
`lua-lib/cvgl_annotations.lua` for the types.

### Cue system (see `ARCHITECTURE.md` §6-7)
Cues are plain Lua tables with `init(outputBundle, stateBundle, pieceTime)` and
`update(event, analysis, output, state, cueTime, pieceTime, source)` functions, hot-reloaded on
file change. `source` tells you why `update` fired (`"frame"` ~60fps visual updates, `"midi"`,
`"osc"`, `"timer"` for precise musical timing independent of frame rate, `"key"` and `"mouse"` for
key/click presses and releases). `cueTime` resets per-cue, `pieceTime` is monotonic since app start.
`set-cue-order.lua` in a project dir lists cue names by index and is itself hot-reloadable. Any
cue file can also be entered by name, listed or not (`c <name>` in lua_cli, `/cue "<name>"`, a
name as `lua.default_cue`): looked for in the project's cue folder, then in `lua-lib/cues/` (cues
any project can use); an unlisted cue has number 0. The current cue is held by name, so a reload
loads the same file even after the order changed. `docs/cue-by-name-plan.md`.

A cue inherits no settings: when it starts, every `/gl/` and `/cv/` setting it does not send in its
first tick goes back to its value at app start. Of the drawables only `frame` starts on, so a cue
with no GL shows the camera image. Write a cue's GL with `lib.gl` (`gl.patch()`, then
`output:set(p:settings())`; reference at the top of `lua-lib/lib/gl.lua`); in `update`, plain
addresses (`/gl/lumakey/tol`).

Keyboard/mouse specifics (detail in `ARCHITECTURE.md` §7d and §8a): keys claimed for cue navigation
by `lua-lib/keyboard/keyboard_map.lua`, and the window's `Cmd` chords, are **eaten** and never reach
a cue — both claimed sets are printed once at boot, so check that output before wondering why a
binding never fires. Cursor *position* is not an event: it is polled via the `mouseX()`/`mouseY()`
globals (normalized 0-1 over the **screen** the piece renders, not the window, through the view's
region; past 0-1 over the black bars) from whatever tick you like, while only clicks dispatch as `"mouse"`. On a `"timer"` tick `event` is empty, so read position from the poll
there, not from `/mouse/*`.

Shared Lua utilities live in `lua-lib/lib/` (easing, vector, random, `Sequence.lua` / `Tracker.lua` for
time-based event sequences, `sc.lua` for SuperCollider helpers, `gl.lua` for a cue's GL picture, `physics.lua` for virtual masses on
springs to moving targets such as CV contours, etc.); input device mappings live
in `lua-lib/keyboard/` and `lua-lib/midi/`. Runnable, engine-free usage examples are in
`lua-lib/lib/examples/`, and `CHANGELOG.md` records API changes to these modules — check it
before relying on a signature, since several have changed in breaking ways.

Two `Sequence` conventions: event keys beginning with `_` are metadata (`_dur`, `_ease`) and
everything else is your payload; and a `Sequence` is data (`seq:at(t)` is a pure read) while a
`Tracker` (`seq:tracker{...}`) is the one object with memory, reporting each event as it starts (1),
sustains (0) and ends (-1), so one sequence can feed several trackers independently.

`_dur` means different things in the two construction modes — check which one you're in before
adding it. With `Sequence.steps`, durations are primary and times are *derived* by accumulating them, so
every event carries a `_dur` and that's what makes the result loop/concat flush. With `Sequence.times`
(explicit times), onsets are primary and already imply each event's length (a segment runs to the
next event's start by default), so `_dur` is **optional** there — an override, plus a terminator on
the **last** event. That terminator is what guarantees the playhead actually *reaches* the final
event: without it `duration()` stops on that event's own onset, so a looping tracker wraps there and
never plays it (events at 0/1/2 with no `_dur` give `duration() == 2`, and t=2 is already back on
event 1). `concat()` has the same shortfall. Don't add `_dur` to every event when building from
known onsets — just close the sequence.

**`Sequence` is not restricted to note events.** It holds time→value data, and how it's *read*
decides what it is: discretely it's a note sequence; with `interp` set (`seq:set{ interp = true }`) `seq:at` is a
breakpoint-function evaluator. `Sequence:toXY` is the same equivalence in the other direction. So a
breakpoint curve authored elsewhere (e.g. an SVG-composed BPF from `svg-parse-to-data`) can arrive
as a `Sequence` and drive control-rate parameters, without going near `lib.sc`.

**Coupling to watch — `POOL_SLOT_FRAMES`.** `Sequence.lua` hardcodes `128` to mirror
`ServerFramework.scd`'s `makeEnvBufPool` `bufSize` default, deliberately (it takes no dependency on
`lib.sc`). That default is **adjustable in the SC setup**, so raising `bufSize` there without
updating this constant leaves `toXY` rejecting sizes the server would happily accept.

### SuperCollider integration (see `ARCHITECTURE.md` §9)

The `.scd` library lives *outside this repo* at `~/Documents/SuperCollider/`; `proj/sc-dev/` holds
only project-specific parts (`start_sc_server.scd` and friends). It is run by hand in sclang, never
built by CMake, and the server is started manually — so either boot order has to work. Sequencing is
split on purpose: the `phraseDriver`/`phrase` defs own micro-timing on the server, Lua owns macro-shape and event dispatch.
Rationale in `ARCHITECTURE.md` §9, analysis in `docs/sc-sequencing-plan.md`, server-side behavior
measured in `tests/sc/`.

Rules when writing cue code:

- **Go through `lib.sc`.** `sc_lib.spawn(output, { def = "...", args = {...} })` handles node IDs,
  ordered address prefixes and pooled buffers. Hand-written `/sc/NN/s_new` and
  `/b_setn` bypass the pool and its async-alloc protection. The SynthDef key is **`def`**, not
  `name`. Bind the module as `sc_lib` — the global `sc` is the FFI manager it calls into.
- **A curve goes through a `d.phrase` stage built with `sc_lib.phrase{...}`**, never hand-written
  `xBuf`/`yBuf` pairs and never on another synth's control — `phrase` is the only SynthDef
  with curve buffers. An x table with no end mark silently plays the previous buffer occupant's
  envelope (`Phrase:expand` appends it, and errors on an x that decreases):
  ```lua
  d.phrase("env", sc_lib.phrase{ x = {0.0, 0.5}, y = {12500, 100}, modDepth = 0.2 }, { to = "src.freq" })
  d.phrase("env", { val = sc_lib.phrase{ x = {0, 1}, y = {0, 1} }, loop = 1 }, { to = "src.amp" })
  ```
  The short form takes the spec bare; other string keys on the spec (`modDepth`, `loop`, ...) are
  stored as `extra` and lifted into the stage args, checked against the `phrase` manifest (an
  explicit arg wins). `x`/`y` (under `.env`) are `lib.vector`-metatabled arrays
  (`p.env.y = p.env.y * 0.8` works); beyond that only `:expand`, `:resample(n, ease)` and
  `:reverse()` — anything richer belongs in `lib.Sequence`. See `docs/phrase-param-design.md`.
  A score's exported curve is `sc_lib.phrase{ bezier = "<page>~<stave>~<name>" }` instead: a Bezier
  buffer the boot script's `~curves` loaded, resolved by name at spawn to the `phrase` def's `bezierBuf`; an
  unknown name refuses a spawn, and in a chain is a dangling connection (that bezier dropped, the rest built). `docs/score-curve-buffers-plan.md`.
- **Never pass `group = 1`.** `spawn`/`spawn_persistent` default to `sc:voiceGroup()`; group 1
  holds the boot script's persistent fx and is not the app's to clear. `group` also takes a name
  from the boot script's `~groups` (`"fx"`, `"source"`, `"decode"`, ...), resolved through
  `sc:groupID(name)` — filled from the `/sc/groups` message every SC boot sends alongside
  `/sc/reset`. `before` / `after` place a voice relative to another node (by node ID or
  `spawn_persistent` key) instead of a group, and override `group` if both are given.
  `sc_lib.order(output, id, { before = ..., after = ..., group = ... })` repositions an
  already-running node the same way, via `/n_order` — no rebuild, no gap in sound.
- **A SynthDef offers a raw signal; a pan body places it.** A def names no speaker array, no
  ambisonic format, no panning method and no bus — it ends with `~synthOutputWrapper.value(( out: sig ))`,
  its raw signal on its own `\out` bus (width-N `out:` is N channels held apart). Placing is a
  PAN BODY — `panLinear`/`panRing`/`panVbap` (`~synthDefaults` keys `speakers:`), `hoaEncode` (`order:`),
  in the SC repo's `synths/` — each MONO `in: 1` in (`fixedInChans`; a stereo source is two pan nodes fed `'0->'`/`'1->'` cables), `out:` out, one `pos` `.ar` control per
  source in DEGREES, built per geometry as an ordinary `~synthDefs` entry and named by a `~nodes`
  `render:` or a chain, per piece, so the same def follows the piece rather than the piece following the def:
  ```supercollider
  // boot script
  ~synthDefs = ~synthDefs ++ [ ( name: \renderVbapMain, body: \panVbap, inChans: 1, speakers: \main ) ];
  ~nodes = ( src: ( def: \noiseSynth, render: ( def: \renderVbapMain, to: \mainPre, pos: 0.5 ) ) );
  ```
  Removed, and each now throws naming its replacement: the def-side `render:` offer, the `~renders`
  table and `renders:` entry key, `~stages`, output gain slots / `outAmpBuf`, the `aux:` offer and the
  `~sends` `auxBus: true` flag. An effect send is a plain chain stage
  `{ name =, def = "send<W>"|"sendDup<W>", to =, args = { amp= } }` (the stage feeding it lists its `name` in its own `to`) (the bodies, `synths/send.scd`/`sendDup.scd` in the SC repo, named in
  the boot script's `~synthDefs`). A `~nodes` pan is its own entry, `( def:, to:, args: [ \pos, deg ] )` that its source names with `to:` (`to:` is a name or an Array of names, each a node or a `~sends` bus; a node hears the sum of the cables into it, with a framework `linkCopy<W>` node where one bus cannot serve; `from:` and `render:` are gone and throw), and a Lua chain
  stage or spawn takes `to = "<~sends name>"` generically (`sc_lib.send{}`/`sc_lib.render{}` are gone): a pan body is a plain stage
  `{ def = "renderVbapMain", to = "main", args = { pos = 0.25 } }`. `to` sets `args.out` after checking the def's `out_widths` entry
  against the destination's width -- a NARROWER writer is allowed (it fills the destination's first channels, a dim note once per def/destination; a chain reader wider than its writer is likewise allowed (its bus is sized to the reader), but not on a `k->` cable; a `readsBus:` read wider than its bus still throws), a WIDER one refuses; `to` plus `args.out` refuses the spawn/chain; an unknown destination refuses a spawn, but in a chain it is a dangling target: yellow warning (once), that target dropped, the rest built (likewise an unknown `stage.control`, an unknown named output key, a `{ bus = }` with no `to` or no writer). A pan body at width N places N sub-sources
  (`sineSlider`'s two detuned oscillators, `pos: { a, b }`) and sums the results, which is just
  addition because every method is linear; a one-channel body fed a wider `out:` must fold it itself
  first (`sig = sig.asArray; sig = sig.sum / sig.size`, as `lpMoog`/`delay` do) or the SynthDef
  fails to compile. A def that mixes internally — `granubuf`/`granScrub` — does not place itself: it reads its
  per-grain gains on its input bus (so its `inChans` is also its output width), written by a pan body
  spawned with `args: [\gainsMode, 1]` (an ordinary `renderHoa3`-style entry, `( name: \renderHoa3, body: \hoaEncode, inChans: 1, order: 3 )`;
  a source that reads nothing, `pos` in degrees) that the granulator's node/stage reads. That is how granubuf reaches the B-format
  reverb: harmonics 0..3 of its order-3 per-grain encode *are* that source at order 1, so the `bRev`
  tap is a 4-wide send reading the prefix of the 16-wide bus, costing no second granulator.
  **`link`** is `( sig:, chans: )` — one direct write to a private bus (no body offers it today;
  `out:` is the usual way): plumbing between two halves of one instrument, no gain slot. Gains fold
  in **ahead of the panner**: one multiply per sub-source, not per output channel.
  The SuperCollider repo's `test/test_renders.scd` and `test/test_render_stage.scd`, and `tests/sc/test_chain.scd`.
- **A chain is one group, and nothing frees it for you.** `sc_lib.chain(output, { stages = {...} })`
  spawns each stage to the tail of one fresh group (list order = execution order) and wires them
  with pooled private buses: the writer's `out`, the reader's generated `in`. **The writer declares
  every connection**: a stage's `to` names who reads it, a string or a list (a list is fan-out, every
  entry gets the whole output), so one source can feed several effects in parallel off **one** bus —
  `In.ar` does not consume a bus, and buses are allocated per writer, not per pair. `"stage"` fills that
  stage's `in`, `"stage.in2"` its second input, `"stage.freq"` maps a 1-wide output onto a control, and
  a `~sends` name is a send bus. No `to` means the output is unconnected (silence); there is no
  "previous stage" default, and `inputs`/`from`/`map` throw naming `to`. Earlier-only (writers precede
  readers) is what makes list order a topological order, so a feedback loop cannot be written down. Several
  writers share one **named bus** by a `{ bus = "harm", to = { "xsynth.in2", "vocoder.in2" } }` entry that
  they name as their `to` (`{ def = "saw", to = "harm" }` x3): it is the same kind of bus as any link, with a
  name. A `to` list may mix stages, named buses and `~sends` buses; a `linkCopy<W>` stage appears where
  one bus cannot serve. `docs/chain-to-plan.md` has the rules. `chain` never touches a level, and a stage's
  output goes only where its `to` says, so a source into an effect is a series insert; parallel dry/wet is
  a second `to` (a pan stage) from the source. `proj/sc-dev/chain-test.lua` has both shapes. Both link controls default to bus **-1**, "not connected", which reads and writes as
  silence — bus 0 is hardware output 0, so an unwired stage would otherwise arrive at a speaker
  unplaced, or read the mains back into itself. Each bus is claimed
  at exactly its width (the widest use of its key, from the send map; a def the map lacks refuses the
  chain). The pool is every audio bus above `~sends` and `~nodes`' private buses, packed by
  `~serverFramework.packChainBusPool` in the boot script and sent to the app as `/sc/chainBusPool`
  `(base, channels)`; the buses are owned against the GROUP, so freeing it hands them back through the ordinary `/n_end` path. End a chain with
  `sc_lib.kill(output, group_id)` or set one stage's `doneAction` to `sc_lib.done.freeGroup` (14 —
  **not** 7, which reaches only the nodes before it, and not 13, which frees the siblings and leaves
  the group behind). **Never write the number**: `sc_lib.done` mirrors SuperCollider's `Done` class
  by name and throws on an unknown one, because a nil would drop the argument and quietly leave the
  chain running. Make `doneAction` a CONTROL in the def, never the constant — baked in, every
  instance ends its chain, so a three-stage chain lives only as long as its shortest phrase. A chain
  that cannot be built emits nothing at all. `docs/synth-chaining-plan.md`.
- **Every synth is a registered, width-taking BODY; `~synthDefs` compiles it.** No file in `synths/`
  calls `SynthDef(...).add` — each does `~synthBodies[\name] = { |inChans, entry| ... }`, and the boot
  script's `~synthDefs` array says which bodies become which defs, at which widths, placed how:
  ```supercollider
  ~synthDefs = [ ( name: \mainComp, body: \outputStage, inChans: { ~chansOf.(\main) } ),
              ( name: \monComp,  body: \outputStage, inChans: { ~chansOf.(\monitor) } ) ];
  ```
  `name:` is the compiled def (what a cue spawns); `body:` names the body when it differs, which is
  how ONE file is two effects at two widths; `inChans:` is a number **or a function** (same rule as
  a `~sends` `chans:`, because `~chansOf`/`~hoaChans` do not exist when the block is read), absent
  for a source, whose body ignores the argument. Why config and not a literal in the def: `In.ar`'s
  channel count must be a build-time constant, so a width can never be a control. **One shape, no
  exceptions** — including sources that read nothing — because a two-shape split makes "this now
  needs a second width" a structural rewrite. Build keys (`speakers:`, `order:`, ...) sit flat on the entry and a body declares them, with
  defaults, in `~synthDefaults[\name]`; any other key throws, and unless `~preloadAllSynthDefs = false` every other `synths/` body is compiled from its defaults too (an Event overrides keys, e.g. `( order: 3 )`), and a body must never branch on `entry[\name]`.
  **`~nodes` still names the bus.** `~rebuildSynths.()` (or `.([\body])`) reloads the files
  and re-sends the defs; `~bodyWatcher` does both on save, keyed by BODY so one save rebuilds every
  def built from that file. A body under development is tried in its own file: DSP in `~synthCores[\name]`, played from below a
  `// ==== dev ====` marker (`~audition`/`~dismiss` are removed and throw; a def with no `~nodes` entry is silent by construction).
  `synths/_exampleBody.scd`, `docs/synth-templates-plan.md`, `test/BodyWatcher_test.scd`.
- **A def says HOW MANY inputs it reads, never WHICH.** `~synthInputWrapper.value(( in: 1,
  chans: 2 ))` — `chans:` required, because nothing here names a destination to derive a width from.
  The bus becomes an `in` control (`in2`, … for N), filled by whoever STARTS the node: a `~nodes`
  entry's `readsBus: [ \reverbSend ]`, or `sc_lib.chain` for a chain link. That is what lets one compiled def
  be two independent effects on two buses. Every bus defaults to **-1**, "not connected", read
  through `linkRead` so an unpointed reader is silent rather than hearing hardware out 0. **NOTHING
  IS SUMMED** and no flag asks for it: one input returns the bare signal, N return an array of N held
  apart; `.sum` in the def if it genuinely wants one signal. The **width bakes in**, because
  `In.ar`'s numChannels must be a build-time literal though its bus may be a UGen (measured). **There
  is no input gain** (deleted 2026-10-01): `inAmpBuf`, `gainSlot`, the `~nodes` `in:` key and
  `sc_lib.dynamic_input` are gone, and `streams:`/`linkIn:` (the old two spellings of `in:`) and a
  `~nodes` `in:` key all throw. A level lives on the `send`/`sendDup` node's `amp`; a reader wanting
  an input level adds an `amp` control to its body. `order:` on a read is gone; write `chans:
  ~hoaChans.(1)`. There is no `reader:` on a `~sends` entry and no `pulled` record:
  `validateReaders` reads the `~nodes` `readsBus:` lists, config like its `~hardware`
  route (a decoder is a `~nodes` entry, so it counts). **The def and the bus still meet, in `startNodes`**: `routeInput` records each def's input
  widths as it compiles (`inWidths`, def -> [width of `in`, `in2`, …]; `in_widths` in the send map is
  the width of `in`), and starting a node throws if a `readsBus:` destination is NARROWER than the def
  reads there, or if the list length is not the number of inputs the def reads. A SHORT read stays
  legal — a prefix of a wider bus is how a lower-order effect works.
  The SuperCollider repo's `test/test_receives.scd`, `docs/generic-input-defs-plan-v2.md`.
- **Positions handed to the routing layer are DEGREES**, 0 ahead and **positive CLOCKWISE** (90 is
  RIGHT; Spat style, the user's convention) — the same convention `~speakers` is written in, and method-independent because the config
  picks the method. `panLinear` and `panRing` convert internally.
- **The pan bodies hold the methods; `lib/Speakers.scd` holds the geometry (`Hoa.scd`, `Vbap.scd` the ambisonic and VBAP helpers).** `panLinear`, `panRing`
  (`PanAz`), `panVbap`, `hoaEncode` in the SC repo's `synths/` (there is no `PanLib`, no dispatcher, no
  `*Gains` forms, no `widen`); a method is chosen per voice by which pan body the chain names.
  `panVbap` is the only method handling unevenly spaced speakers; it needs a `~speakers`
  config carrying positions. **"Unevenly spaced" includes a close pair, not just an irregular
  multi-speaker rig** — `panRing` (`PanAz`) has no notion of where speakers are at all, it just
  divides 360° by channel count, so a 2-speaker `~speakers` array that is actually a narrow +/-30°
  pair (not a symmetric 180° stereo split) gets treated as if it were: `pos: 0` lands dead on
  channel 0 instead of splitting both, because `panRing` assumes the pair sits opposite each other.
  `panVbap` reads the real positions and gets this right; reach for it whenever an array's speakers
  are not genuinely evenly spread around a full circle, stereo pairs included. A per-grain placer
  (`granubuf`) gets its gains from a pan body spawned with `\gainsMode 1`, which pans a unit signal. The `hoaEncode` fx tap is `sig[0]` (W) rather than `sig.sum`: W's gain is
  1.0 in every direction while the harmonic sum is direction-dependent. Both measured,
  the SuperCollider repo's `test/probe_hoa_w.scd`.
  `docs/panning-plan.md` is the working document: what landed, the VBAP buffer hazard, and the
  ambisonics design. **Build the speaker buffer with `~vbapLib.makeBuffer`, never `VBAPSpeakerArray`'s
  own `loadToBuffer`** — the latter's 2D layout crashes scsynth (sc3-plugins writes 10 floats
  per speaker set where the UGen reads 6; details in `Vbap.scd`). Verified end to end in
  the SuperCollider repo's `test/test_vbap.scd`.
- **A `~sends` destination is a WIDTH, and nothing else.** `chans:` — a number, or a **function**
  resolved at pack time (`{ ~chansOf.(\main) }`, `{ ~hoaChans.(3) }`), because the helpers a width
  is derived from do not exist yet while the block is read. What a bus *carries* is decided by
  whoever writes it (a pan body or `send` stage in a chain, a `~hardware` wrapper) and whoever reads it (a `~nodes` entry's `readsBus:`, a
  decoder included) — so nothing in `~sends` can disagree with anything
  elsewhere, because nothing in `~sends` restates it. Any destination can be sent to (there is
  no `auxBus:` flag any more; it throws). **Every destination is private**: `~hardware` owns the converter channels
  in both directions and its wrappers are the only synths that name one. `bus:` is optional and
  anchors what follows. The SuperCollider repo's `test/test_sends.scd`.
- **The pan body ENTRY carries the geometry.** `( name:, body:, inChans:, speakers: | order: )` —
  `speakers:` for `panLinear`/`panRing`/`panVbap`, `order:` for `hoaEncode`. Then the chain's width
  check (`to =` against the send map's `in_widths`/`out_widths`) insists the result fits
  the bus, which is the only cross-check needed.
- **`sc_lib.mix{}` and gain slots are gone** (with `slot_map`/`def_slots` in the send map): a level is
  a source's own amp or a send stage's `amp`, never a render's. Input gains went too
  (2026-10-01). `sc_id_bus_defs.lua` was deleted 2026-08-25;
  `sc_lib.node("convBFormat").id` replaces `id_bus_defs.<name>.id` and throws on an unknown name.
- **An ambisonic bus is a `~sends` destination, not a separate container.** It declares a width
  like any other bus (`chans: { ~hoaChans.(3) }`); its ORDER is derived from that width by
  `~hoaLib.orderFromChans`, and a width that is not `(order+1)²` was never B-format. There is no `~ambi`: order fully determines an
  ambisonic format, so a second set of names discriminated nothing. (`~speakers` stays separate
  precisely because it does not have that property — `house` and `subs` can be the same width and
  utterly different things, so there the **name** carries what the width cannot.) Read one with
  `~sendNamed.(\name)` and read its order with `~hoaLib.orderFromChans`.
  **A lower-order consumer READS A PREFIX of the bus; nothing truncates on write.** ACN is
  order-nested, so the first 4 channels of an order-3 signal *are* the order-1 signal (measured
  against spaudiopy at exactly 0.0) — and because encoding is linear and buses sum, those 4
  channels of the shared bus already are the whole scene at first order. No second write per voice,
  no second bus, no gain slot. What that costs is per-voice wetness, making such an effect an
  insert rather than a send; one that genuinely needs per-voice wetness gets its own destination
  and its own `hoaEncode` entry at that order.
  **A `hoaEncode` entry that DECLARES `order:` may WRITE a prefix**, the mirror of that read and the one short
  write the framework allows: harmonics 0..(order+1)²−1 of a wider *ambisonic* destination, the rest
  left alone because zero is this source's correct higher-order part. Nothing is dropped, so it is
  not the narrowing the rule above refuses — and it beats padding with silence by 12 channel writes
  on an order-1-into-order-3. The B-format reverb's return
  is the case it exists for. The destination's width goes through `~hoaLib.orderFromChans`, so a
  non-ambisonic width throws — 8 speakers are not order 2. Writing *up* needs no check of its own:
  more harmonics than the bus is wide is never a short write, and the ordinary width error catches
  it. The SuperCollider repo's `test/test_renders.scd`.
- **Ambisonics: encode per source, decode per venue.** Encoding is per-instrument like any other
  method — a `hoaEncode` pan body, degrees, same sense as `vbap`; decoding is
  *not* — it is one persistent `~nodes`
  entry per decoder (`mainDec: ( readsBus: [ \ambi ], to: \mainPre, group: \decode )`) running an
  ordinary `~synthDefs` entry (`body: \hoaDecode`, `speakers:`, `method:`, `inChans:` = the bus width),
  whose matrix is resolved when the def compiles. `~hoaLib.checkDecoders` is the boot step that
  refuses an entry no node runs and a `to:` narrower than the array. `~decoders` is gone and throws.
  On a stereo rig, run no decoder and declare no `\hoa` destination: first order
  needs W, X and Y, so **fewer than three speakers cannot resolve azimuth at all** — a swept
  encoded voice comes out of a 2-speaker decode at an identical level either side while the
  B-format bus behind it moves correctly. ATK's kernel/matrix download warnings are irrelevant
  here (they back the FOA file-based decoders), but the **quark class path is required**: a bare
  `sclang` has no ATK, which is why the SuperCollider repo's `test/run.sh` passes `-l <repo>/config.yaml`.
  The SuperCollider repo's `test/test_hoa.scd`.
- **A decoder can be designed outside SuperCollider.** A `hoaDecode` `~synthDefs` entry takes **either**
  `method:` (ATK builds it) **or** `matrixFile:` (a matrix designed in `~/Documents/SuperCollider/python/`
  on `spaudiopy` and loaded by `~hoaLib.loadMatrix`) — both is an error, not a precedence
  rule. That toolkit exists for AllRAD, the standard decoder for irregular and horizontal-only
  arrays, which ATK has no equivalent for, and for the performance plots that make the choice
  visible; setup is `python/README.md`. Geometry only ever travels *out* — `~writeVenue` exports
  `~speakers`/`~sends` and the decoder nodes to `venue/venue.json` on every boot (its `"ambi"` block is
  derived from the ambisonic destinations, so the JSON shape and the Python reader are unchanged),
  so the room stays described in the boot script alone. The two libraries' ACN/N3D conventions agree to 1.8e-15 up to one
  scalar of `2*sqrt(pi)`, measured elementwise against ATK's own matrices — never re-derive this
  by reasoning; run `compare_atk.py`. The SuperCollider repo's `test/test_hoa_matrix.scd`.
- **Several decoders may read one B-format bus**, which is the point of decoding per venue: one
  encode, several renders — an array plus a stereo monitor downmix, say. `~soloDecoder.(\name)`
  puts one of them on outs 0.. and mutes the rest, in a single call: repointing without muting
  sums two decodes into the same outs, which sounds like a broken decode rather than like two
  decoders. No rebuild — `out` and `gain` are plain controls on the `hoaDecode`-built def and `gain` is
  lagged, so it fades. That is the difference from `~switchDecoder`, which changes the *matrix*
  and so costs a def rebuild and a respawn. A two-speaker decode cannot resolve azimuth at all
  (measured), so treat it as a downmix for balance and mono-compatibility, not a spatial render.
  The SuperCollider repo's `test/test_solo_decoder.scd`.
- **A bank of decoders is auditioned live, not chosen from a plot.** `--bank` writes every
  candidate into one file; the `hoaDecode` entry names it plus `matrixKey:`, and
  `~switchDecoder.(\houseDec, \epad)` (the decoder's node name) swaps it with the music playing. Naming a bank with no key
  errors listing the keys. The swap rebuilds the `hoaDecode` defs and `~respawnNode`s the node (same id, live values kept) — a ~50ms dip,
  because the matrix bakes in at SynthDef build time (same as the VBAP buffer) and a playing node
  keeps its original graph. Python can read `~speakers` straight out of the boot script with
  `--from-scd`, so designing needs no SC run; it strips `//` comments first, because the shipped
  block has commented-out arrays that a regex would return as real ones.
- **Speaker positions use IRCAM Spat's naming** in `~speakers`, in `venue.json` and in the
  generated matrix files: `chans` plus exactly one of `azim` / `ad` / `aed` / `xy` / `xyz`, flat and
  interleaved, degrees and metres. **The user works in Spat style, everywhere a position is typed:
  azimuth 0 = front, positive = RIGHT (clockwise); elevation +90 = top; cartesian x positive = RIGHT,
  y positive = FRONT, z up** (so a stereo pair is `azim: [-30, 30]`, ch0 left). Same for every pan
  body's `pos`. ATK and spaudiopy are the opposite (azimuth counter-clockwise, x front, y left), and
  the flip is made at exactly the ATK boundary — `hoaEncode` negates `pos`, `~hoaLib.directionsOf`/
  `loadMatrix` negate speaker azimuths, the `\panto` decoder runs its ring clockwise from +pi/n, and
  `python/spatial/positions.py to_azi_zen` negates on the way into spaudiopy — so a source at azimuth
  A lands on the speaker declared at A and the field is not mirrored against ATK material. A matrix
  file designed before 2026-10-09 assumed the old (cancelling) convention and is mirrored: regenerate
  it. The SuperCollider repo's `test/test_convention.scd` pins all of it. **Everything is 3D** — elevation and z are zero
  unless set, there is no `dim:` key, and VBAP's ring-vs-dome choice is derived (`~speakerLib.dimOf`)
  so it cannot contradict the positions. Read a layout with `~speakerLib.positionsOf(cfg, name)`,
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
- **Every name typed by hand goes through a guard that throws.** `~speakerArray.(\main)` reports
  `~speakers has no array called \mian. Known: [...]` where a bare `~speakers[\mian]` returns nil
  and surfaces later as `~speakerLib` reporting "no speaker config passed" — a message that suggests
  the array you meant and hides that the fault is the name. Same shape: `~sendNamed.(\name)`, and
  `~chansOf.(\array)` / `~hoaChans.(order)`, the two helpers a `chans:` function calls. No def in
  `synths/` names any of them: the config does, and `validateSends`/`validateReaders` check it at boot.
- **What a boot script must provide is declared, not documented.**
  `~serverFramework.requirements` lists every setting `lib/` reads, what it is for, and whether
  it is `\required` / `\default` / `\optional` / `\written`; `~bootServer` checks it *before*
  `waitForBoot`, naming every missing one at once. `~/Documents/SuperCollider/tools/audit_globals.py`
  cross-checks that table against a text scan of `lib/` and fails in either direction, so adding
  a global to one and not the other is caught in ~0.1 s with no server. Never add a global
  `lib/` reads without a row in the table.
- **A destination nothing reads is warned about at boot.** `validateSends` checks a `~sends`
  entry is writable; `validateReaders` checks the signal is picked back up — by the hardware (it
  carries feeds for a `~speakers` array), or by a persistent node (a `~nodes` entry names it in `readsBus:` — a decoder is one). Both are CONFIG, read at boot —
  it no longer observes compiled defs, because a def names no destination. It
  warns rather than throws, because declaring the send before writing the fx is normal while
  building; `\delay`, `\example_fx1` and `\example_fx2`
  currently have no reader.
- **A persistent node that needs CREATION arguments declares `args:`** — a *function* returning a
  flat `[ \key, value, ... ]` list, evaluated by `startNodes`, because the buffers it names do not
  exist when the config block is read. It is for what `/n_set` genuinely cannot reach, not for
  ordinary controls and never for a level (those are `in:`/`out:`). The case it exists for: **PartConv
  reads its IR bufnum once, in its constructor**, and then holds the buffer's *data pointer* — so an
  `/n_set` afterwards does nothing, an `Index.kr` into a buffer-of-bufnums cannot work (no
  control-rate UGen has a value yet at constructor time), and the buffer **cannot be resized** under
  a running node (`/b_alloc` frees the old block). Its *contents* can be overwritten live, which is
  what `SampleManager.swapPartConv` does — for auditioning rooms while building, not for changing
  room mid-piece; that is a second convolver and a gain-slot crossfade, which can actually be faded.
  `SampleManager.preparePartConv` owns the spectral buffers, and warns (still loading) when a file's
  rate is not the server's, since `Buffer.read` does not resample and an IR is filter coefficients
  that nothing corrects. `docs/bformat-reverb-plan.md`.
- **A cue owns its persistent voices.** Nothing is freed on a cue change (deliberate, so transitions
  can overlap), and a `loop = 1` voice has no `doneAction` — `sc_lib.kill` it or it runs until the
  app quits.
- **New spawn/set paths go through `M.resolve_args(output, node_id, args)`**, or envelope
  termination and buffer ownership get bypassed.
- **Argument names are checked against the server.** `proj/<name>/synth_controls.lua` is generated
  on every SC boot from the loaded SynthDefs; `spawn`/`spawn_persistent` warn once per `(def, arg)`
  for anything the synth does not have — scsynth ignores such arguments silently. Regenerate after
  editing a body with `~rebuildSynths.(); ~writeControls.();` — or just save the file, since
  `~bootServer` starts a watcher that does both (`~autoWatchSynths = false` opts out;
  `~bodyWatcher.unwatch` stops a running one — *not* `.stop`, which `Event:stop` silently shadows;
  a body that fails to compile is reported as `NOT rebuilt`). The
  boot script prints these and the other `~` helpers on every boot; `~help.()` reprints. Never edit
  the manifest by hand.
  The manifest is read when `lib.sc` loads, i.e. **once per cue load** (cues clear
  `package.loaded["lib.sc"]`) — and regenerating it *is* a cue reload, because `synth_controls.lua`
  is a `.lua` file in the watched project folder, so `~writeControls.()` picks itself up with no
  further step. `sc.lua` prints in green which defs it is checking against each time it loads; no
  green line means checking is not running. Note the reload resets `cueTime` and re-runs `cue.init`,
  same as any cue edit.
- **An argument you never sent is an active value.** The `phrase` def's `yBuf` left unset
  reads buffer 0, the zeroed null buffer, so it collapses to `offset`'s default — a hard zero
  when that is 0 too, which into a rate input is silence or a frozen sample. `spawn` warns for an unsent buffer arg (default 0); `sc_lib.describe(params)` — same table you pass `spawn` — prints where every
  param's value comes from and counts the silent ones. A bare `sc_lib.describe("myDef")` shows what
  the defaults alone would do, which is how to read a SynthDef you have just written.

Check `CHANGELOG.md` before relying on a `lib.sc` signature; several have changed in breaking ways.

