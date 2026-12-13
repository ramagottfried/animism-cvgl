# Settings dump and per-run settings log (`lua_core`)

Status: built 2026-11-23, uncommitted. `cvgl_tests` passes (`test_settings_dump`); hold, cmd+p,
the button, the clipboard and autosave are not yet checked in the running app.

As built, one departure: `m_initGeneration` is bumped AFTER `init` runs (with the pending merge,
under the same lock), not at the top of `callCueInit`. Bumped at the top, a frame could read the
new number while Lua `init` was still running, find nothing pending, and capture the baseline
before that cue's settings were applied. (Replaced 2026-12-11 with the GL patch: the pending bundle
and the generation counters are gone, and the baseline is taken once `sendOSCBundle` has applied a
cue's start.) The baseline label uses `cueNames()[currentCue()-1]`,
since `cueNameAt` is private.
Quit: the plan says cmd+esc, but on macOS that chord never reaches the key callback (measured with
a key log: the cmd press arrives, the esc never does), so it only ever worked through the bare-esc
check. Quit is cmd+q, which GLFW's macOS menu turns into a window-close request.

## What it is for

Tune CV/GL settings in the panel, then get them back as Lua to paste into a cue's `init`
(`outputBundle:set({...})`, the form cues already use). And never lose a run's tuning to an
accidental quit: every run keeps a log of its latest settings.

## Behaviour

- **cmd+p** and a **"Print settings"** button in the panel (the existing
  `cvglGUI::registerConfigCallback` hook) both: print the block to the console, put it on the
  clipboard (`glfwSetClipboardString`), and write the run's log file. cmd+p joins
  `kAppShortcuts`, so bare `p` still reaches cues.
- **Log file:** `<project root>/logs/cvgl-settings-YYYYMMDD-HHMMSS.txt`, one per run, stamp = app
  start; `logs/` created if missing. Rewritten by autosave, by print, and once at the top of
  `stop()` (before anything is torn down). Written to a `.tmp` beside it and renamed, so a crash
  mid-write leaves the previous version.
- **Autosave:** every 2 s on the main thread (`draw()`): format the file text; write only if it
  differs from the last text written. First failure prints one red error and turns autosave off;
  print and `stop()` still try and report.
- **What is printed:** visible sections only (what the panel shows), in registration order, a
  `-- <section>` comment whenever the section name changes. Skipped: parameters with no getter,
  `TRIGGER`s. An address shared by several sections prints once, first visible one wins.
  *Changed 2026-11-30:* printed in the panel's order instead (one header per section name, in
  first-appearance order, addresses sorted within it), so the dump reads alongside the GUI.
