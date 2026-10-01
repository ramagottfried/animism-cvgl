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
luajit servers/tests/lua/test_sc_param.lua    # lib.sc Param/phrase + buffer pooling (stubs `sc`)
luajit servers/tests/lua/test_cue_args.lua    # cue args vs proj/*/synth_controls.lua (static)
./tests/sc/run.sh                             # headless sclang; boots a real scsynth per file
```

**Use `luajit`, not `lua`, for those three.** The engine's scripting layer *is* LuaJIT, and the
library targets it — so LuaJIT-isms are legitimate, not portability bugs. Substituting a plain
`lua` 5.2+ binary makes suites die partway through on things like the global `unpack`
(`Sequencer:repeatN`), which reads as a library fault when it is only the wrong interpreter.
`lua-lib/lib/examples/*.lua` are runnable the same way and have the same requirement.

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

- **Every instrument names its own panning method and its own speaker array** — one voice can be
  VBAP'd across the house ring while another plays a stereo pair. What changed in the 2026-08-13
  routing work is only *where that is written down*: a `~renders` entry per SynthDef in the boot
  script, rather than a `~panLib` call inside the shared def file. **This is still per-instrument**;
  `~renders` is a dispatcher and is allowed to be one precisely because it dispatches per entry.
  A project-wide wrapper fixing one method for every synth remains the thing to refuse.
- **Arrays differ in channel count, layout and channel order** (subs are not the mains), so there
  is no single "the" output width. `~nOuts` is only the main array's width; it is not a global
  answer to "how many channels".
- **The boot script owns the venue AND the routing; the SynthDef owns neither.** `~speakers`
  describes the room, `~sends` the buses, `~renders` which instrument reaches which of them and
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
Anything about `lib/ServerFramework.scd` or `lib/PanLib.scd` specifically belongs *there*, not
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
  `Event:stop` shadowing `~bodyWatcher.stop`, and `Event:keys` shadowing a `keys:` entry the
  watcher briefly had (it returned the watcher Event's own eleven key names and the thing simply
  never fired). **Read data out of an Event with `[\key]`**;
  reserve `.name` for Event-of-functions dispatch, where the call is the point.
  The flip side: dispatch libraries (`~panLib`, `~phraseLib`, `~serverFramework`) can only *have*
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
every headless probe needs. Read that first; neither is repeated here.

What is specific to *this* repo's harness (`tests/sc/`, `run.sh`, `lib/harness.scd`):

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
- **Most of `PanLib` needs no server**, so a suite that only checks config validation or error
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
`~speakers` / `~sends` / `~renders` / `~nodes` / `~decoders` / `~hardware` was designed before it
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

`_dur` means different things in the two construction modes — check which one you're in before
adding it. With `fromSteps`, durations are primary and times are *derived* by accumulating them, so
every event carries a `_dur` and that's what makes the result loop/concat flush. With `from_array`
or explicit times, onsets are primary and already imply each event's length (a segment runs to the
next event's start by default), so `_dur` is **optional** there — an override, plus a terminator on
the **last** event. That terminator is what guarantees the playhead actually *reaches* the final
event: without it `duration()` stops on that event's own onset, so a looping cursor wraps there and
never plays it (events at 0/1/2 with no `_dur` give `duration() == 2`, and t=2 is already back on
event 1). `concat()` has the same shortfall. Don't add `_dur` to every event when building from
known onsets — just close the sequence.

**`Sequencer` is not restricted to note events.** It holds time→value data, and how it's *read*
decides what it is: discretely it's a note sequence; with `seq:cursor{ interp = true }` it is a
breakpoint-function evaluator. `Sequencer:toXY` is the same equivalence in the other direction. So a
breakpoint curve authored elsewhere (e.g. an SVG-composed BPF from `svg-parse-to-data`) can arrive
as a `Sequencer` and drive control-rate parameters, without going near `lib.sc`.

**Coupling to watch — `POOL_SLOT_FRAMES`.** `Sequencer.lua` hardcodes `128` to mirror
`ServerFramework.scd`'s `makeEnvBufPool` `bufSize` default, deliberately (it takes no dependency on
`lib.sc`). That default is **adjustable in the SC setup**, so raising `bufSize` there without
updating this constant leaves `toXY` rejecting sizes the server would happily accept.

### SuperCollider integration (see `ARCHITECTURE.md` §9)

The `.scd` library lives *outside this repo* at `~/Documents/SuperCollider/`; `proj/sc-dev/` holds
only project-specific parts (`start_sc_server.scd` and friends). It is run by hand in sclang, never
built by CMake, and the server is started manually — so either boot order has to work. Sequencing is
split on purpose: `PhraseLib` owns micro-timing on the server, Lua owns macro-shape and event dispatch.
Rationale in `ARCHITECTURE.md` §9, analysis in `docs/sc-sequencing-plan.md`, server-side behavior
measured in `tests/sc/`.

Rules when writing cue code:

- **Go through `lib.sc`.** `sc_lib.spawn(output, { def = "...", args = {...} })` handles node IDs,
  Janitor registration, ordered address prefixes and pooled buffers. Hand-written `/sc/NN/s_new` and
  `/b_setn` bypass the pool and its async-alloc protection. The SynthDef key is **`def`**, not
  `name`. Bind the module as `sc_lib` — the global `sc` is the FFI manager it calls into.
- **A phrase param's offset/scale/envelope go through `sc_lib.param`**, never hand-written
  `foo_xBuf`/`foo_yBuf` pairs — an x table with no end mark silently plays the previous buffer
  occupant's envelope (`Param:expand` appends it, and errors on an x that decreases):
  ```lua
  args = { freqEnv = sc_lib.param{ x = {0.0, 0.5}, y = {12500, 100} } }  -- -> freq_xBuf/_yBuf
  ```
  `x`/`y` (under `.env`) are `lib.vector`-metatabled arrays (`p.env.y = p.env.y * 0.8` works);
  beyond that only `:expand`, `:resample(n, ease)` and `:reverse()` — anything richer belongs in
  `lib.Sequencer`. **`sc_lib.phrase(cfg)`** builds the shared driver (`dur`/`loop`/`trig`/`start`/
  `end`) plus a `params = { name = sc_lib.param(...), ... }` table in one call; its result goes in
  the ARRAY part of `args`, spliced together with plain scalar/buffer keys:
  `args = { sc_lib.phrase{ dur = 0.3, params = {...} }, outAmpBuf = ... }`. See
  `docs/phrase-param-design.md`.
- **Never pass `group = 1`.** `spawn`/`spawn_persistent` default to `sc:voiceGroup()`; group 1
  holds the boot script's persistent fx and is not the app's to clear. `group` also takes a name
  from the boot script's `~groups` (`"fx"`, `"source"`, `"decode"`, ...), resolved through
  `sc:groupID(name)` — filled from the `/sc/groups` message every SC boot sends alongside
  `/sc/reset`. `before` / `after` place a voice relative to another node (by node ID or
  `spawn_persistent` key) instead of a group, and override `group` if both are given.
  `sc_lib.order(output, id, { before = ..., after = ..., group = ... })` repositions an
  already-running node the same way, via `/n_order` — no rebuild, no gap in sound.
- **A SynthDef offers a source and a position; `~renders` places it.** A def names no speaker
  array, no ambisonic format, no panning method and no bus — that all lives in the boot script,
  per piece, so the same def follows the piece rather than the piece following the def:
  ```supercollider
  // in the def
  ~synthOutputWrapper.value(( render: ( sig: sig, pos: panSig ) ));
  // in the boot script
  ~renders = ( noiseSynth: [ ( name: \main, method: \hoa, to: \ambi ) ] );
  ```
  Every `~renders` entry states a **`method:`** — required, and `\direct` is the name for "already
  shaped for its destination, write it through". A missing one used to mean that silently and now
  throws, at boot (`validateRenders`) and at build time. `\direct` declares no `needs`, so it
  resolves no geometry and demands no `pos`. A def that places its own signal is **not** `\direct`:
  its entry still names the real method, because `~renderSlot` reads it for the per-grain gains, and that CALL is what marks the def (recorded in `~serverFramework.placedBy`,
  so `routeRenders` writes the signal through instead of placing it twice).
  Offer keys are `render`, `link` and `out`; the old **`aux`** tap (and the `~sends` `auxBus: true`
  flag it fed) is gone and throws — an effect send is a `sc_lib.send{ from=, to=, level= }` chain
  stage (the `send<W>`/`sendDup<W>` bodies, `synths/send.scd`/`sendDup.scd` in the SC repo, named in
  the boot script's `~synths`), so a def that should not feed some bus simply is not sent to it. **`render`** is
  `( sig:, pos: )`, or an *array* of those for a source made of sub-sources at their own positions
  (`sineSlider`'s two detuned oscillators); each is placed and the results summed, which is just
  addition because every method is linear. A single `sig:` (not an array) must already be MONO --
  `adaptWidth` broadcasts one channel across a wider destination but refuses any other mismatch, so
  a body reading a wide `inChans` and placing the result at one `pos:` has to fold it itself first
  (`sig = sig.asArray; sig = sig.sum / sig.size`, as `lpMoog`/`delay` do) or the SynthDef fails to
  compile ("`[HoaUGen] In number of channels (N) does not match expected numInputs (1)`" for a
  `\hoa` render; every other method mismatches too, just with a different message). A def that did
  the placing ITSELF offers a `render` with
  no `pos:` — `granubuf` alone, which applies gains per grain inside the granulator and asks
  `~renderSlot.(\name)` for its width and its gains; that call is what marks it, so nothing is placed twice. A def may ask **more than
  once**, for more than one rendering, and then keys `render:` **by rendering name** —
  `( encoded: ( sig: x ), bRevSend: ( sig: y ) )`, told from a one-source offer by having no `sig`
  of its own. That is how granubuf reaches the B-format reverb: harmonics 0..3 of its order-3
  per-grain encode *are* that source at order 1, so `\bRevSend` is a `\direct` slice of an array it
  already produced, costing no second granulator.
  **`link`** is `( sig:, chans:, to: )` — a chain link: one direct write to a private
  bus with **no gain slot and no `~renders` entry**, because it is plumbing between two halves of
  one instrument rather than a rendering a cue should be able to level. `chans:` is required (no
  `~sends` entry behind a chain bus states a width) and `to:` defaults to a generated `\linkOut`.
  Gains fold in **ahead of the panner**: one multiply per sub-source, not per output
  channel. `tests/sc/test_renders.scd`, `tests/sc/test_chain.scd`.
- **A chain is one group, and nothing frees it for you.** `sc_lib.chain(output, { stages = {...} })`
  spawns each stage to the tail of one fresh group (list order = execution order) and wires them
  with pooled private buses: the writer's generated `linkOut`, the reader's generated `in`. A stage's
  `from` names the EARLIER stage it reads (by `name` or index), so one source can feed several
  effects in parallel for **one** bus — `In.ar` does not consume a bus, and buses are allocated per
  writer-that-is-read, not per pair. Absent means the previous stage; `false` means no input.
  Earlier-only is what makes list order a topological order, so a feedback loop cannot be written
  down. `chain` never touches a level, so a source whose own rendering still has one gives parallel
  dry/wet rather than a series insert — zero it for an insert. `proj/sc-dev/chain-test.lua` has both
  shapes. Both link controls default to bus **-1**, "not connected", which reads and writes as
  silence — bus 0 is hardware output 0, so an unwired stage would otherwise arrive at a speaker
  unplaced, or read the mains back into itself. The pool is
  `~serverFramework.packChainBusPool(sends, width, count, server)` in the boot script, derived above
  everything `~sends` claimed and sent to the app as `/sc/chainBusPool`; the buses are owned against
  the GROUP, so freeing it hands them back through the ordinary `/n_end` path. End a chain with
  `sc_lib.kill(output, group_id)` or set one stage's `doneAction` to `sc_lib.done.freeGroup` (14 —
  **not** 7, which reaches only the nodes before it, and not 13, which frees the siblings and leaves
  the group behind). **Never write the number**: `sc_lib.done` mirrors SuperCollider's `Done` class
  by name and throws on an unknown one, because a nil would drop the argument and quietly leave the
  chain running. Make `doneAction` a CONTROL in the def, never the constant — baked in, every
  instance ends its chain, so a three-stage chain lives only as long as its shortest phrase. A chain
  that cannot be built emits nothing at all. `docs/synth-chaining-plan.md`.
- **Every synth is a registered, width-taking BODY; `~synths` compiles it.** No file in `synths/`
  calls `SynthDef(...).add` — each does `~synthBodies[\name] = { |inChans| ... }`, and the boot
  script's `~synths` array says which bodies become which defs, at which widths, placed how:
  ```supercollider
  ~synths = [ ( name: \mainComp, def: \outputStage, inChans: { ~chansOf.(\main) },
                renders: [ ( name: \mainCompOut, method: \direct, to: \mainOut ) ] ),
              ( name: \monComp,  def: \outputStage, inChans: { ~chansOf.(\monitor) },
                renders: [ ( name: \monCompOut,  method: \direct, to: \monOut ) ] ) ];
  ~renders = ~serverFramework.extractRenders(~synths);
  ```
  `name:` is the compiled def (what a cue spawns); `def:` names the body when it differs, which is
  how ONE file is two effects at two widths; `inChans:` is a number **or a function** (same rule as
  a `~sends` `chans:`, because `~chansOf`/`~hoaChans` do not exist when the block is read), absent
  for a source, whose body ignores the argument. Why config and not a literal in the def: `In.ar`'s
  channel count must be a build-time constant, so a width can never be a control. **One shape, no
  exceptions** — including sources that read nothing — because a two-shape split makes "this now
  needs a second width" a structural rewrite. `renders:` sits on the entry and `~renders` is
  DERIVED from it, so a rendering for a def that does not exist cannot be written down. **`~nodes`
  is unchanged**; it still names the bus. `~rebuildSynths.()` (or `.([\body])`) reloads the files
  and re-sends the defs; `~bodyWatcher` does both on save, keyed by BODY so one save rebuilds every
  def built from that file. **`~serverFramework.tryBody(\key, 2 [, \name])`** compiles a body with
  no `~synths` entry into a playable def — the only way to hear something you are still sketching.
  `synths/_exampleBody.scd`, `docs/synth-templates-plan.md`, `test/BodyWatcher_test.scd`.
- **A def says HOW MANY buses it reads, never WHICH.** `~synthInputWrapper.value(( streams: 1,
  chans: 2 ))` — `chans:` required, because nothing here names a destination to derive a width from.
  The bus becomes an `in` control and the `inAmpBuf` index a `gainSlot` control, both filled by
  whoever STARTS the node: a `~nodes` entry's `reads: [ \reverb ]`, or `sc_lib.dynamic_input` for a
  spawned voice. That is what lets one compiled def be two independent effects on two buses; baking
  the slot was the dead end, because repointing `in` still multiplied by the original destination's
  gain — silently wrong rather than an error. N sources give `in`/`gainSlot`, `in2`/`gainSlot2`, …,
  every bus defaulting to **-1**, "not connected", read through `linkRead` so an unpointed reader is
  silent rather than hearing hardware out 0. **NOTHING IS SUMMED** and no flag asks for it: one
  source returns the bare signal (so a single-source def is written as it always was), N return an
  array of N held apart. Sources meant to blend already summed on the shared destination they were
  written to, before any reader saw them — so every remaining reason to read two at once is
  asymmetric (ducking, an envelope follower, a modulator) and needs them separate; `.sum` in the def
  if it genuinely wants one signal. The **width bakes in**, because `In.ar`'s numChannels
  must be a build-time literal though its bus may be a UGen (measured). `order:` on a read is gone
  with the name it needed; write `chans: ~hoaChans.(1)`. `linkIn: N` is the private chain-bus side —
  a plain COUNT, no gain slot, every bus defaulting to -1 because `sc_lib.chain` sets the real one
  at spawn; `linkIn:` and `streams:` together throw. (These two were `reads:` and `from: [-1]`
  before 2026-08-23 — renamed because `reads:` collided with the `~nodes` key of the same name,
  which is a LIST OF DESTINATION NAMES and is untouched.) **Input gains default to 0**, not
  1: `inAmpBuf` reads bufnum 0, the zeroed null buffer, exactly as `outAmpBuf` does, so a reader
  nothing has given a level is SILENT. A persistent node declares both halves in `~nodes` and a name
  in one without the other throws; a spawned one gets all three controls from
  `sc_lib.dynamic_input(name, level)`, where the level is required for the same reason. An all-ones
  default existed for one stage and was removed on purpose — a level belongs where the node is
  declared, not in a default that quietly makes an unset buffer audible. If you find a doc claiming
  otherwise it predates that: the authority is `tests/sc/test_receives.scd` and the "what is
  actually true" table at the top of `docs/sc-routing-plan.md`. There is no `reader:` on a `~sends`
  entry and no `pulled` record either: `validateReaders` reads the `~nodes` `reads:` lists, config
  like its `~hardware`/`~decoders` routes. What it cannot see is a destination read only by a
  SPAWNED voice — `sc_lib.report_unused_sends()` covers that, per session, from the side that knows.
  **The def and the bus still meet, in `startNodes`**: `routeInput` records each def's read widths
  as it compiles (`readWidths`, like `placedBy`/`fedSlots`), and starting a node throws if a
  `reads:` destination is NARROWER than the def reads there, if the list length is not the number of
  sources the def reads, or if the def reads no `~sends` destination at all. A SHORT read stays
  legal — a prefix of a wider bus is how a lower-order effect works. A spawned reader's width is
  still unchecked: `dynamic_input` is not told the def.
  `tests/sc/test_receives.scd`, `docs/generic-input-defs-plan-v2.md`.
- **Positions handed to the routing layer are DEGREES**, 0 ahead and **positive CLOCKWISE** (90 is
  RIGHT) — the same convention `~speakers` is written in, and method-independent because the config
  picks the method. `\linear` and `\ring` convert internally.
- **`lib/PanLib.scd` holds the methods** (`linear`, `ring`/`ringGains` over `PanAz`,
  `vbap`/`vbapGains`, the `hoa` ambisonics namespace, and the `widen` sub-signal helper). The
  dispatcher is `~serverFramework.renderMethods`, and it is per-`~renders`-entry, never
  project-wide. `vbap` is the only method handling unevenly spaced speakers; it needs a `~speakers`
  config carrying positions. **"Unevenly spaced" includes a close pair, not just an irregular
  multi-speaker rig** — `ring` (`PanAz`) has no notion of where speakers are at all, it just
  divides 360° by channel count, so a 2-speaker `~speakers` array that is actually a narrow +/-30°
  pair (not a symmetric 180° stereo split) gets treated as if it were: `pos: 0` lands dead on
  channel 0 instead of splitting both, because `ring` assumes the pair sits opposite each other.
  `vbap` reads the real positions and gets this right; reach for it whenever an array's speakers
  are not genuinely evenly spread around a full circle, stereo pairs included. Every method has an
  `xGains` form returning the gain array instead of
  the signal — `granubuf` needs it for per-grain `amps:`. With `hoa.encodeGains` the "channels" it
  spreads across are harmonics, and its fx tap is `sig[0]` (W) rather than `sig.sum`: W's gain is
  1.0 in every direction while the harmonic sum is direction-dependent. Both measured,
  `tests/sc/probe_hoa_w.scd`.
  `docs/panning-plan.md` is the working document: what landed, the VBAP buffer hazard, and the
  ambisonics design. **Build its speaker buffer with `~panLib.makeVbapBuffer`, never `VBAPSpeakerArray`'s
  own `loadToBuffer`** — the latter's 2D layout crashes scsynth (sc3-plugins writes 10 floats
  per speaker set where the UGen reads 6; details in `PanLib.scd`). Verified end to end in
  `tests/sc/test_vbap.scd`.
- **A `~sends` destination is a WIDTH, and nothing else.** `chans:` — a number, or a **function**
  resolved at pack time (`{ ~chansOf.(\main) }`, `{ ~hoaChans.(3) }`), because the helpers a width
  is derived from do not exist yet while the block is read. What a bus *carries* is decided by
  whoever writes it (a `~renders` entry, a `~hardware` wrapper) and whoever reads it (a `~decoders`
  entry, a `~nodes` entry's `reads:`) — so nothing in `~sends` can disagree with anything
  elsewhere, because nothing in `~sends` restates it. Any destination can be sent to (there is
  no `auxBus:` flag any more; it throws). **Every destination is private**: `~hardware` owns the converter channels
  in both directions and its wrappers are the only synths that name one. `bus:` is optional and
  anchors what follows. `tests/sc/test_sends.scd`.
- **The RENDER carries the geometry.** `( name:, method:, speakers:, order:, to: )` — `speakers:`
  for `\linear`/`\ring`/`\vbap`, `order:` for `\hoa`. Then `adaptWidth` insists the result fits
  the bus, which is the only cross-check needed.
- **`sc_lib.mix{}` addresses gain SLOTS, not sends.** A slot is a *rendering* name; a destination receiving only placed signals (`\main`, `\ambi`) has no slot of
  its own, because the renderings writing to it each have one. Two renderings to one destination
  get two names and so crossfade rather than sum. The generated map exports `slot_map` /
  `total_slots` / `def_slots`. It lives on **`lib.sc`** — `sc_id_bus_defs.lua` was deleted
  2026-08-25, being a second reader of `sc_send_map.lua` alongside the one `lib.sc` already had;
  `sc_lib.node("bformatReverb").id` replaces `id_bus_defs.<name>.id` and throws on an unknown name.
  There is **no pre-boot fallback slot map** any more: without a generated `sc_send_map.lua`,
  `mix{}` warns and returns `{}` rather than guessing an order, because a map one entry out of step
  puts a cue's reverb level on its delay send silently.
- **An ambisonic bus is a `~sends` destination, not a separate container.** It declares a width
  like any other bus (`chans: { ~hoaChans.(3) }`); its ORDER is derived from that width by
  `~panLib.hoa.orderFromChans`, and a width that is not `(order+1)²` was never B-format. There is no `~ambi`: order fully determines an
  ambisonic format, so a second set of names discriminated nothing. (`~speakers` stays separate
  precisely because it does not have that property — `house` and `subs` can be the same width and
  utterly different things, so there the **name** carries what the width cannot.) Read one with
  `~sendNamed.(\name)` and read its order with `~panLib.hoa.orderFromChans`.
  **A lower-order consumer READS A PREFIX of the bus; nothing truncates on write.** ACN is
  order-nested, so the first 4 channels of an order-3 signal *are* the order-1 signal (measured
  against spaudiopy at exactly 0.0) — and because encoding is linear and buses sum, those 4
  channels of the shared bus already are the whole scene at first order. No second write per voice,
  no second bus, no gain slot. What that costs is per-voice wetness, making such an effect an
  insert rather than a send; one that genuinely needs per-voice wetness gets its own destination
  and its own `~renders` entry encoding at that order.
  **A render that DECLARES `order:` may WRITE a prefix**, the mirror of that read and the one short
  write `adaptWidth` allows: harmonics 0..(order+1)²−1 of a wider *ambisonic* destination, the rest
  left alone because zero is this source's correct higher-order part. Nothing is dropped, so it is
  not the narrowing the rule above refuses — and it beats padding with silence by 12 channel writes
  on an order-1-into-order-3. Works for any method, not just `\direct`; the B-format reverb's return
  is the case it exists for. The destination's width goes through `~panLib.hoa.orderFromChans`, so a
  non-ambisonic width throws — 8 speakers are not order 2. Writing *up* needs no check of its own:
  more harmonics than the bus is wide is never a short write, and the ordinary width error catches
  it. `tests/sc/test_renders.scd`.
- **Ambisonics: encode per source, decode per venue.** Encoding is per-instrument like any other
  method — `method: \hoa` on a `~renders` entry, degrees, same sense as `vbap`; decoding is
  *not* — it is one persistent node per `~decoders`
  entry, its SynthDef generated at boot from the ambisonic `~sends` destinations + `~speakers`.
  A `~decoders` entry names its source destination with `ambi: \<sendName>`. On a stereo rig,
  leave `~decoders` empty and declare no `\hoa` destination: first order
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
  `~speakers`/`~decoders`/`~sends` to `venue/venue.json` on every boot (its `"ambi"` block is
  derived from the ambisonic destinations, so the JSON shape and the Python reader are unchanged),
  so the room stays described in the boot script alone. The two libraries' ACN/N3D conventions agree to 1.8e-15 up to one
  scalar of `2*sqrt(pi)`, measured elementwise against ATK's own matrices — never re-derive this
  by reasoning; run `compare_atk.py`. `tests/sc/test_hoa_matrix.scd`.
- **Several decoders may read one B-format bus**, which is the point of decoding per venue: one
  encode, several renders — an array plus a stereo monitor downmix, say. `~soloDecoder.(\name)`
  puts one of them on outs 0.. and mutes the rest, in a single call: repointing without muting
  sums two decodes into the same outs, which sounds like a broken decode rather than like two
  decoders. No rebuild — `out` and `gain` are plain controls on the generated def and `gain` is
  lagged, so it fades. That is the difference from `~switchDecoder`, which changes the *matrix*
  and so costs a def rebuild and a respawn. A two-speaker decode cannot resolve azimuth at all
  (measured), so treat it as a downmix for balance and mono-compatibility, not a spatial render.
  `tests/sc/probe_solo_decoder.scd`.
- **A bank of decoders is auditioned live, not chosen from a plot.** `--bank` writes every
  candidate into one file; `~decoders` names it plus `matrixKey:`, and
  `~switchDecoder.(\houseDec, \epad)` swaps it with the music playing. Naming a bank with no key
  errors listing the keys. The swap rebuilds that def and respawns its node — a ~50ms dip,
  because the matrix bakes in at SynthDef build time (same as the VBAP buffer) and a playing node
  keeps its original graph. Python can read `~speakers` straight out of the boot script with
  `--from-scd`, so designing needs no SC run; it strips `//` comments first, because the shipped
  block has commented-out arrays that a regex would return as real ones.
- **Speaker positions use IRCAM Spat's naming** in `~speakers`, in `venue.json` and in the
  generated matrix files: `chans` plus exactly one of `azim` / `ad` / `aed` / `xy` / `xyz`, flat and
  interleaved, degrees and metres. **Azimuth is positive CLOCKWISE** — 90 is RIGHT — as in Spat,
  ICST and IEM. Cartesian is x front, y left, z up.
  ATK and spaudiopy are the opposite (positive counter-clockwise), and **nothing flips for that**:
  speaker positions and source positions both pass through the same library, so the sense cancels
  and a source at azimuth A lands on the speaker declared at azimuth A. The one place it does not
  cancel is cartesian input, where `atan2` has a handedness of its own — `positionsOf` negates
  there and nowhere else (`tests/sc/test_pan_methods.scd`). One caveat: a `\panto` decoder derives
  its own even ring in ATK's sense and never reads your positions, so on a clockwise-ordered rig it
  mirrors; use `\modeMatch` or `\projection`, which read the positions. **Everything is 3D** — elevation and z are zero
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
- **Every name typed by hand goes through a guard that throws.** `~speakerArray.(\main)` reports
  `~speakers has no array called \mian. Known: [...]` where a bare `~speakers[\mian]` returns nil
  and surfaces later as `~panLib` reporting "no speaker config passed" — a message that suggests
  the array you meant and hides that the fault is the name. Same shape: `~sendNamed.(\name)`, and
  `~chansOf.(\array)` / `~hoaChans.(order)`, the two helpers a `chans:` function calls. No def in
  `synths/` names any of them: the config does, and `validateRenders` checks it at boot.
- **What a boot script must provide is declared, not documented.**
  `~serverFramework.requirements` lists every setting `lib/` reads, what it is for, and whether
  it is `\required` / `\default` / `\optional` / `\written`; `~bootServer` checks it *before*
  `waitForBoot`, naming every missing one at once. `~/Documents/SuperCollider/tools/audit_globals.py`
  cross-checks that table against a text scan of `lib/` and fails in either direction, so adding
  a global to one and not the other is caught in ~0.1 s with no server. Never add a global
  `lib/` reads without a row in the table.
- **A destination nothing reads is warned about at boot.** `validateSends` checks a `~sends`
  entry is writable; `validateReaders` checks the signal is picked back up — by the hardware (it
  carries feeds for a `~speakers` array), by a decoder (a `~decoders` entry names it as its `ambi:` source), or
  by a persistent fx (a `~nodes` entry names it in `reads:`). All three are CONFIG, read at boot —
  it no longer observes compiled defs, because a def names no destination. It
  warns rather than throws, because declaring the send before writing the fx is normal while
  building; a destination read only by a SPAWNED voice is expected to show up here, and
  `sc_lib.report_unused_sends()` is what covers those. `\delay`, `\example_fx1` and `\example_fx2`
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
- **A body using `~phraseLib.phrase` needs to opt IN for `doneAction` to be overridable at all.**
  `loop`/`trig`/`start`/`end` all default to a real `.kr` control automatically, but `doneAction`'s
  default is the bare literal `2` (`cfg[\doneAction] ? 2`, not run through the same resolver) —
  so a body that doesn't explicitly pass `doneAction: \doneAction.kr(2)` (as `delay`'s body does)
  has no control for a `~nodes` entry's `args:` to reach. The failure is silent and looks like a
  missing-node bug rather than a missing-control one: started as a persistent `~nodes` entry, it
  plays its default 1-second phrase once, frees itself via the baked-in `Done.freeSelf`, and is
  gone from the node tree before anyone notices it existed.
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
  is a `.lua` file in the watched cue directory, so `~writeControls.()` picks itself up with no
  further step. `sc.lua` prints in green which defs it is checking against each time it loads; no
  green line means checking is not running. Note the reload resets `cueTime` and re-runs `cue.init`,
  same as any cue edit.
- **An argument you never sent is an active value.** A phrase param whose `<name>ValBuf` is unset
  reads buffer 0, the zeroed null buffer, so it collapses to `<name>Offset`'s default — a hard zero
  when that is 0 too, which into a rate input is silence or a frozen sample. `outAmpBuf` unset is
  worse: every send amplitude reads 0 and the synth is routed nowhere. `spawn` warns for both
  unconditional cases; `sc_lib.describe(params)` — same table you pass `spawn` — prints where every
  param's value comes from and counts the silent ones. A bare `sc_lib.describe("myDef")` shows what
  the defaults alone would do, which is how to read a SynthDef you have just written.

Check `CHANGELOG.md` before relying on a `lib.sc` signature; several have changed in breaking ways.