- **Values:** float = shortest round-trip (`std::to_chars`), int, `true`/`false`, string as a
  quoted Lua literal (escape `\`, `"`, control chars), colour/array = `{ a, b, c }`
  (`outputBundle:set` takes a table there, `MapOSC_FFI.cpp:142`).
- **`-- was X` mark:** an entry whose value differs from the **baseline** gets a trailing
  `-- was <old value>`. Baseline = every value as it stood once the current cue's `init` settings
  had been applied. So the marks are exactly "what changed during this cue" (panel, OSC, MIDI, or the
  cue's own `update`), which is what belongs in that cue's `init`.
- **Header** (console and file, not clipboard): cue number and name the baseline belongs to, and
  when it was taken; or `no baseline yet` when no frame has arrived since the cue loaded. The file
  also starts with `-- vim: ft=lua`.

Example (clipboard form):
```lua
outputBundle:set({
    -- CV Analysis
    ["/use/preprocess"] = "basic",
    ["/threshold"] = 112, -- was 100
    -- Scene / Shaders
    ["/hull/color"] = { 0, 0, 1, 1 },
})
```

## Mechanism

- **Pure functions** (new `servers/lua_core/SettingsDump.{hpp,cpp}`, in `lua_core` and
  `cvgl_tests` like `AppStatus.cpp`): `captureSettings(const ParameterRegistry&)` returns entries
  `{section, address, type, value}`; `formatSettingsBlock(entries, baseline*)` returns the
  `outputBundle:set({...})` text. Unit-tested in `test_main.cpp`.
- **Baseline timing.** Cue `init` output is applied only in `processFrame` (camera thread), from
  `CueRunner`'s pending bundle. `CueRunner` gains `m_initGeneration`, incremented under
  `m_pendingCVLock` at the top of `callCueInit` (before its no-init early return, so a cue with no
  `init` still starts a new baseline), read by `cueInitGeneration()`. In `processFrame`: read the
  generation **before** consuming, apply pending if any, then store it in
  `m_appliedInitGeneration` (atomic, release). Reading it after consuming could label a baseline
  with a cue whose settings have not been applied yet. The main thread, in `draw()`, captures the
  baseline when that value differs from the one it last captured. Getters then run only on the main
  thread, as the GUI's do, and the baseline is touched only there, so it needs no lock.
- **Init-order guard.** `startDefaultCue` and the camera start come before
  `initMainParamHandlers` builds `m_params`, so a first frame could apply pending settings into
  the registry while it is being filled: the same race the UDP-reader comment describes. An atomic
  `m_paramsReady`, set at the end of `initMainParamHandlers`, gates the pending block in
  `processFrame`. Pending settings wait rather than being lost.
- **`/model/path`** setter returns early when the path equals the loaded one (compared under
  `m_net_mutex`, which guards `m_model_path` in `loadModel`) and no reload is pending, so replaying
  it does not reload the ONNX model.
- **`/video/movie/frame`** gets a real getter: the active player's position (0 with no player),
  so the panel slider follows the video and the dump prints it like any setting. With hold (below),
  "seek to frame N and hold" is a still a cue can ask for. While the video plays, the line is a
  moving number with a `-- was` mark, and is deleted by hand if unwanted.

## Video hold (`/video/hold`)

For tuning on a still frame: the image stops, CV keeps analysing it, so every setting change
shows. Video player only; live cameras keep running (see Decided against).

- `/video/hold` (Bool, Main section, beside `/video/loop`), through `activePlayer` like
  `/video/loop`; false and a no-op with no player.
- In `cvglVideoPlayer`: `std::atomic<bool> m_hold`, `setHold`/`getHold`. A held frame
  (`m_heldFrame`) touched only by the player thread. At each fps tick, after the existing pause
  check:
  - a pending seek (`manual_frame`) is consumed as now, and the bound becomes `< nFrames` (it was
    `<= nFrames`, which seeks one past the last frame);
  - **held:** if a seek was consumed this tick or nothing is held yet, read one frame as usual
    and keep a copy in `m_heldFrame`; otherwise do not read, and deliver `m_heldFrame.clone()`.
    It has to be a copy every time, because the CV pipeline moves the buffer it is given;
  - **not held:** release `m_heldFrame` and read as now.
  Engaging hold therefore shows the next frame, a one-frame step. Seeking while held shows the
  frame sought, which makes the frame slider a scrubber. Releasing continues from the frame
  after the held one.
- `getCurrentFrame()` returns an atomic position the loop updates after every read (index of the
  frame delivered). It no longer calls `cap.get` from the caller's thread, since `VideoCapture` is
  not thread-safe and the panel would read it every frame. `getNumFrames()` returns `nFrames`,
  set before the thread starts.
- No unit test for the loop (timing and a file it would need); `cvgl_tests` must still pass, and
  hold is checked by hand on a video file.

## Esc

Bare esc currently quits: `cvglContext::shouldClose()` also tests `glfwGetKey(ESCAPE)`, with
sticky keys on. Change: `shouldClose()` tests only `glfwWindowShouldClose`; drop the sticky-keys
line and the never-called `processInput` in `cvglCallbacks.cpp`. Quit is cmd+esc, window close,
Ctrl-C or SIGTERM, all through `stop()`. The legacy servers (`zhdk`, `basic`, `animism`, not built
by default) lose their esc quit.

## Docs

`CHANGELOG.md`; `ARCHITECTURE.md` :35 (shutdown paths list Esc) and §7d (shortcut list and the
printed reserved-keys line).

## Decided against

- **A `.lua` log in the project.** The cue watcher is recursive and reloads the current cue on any
  modified `.lua` (`CueRunner.cpp:85,156`). Every save would re-run `init` over the tweaks.
- **A skip list in the printer.** The parameters that misbehave on replay are fixed at the source
  instead (`/model/path`, `/video/movie/frame`).
- **Diffing against the cue's `init` bundle plus a boot snapshot.** Two baselines, two kinds of mark;
  "changed since this cue's settings were applied" is one baseline and the question being asked.
- **A save timestamp in the file body.** It would change the text every autosave; the mtime has it.
- **Keeping `/video/movie/frame` out of the dump** (write-only, or a new `Parameter` flag). A
  playback position looked unsafe to replay, but with hold it is how a cue picks a still, and a
  cue starting a video at a given frame is legitimate. The only fault was the getter returning 0.
- **Hold in the frame handler, for every source.** For a video the decoder would keep advancing
  underneath, so releasing would jump ahead and seeking while held would show nothing. For video
  it has to stop the player.
- **Hold or pause for live cameras, and a pause control.** Not now. Every camera already has
  `pause()`, but a paused source sends no frames, so CV stops and cue `init` settings wait. Camera
  hold would be the frame-handler version above, a separate change if wanted.

## The patch form (agreed 2026-12-11)

Status: built 2026-12-11, tests pass; run in the app (sc-dev, feedback-test), where it printed a
patch. Not yet reported: a print pasted back into a cue.

Since the GL patch (`compositing-framework-plan.md`), a cue starts from the app's start values, so
most of the block above does nothing when it is pasted. **Cmd+P and "Print settings" now print what
the cue has to send, with its GL as a `lib.gl` patch**; the log keeps the full list.

### Agreed

- The patch form goes to the console and the clipboard **instead of** the full block. Rejected:
  printing both (the patch would be buried under 150 lines).
- All `/video/` and `/anim/` lines, as before: they do not reset between cues, so a line left out
  takes whatever the previous cue set. Rejected: only the changed ones.
- It is a fresh patch: the names, comments and logic of a patch written by hand are not known. The
  `was` marks show which numbers to copy over.
- Any `/gl/` setting the patch form cannot express is a plain line in the block above it, so nothing
  is lost.

### What it prints

```lua
output:set({
    -- Main
    ["/video/source"] = 0,
    -- CV Analysis
    ["/cv/denseflow/thresh"] = 5.2, -- was 4.728
})

local p = require("lib.gl").patch()
local _input = p.target("_input")
local lumakey = p.lumakey(_input, { fade = 0.113, luma = 1, tol = 0.08 }) -- tol was 0.069
local motion = p.motion{ fade = 0, tol = 0.763 }
local mask_combine = p.mask_combine(lumakey, motion)
local feedback = p.feedback(_input, { displace_amt = 1, fb = 1, pregain_mask = mask_combine })
p.flow{ method = 2 }
p.frame{ to = { _input, "screen" } }
p.layer(1, feedback)
output:set(p:settings())
```

- **The block** holds every captured entry (what the full list holds) that no cue start resets, and
  of those it does reset (`/gl/`, `/cv/`) the ones that differ from their start value *or* from the
  baseline. The second, so that a setting the cue sent and the panel put back at its start value
  still shows its mark. Of the `/gl/` ones, only those the patch leaves out. No block if it is empty.
- A changed `/gl/chain` is three comment lines under the patch's first line, the old chain and the new (no call
  holds the chain, so there is no line to mark; a removed operation shows nowhere else):

  ```lua
  local p = require("lib.gl").patch()
  -- the chain changed since the cue started:
  --   was: _input lumakey mask_combine feedback
  --   now: _input lumakey mask_combine rgb_split
  ```
- **The patch**: no patch if no `/gl/` setting qualifies, or if it could not be written (then all of
  them are in the block).
- `formatSettingsBlock` opens with `output:set({` (it was `outputBundle:set({`), in the log too.
- Clipboard: block and patch. Console: the same, under the baseline line. Log: as before.

### Lua: `gl.patch_code(now, start, was)`

In `lib.gl`, where the names and the rules are. `now`, `start` and `was` are tables of address ->
value: the `/gl/` settings as they are, at app start, and (or nil) at the baseline. Returns the
patch's code ("" for none) and the list of changed addresses it left out.

It makes the patch for real on a `gl.patch()`, writing each call down as it is made: the chain's
entries in order (`motion` just before the first call that reads it), then settings-only owners,
then drawables in draw order. Then it checks: every setting the patch sends must be the value in
`now`. If one is not, or a chain entry could not be made, there is no patch and every changed
address is left out. What a patch accepts is thus decided in one place, the patch's own calls.

A changed setting that a call cannot say (a mask that is not an image of this patch, `to` nowhere)
is left out of the call; a drawable whose call fails is left out whole (a tuned layer with no tex).

### C++

- `ParameterRegistry`: `const ParamValue *startValue(address) const` (null if none; the first one
  registered for the address) and `bool isReset(address) const` (some `addReset` prefix covers it).
- `SettingsDump`: `SettingsBaseline` becomes `SettingValues` and `baselineOf` `valuesOf`, as the
  same map now also holds start values. New:
  - `std::string formatLuaTable(const SettingValues &)`: `{ ["<address>"] = <value>, ... }`.
  - `struct PatchCode { std::string text; std::vector<std::string> left; };`
  - `using PatchWriter = std::function<std::optional<PatchCode>(const SettingValues &now, const
    SettingValues &start, const SettingValues *was)>;`
  - `std::string formatCueSettings(const ParameterRegistry &, const SettingValues *baseline, const
    PatchWriter &)`: the text above. `nullopt` from the writer: every `/gl/` entry stays in the block.
- `CueRunner::patchCode(now, start, was)`: under the Lua lock, runs `return
  require("lib.gl").patch_code(<now>, <start>, <was or nil>)`. An error is one line on stderr and
  `nullopt`. Values cross as text (`formatLuaTable`), so a float arrives as its shortest decimal and
  prints as the panel shows it.
- `LuaCoreProcess::printSettings`: `formatCueSettings` to the console (after the baseline line) and
  the clipboard; `settingsReport()` to the log, unchanged.

### Tests

- `test_gl_patch.lua`: `patch_code`'s text is *run* and its settings compared with `now`.
- `cvgl_tests`: the new registry and `SettingsDump` functions, and `CueRunner::patchCode` through a
  real Lua state.
