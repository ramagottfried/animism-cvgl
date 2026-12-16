# cvgl changelog

Changes worth knowing about anywhere in the project, not only in Lua: the Lua-facing
API (the shared libraries under `lua-lib/lib/`, and the globals and event sources the
engine hands a cue), and engine, build and tooling behavior that changes how the app
runs or how you run it. Newest first.
Open items are collected in [Future improvements](#future-improvements) at the end.

## 2026-12-16 — hands: `mediapipe_hand`, and the table of model kinds

Step 4 of `docs/ml-models-plan.md`. `models/mediapipe_hand.json` (`decoder.kind` `"mediapipe_hand"`,
set `"mediapipe_hand"`, selected in `/cv/models`) finds hands with MediaPipe's palm detector, crops
each (rotated, scaled) into the landmark network and, on the next frame, crops each hand from its
last landmarks; the detector runs only while fewer than `max_instances` hands are tracked. 21 named
points per hand (`wrist` ... `pinky_tip`), score = the hand's presence, ids from tracking (a hand
keeps its id while tracked, ids are never reused). Settings: `/cv/mediapipe_hand/max_instances`
(2, 1-8), `/cv/mediapipe_hand/min_score` (0.5: below it a hand is not reported and stops being
tracked), `/cv/mediapipe_hand/detect_score` (0.5, the palm detector's). The model copies the whole
frame to its thread and does the crops there. Test cue: `proj/ml-dev/mediapipe-hand-test.lua`.

Lua: `analysis:instance_label(set, i)`, the instance's label (`"left"` / `"right"` for a hand), nil
when the set has none. The label is MediaPipe's own, not inverted: it describes the hand as it
appears in the frame (measured on MediaPipe's test image), so with a flipped camera it is the
performer's other hand. To show performers a mirror, flip the view (`screen.views[].flip`) and leave
the camera unflipped; `proj/ml-dev/config.json` now does that.

Descriptions: a network is now a block (`model`, `color`, `mean`, `std`, `source`, `sha256`, `fit`
when the block takes one, optional `size`): the top level of an `image` or `movenet` description,
`detector` and `landmarks` in a `mediapipe_hand` one (`landmarks` has no `fit`: the crop is its
input). `decoder.labels` names a set's labels (two for a hand: MediaPipe's Left, then Right).
`scripts/fetch_models.py` fetches every network block of a description, one line per block.

C++: the kinds are one table, `src/cv/models/ModelKinds.cpp` (a name and a factory); a points kind
is a `PointsKind` that a `PointsModel` runs (the thread, selection, newest-wins and newest result are
the `PointsModel`'s). `image` and `movenet` moved onto it with no change in behavior. The
`Kind` enum and the per-kind fields of `ModelDescription` are gone: `ModelFile`, `NetworkBlock` and
the per-kind `parse...Description` replace them. How to add a kind: `docs/adding-a-model.md`.

## 2026-12-15 — points models: pose with MoveNet (`/cv/models`)

Step 3 of `docs/ml-models-plan.md`. A description with `decoder: { kind: "movenet", points: [...] }`
(`models/movenet.json`: 17 named points) is a points model, not a `/cv/process` processor: selected
by the new `/cv/models` (names separated by spaces, `"none"` at app start; a points name in
`/cv/process`, or an image name in `/cv/models`, is refused naming the right setting). Each runs on
a thread of its own on the newest frame; its newest result is attached to every analysis frame. Per
model: `/cv/<name>/min_score` (default 0.2) and `/cv/<name>/track_radius` (default 0.2).

Lua, on `analysis`, the set being the model's name: `num_instances(set)`, `num_points(set)`,
`point_index(set, name)`, `point_x` / `point_y` / `point_score(set, i, k)`, `instance_id(set, i)`,
`instance_score(set, i)`, `box(set, i)` (centre x, centre y, w, h), and `instances_started(set)`,
`instances_continued(set)` (1-based indices), `instances_ended(set)` (ids). Positions are 0-1 of the
frame, y up, as `contour_points`; a point in the padding lies a little outside 0-1. Ids count up from
0 per set and are never reused. The three event lists compare ids with the last frame the cue ran
(timer and osc ticks see the same lists; handle them on `"frame"`). An unknown set or point name is
a Lua error listing the known ones; a frame with no point sets at all (no CV) reads every set as
empty. The inspector shows `/<name>/count`. Test cue: `proj/ml-dev/movenet-test.lua`.

Every description now has a required `"fit"` (`"stretch"` or `"pad"`: scaled to fit, centred, the
rest black, the border taken off the output) and an optional `"size": [W, H]` for a network whose
input size is free (refused when the network fixes it). `selfie.json` and `pphumanseg.json` gained
`"fit": "stretch"`; a description without `fit` is refused. A points kind accepts an NHWC and an
int32 input.

Lines drawn by `line_extrude` (`lua_shape`, `lua_bezier`, the auto hull and min-rect) now draw a
path that turns straight back on itself, as the skeleton does along each limb: `line_extrude.vs`
averaged the two directions at a corner, which is zero at a reversal, so both segments meeting
there vanished.

## 2026-12-15 — described image models (`models/<name>.json`)

Step 2 of `docs/ml-models-plan.md`. A JSON file in a folder `paths.models` lists (default
`["models/"]`, like `paths.shaders`) describes a segmentation network: its file, colour order, mean
and std (0-1 units), `decoder: { kind: "image", channel }`, and `source` and `sha256` for the fetch
script. Every description is loaded at boot (a wrong one prints a red `not loaded` line) and offered
by its file stem in `/cv/process` (`"basic selfie"`), as a `ProcessorImageModel`. Its mask (the
decoder channel, resized to the frame, 0-255) is a stat layer named `<name>`
(`analysis:layer_stat_mean("selfie", i)`); first in `/cv/process`, its contour image is the mask
above `/cv/<name>/threshold` (default 128), published as `cv_mask`, with the soft mask as
`cv_display`. Shipped: `selfie` and `pphumanseg`; test cues in `proj/ml-dev/`. Network files are
gitignored: a fresh clone runs `python3 scripts/fetch_models.py` once (a description with no network
file prints one yellow line and is skipped). `lua_core` makes its `CVPipeline` in `init()`, after the
config loads.

## 2026-12-14 — a model path may name a `.tflite` file

`ModelRunner` picks the importer by extension: `.tflite` loads with OpenCV's
`readNetFromTFLite`, anything else with `readNetFromONNX` as before. MediaPipe publishes its
models (face mesh among them) only as `.tflite`; the load check in `docs/ml-models-plan.md`
lists which candidate files load and run under OpenCV 5.1. Applies to every `<prefix>/path`
setting, `/cv/texturesynthesis/path` today.

## 2026-12-14 — ONNX models run through `ModelRunner`

Step 1 of `docs/ml-models-plan.md`. `ProcessorTextureSynthesis`'s network handling moved into
`ModelRunner` (`src/cv/models/`), the class every model in that plan will run through: the network
and its lock, the `<prefix>/path` setting with its deferred reload (setting the loaded path again
does not reload), the default path resolved against `$ANIMISM_ROOT`, and the layer names. The
processor keeps its input preparation, its output decoding and its layer selection. Nothing changes
for a cue or a config: the `/cv/texturesynthesis/*` addresses, defaults and ranges are the same.
Two log lines name the model instead of saying `[ONNX]`: `[TextureSynthesis] Network is empty - no
model loaded` and `[TextureSynthesis] Forward failed for output '...'`.

Fixed on the way: under OpenCV 5.1 TextureSynthesis showed nothing for any layer, the default
included, and printed `Forward failed ... tensor '/0/0.0/Conv' is not found in the graph` every
frame. OpenCV 5's `forward(name)` takes a layer's output TENSOR name, and the list came from
`getLayerNames()`, which gives node names. The list is now every layer's output tensors, so
`/cv/texturesynthesis/layer` reads and takes names like `/0/0.0/Conv_output_0`, the boot print
is headed `Outputs (n)`, and the network's final output is the last entry, `output`.

## 2026-12-14 — a fresh clone configures without the DeckLink SDK

`cmake -B build` used to fail on any machine without the Blackmagic DeckLink SDK beside the repo,
because `WITH_BLACKMAGIC` is on by default and its sources were added unchecked. The SDK cannot be
in the repo, so now, when it is not found, CMake warns and builds without DeckLink (a `decklink`
camera in a config is skipped with a warning at startup, as before with the option off). Where the
SDK lives is the cache variable `DECKLINK_SDK_ROOT`, default `../Blackmagic DeckLink SDK 12.4`;
`-DWITH_BLACKMAGIC=OFF` still turns it off outright and silences the warning.

`camera_probe` is built on macOS only: it asks AVFoundation for device names, so elsewhere it could
not compile, and on Linux it stopped the whole build. `midi_probe` is unchanged.

## 2026-12-14 — Ctrl-C no longer hangs in an OSC listener

The `UDPServer` listener thread (OSC in, and SuperCollider's replies) treated a failed `select()` as
"a packet is waiting". When Ctrl-C or SIGTERM landed on that thread, `select()` returned `EINTR` and
the thread blocked in `recvfrom()` on an empty socket, so shutdown could not join it until a packet
arrived or a second Ctrl-C forced the quit. It now goes back round the loop on `EINTR`, stops on
other `select()` errors, and skips a `recvfrom()` that failed rather than parsing its `-1` as a
length. Also: the timeout is reset every pass (Linux's `select()` zeroes it, which spun a core), and
the stop flag is atomic.

## 2026-12-13 — the cue list

The inspector in `lua_core` has a "Cue" menu at the top. Closed, it shows the current cue; open, it
lists the current cue first as `0  <name>` when it is in neither list, the cue order
(`<n>  <name>`), then the cues in `lua-lib/cues` by canonical name. Choosing an entry enters that
cue (as `/cue <n>` or `/cue "<name>"`); choosing the current one does nothing. The console's `l`
prints the same list, `*` marking the current cue.

- `CueRunner::cueList()` returns a `CueList` snapshot (`src/lua/CueList.hpp`) under a mutex of its
  own, never the Lua lock, so the render thread does not wait on a tick. The order, number and
  name are refreshed at the end of every cue load; the shared names by a scan of the folder at
  startup and by the file watcher on any Add, Delete or Move under it (a rescan only; no reload).
- `~CueRunner` ends the file watcher before its other members.

## 2026-12-13 — the cue console, in `lua_core` too

`lua_cli`'s prompt is now `cue_app::CueConsole` (`src/app/CueConsole.{hpp,cpp}`), a thread both apps
run when stdin is a terminal (`rlwrap ./launch_animism.sh sc-dev`). Commands as in `docs/lua-cli.md`.

- **`/address args` lines** are an OSC message handled as if it had arrived on the OSC port:
  `/gl/lumakey/tol 0.3`, `/cue "dev/foo"`, `/anim/...`. An integer token is int32, another number
  a float, anything else a string (`"two words"` keeps spaces). A malformed line prints its error
  and sends nothing.
- **`q` and Ctrl-D no longer quit.** `q` is Lua like any other line. Ctrl-D closes the console
  (`console closed; Ctrl-C quits`); Ctrl-C quits both apps, gracefully.
- Reading is `select()` on stdin and a wake pipe, not `std::getline`. `RestartCalls` is gone:
  `installShutdownSignals()` always installs with `SA_RESTART`. `lua_cli`'s `repl()` is `run()`,
  which waits for Ctrl-C/SIGTERM; with no terminal it runs with no console.
- `lua_core` stops the console first in `stop()`, before freeing the app's voices.

## 2026-12-13 — cues by name

A cue file can be loaded by name, whether `set-cue-order` lists it or not:

- `c test-speakers` or `c dev/foo` in `lua_cli`; `/cue "dev/foo"` over OSC; `"default_cue":
  "test-speakers"` in the config's `lua` block (a number still works).
- A name is found in the project's cue folder, then in the new `lua-lib/cues/`, which holds cues any
  project can use. `dev/foo`, `dev/foo.lua` and `dev.foo` are one cue. A name with no file, or one
  leaving those folders (`..`, absolute), is refused and the running cue keeps running.
- A cue the order does not list has number 0 (`/anim/cue/current`, the prompt). `n` from it goes to
  cue 1.
- The current cue is held by name: a save, an SC boot or `r` loads that file again, so editing
  `set-cue-order` while on a cue no longer lands you on whichever file now sits at your number.
- Cue names are no longer looked up through `package.path`, so a cue named like a library module
  (`gl`, `easing`) loads the cue file.
- Saving a file in `lua-lib/cues/` reloads the current cue.
- Config: a relative `lua.cue_directory` containing `cues` that does not exist is still taken as
  project-relative; other paths containing `cues` (`lua-lib/cues`) now resolve like any repo path.
- `CueRunner`'s constructor takes `sharedCueDirectory` after `cueDirectory`; `CueManager:load_cue`
  and `name_at` are replaced by `lookup` and `load`.

Plan: `docs/cue-by-name-plan.md`.

## 2026-12-11 — editor help for the GL patch

A `lib.gl` patch now gets the help the SC patch has, in any editor running lua_ls:

- `p.` lists the operations, drawables and layers, each with a one-line description and its call
  with every setting at its start value.
- Inside a call's `{ }`, completion offers that call's settings, each with its description, range
  and start value: `p.lumakey(image, { ... })`, `p.frame{ ... }`, `p.layer(2, image, { ... })`.
- In an image argument, `"` offers `"camera"`, `"camera_<n>"` and the `"cv_<name>"` textures;
  `op = "` offers mask_combine's choices.
- The editor flags an unknown `p.<name>`, a string that is not a source, a target where a mask is
  wanted, a mask where a target is wanted, and a layer that does not exist. It does not flag a
  misspelled settings key (lua_ls does not check those): the patch still raises its error when the
  cue runs.

At boot `lua_core` writes the project's `gl_types.lua`, beside `osc_types.lua` and like it only when
the text changed. `lib.gl` makes it (`types_code`), so your own shader operations are in it, with
their `DESCRIPTION`. Without the file (a project lua_core has not booted yet) the editor reports
`p.lumakey` as an undefined field. The hand-written half is `lua-lib/lib/gl/types.lua`, and
`gl.patch()` now returns a `GlPatch`.

In the nvim setup, `<leader>sa` on a GL patch's `p.<name>` line inserts that call's settings table,
each setting at its start value with its description. Plan: `docs/gl-patch-completion-plan.md`.

## 2026-12-11 — Cmd+P prints what the cue has to send, its GL as a patch

Since a cue now starts from the app's start values, most of the 150 lines Cmd+P printed did nothing
when pasted. **Cmd+P** and **Print settings** now print only what a cue has to send, and write its
GL as a `lib.gl` patch:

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
p.layer(1, lumakey)
output:set(p:settings())
```

- The block holds every `/video/` and `/anim/` setting (they stay from one cue to the next), and the
  `/cv/` ones that are not at their start value or were changed since the cue started. A `/gl/`
  setting a patch cannot say is there too.
- It is a new patch, not an edit of the cue's own: names, comments and logic written by hand are not
  in it. When only a number moved, copy it from the `-- was` marks.
- It goes to the console and the clipboard. The run's log still has every setting. Both now say
  `output:set` (it was `outputBundle:set`).

## 2026-12-11 — the GL patch, and every cue starts from the same picture (breaking)

**A cue's picture no longer depends on the cue before it.** When a cue starts (its file has loaded
and its `init` ran without an error), every `/gl/` and `/cv/` setting it does not send in that first
tick goes back to its value at app start. `/video/` and `/anim/` settings stay.

- **Only the camera image starts on**, so that is what a cue that sends no GL shows. A cue that
  counted on another drawable being on enables it:

  ```lua
  output:set{
    ["/gl/hull/enable"] = 1,         -- likewise hull/filled, minrect, lua_shape, lua_bezier,
    ["/gl/defect/line/enable"] = 1,  -- defect/line and defect/dot
  }
  ```

  For black, switch the camera image off: `["/gl/frame/enable"] = 0`, or in a patch
  `p.frame{ enable = false }`.

- **Saving a cue undoes what was tuned in the panel** and not copied into the cue. `Cmd+P` prints it.
- **Trails are emptied when a cue is entered**, and kept when it is loaded again (a save, the reload
  key, SC booting).
- A cue whose file or `init` fails does not start, and nothing is reset.

Three new actions do this, and can be sent from a cue or from outside: `/gl/reset` and `/cv/reset`
(every setting the same bundle does not name goes back), and `/gl/clear` (empties all trails). In any
bundle, resets apply first, then settings, then actions.

**`lib.gl` writes a cue's GL as expressions**, in place of `/gl/chain` and a list of addresses:

```lua
local gl = require("lib.gl")
local p = gl.patch()

local input = p.target("_input")
p.frame{ to = { input, "screen" } }
p.flow{ method = 2 }

local key    = p.lumakey(input, { luma = 1, tol = 0.069, fade = 0.113 })
local moving = p.motion{ tol = 0.763, fade = 0 }
local mask   = p.mask_combine(key, moving)
local loop   = p.feedback(input, { fb = 1, displace_amt = 1, pregain_mask = mask })

p.layer(1, loop)
output:set(p:settings())
```

Drawing with a drawable switches it on, an operation is listed in `/gl/chain` where it is called, and
a setting is its address with `_` for `/` (`/gl/feedback/pregain/mask` is `pregain_mask`). What the
patch does not mention is at its start value. A wrong name, or an image where it cannot go, is an
error at the line that made it. `p:print()` shows the addresses. In `update`, plain addresses
(`/gl/lumakey/tol`) work as before. The reference is the comment at the top of
`lua-lib/lib/gl.lua`; `proj/sc-dev/feedback-test.lua` is a full example.

Also:
- `/gl/lua_bezier/resolution` is in the panel, limited to 1-256.
- A user operation's file can't be named `reset`, `target`, `settings` or `print`.
- The first cue now starts after the scene and its parameters exist. Before, its first settings could
  be sent too early to apply.
- What a cue's `init` sends is applied once. Before, it was applied again at the next camera frame,
  which could overwrite what the first `update` had set, and a trigger in `init` fired twice.

## 2026-12-11 — DenseFlow's optical flow runs on the CPU

It ran on the GPU (OpenCL), which is slower on an M5 Max. `/cv/denseflow/gpu` (off by default) puts
it back there, for hardware where that is faster. It can be switched while running.

Time per 1080p frame for `basic denseflow`, M5 Max, median:

| `/cv/denseflow/preset` | CPU | GPU | CPU, `/cv/resize` 0.5 | GPU, `/cv/resize` 0.5 |
|---|---|---|---|---|
| 0 | 10.4 ms | 18.2 ms | 4.7 ms | 14.2 ms |
| 1 | 18.1 ms | 29.9 ms | 8.2 ms | 19.1 ms |
| 2 | 48.5 ms | 50.1 ms | 17.2 ms | 27.0 ms |

Each frame's flow also starts from nothing. Before, after a frame whose analysis was dropped, it
started from that frame's flow.

## 2026-12-11 — several CV processors at once (breaking)

`/cv/process` lists the CV processors to run. It replaces `/cv/use/preprocess`, and one name alone
does what it did there.

```lua
["/cv/use/preprocess"] = "basic",      -- before
["/cv/process"] = "basic",             -- now
["/cv/process"] = "basic denseflow",   -- Basic's contours, with DenseFlow's flow
```

The first processor finds the contours (and makes `cv_mask` and `cv_display`). Every one's layers are
measured over them, so here each blob has its color, its focus and its motion:

```lua
for i = 1, analysis:num_contours() do
  local vx     = analysis:layer_stat_mean("flow_x", i)
  local moving = analysis:layer_stat_mean("moving", i)
end
```

- **`layer_stat_mean`, `layer_stat_var` and `layer_stat_max` take a layer's name**, or its index as
  before. A name that was not measured reads 0.
- **`moving`** is a new DenseFlow layer: its mean is the share of the contour's pixels that move, 0
  to 1. The flow layers average over the moving pixels only (those above `/cv/denseflow/thresh`), so a
  few stray ones in a still blob read as motion; `moving` tells them apart.
- Of two layers with one name (`edge_strength`, `intensity`), the first in the list is kept.
- Changing the first processor restarts tracking. Changing only the others does not.
- A list that can't run leaves the running processors as they are and prints why: an unknown name,
  `none` with others, or `texturesynthesis` with others.
- **Canny's color layers follow `/cv/color_mode`** like the other processors', so they are now
  `l a b` by default. They were always `b g r`.
- The panel and the settings dump show the settings of every running processor.

## 2026-12-11 — each CV processor has its own addresses (breaking)

A CV processor's settings are at `/cv/<processor>/<setting>`, with the names `/cv/use/preprocess`
takes. Before, several processors answered to one address (`/cv/thresh` set five), which cannot work
once more than one runs at a time.

```lua
["/cv/use/preprocess"] = "denseflow",
["/cv/denseflow/thresh"] = 4.728,   -- was /cv/thresh
["/cv/denseflow/preset"] = 0,       -- was /cv/flow/preset
```

| before | now |
|---|---|
| `/cv/thresh`, `/cv/invert`, `/cv/gauss/sigma`, `/cv/erosion`, `/cv/dilation` | `/cv/<processor>/thresh`, ... |
| `/cv/flow/preset` | `/cv/denseflow/preset` |
| `/cv/texture/sigma` | `/cv/textureenergy/sigma` |
| `/cv/seg/*`, `/cv/filter/*`, `/cv/temporal/alpha`, `/cv/unsharp/amount` | `/cv/graphseg/*` (`scale`, ..., `filter/radius`, ...) |
| `/cv/model/*` | `/cv/texturesynthesis/*` |

`/cv/canny/*` and `/cv/seeds/*` are as they were, and so is every `/cv/` address not listed.
`/cv/color_mode` is now one value for all processors. A cue that sends an old address gets one
warning in the console. A value no longer carries over to another processor; a cue that switches
between them can build the address: `"/cv/" .. name .. "/thresh"`.

## 2026-12-11 — many contours: shapes are measured faster

`ContourSet::measureShapes` queued a task for every contour, which took longer than measuring it.
It now queues one per pool thread. At 1080p, 200 contours take 0.1 ms instead of 0.6, 2,000 take 0.3
instead of 5.9, and 11,700 take 0.6 instead of 34. The numbers are the same.

## 2026-12-11 — a contour inside another has pixel stats

A contour's pixel stats (`layer_stat_mean(...)`, `focus(i)`, ...) are measured over everything inside
its own outline. Before, each pixel counted for one contour only, so an island in a ring's hole read 0
everywhere, `focus` included, and with `/cv/parents_only` off a ring left out its hole. Now the island
reads its own pixels, and the ring's numbers include the hole and the island. For SEEDS, a region
around others includes their pixels.

## 2026-12-11 — Canny's and SEEDS's pixel stats; a processor only makes images

**Canny.** Its stat layers are now `b g r edge_strength intensity edge`. They were `r g b edge`,
which had red and blue swapped (frames are BGR), and `focus(i)` was always 0 because the two focus
layers were missing. A cue reading Canny's layers by index moves: blue is 1 and red is 3.

**SEEDS.** Each contour's stats are measured over the contour's pixels, like every other
processor's. They were the merged superpixel's own, accumulated while segmenting. The layers keep
their names and order; the numbers shift a little (the one-pixel boundary no longer counts, and
`edge_strength` and `intensity` come from gray, not from Lab's L).

**Engine.** `ICVProcessor` now only makes images: `analysisInput()` returns the image contours are
found in and a function that makes the named layers (`StatLayer`) their stats are measured over.
`ContourSet` (`src/cv/ContourSet.hpp`, owned by `CVPipeline`) finds, measures and tracks the
contours, and owns `/cv/track_radius`, `/cv/min_size`, `/cv/max_size` and `/cv/parents_only` (same
addresses). A layer has its own mask, and a layer or mask of the wrong size prints an error and
leaves the frame without pixel stats rather than reading out of bounds. Tracking history lives in
one place and empties itself when a frame's tracking restart count differs.

**Shutdown.** `CVPipeline::shutdownWorkers()` no longer nulls a pool pointer the analysis threads
may be reading: the analysis pool is the last member and is joined first, so frames still queued
finish measured.

## 2026-12-10 (d) — A target's name in `/gl/chain` starts with `_`

**Breaking.** The names you make up in `/gl/chain` (the targets, which things draw into) now start
with `_`; every other word must be an operation.

```lua
out:add("/gl/chain", "input lumakey feedback")    -- before
out:add("/gl/chain", "_input lumakey feedback")   -- now
out:add("/gl/frame/to", "_input screen")
```

A misspelt operation (`feedbak`) used to become an empty target without a word; now it is ignored
with the warning `'feedbak' is not an operation (a target's name starts with _)`. A new `.fs` file
can no longer take over a target of the same name: an operation's name may not start with `_`.

The defaults follow: `/gl/chain` is `_input lumakey mask_combine`, `/gl/feedback/in` and
`/gl/lumakey/in` are `_input`. A saved or typed `input` has to become `_input`. Operations keep
their names and addresses.

## 2026-12-10 (c) — Persistent user operations: a shader that reads its own last frame

A user operation (a `.fs` file `/gl/chain` can list) whose header says `"PERSISTENT": true` can
read what it drew the frame before, as the image `LASTFRAME`, through the same `IMG_*` functions as
an image input. Trails, echoes and other accumulating effects are now a shader file, beside the
built-in loop and with their own decay. `shader-lib/trails.fs` is one:

```glsl
vec4 c = IMG_THIS_PIXEL(inputImage);
float k = decay > 0.0 ? pow(0.001, TIMEDELTA / decay) : 0.0;
FragColor = c + IMG_THIS_PIXEL(LASTFRAME) * k * (1.0 - c.a);
```

```lua
out:add("/gl/chain", "_strokes trails")         -- `_strokes` is a target
out:add("/gl/lua_shape/to", "_strokes screen")  -- draw into it, and on the screen as before
out:add("/gl/trails/inputImage", "_strokes")
out:add("/gl/trails/decay", 4.0)                -- seconds to -60 dB
out:add("/gl/layer/1/tex", "trails")
out:add("/gl/layer/1/enable", 1)
```

- It runs every frame while listed, read or not, as `feedback` does, and starts empty when listed.
- `LASTFRAME` is transparent past the screen's edge. A value that reaches infinity or NaN stays
  until a clear.
- `/gl/<name>/clear` and the new `/gl/feedback/clear` empty the trails (no argument, or a number
  above 0). Neither is in the panel.
- Saving the file keeps what it has accumulated; adding or removing `PERSISTENT` needs a restart.
- An operation's input may no longer be named `clear` or `LASTFRAME` (the file is refused).

Design: `docs/compositing-framework-plan.md`, G5 spec.

## 2026-12-10 (b) — `Scene` split into classes

No behaviour change, except that when one save batch changes a built-in shader's file and an
operation's, the built-ins' log lines print first. `Scene` keeps the compositing (`/gl/chain`
planning, passes, drawables) and owns four new classes in `src/gl/scene/`: `ShaderLibrary` (shader
specs and files, reload on save), `UserOperations`, `FlowField` and `Sources` (camera and CV
textures, placements). A new built-in shader is registered in `ShaderLibrary::defineShaderSpecs`.
Design: `docs/scene-split-plan.md`.

## 2026-12-10 (a) — `src/gl/` sorted into the GL toolkit, `gl/scene/` and `gl/window/`

No behaviour change; include paths change. `src/gl/` keeps the GL toolkit (shaders, textures,
framebuffers, `Screen`, meshes, `Drawable`, `ShaderSpec`, `Renderer`). `Scene` and what only it
uses (`StandardShaderSpecs.hpp`, `IsfOperation`, `ContourGeometryExtractor`) are in `gl/scene/`,
with `Scene.cpp` split by area into `Scene.cpp`, `SceneChain.cpp`, `ScenePasses.cpp`,
`SceneParameters.cpp`, `FlowField.cpp`, `Sources.cpp`, `ShaderLibrary.cpp` and
`UserOperations.cpp` (`docs/scene-split-plan.md`; the last four are classes, see (b)). `GLWindow`,
`Views`, `Recorder` and `Recording` are in `gl/window/`. `RenderContext` and `common_uniform` moved into `ShaderSpec.hpp`, so the toolkit includes neither folder.
`gl/DrawCommand.hpp`, unused since Lua drawing became the `/gl/lua_shape/points` and
`/gl/lua_bezier/points` parameters, is deleted.

## 2026-12-09 (h) — The headless SC test harness moved to the SuperCollider repo

`tests/sc/`'s harness (`run.sh`, `parse.sh`, `lib/harness.scd`, `lib/panprobe.scd`, fixtures) and
the 21 files that test the SC framework itself (panning, sends, receives, ambisonics, sample
watching, `bench_*`, `probe_hoa_w`, `probe_vbap`) now live in the SuperCollider repo's `test/`,
run there with `./test/run.sh`. What stays here are the 12 files that check server behavior
this repo's messages rely on (buffers, `/b_setn`, groups, `In.ar`, chains). `./tests/sc/run.sh`
and `./tests/sc/parse.sh` are now wrappers that run them through that harness: they need the
SuperCollider repo at `$SC_ROOT` (default `~/Documents/SuperCollider`). `~scRoot` in the harness
is derived from where the harness lives, so `SC_ROOT` now only tells a test file and the wrappers
where that repo is. The runner takes `SC_TEST_DIR` to run another folder's `test_*.scd`.

## 2026-12-09 (g) — Boot scripts name no home path

The `sc-dev`, `sc-basic` and `svg-score-player` boot scripts reach the SuperCollider library as
`"~/Documents/SuperCollider/...".standardizePath`, and load samples that are not part of that
library from the project's own `media/` folder (`~projDir +/+ "media/<file>"`, gitignored like
movie clips). `~projDir` is set before `~samplePath` for that reason. Put the sample files there
to boot with them: `GazzillionEar.mp3` in all three, `bsn_tele_44.aif` in `sc-dev` and `sc-basic`.

`tests/sc/` finds the SuperCollider repo through one setting, `~scRoot` in `lib/harness.scd`:
`$SC_ROOT`, else `~/Documents/SuperCollider`. It replaces `panprobe.scd`'s `SC_PP_ROOT` and the
hard-coded home paths in the other files.

## 2026-12-09 (f) — A movie camera's `path` resolves like other config paths

`cameras[].path` for a `"movie"` entry now goes through `ConfigLoader::rebasePath`: a relative
path is looked up in the project folder, then the repo root, then `$ANIMISM_ROOT`; an absolute
one is unchanged. Before, it reached OpenCV raw and a relative path resolved against `build/`.
The bundled configs (`basic-test`, `apo-basic-send`, `servers/lua_core`) now name
`media/<file>.mov` in their project folder instead of a home path; put the clip there to use it.

## 2026-12-09 (e) — `test_cue_args.lua` checks `d.<def>` stages

- **Fixed:** `servers/tests/lua/test_cue_args.lua` checked no arguments at all. Cues build stages
  with `lib.sc.defs` (`d.<def>(name, args, opts)`) rather than `{ def = ..., args = ... }` literals,
  which were all it read. It now reads those stages too (`d` being any local bound to
  `require("lib.sc.defs")`), with d.phrase's short form counted as `val` and the extra keys it lifts
  off the `sc_lib.phrase{...}` spec (`modDepth`, ...) checked against the `phrase` def, refusing a
  curve-owned control as d.phrase does. A `to = "<stage>.<control>"` cable counts as sending that
  control, for the `unset` advisory only. `--[==[ ]==]` comments are stripped.
- The committed `proj/*/synth_controls.lua` date from 2026-10-23, before the `val_` prefix was
  dropped, so the run now fails every d.phrase stage until SC is booted for each project to
  regenerate them.

## 2026-12-09 (d) — `sc_lib.process_args` removed

- **Removed:** `sc_lib.process_args(osc_bundle, args, target_map, node_id)`, a shim over
  `sc_lib.resolve_args` with no callers. Use `sc_lib.resolve_args(output, node_id, args)`.
- Hover docs: a few `---` doc blocks (`sc_lib.release`, `lib.table`, `lib.WFS`) had plain `--`
  continuation lines that LuaLS does not show; they are `---` now.

## 2026-12-09 (c) — Parameter setters on several threads

- **Fixed:** quitting could crash when a cue with a timer sent a `/gl/...` or `/anim/record`
  parameter during shutdown. `~LuaCoreProcess` destroyed the `Scene` and the `Recorder` before the
  `CueRunner`, whose timer, MIDI and file-watch threads were still ticking; it now destroys the
  `CueRunner` first, once the analysis workers have finished.
- **Fixed:** races between parameter setters, which run on the OSC, camera, cue-tick and GUI
  threads at once:
  - `/cv/model/path` read and wrote its path strings with no lock, which could corrupt memory while
    a model loaded; a path set during a load is no longer lost.
  - an `/order` set while the scene was sorting is no longer lost until the next `/order`.
  - two `/cv/use/preprocess` at once could leave the processor the GUI and the settings log name
    differing from the one running.
  - two `/cv/erosion` or `/cv/dilation` at once could leave the size and the kernel disagreeing,
    and sending the size again did not repair it.
  - `/video/enable`, `/anim/black` and `/cv/track_radius` are atomic. Shader attributes,
    user-operation values, `/gl/defect/*` and a drawable's `/enable` and `/order` stay plain on
    purpose (`ShaderSpec::Attributes`).
- Detail: `ARCHITECTURE.md` §4a. Still open: Future improvements 24, ticks sending out of order.

## 2026-12-09 (b) — Shutdown shared by `lua_core` and `lua_cli`; no voice spawned after the free

- **Fixed:** quitting could leave a voice playing that nothing frees. `stop()` freed the voice group
  while the cue was still ticking (timer, OSC, analysis, MIDI), and a tick sends its output after
  releasing the Lua lock, so a spawn built just before the free could reach scsynth just after it.
  `SuperColliderManager::leave()` now marks the manager left, waiting for a send in progress, before
  it frees the groups and sends `/notify 0`; cue `/sc/` messages after that are dropped. Every
  cue's `/sc/` output goes through the new `SuperColliderManager::sendCueMessages`.
- **Moved (C++ only):** Ctrl-C/SIGTERM handling is `cue_app::installShutdownSignals` /
  `cue_app::shutdownRequested` in `src/app/ShutdownSignal.hpp`, replacing each program's own copy;
  the leave sequence is `cue_app::disconnect(sc, status)` (`leave()`, then `/anim/bye`) in
  `CueAppSetup`. `lua_cli` gains `lua_core`'s second-Ctrl-C force quit and its interrupt message.
- After pulling: `cmake -B build` (a new `.cpp`). Detail: `ARCHITECTURE.md` §2a, §2g.

## 2026-12-09 (a) — Small fixes found in the comment pass

- **`lib.sc` reload:** an edit to `lib/sc/phrase.lua` now takes effect on the next cue reload, like
  the other `lib/sc/` submodules. The facade's clear-on-reload list still named `param`, the
  module's name before it became `phrase`, so `phrase.lua` stayed cached until the app restarted.
- C++ only: `Shader` stores uniform locations as `GLint` (they were `GLuint`, so the "not found"
  `-1` from `getUniformLocation` wrapped); the Windows branch of `GLWindow` no longer assigns an
  undeclared variable; `CueRunner` no longer calls `printError` with no error on the Lua stack;
  `ProcessorDifference` drops an unused `m_learningRate`.

## 2026-12-08 (i) — Shared code out of `servers/`; `OscAutocomplete`

- **Moved (C++ only):** `servers/` now holds only each program's own files; the rest of
  `servers/lua_core/` is in libcvgl. `src/app/`: `ConfigLoader`, `AppStatus`, `CueAppSetup`,
  `BuildStamp.hpp`. `src/camera/CameraFactory`. `src/lua/`: `OscTypes` (renamed, below),
  `SettingsDump`. Includes name the folder (`#include "app/CueAppSetup.hpp"`). lua_cli and
  cvgl_tests no longer compile `servers/lua_core/*.cpp` or put that folder on their include path.
- **Renamed:** `OscTypes` is `OscAutocomplete` (`lua/OscAutocomplete.hpp`,
  `cue_app::formatOscAutocomplete`, test `test_osc_autocomplete`): in OSC "types" reads as type
  tags, and the file it writes exists only for editor completion. That file is still
  `<project>/osc_types.lua`.
- After pulling: `cmake -B build`, since `.cpp` files moved. Reasons:
  `docs/naming-and-flow-plan.md`, "Shared code out of `servers/`".

## 2026-12-08 (h) — `src/io/`; `CvTexSet` into `AnalysisData.hpp`; `NewestGate`, `OscFileWriter`

- **Moved (C++ only):** `src/io/` replaces `input/`, `midi/`, `osc/` and `udp/`: `#include
  "io/MapOSC.hpp"`, `"io/UDPServer.hpp"`, `"io/MidiParser.hpp"`, and so on. `CvTexMap` and
  `CvTexSet` are declared in `cv/AnalysisData.hpp`; `cv/CvTexSet.hpp` is gone (every user already
  included `AnalysisData.hpp`).
- **Renamed:** `NewestAnalysisGate` is `NewestGate`, in `utils/NewestGate.hpp` (it is a generic
  template); its test is `test_newest_gate`. `OSC_readwriter` is `OscFileWriter`, in
  `io/OscFileWriter.hpp` (it only writes; unused today, kept for recording OSC streams).
- After pulling: `cmake -B build`, since `.cpp` files moved. Reasons:
  `docs/naming-and-flow-plan.md`, "Headers beside their sources".

## 2026-12-08 (g) — Headers beside their sources; `.h` -> `.hpp`

- **Moved (C++ only):** `include/` is gone. Each libcvgl header sits in the `src/` folder of its
  `.cpp`, and `src/` is the include root: `#include "gl/Scene.hpp"`, folder always named, also from
  the same folder. Headers with no `.cpp` went to `src/gl/`, `src/cv/`, `src/osc/`, `src/utils/` and a
  new `src/params/` (`IControllable.hpp`, `ParameterHelpers.hpp`); `BuildStamp.hpp` is the app's
  (`servers/lua_core/`); the vendored `json.hpp`, `earcut.hpp` and `delaunator.hpp` are under
  `extern/include/`, included as `<nlohmann/json.hpp>`, `<mapbox/earcut.hpp>`,
  `<delaunator/delaunator.hpp>`. An `include/X` path in an older entry or a landed plan is now
  `src/<folder>/X`. Table: `docs/naming-and-flow-plan.md`, "Headers beside their sources".
- **Renamed:** the ten `.h` headers are `.hpp`: `CueRunner`, `KeyboardParser`, `LuaWrapper`,
  `MidiManager`, `MidiParser`, `OSC_readwriter`, and the four `*_FFI`.
- After pulling: `cmake -B build`, since the include root changed.

## 2026-12-08 (f) — C++ classes drop the `cvgl` prefix

- **Renamed (C++ only; Lua, OSC and config unchanged):** classes and their files lose the `cvgl`
  prefix and stay global; free functions stay in `namespace cvgl`, their files unprefixed
  (`Conversions`, `ConvexHull`, `HelperFunctions`). Most names are the plain drop (`Scene`, `Shader`,
  `Renderer`, `Framebuffer`, `FlowTargets`, `Texture`, `Recorder`, `UDPServer`, `CameraBase`,
  `CVCamera`, `DeckLinkCamera`, `VideoPlayer`, `ContourGeometryExtractor`, `Screen`, `Views`, `GUI`;
  files `AnalysisData`, `ThreadPool.hpp`). Real names: `cvglCV` -> `CVPipeline`, `cvglContext` ->
  `GLWindow`, `cvglObjectBase` / `cvglStandardObject` / `cvglLineObject` -> `Mesh` / `FillMesh` /
  `LineMesh`, `cvgl_lua_MainProcess` -> `LuaCoreProcess` (`lua_core_main.cpp`, as `lua_cli`'s
  `LuaCliProcess`). The four `.h` headers are `.hpp`. `cvgl` stays where it names the project:
  `libcvgl`, `cvgl_tests`, `cvgl_annotations.lua`, the Lua metatable keys. `legacy-cues/` keeps the
  old names. Table and reasons: `docs/naming-and-flow-plan.md`, "Name table".
- **Removed:** `cvglObject` and `cvglVertex` (never instantiated), the 11 `Conversions` functions only
  they or nothing used (`getRGBA`, `toNDC` stay), the include-only `.cpp` files of header-only classes
  (`cvglThreadPool.cpp`, `cvglVertex.cpp`, `cvglFramebuffer.cpp`, `cvglTexture.cpp`), the `cvgl::CameraProvider` forward declaration, `using namespace cvgl` in the app.
  `handleShutdownSignal` (was `cvgl_handleShutdownSignal`) is file-local.

## 2026-12-08 (e) — Legacy C++ servers and dead classes deleted

- **Removed:** the legacy C++ apps (targets `cvgl`, `zhdk`, `basic_app`) and the
  `BUILD_LEGACY_APPS` CMake option. None had built since `cvglContext`'s transform and resize
  callback were removed. Tag `legacy-servers` (at `f2c5c3c`) keeps the whole tree as it was.
- **Moved to `legacy-cues/`** (not built, reference for porting animism to Lua cues): the cue code
  of `servers/animism`, the zhdk-only files of `servers/zhdk` (its other cues were identical),
  `backup/{acker,plastisphere,dev}`, the classes only they used (`cvglCues`, `cvglMixer`,
  `cvglRandom`, `cvglLookupFigure`, `cvglProfile`, out of `libcvgl`), and the shaders they loaded
  that `shader-lib/` no longer has (`shader-lib/backup/`, plus `flow_repos.fs` from before
  2026-11-23). `legacy-cues/README.md`.
- **Removed:** `servers/basic`, the rest of `backup/` (an old Max/MSP Lua cue engine), `cvglVAO`,
  and `delabella` (a second Delaunay triangulator; `delaunator.hpp` stays). Nothing used them.
- First step of dropping the `cvgl` prefix: `docs/naming-and-flow-plan.md`, "The `cvgl` prefix".

## 2026-12-08 (d) — `Flip` moves into `Transform2D.hpp`; `flipMap`

- **Moved (C++ only):** `include/Flip.hpp` is deleted; `Flip`, `flipFromName`, `flipName`,
  `flipsX` and `flipsY` are in `include/Transform2D.hpp`, unchanged. A flip is a transform.
- **New:** `flipMap(Flip)`, the flip as a `Transform2D` of 0-1 onto itself (a flipped axis runs
  from 1 to 0). `screenToWindow` uses it; behaviour unchanged.
- `docs/naming-and-flow-plan.md`, "Where a picture sits".

## 2026-12-08 (c) — `Transform2D`: where a picture sits

- **Replaced (C++ only; nothing Lua-facing, Lua's `cameraToScreen(x, y)` is unchanged):**
  `include/ScreenFit.hpp` -> `include/Transform2D.hpp`. `Transform2D` is `q = p * scale + offset`
  (`apply`, `then`, `inverse`, `matrix`, `ndcMatrix`, `sampleMatrix`); builders `fitRect(picture,
  area, fit)`, `cameraToScreen`, `screenToWindow`, `visibleBounds`; `Fit` and `regionPixels` stay.
  Deleted: `Placement` (the old struct) and `place()`, `regionInWindow`, `cursorToScreen`,
  `cameraToWindow`.
- **Renames:** `cvglScene::SourceView` -> `Placement`, `m_views` -> `m_placements`, `viewOf` ->
  `placementOf`; `analysedPlacement()` -> `analysisToScreen()` (`const std::optional<Transform2D> &`).
  `m_analysed` and `m_camera_placements` -> `m_analysis_to_screen` / `m_analysis_area` and
  `m_camera_to_screen` / `m_camera_areas` (one `placementOf` per source at the top of `render`).
  `cvglRenderer::draw` loses its placement parameter; `RenderContext` gains `cameraToScreen` and
  `cameraScissor`. `Utility_FFI::setCameraToScreen` takes a `Transform2D`.
- **Known differences:** the scissor rounds through `regionPixels` (double) rather than a float
  `lround`, so it can differ by one pixel at an exact half; with an empty window the GUI overlay's
  matrix is the identity rather than collapsing to (0, 0); a zero-size area (not reachable by OSC,
  which refuses it) is now unplaced, where it used to be placed with NaN sampling maps. Matrices
  equal up to float rounding (checked against the old functions over a grid before deleting them).
- Design and the ones turned down: `docs/naming-and-flow-plan.md`, "Where a picture sits".

## 2026-12-08 (b) — `AppStatus`; `new…` factories; `driveCueTick` steps named

- **Renames (C++ only; no behaviour change, nothing Lua-facing):**
  - `servers/lua_core/StatusSender.{hpp,cpp}` -> `AppStatus.{hpp,cpp}`, class
    `cue_app::StatusSender` -> `cue_app::AppStatus` (it keeps the state the `/anim/query` snapshot
    repeats, so it is not only a sender)
  - `cue_app::createStatusSender` -> `newAppStatus`, `createCueRunner` -> `newCueRunner`,
    `wireStatus` -> `connectAppStatus`
  - `CueRunner::isStale` -> `processorChanged` (the name of the `cvglCV` check it wraps)
  - `cvglScene::m_no_colour` -> `m_no_color`
- **`CueRunner::driveCueTick`:** its steps are private methods it calls in order:
  `reloadIfChanged()`, `reenterIfSCBooted()`, `holdFirstCue()`. Same behaviour.
- **Deleted:** `CueRunner::getTableColor` / `getTablePoints` (no callers).
- Names and the ones turned down: `docs/naming-and-flow-plan.md`, "App setup", "CueRunner",
  "cvglScene".

## 2026-12-08 — Methods cleared when read are `get…`; `Fn` refs

- **Renames (C++ only; no behaviour change, nothing Lua-facing):**
  - `PlotStore::takeNewGroup` -> `getNewGroup`
  - `SuperColliderManager::takeCueReloadAfterReset` -> `getCueReload`
  - `CueRunner::consumePendingCVSettings` -> `getPendingCVSettings` (`hasPendingCVSettings` stays)
  - `CueRunner::m_cueUpdateFunctionRef` / `m_cueInitFunctionRef` / `m_cueCloseFunctionRef` ->
    `m_cueUpdateFnRef` / `m_cueInitFnRef` / `m_cueCloseFnRef`
  - `lua_core`: `applyCVSettings` split out of `processFrame` (applies a cue init's pending CV
    settings before the frame is analyzed)
- Each `get…` hands over what is waiting once; a second call gets nothing, which its header
  comment says. The names and the ones turned down: `docs/naming-and-flow-plan.md`, "Cleared when
  read".

## 2026-12-07 — Frame path: one analysis task per frame; plainer names

- **Passthrough:** with `/cv/use/preprocess "none"`, the cue's "frame" tick now runs on an
  analysis thread, no longer on the camera thread inside `processFrame`'s lock.
- **Tracking:** with a processor, tracking and the cue's frame tick run straight after analysis on
  the same thread, instead of re-queueing behind waiting work.
- **Queue-full drop:** passthrough frames fall under it too (4 queued frames, one per thread).
- **Processor change:** hides the contours at the next draw instead of the next camera frame.
- **Contours:** rebuild only when new results arrive (they used to rebuild from the last results
  on every camera frame). So with contour analysis off, a contour drawable enabled after the last
  result stays empty until a result arrives.
- **Renames (C++ only; nothing Lua-facing changed):**
  - `SwapBuffer::takeLatest` -> `update`
  - `AnalysisData::processor_generation` -> `n_processor_changes`, `track_epoch` ->
    `n_tracking_restarts`; `cvglCV::processorGeneration()` -> `processorChangeCount()`, plus
    `processorChanged(data)`
  - `ICVProcessor::takeAnalysisJob` / `AnalysisJob` -> `analysisInput` / `AnalysisInput`;
    `analyzeContour` -> `analyzeContours` (no timestamp); `analysisThread` split into
    `measureShapes` and `track`; `analyzeAsync` and `m_main_pool` removed; `setThreadPools` takes
    the contour pool only
  - `cvglCV::submitFrame` -> `processFrame` (`m_submit_lock` -> `m_process_lock`);
    `triggerAnalysis` -> `analyzeFrame` (protected; `FrameStamp`, `processResult`);
    `getDisplayFrame` / `displayFrameTime` / `displayFrameCamera` -> `analysisFrame` /
    `analysisFrameTime` / `analysisFrameCamera`; `getCaptureFrame` removed
  - `CueRunner::setProcessorGeneration` -> `setProcessorChangedFn`
  - `cvglScene::setDisplayFrame` -> `setAnalysisFrame`, `setAnalysedSource` -> `setAnalysisCamera`
  - `lua_core`: `processGeometry` -> `geometryToGL`; `takeNewFrame` split into `frameToGL` (when a
    camera frame was accepted; returns which of frame, results and inspector bundle are new) and
    `updateContours` (every draw; replaces `updateGeometryStaleness`); `KeptFrame` -> `CachedFrame`,
    `m_display_frame_pending` -> `m_analysis_frame_pending`; `cacheCameraFrame` split out of
    `processFrame`
- Plan: `docs/naming-and-flow-plan.md`.

## 2026-12-07 — Fix: a new `lua_shape` / `lua_bezier` point set replaces the last one

- **Fix:** since 2026-11-27 (c), every point set sent to `/gl/lua_shape/points` or
  `/gl/lua_bezier/points` was drawn on top of all the earlier ones, so a cue that redraws each frame
  left a growing trail that never cleared. The line mesh only appends, and making these drawables
  `is_static` took them out of the only place that emptied it (`clearDynamic()`). Now
  `applyLuaGeometry()` clears the mesh before building the new set.
- An **empty** point set now clears the shape (it used to be ignored). `/enable 0` still hides one.

## 2026-12-06 — Gray is taken as BGR; DeckLink RGB 4:4:4 input reads correctly

- **Every CV gray image is now `BGR2GRAY`** (was `RGB2GRAY` on BGR frames, which swapped the red
  and blue weights). Camera, video file and DeckLink frames are all BGR. This shifts the
  thresholds of Basic, Canny, Difference, DenseFlow and TextureEnergy slightly on colored
  input, and the `intensity` / `edge_strength` layer stats (and so `focus(i)`) that cues read.
  A tuned threshold may need a small nudge.
- **`ICVProcessor::computeFeatureLayers(color, gray, color_mode, ...)` no longer converts**:
  `color` must already be in `color_mode`'s space, and the focus layers come from the `gray`
  passed in. `colorStats` still converts on the analysis worker. A processor that segments in a
  color space passes the image it already has, then calls `measureStats` from its own stats
  callback (as DenseFlow does), so nothing is converted twice.
- **DeckLink**: an RGB 4:4:4 signal used to switch capture to 10-bit RGB, which the frame
  handler then read as 8-bit YUV (garbage). It now captures 8-bit BGRA (alpha dropped), and
  the frame handler picks its conversion from the frame's own pixel format, and honors the
  row stride.

## 2026-12-04 (e) — `lib.physics`: virtual masses tied to targets

`lua-lib/lib/physics.lua` (`require("lib.physics")`): masses on springs to moving targets, such as
CV contours. The module never reads `analysis`; the cue decides what becomes a mass. All motion is
in `world:tick`, from the timer.

```lua
local physics = require("lib.physics")
world = physics.World:new{ anchor = "lerp", onEvent = function(m, kind, ctx) end }  -- "add" "untie" "rest" "remove"
local m = world:add({ x = 0.5, y = 0.3 }, output)
world:follow(m, x, y, analysis:frame_time())   -- ties it, or moves its target
world:untie(m, output)                         -- it coasts to rest
if source == "timer" then world:tick(cueTime, output) end
-- in close: world:clear(output)
```

Units are the cue's, by convention frame widths on both axes with y up (`centroid_y(i) /
analysis:aspect()`). Defaults, events, edge rules and what was rejected: `docs/physics-plan.md`.
Test: `luajit servers/tests/lua/test_physics.lua`. The example cue is not built yet.

## 2026-12-04 (d) — `analysis:frame_time()`, `frame_interval()`, `aspect()`

`analysis:frame_time()` is the system-clock time (seconds since the Unix epoch) the camera handed
this frame over, before analysis. A velocity or glide should span the gap between two tracked
frames' stamps: a `"frame"` tick's `cueTime` is delivery time, and newest-wins can drop a frame.

`analysis:frame_interval()` is the seconds from the previous *submitted* frame (any camera,
analysed or not) to this one. A flow value spans that gap, which a submit drop makes longer than
one camera frame and which the tracker never sees. 0 on the first frame; `<= 0` means no usable
interval.

`analysis:aspect()` is width over height of the submitted frame. `centroid_x`/`centroid_y` are
fractions of width and height, so `centroid_y(i) / aspect()` puts both axes in one unit (frame
widths). Also fixes the `id(i)` annotation (the contour's tracked id). Test: `test_cv_frame_stamps`.

## 2026-12-04 (c) — Tracking restarts cleanly on a processor change or `/cv/track/reset`

Contour tracking keeps history per processor. Before: switching processor never reset it, so a
processor coming back resumed against stale history (contours arrived as sustains under old ids
with no `noteOn`); the processor switched away from, or passthrough (`"none"`), never sent
`noteOff`s for its open contours; and `/cv/track/reset` emptied every processor's history from the
parameter thread mid-stream, so everything `noteOn`ed again from id 0, the old ids never got a
`noteOff`, and it raced frames in flight.

Now `cvglCV` keeps a tracking epoch, bumped by a real processor change and by `/cv/track/reset`
(which no longer empties anything itself) and stamped on each analysis (`AnalysisData::track_epoch`,
not exposed to Lua). The first frame tracked in a new epoch is tracked against empty history, and
`CueRunner` gives the first frame the cue runs in a new epoch a `noteOff` for every contour it has
open (`prev_id` / `noteOff_prev_idx`). What a cue sees: every `noteOn` gets exactly one `noteOff`,
and never a sustain for an id it has no open `noteOn` for; a returning processor starts fresh (all
`noteOn`s, no sustains); passthrough closes everything once, then sends nothing.
`m_select_lock` makes a frame's generation, epoch and processor change and be read together.
Test: `test_cv_track_epoch`.

## 2026-12-04 (b) — The "frame" tick arrives one analysis at a time, in submit order

Analyses run in parallel on the CV thread pool and finish in any order, and each then ran the
tracker and the cue's `"frame"` tick on its own pool thread. Two overlapping tracking steps both
tracked against the same predecessor, and frames could be tracked out of order, so a cue saw
duplicate `noteOn`s, stale `noteOff`s and ids going back in time.

Now tracking and the `"frame"` tick go through `NewestAnalysisGate` (`include/NewestAnalysisGate.hpp`):
one at a time, in submit order. When a newer analysis is ready the tracker skips to it and drops
the older one, and an analysis that finishes after a newer one was already taken is dropped.
Analysis itself stays parallel, and no pool thread waits for the tracker. What changes for a cue:
under load it receives the newest analysis instead of every one (before, every analyzed frame was
delivered, in completion order), and the `noteOn` / sustain / `noteOff` lists and contour ids are
consistent from one delivered frame to the next. Test: `test_newest_analysis_gate`.

## 2026-12-04 — Contour tracking: the track radius works; a recycled id starts fresh

Two tracker fixes in `ICVProcessor::analysisThread`, found while designing `docs/physics-plan.md`.

**`/cv/track_radius` now limits matching.** It was multiplied by the frame height in pixels while
centroids are fractions of the frame, so at 1080p the default 0.2 became 216, and every contour
matched its nearest predecessor however far away. Now 0.2 means a fifth of the frame, as the
parameter's description always said. What changes for a cue: a contour that moves farther than the
radius between two frames now ends (`noteOff`) and a new one starts (`noteOn`). Before, one object
stopping while another started moving elsewhere read as a single contour jumping across the frame.

**A recycled contour id no longer inherits the vanished contour's values.** The tracker frees a
vanished contour's id before giving ids to new contours, and a new contour can get that id in the
same frame. Its `delta_centroid_x/y/dist`, `start_centroid_x/y` and `elapsed_contour` were taken
from the vanished contour; now a new contour starts at 0 and at its own centroid. This case
became reachable only with the radius fix. Test: `test_cv_tracker_recycled_id`.

## 2026-12-01 (h) — `tests/sc/parse.sh`

`./tests/sc/parse.sh <file.scd> ...` checks that sclang files parse, without booting a server:
OK or REJECTED per file, sclang's error under a rejected one, exit 1 if any is rejected. It passes
the same class-path config as `run.sh` and applies a 30 s timeout. A synth body is checked up to its
`// ==== dev ====` line. A file of several IDE blocks, or a `Classes/*.sc` file, is a false REJECTED.
It exists so the check can be one sandbox exclusion (`./tests/sc/parse.sh *`); the hand-written
`perl -e 'alarm N' ... sclang` form starts with `perl` and stays sandboxed, where sclang cannot start.

## 2026-12-01 (g) — `envADSR` `t_retrig`: restrike a held note

`envADSR` (SC repo `synths/envADSR.scd`) has a trigger control, `t_retrig`. Setting it to 1 on a
HELD envelope restarts the attack from the level it is at; on a released one it does nothing.
Setting `gate` to 1 again cannot do this, because EnvGen restarts only when the gate rises from 0;
`t_retrig` holds the gate at 0 for one sample (EnvGen reads an audio-rate gate per sample).
Measured in `tests/sc/test_env_retrig.scd`: from sustain 0.5 the level never dips below 0.4999
and peaks at 0.9999, with no step over 0.005.

What it is for: one voice per key instead of a new chain per press. A cue restrikes a held voice
with `sc_lib.set(output, key, { t_retrig = 1 })` on the chain's key, which reaches every
`envADSR` in the chain. tzara's `keyboard-dev.lua` does this for a key that is down or held by the
pedal, and sets the new velocity on a named `scaleOffset` stage (`p.scaleOffset("vel", env, ...)`,
set by the ID `chain` returns under that name).

## 2026-12-01 (f) — A full node-ID pool refuses new nodes

Before: with all 6001 node IDs (4000-10000) taken, `getNextId` printed "FATAL" and returned an ID
that was already in use, so `/s_new` duplicated a live node's ID, and a persistent key could map to
another voice's node, so `set`/`kill` reached the wrong voice. Now it returns -1 and changes
nothing. The first refusal prints a red line (once per episode); when an allocation succeeds again
a yellow line gives the count refused.

Lua-facing: `sc:nextID` and `sc:persistentID` return -1 when the pool is full (`persistentID` as
`-1, false`, with the key not registered). `sc_lib.spawn`, `spawn_persistent` (`nil, false`),
`spawnGroup` and `chain` return nil and emit nothing. A cue calling `sc:nextID` directly must
check the result (`proj/basic-test/cue_2.lua:92` does not).

## 2026-12-01 (e) — `tests/run_cvgl_tests.sh`

Runs `cvgl_tests` from `build/` with a 300 s timeout (`CVGL_TEST_TIMEOUT`), the full log in
`build/cvgl_tests.log` and only a summary on stdout. It exists for the Bash sandbox: an
`excludedCommands` entry matches the text of the whole call, so `cd build && ./cvgl_tests > log`
never matched `./cvgl_tests *` and ran sandboxed, where `test_gl_feedback` hangs. The script is
excluded as `./tests/run_cvgl_tests.sh *`; call it exactly that way (CLAUDE.md, Tests).

## 2026-12-01 (d) — Leak sweep for lost /n_end

scsynth queues node notifications (`/n_end` etc.) in a 1024-entry FIFO drained once per audio
callback and drops overflow silently. A pedal release ending ~335 chains (~14 nodes each) in one
callback lost ~70% of its `/n_end`; the app's node IDs and the chain buses owned by those group
IDs leaked (measured: 3136 of 4028 chain-bus channels still claimed after everything stopped).

`SuperColliderManager::tick()` now polls `/status` every 2 s while an ID older than 2 s is held.
`/g_queryTree 0 0` is sent only if the server reports <= 200 nodes (synths + groups) AND the app
holds more IDs older than 2 s than the server has nodes; the reply reclaims allocated IDs absent
from the tree as before, chain buses included. Why `/status` first: scsynth sends the tree reply as
one UDP packet, macOS loopback refuses datagrams over 9216 B (EMSGSIZE), and a synth entry is at
most 43 B, so 200 nodes (~8.6 KB) always fits; scsynth also builds the tree on the audio thread
into a 64 KB buffer, whereas `/status`'s counts are read on the NRT thread.

The query is also skipped when the reported nodes plus the IDs the app allocated since the
`/status` went out exceed 200, so a chord landing in between cannot overflow the reply.

Removed: the 75%-full-pool trigger and getNextId's full-pool sweep request.

Known limits: it heals only once the server is down to <= 200 nodes (~14 keyboard-dev chains); a
leak smaller than the number of server nodes the app did not allocate is not seen; it does not
prevent the loss; the young rule (an ID under 2 s old is never reclaimed) assumes no `/s_new` is
scheduled more than 2 s ahead (nothing in `lua-lib` or `proj/` sends `/sc/sc_timetag` today).

## 2026-12-01 (c) — Chain buses claimed at their exact width (breaking, both repos)

`sc_lib.chain` used to hand every link a fixed slot (16 channels by default) from a pool of
`chainPoolCount` slots. A voice of one-channel links reserved 16x what it used, so tzara's
14-stage piano patch ran the default pool dry at about 10 notes. Now each bus takes exactly its
width, from a pool that is every audio bus above `~sends` and `~nodes`. Spec, with the alternatives
that were turned down: `docs/chain-bus-pool-plan.md`.

- **Boot config: `chainPoolWidth` and `chainPoolCount` are gone**, and a boot script that still
  sets either one throws, naming the replacement. The pool is whatever `serverOptions.numAudioBusChannels`
  leaves above `~sends` and the `~nodes` private buses (which now sit directly above `~sends`).
  Raise `numAudioBusChannels` if chains run out. A boot that leaves no channels for chains throws.
- **`/sc/chainBusPool base channels`**: two integers, where it used to be three (`base width count`).
  The app rejects the old shape with an error, so the boot script and the app have to be updated
  together.
- **FFI**: `sc:poolChainBusFor(group_id, key, width)` takes the width.
  `sc:chainBusPool()` returns `channels, in_use, largest_free`, and replaces `sc:chainBusWidth()` and
  `sc:chainBusesInUse()`. The allocator is first fit over contiguous runs.
- **A chain refuses a def the send map does not list** (or a missing send map). It used to fall back
  to the slot width. A guessed width that is too narrow writes into another voice's bus.
- **A chain reader wider than its writer is allowed anywhere except on a `k->` cable**. The bus is
  sized to the reader, and the channels nobody writes read as silence. It used to be allowed only inside
  the writer's slot.
- **`~writeControls` writes `sc_send_map.lua` too, before `synth_controls.lua`**, so saving a body
  whose width changed updates the widths Lua claims at. `~rebuildSynths` also builds `linkCopy`/`linkFade`
  defs for any new out width. Boot builds them at 1, every def's out width and every `~nodes` link
  width, no longer at every width up to the slot width.

## 2026-12-01 (b) — `ScalePlayer.tuned`

- **`ScalePlayer.tuned(m, { tuning, baseMIDI = 60 })`** maps MIDI keys one-to-one onto a tuning
  (semitone offsets per octave, cents/100), returning fractional MIDI notes: a retuned 12-key
  keyboard is a 12-entry `tuning`. Takes a note or a list; touches no module state (unlike
  `setScale`/`scaleStep`/`midiScaleShift`, which share one module-wide scale and base).
  `midiScaleShift` is not suited to this: it snaps a key down to the highest entry at or below
  it, so a degree tuned sharp of its key snaps to the one below.
  ```lua
  local just = { 0, 1.12, 2.04, 3.16, 3.86, 4.98, 5.90, 7.02, 8.14, 8.84, 9.96, 10.88 }
  ScalePlayer.tuned(64, { tuning = just })   --> 63.86
  ```
- The private `find_closest_idx` no longer errors (it compared against an uninitialised value).
  Still unused.

## 2026-12-01 — Plots scroll left to right

- **A plot's time axis is inverted**: the newest sample is at the left edge and older samples move
  off to the right (before, newest at the right, scrolling leftward). Pause, pan and zoom are
  unchanged.
- **`lua_cli` drops cue output to `/gl/`, `/cv/` and `/video/` silently.** It has no engine
  parameters, so every such address used to print an `[osc] ... has no destination` warning (once
  per address, but a visual cue sends hundreds). Other unrouted addresses still warn.

## 2026-11-30 (h) — Analysis window; Cmd+I inspector; off-screen fix

- **Cmd+I toggles the inspector (was Cmd+A); Cmd+A toggles the new Analysis window.** The boot
  line reads `cmd+i=inspector, cmd+a=analysis window`. The inspector has a button for it too.
- **The Analysis window** is its own OS window (own ImGui + ImPlot context, not a `cvglViews` view:
  no picture, no pacing, swap interval 0, presented after `swapAll`). It holds the "CV Analysis"
  parameters (also still in the inspector), Raw OSC Data, the OSC log and the plots, in a resizable
  two-column table. The inspector loses Raw OSC Data, the OSC log and the `Show Plots window`
  checkbox; the separate Plots window is gone. It opens beside the operator window on a `Plot`
  click or a first-seen `plot()` name, and its close button hides it. Placement is worked out on
  the first show of each launch (nothing is saved). Keys typed there reach cues as in the operator
  window; clicks and the cursor do not, and Cmd+F / Cmd+W are ignored there.
  `cvglGUI::init(operatorWindow, installAppCallbacks)`, `update` / `drawInspector(bundle)` /
  `buildAnalysis` / `presentAnalysis`, and `wantsKeyboard/Mouse/TextInput(window)` replace the old
  signatures; `m_show_plots` became `m_show_analysis`. `docs/analysis-window-plan.md`.
- **Inspector windows no longer run off the screen.** Each frame an ImGui window is capped to its
  display and moved back onto it (startup included); `keepInspectorOnScreen` only moved on a display
  resize.
- **`/cv/resize` moved from the "Main" section to "CV Analysis"** (address unchanged), so it shows
  in both windows.

## 2026-11-30 (g) — Lua `plot()`

- **`plot(name, value [, id])` draws a cue's value in the Plots window.** `plot("amp", amp)` is one
  series in its own plot; `plot("amp", amp, analysis:id(i))` is one plot `amp` with a line per id,
  overlaid and labelled `ID:<id>` like the analysis plots. Non-finite values are dropped. Callable
  from every tick source (frame, MIDI, OSC, timer, key, mouse).
- **The Plots window opens the first time a name appears** in a session (`PlotStore::takeNewGroup`);
  closing it keeps it closed, even when the series is pruned and comes back.
- **The store is process-wide** (`PlotStore::global()`): `cvglGUI` is destroyed before the cue
  runner's timer thread is joined, so a GUI-owned store could be written after its destruction.
  Under `lua_cli` (no GUI) `plot()` still writes to it; rings are bounded and nothing reads them.

## 2026-11-30 (f) — Plots window on ImPlot

- **The inspector's "Live Plots" is now a separate "Plots" window built on ImPlot** (fetched next to
  ImGui, built into the `imgui` library). It opens on the first `Plot` click (or the inspector's
  `Show Plots window` checkbox) and hides with the inspector. One plot per monitored
  address (Raw OSC Data, `Plot`/`Stop`), its series overlaid, X in seconds over a `Window (s)`
  of 2-60 (default 10), `Pause` (pan/zoom the frozen window) and `Clear`.
- **Samples are timestamped and kept in `PlotStore`** (`include/PlotStore.hpp`): a mutex-guarded
  ring of 4096 samples per series, writable from any thread. A series is recorded only when a new
  bundle arrives (before, the same values were re-recorded every render frame), and it persists for
  the whole window instead of being dropped after 5 frames without an update, so plots of
  contours that come and go no longer blink. Recording runs whether or not the inspector is shown.
- **Y axis per plot**: `fit` (autofit on the visible data) or `hold` (min/max of everything seen
  since chosen or `Reset`, never shrinking). A table under each plot gives cur, min, max, p5 and
  p95 of the window's samples (`%.4g`; flow values are ~0.01).
- **Removed**: the address-guessed ranges (`getPlotRange` assumed `/pix` was 0-255; `/pix` layers
  are floats) and the `Auto-Fit Y-Range` checkbox. `drawInspector(bundle, fresh)` takes whether the
  bundle is new.

## 2026-11-30 (e) — DenseFlow's flow stats over the moving pixels; `edge_strength`

- **DenseFlow's flow stats average over the contour's moving pixels only**: `flow_x`, `flow_y`,
  `magnitude`, `divergence`, `curl` (`/pix/<layer>/mean|var|std|max`, `layer_stat_*`) count a
  pixel only where the motion mask (flow above `/thresh`) is set. A contour is measured filled, and
  a smooth surface shows almost no flow inside its moving outline, so the plain mean read well
  below the real motion (a ring moving at 0.5 inside its filled square read 0.28). The focus layers
  still use the whole contour. `measureStats` takes the mask and which layers it applies to;
  other processors are unchanged.
- `gradient_energy` (entry (c) below) is now called **`edge_strength`**: `/pix/edge_strength/...`.
- `ProcessorDenseFlow::computeFlowLayers` builds the five flow layers on its own, tested on
  synthetic flow (`test_cv_flow_layers`: units, the y flip, divergence and curl signs).

## 2026-11-30 (d) — Typing into an inspector field no longer changes the cue

- **Cue-navigation keys go to the field while an inspector text field is active** (a slider in its
  edit box included): typing `1` into `/video/source` used to load cue 1, because reserved keys
  were taken before the GUI was asked. The Cmd shortcuts still work while typing.

## 2026-11-30 (c) — Dense flow in the contours' frame, divergence and curl; a new `focus`

### `focus(i)` is a contrast-normalized Tenengrad (values change: remap anything tuned to it)

- **`focus(i)` = RMS gradient / mean intensity over the contour** (Gx, Gy per-pixel derivatives of
  the unblurred gray). It was the variance of `Sobel(gray, 1, 1)`, the mixed x-y derivative, which
  reads ~0 on a straight horizontal or vertical edge (a sharp silhouette scored as blurred) and
  scaled with lighting and contrast. The new value sees edges in every direction and is unchanged
  when the light or the material's brightness changes. Near-black contours (mean < 1/255) read 0.
  Same value on `/focus` over OSC.
- **The `sobel` layer is gone**, replaced in every processor that had it by two layers:
  **`edge_strength`** (Gx² + Gy²) and **`intensity`** (gray, 0-255). `focus` is computed from these
  by name. SEEDS takes both from the Lab L channel before its CLAHE.
- Fixed: in HLS and Lab color modes the shared stats took "gray" from the already-converted image,
  so focus was measured on hue/lightness/saturation as if they were RGB.

### `ProcessorDenseFlow`'s layers, by index (`layer_stat_mean/var/max(layer, i)`)

1. **`flow_x`**, 2. **`flow_y`**: now in the frame `centroid_x/y` use, **fraction of the frame per
   frame, y up**. They were pixels per frame at the CV resolution, with OpenCV's y-down sign. A blob
   translating as one piece now has mean flow equal to its `delta_centroid_x/y`, and resizing the
   CV input no longer rescales them.
3. **`magnitude`**: from the normalized components, so in the units of `delta_centroid_dist`. The
   `/thresh` cut is unchanged: still pixels per frame.
4. **`divergence`** (new): positive = expanding or approaching the camera, negative = contracting.
5. **`curl`** (new): rotation, positive = counter-clockwise on screen.
6. `edge_strength`, 7. `intensity`: the focus layers above (were 4 `sobel`).

Divergence and curl come from the pixel-space flow, so they are per frame and independent of
resolution and aspect: a uniform expansion reads 2 x its rate, a rotation 2 x its angular rate
(radians per frame). Like every layer stat they average over the whole filled contour, smooth
interior included.

## 2026-11-30 (b) — Settings dump in the panel's order

- **The settings dump (Cmd+P, the settings log) lists parameters in the GUI's order**: one
  `-- <section>` header per section name, in first-appearance order, addresses sorted
  alphabetically within it. Before, it followed registration order, so a section registered in
  several pieces (`Scene / Shaders`) printed as one jumble and did not line up with the panel.
  Which entries print, and the `-- was` marks, are unchanged.

## 2026-11-30 — OSC address completion in cues

Spec: `docs/osc-completion-plan.md`.

- **`<project>/osc_types.lua` is generated at boot** by `lua_core` from the parameter registry: a
  LuaLS `---@alias OscAddress` with one literal per OSC address, each with type, range (float/int)
  and description. Typing `output:add("/` in a cue offers them. It is rewritten only when its text
  differs (the project folder is the watched cue folder, so a rewrite would reload the cue), and
  `lua_cli` does not write it. Commit it like `synth_types.lua`.
- **`lua-lib/cvgl_annotations.lua`**: `---@alias OscAddress string` (any other address, a cue's own
  root or `/sc/...`, still passes; it merges with the generated alias). `MapOSC:add`, `exists` and
  `get` take an `OscAddress`.
- **`scripts/nvim/animism-dev.lua`** completes the same addresses in table keys
  (`output:set({ ["/gl/fe`), the one place lua_ls offers nothing. Tab inside such a key finishes it and
  puts the cursor on the value: `["/gl/feedback/fb"] = |,`.

## 2026-11-29 (b) — Flips: a camera's and a view's, one notation

Spec: `docs/output-plan.md`, S5.

- **`cameras[].flip` is a string**: `"none"`, `"x"` (left-right mirror), `"y"` (upside down) or
  `"xy"` (both), replacing the numbers 0-3. Anything else, a number included, is FATAL at load.
  ```json
  "cameras": [ { "type": "cv", "id": 0, "flip": 1 } ]     // before
  "cameras": [ { "type": "cv", "id": 0, "flip": "x" } ]   // after
  ```
  The camera's frames are turned as they arrive, before analysis, so the picture, the contours and
  every analysis value agree. Existing configs are migrated (`0` to `"none"`, `1` `"x"`, `2` `"y"`,
  `3` `"xy"`).
- **`/video/flip` becomes `/video/<n>/flip`**, per camera (it reached only the camera shown), a
  choice `none x y xy`, live from OSC and the panel. A camera that failed to open has no address.
- **A view's `flip`**: `screen.views[].flip`, the same four names, config only. It turns that view's
  copy of the screen (for a projector hung from the ceiling, say) and nothing else: the other
  views and the recording are untouched. The cursor over a flipped view gives the point under it
  (`mouseX()`/`mouseY()`), and view 0's camera overlay follows the flip. The boot line adds
  `flip x` to the view's tags. A bad value is FATAL.
- **`/anim/mirror_gui` is removed**; the panel never flips. Put the GUI on a view of its own (the
  operator's) so it never reads through a flip.
- **Movie sources now flip too**: `cvglVideoPlayer` never applied the flip, so one set on a movie did
  nothing. A held frame is flipped at delivery, so a change during a hold shows at once.
- API: `Flip` (`include/Flip.hpp`: `flipFromName`, `flipName`, `flipsX`, `flipsY`);
  `cvglCameraBase::setFlip`/`getFlip` take and return a `Flip`; `cursorToScreen` and
  `cameraToWindow` take a required `Flip`.

## 2026-11-29 (a) — Views: the screen in several windows, paced by a display

Spec: `docs/output-plan.md`, S4.

- **`screen.views`** declares the app's windows, each a region of the one screen:
  ```json
  "screen": { "size": [3840, 1080],
              "views": [ { "name": "operator" },
                         { "name": "left",  "region": [0,   0, 0.5, 1], "paces": true },
                         { "name": "right", "region": [0.5, 0, 0.5, 1] } ] }
  ```
  `name` (required, non-empty, unique) is the window's title. `region` is `[x, y, w, h]` in screen
  0-1, top-left origin, Y down (the units of `area` and `mouseX()`), inside the screen; default the
  whole screen. `paces` marks the view whose display paces the loop: at most one, the first when
  none. The first view is the inspector's and the app's one GL context; the others are windows
  sharing it. No `views` is one view named `cvgl` of the whole screen, as before. An empty list, a
  bad region, a duplicate name, two `paces` or an unknown key under `screen` or a view is FATAL.
- **Placement is by hand**: drag each window to its display, Cmd+F makes it fullscreen. Cmd+F and
  Cmd+W act on the focused view. A view other than the first cannot be closed (the close button
  does nothing); closing the first, or Cmd+Q, quits. Views open cascaded 40 points apart, and all
  but the first hide the cursor.
- **The loop is paced by the pacing view's display and presents on its tick**, for every config
  including no `views`: poll, render, draw every view, wait for the refresh, swap. On macOS this is
  a `CVDisplayLink` that follows the pacing window to the display it is on. The cost is one refresh
  more between camera and light (16.7 ms at 60 Hz). The loop runs at the display's rate when a
  render fits in one refresh: 60.0 Hz on a 60 Hz projector, every loop within 0.7 ms of 16.7 ms
  (p05-p95). On the 120 Hz built-in display it measured about 100 Hz, a render that overruns a
  refresh waiting for the next. With no link (not macOS, or one cannot be made) the pacing view's
  swap, at interval 1, paces it as before.
- **`mouseX()`/`mouseY()` and clicks go through the view's region**: a click at the centre of
  `right` above is `mouseX() = 0.75`. Over a view's black bars the value spills into the neighbouring
  region's coordinates. Keys arrive from every view; the inspector's want-keyboard / want-mouse
  gating applies to the first view only.
- **Lines:** at boot `[views] operator 1512x425 (gui), left 1920x1080 [0, 0, 0.5, 1] (paces), ...`
  in green; each display link made prints `[views] left paced by <display name> (display <id>),
  60.00 Hz`; in yellow, once per streak, `[views] no refresh from display <id> for 100 ms: presenting
  without waiting`; in red when no display link can be made.
- Removed with it: `cvglScene::present`, `cvglScreen::blitTo`, `cvglContext::drawAndPoll`, the
  context's fullscreen methods (now per view in `cvglViews`), `cvglGUI::render` (now `buildFrame` and
  `drawFrame`) and the GUI's multi-viewport block. `cursorToScreen` and `cameraToWindow` take a
  required `region`. The legacy apps that called `drawAndPoll` already did not build.

## 2026-11-28 (g) — Recording the screen (`/anim/record`, Cmd+R)

Spec: `docs/output-plan.md`, S3.

- **`/anim/record`** (1 starts, 0 stops) and **Cmd+R** (toggles it; eaten, never reaches a cue)
  record the screen as it is after `render`, at its own size: what the window shows minus the GUI
  and the bars. While `/anim/black` is on, black frames are written. Alpha is dropped.
- **Write-only.** `/anim/record` has no getter, so it is not in the panel and not in the settings
  dump (a pasted `outputBundle:set` would otherwise start or stop a recording when a cue starts).
  `param::Bool(address, description, get, set)` with an empty `get` now leaves `p.get` empty
  (write-only) instead of wrapping it, which would throw when the GUI called it.
- **The `record` config block**, both keys optional: `"record": { "codec": "h264", "rate": 30 }`.
  `codec` is `"prores"` (default, ProRes 422 HQ) or `"h264"`; `rate` is an integer from 1 to 240
  (default 60). Anything else, an unknown key included, is FATAL at load.
- **Files:** each start opens `<project>/recordings/<YYYYmmdd-HHMMSS>.mov` (`-2`, `-3`, ... if it
  exists), beside `logs/`; `proj/*/recordings/` is in `.gitignore`. Output is a fixed rate: each
  output frame takes the render nearest its time, a repeat when the render is slow, a skip when
  fast, so the duration is right. The render never waits on the GPU or the encoder; a frame the
  recorder cannot take is dropped (a repeat of the one before) and counted.
- **ffmpeg** (the binary, on `PATH`) encodes: raw frames are piped to a child process, with the
  VideoToolbox encoders, so recording is macOS-only (elsewhere a start is refused). Homebrew's OpenCV
  already installs it. A start is refused (red line, the request goes back to 0) when it is missing,
  when the screen's size is odd (ProRes needs an even width, H.264 an even width and height), or when
  the folder cannot be made.
- **Lines:** at boot `[record] prores at 60 fps into <folder> (ffmpeg: <path>)`, or in red that
  ffmpeg was not found; at start `[record] 1920x1080 prores at 60 fps -> <path>`; at stop the path,
  frames, seconds, repeats and drops, in red with the cause when ffmpeg or the disk failed. The
  inspector shows `REC m:ss` while recording (so Cmd+A hides it with the rest).
- **A crash** (even SIGKILL) leaves the file readable up to its last whole second (fragmented
  `.mov`). A normal quit closes the file; Ctrl-C reaches only the app, so its shutdown does.

## 2026-11-28 (f) — `p:sum(list)` in a patch

`lib.sc.patch` gains `p:sum(list)`: the sum of a list of signals, the same as writing
`list[1] + list[2] + ...`, so it builds no stage and whatever reads it gets a cable from each.
It is for a list built by a loop or `lib.mapFn`, where `lib.sum` would start from the number 0
and `0 + sig` builds a `scaleOffset`. An empty list, a hole, a non-signal entry, a signal from
another patch, or `p.sum` with a dot is an error. `docs/sc-patch.md` §3.

```lua
local oscs = lib.mapFn(midi, function(m) return p.sawtooth{ freq = lib.mtof(m), amp = 0.2 } end)
local lp   = p.lowpass(p:sum(oscs), { freq = 800 })
```

## 2026-11-28 (e) — Fit per source: each camera placed by its own aspect

**Breaking for a cue that draws `lua_shape` / `lua_bezier` at CV positions, and for a project that
relied on a wider or taller camera filling the screen's width.** Spec: `docs/output-plan.md`, S2.

- **`/video/<n>/fit`** (`fit` or `fill`, default `fit`) and **`/video/<n>/area`** (`x y w h` in
  screen 0-1, top-left origin, Y down, default `0 0 1 1`; `w` and `h` above 0) for each configured
  camera. `fit` shows the whole picture in its area with bars; `fill` covers the area and crops.
  A bad value is refused with a warning and the old one stays. Split screen or picture-in-picture
  is two `area` sets.
- **Every camera-space image is read through the placement of its source**: `camera_<n>` through
  camera n's, and `camera`, every `cv_*`, the flow field, the contours, the hulls, the `frame` and the
  inspector's markers through the analysed camera's (the one that `/video/source` picks). The
  camera-space drawables are scissored to the analysed area. A source with no frame yet has no
  placement and shows no data. `render(transform, dt)` is now `render(dt)`; the scene computes the
  placements.
- **A camera of another aspect is fitted, not filled to the width**: before, a taller camera was
  cropped and a wider one barred, an artifact of how the picture used to be scaled. With no
  `screen.size` the first camera looks as before under either rule.
- **`lua_shape` and `lua_bezier` points are screen 0-1**, so a shape at `mouseX(), mouseY()` sits
  under the cursor whatever the placement, and a cue's drawing does not move when `/video/source`
  switches. A project with no camera draws as before.
- **`cameraToScreen(x, y)`** takes a position as the analysis reports it (0-1 over the analysed
  frame, **Y up**, as `centroid_y`/`center_y` are) to screen 0-1 (Y down, as `mouseY` and shape
  points are), through the analysed camera's placement. Before a placement exists, and in
  `lua_cli`, it is as if the frame filled the screen: `(x, 1 - y)`. It takes the getters' Y up
  because they are the only camera positions Lua has; a function wanting Y down would make every
  caller remember a flip, and forgetting it draws upside down with no error.

Rationale: the one scene transform placed only the analysed camera, so any other camera's image
was stretched to its rect, and drawing in camera space tied every Lua shape to whichever
camera was analysed. A placement per source, read by screen position, gives each image its own
aspect and keeps screen-space drawing independent of the camera.

Before and after, a cue that drew a shape through the contours' centroids
(`proj/basic-test/cue_1.lua`, which before this drew it upside down: the points were Y down and
`centroid_y` is Y up):

```lua
-- before: the getters' values passed straight in as points
table.insert(points, analysis:centroid_x(i))
table.insert(points, analysis:centroid_y(i))
-- after: screen 0-1, through the analysed camera's placement
local sx, sy = cameraToScreen(analysis:centroid_x(i), analysis:centroid_y(i))
table.insert(points, sx)
table.insert(points, sy)
```

## 2026-11-28 (d) — Cmd+F is the window's own macOS fullscreen

- **`Cmd+F` / `Cmd+W` enter and leave macOS's own fullscreen**, the same as the window's green
  button: on the monitor the window is on, at the display's own resolution, and macOS restores the
  window on leaving. It used to switch the display's mode (on a Retina laptop to 1920x1200 at 1x,
  shrinking the inspector), because GLFW lists no Retina modes to ask for the current one.
- `Cmd+F` no longer steps to the next monitor: move the window to a monitor first, then press it.
- Other platforms keep GLFW's monitor fullscreen. `libcvgl` links `objc` on macOS.

## 2026-11-28 (c) — The screen: a fixed output size of its own

**Breaking for a cue that reads `/mouse/px`, `/mouse/py` or relies on `mouseX()`/`mouseY()` being
over the window.** The legacy apps (`cvgl`, `zhdk`, `basic_app`, `-DBUILD_LEGACY_APPS=ON`) no longer
build. Spec: `docs/output-plan.md`, S1.

- **`"screen": { "size": [1920, 1080] }`** in the config: the size of the image the piece renders,
  two positive integers (anything else, or another key under `screen`, fails at boot naming it; so
  does a size over the GPU's texture limit). Without the key it is the first camera's size
  (1280x720 with no camera), printed at boot as `[screen] WxH (config|camera N|no camera)`. On a
  Retina display that is half the resolution the window used to render at in each direction, so a
  project looks softer until the key is set; the RGBA32F loop is 4x cheaper.
- **The window shows the screen**, fitted whole and centred with black bars, recomputed every
  frame. Resizing, fullscreen or minimizing the window changes nothing rendered. Everything routed
  `to screen` draws into an offscreen 4x-multisampled RGBA8 image that the window blits; ImGui draws
  over the window only.
- **The screen renders while the window is minimized** (it used to skip the passes and freeze the
  loop).
- **The camera picture** fills the screen's width, its height set by the two aspects, from the
  `/video/source` camera's current size, so switching to a camera of another aspect no longer
  stretches it.
- **`mouseX()`/`mouseY()` are 0-1 over the screen**, not the window; over a bar they pass 0 or 1
  (not clamped), so a shape drawn at the cursor sits under it. `/mouse/px`, `/mouse/py` are screen
  pixels. The inspector's object labels are placed through the same fit.
- **Line widths are screen pixels** (they were window points), and line extrusion uses the
  screen's aspect, not the first camera's: a line is no longer thicker one way after the window's
  aspect changes. The vignette is given the camera picture's aspect.
- **Cmd+W restores the window's size** (it restored the monitor's after Cmd+F). The window opens
  at the screen's size, capped to the primary monitor's work area at the screen's aspect
  (`[screen] window capped to WxH (monitor work area WxH)`).
- Removed: `cvglContext`'s transform, aspect, viewport and resize machinery, `cvglCallbacks.*`,
  `cvgl_lua_MainProcess::setVignette`. `cvglScene::init(paths, screen_size)`,
  `render(transform, dt)`, `present(window_pixels)`.
- `cvgl_tests`: `test_screen_fit`, `test_screen_config`; the GL tests read `getTexture("screen")`;
  `test_gl_feedback` 8 and `test_gl_chain` 17 are rewritten (resize changes nothing rendered;
  present).

## 2026-11-28 (b) — Shader compile errors print only the GL log

- A failed compile (an operation, a built-in, the prelude) prints the line naming the file, then
  the GL log indented under it, e.g. `fragment: ERROR: 0:14: Use of undeclared identifier 'foo'`.
  An operation's line numbers are its file's own. The whole assembled source, prelude included, is
  no longer printed after it.
- Every compile, at boot and on each reload, no longer prints a `Caching for Shader Obj` line per
  uniform.
- `cvglShader` keeps the log (`log()`) instead of printing; the scene, or `loadShaderFiles` for the
  legacy apps, prints it. A log longer than 1024 bytes is no longer cut short.
- `cvgl_tests`: `test_gl_ops` 13b.

## 2026-11-28 — OSC: every engine parameter moves under `/cv`, `/gl`, `/video` or `/anim`

**Breaking, for every cue that sets an engine parameter.** The root is left to cues and controllers.
Spec and reasons: `docs/osc-namespace-plan.md`.

- **`/cv/`**: every CV processor and `cvglCV` parameter, leaf unchanged (`/thresh` -> `/cv/thresh`,
  `/use/preprocess` -> `/cv/use/preprocess`, `/track/reset` -> `/cv/track/reset`), except
  `/analysis/color_mode` -> `/cv/color_mode` and `/analysis/resize` -> `/cv/resize` (the
  commented-out `/resize_scale` alias is gone). `/gauss_sigma`, `ProcessorBasic`'s alias of
  `/gauss/sigma`, is deleted: use `/cv/gauss/sigma`. One address still sets every processor that
  registers it, so a cue reaches the active processor without knowing which it is.
- **`/gl/`**: everything the scene registers: `/feedback/fade` -> `/gl/feedback/fade`, `/chain` ->
  `/gl/chain`, `/layer/N/...` -> `/gl/layer/N/...`, `/mix/a` -> `/gl/mix/a`, and user operations,
  `/<op>/<input>` -> `/gl/<op>/<input>`.
- **`/video/`**: `/use/camera` -> `/video/source`, `/camera/flip` -> `/video/flip`;
  `/video/movie/frame|loop|hold` and `/video/enable` are unchanged.
- **`/anim/`**: `/video/black` -> `/anim/black`, `/video/mirror_gui` -> `/anim/mirror_gui`. An
  incoming `/anim/*` other than `/anim/query` now reaches parameter dispatch (it used to be removed
  before it, with all of `/anim/*`).
- **Status:** `/anim/camera/<id>` -> `/anim/video/<id>`, arguments unchanged (the inspector console
  in the SuperCollider repo reads the new address).
- **Config:** `osc.destinations` refuses `cv`, `gl`, `video` and `anim` as names, as it refuses `sc`:
  a destination with a root's name would take every message meant for that root.
- **Operation names** only have to avoid the scene's own names under `/gl/` (`feedback`, `mix`,
  `chain`, ...), so `shader-lib/invert.fs` loads as `/gl/invert/...` beside the CV `/cv/invert`. G4
  spec change J in `docs/compositing-framework-plan.md`.
- `proj/basic-test`'s `/threshold` lines, which never matched a parameter, now send `/cv/thresh`.
- `/flow/` was shared and now splits: `/flow/preset` (the DenseFlow processor) -> `/cv/flow/preset`,
  every other `/flow/*` (the scene's flow pass) -> `/gl/flow/*`.
- `cvgl_tests`: `test_osc_namespace_cv` and `test_osc_namespace_gl` (every address under its root;
  `invert` loads as an operation beside `/cv/invert`; `contour`, a scene name, is still refused, and
  that assertion was measured to fail when the check read the first segment); `test_anim_status`
  (`/anim/black` stays in the bundle) and `test_osc_config` (the five reserved names).

## 2026-11-27 (d) — User shader operations; every shader read from `shader-lib/` (G4)

A `.fs` file with an ISF-shaped header in a shader folder is an operation in `/gl/chain`, its
parameters taken from the header. The engine's own shaders are read from the same folders, nothing
is embedded, and any of them recompiles on save. Step G4 of `docs/compositing-framework-plan.md`,
whose G4 spec has the file format and every rule. Addresses are given as they are after the next
day's namespace change (2026-11-28).

- **Config, breaking:** `paths.shaders`, an array of folders searched in order, each resolved as
  other config paths are (project folder, its `../..`, `$ANIMISM_ROOT`, cwd); absent means
  `["shader-lib/"]`. A project lists its own folder first: `["shaders/", "shader-lib/"]`.
  `paths.shader_directory` is gone: a config that still has it warns once at load, and the value is
  not used. The configs in `proj/` dropped it, `proj/sc-dev/config.json` only in the working tree
  (it holds other uncommitted changes), so the committed copy still warns.
- **`shader-lib/`** at the repo root, beside `lua-lib/`: `engine/` holds the built-ins' files (moved
  from `src/shaders/`) and `isf_prelude.glsl`; `backup/` the six files no program uses (read only by
  the legacy apps' copy step); the `.fs` files directly in it are shared operations, `invert.fs` and
  `rgb_split.fs` to start. A file in two folders is taken from the first, and one line at boot names
  both. A built-in whose file no folder holds stops the app at boot, printing every folder searched.
- **Nothing is embedded:** `src/shaders/`, `scripts/generate_embedded_shaders.sh`,
  `include/EmbeddedShaders.h` and CMake's embedding step are deleted, so a new shader file needs no
  `cmake -B build`. `cvgl_tests` gets `shader-lib/` copied beside it, as `lua-lib/` is.
- **An operation's file:** a `/*{ ... }*/` JSON header first (`DESCRIPTION`, `INPUTS`; `ISFVSN` is
  allowed and ignored; any other key refuses the file), then `#version 330 core`. Input types are
  `float`, `bool`, `long`, `color`, `point2D` and `image` (at most 8). An image input is read only
  through `IMG_NORM_PIXEL`, `IMG_PIXEL`, `IMG_THIS_NORM_PIXEL` and `IMG_THIS_PIXEL`, which read any
  tex as a layer at white shows it (premultiplied, no data transparent); a raw `texture()` on it does
  not compile. The prelude supplies `TIME`, `TIMEDELTA`, `FRAMEINDEX`, `RENDERSIZE` and
  `unpremultiply()`. The output is premultiplied. These are ISF-shaped files, not ISF files: one
  written for another ISF host does not load as it is. A refused file is named with its reason.
- **In `/gl/chain`:** an operation's name is the file's stem (`[a-z0-9_]+`), and it is a word like
  `mix`: one instance, no state, run only when something reads it, earlier-only, writing the tex
  `<name>` (screen space, `GL_RGBA16F`) that a layer shows and later entries read. Its parameters
  are `/gl/<name>/<NAME>`: an image input takes a tex name (default `""`), any other a value with
  the header's range and default. The tex dropdowns list operations after `mix`. Not loaded, with a
  warning, leaving the name free for a target: a `/gl/chain` word (`mix`, `feedback`, ...), `input`,
  a name the scene uses directly under `/gl/`, a stem an earlier folder already has, a file with no
  header. A file whose header loads and whose code does not compile keeps its name and parameters
  and makes nothing (`'<name>' is not compiled; it makes nothing`, once something reads it).
- **Reload on save** (one efsw watcher over every listed folder). It applies at the next render, and
  `lua_core` renders on camera frames, so with no camera nothing reloads. A built-in's file
  recompiles every program using it, the prelude every operation, an operation's file that
  operation with its values kept. A failed compile keeps the old program and prints the GLSL log,
  whose line numbers are the file's own. Changed inputs print `<name>: inputs changed: restart to
  apply`; changed ranges, defaults or labels apply at restart; a new `.fs` prints `new shader:
  restart to load`.
- **Fixes, in `cvglShader`:** a program that failed to link was used as if it had linked; it is now
  a failure. Uniform names longer than 27 characters were cut short when cached, so setting one did
  nothing.
- `cvgl_tests`: `test_isf` (no GL: the header parse, its refusals, the assembled source) and
  `test_gl_ops` 1-14 (folders, placement equal to `mix`'s, parameters, names, shadowing, the ISF
  uniforms, reload, `#line`, a long uniform name). `proj/sc-dev/feedback-test.lua`: key `i` cycles
  off -> `rgb_split` of the camera -> `invert` of `rgb_split` -> off.

## 2026-11-27 (c) — Fix: `lua_shape` and `lua_bezier` no longer blink

- **Fix:** the Lua-drawn trail and curve went blank for a camera frame at a time. Every new camera
  frame cleared all geometry not marked static (`updateFromAnalysis` -> `clearDynamic()`), the Lua
  drawables' included, and they were refilled only if new points had arrived since the last camera
  frame. The cue's points and the camera's frames are not in step, so a frame that came first left
  the shape empty until the next. Seen where nothing covers the gap: through the loop in bright
  camera areas, where the camera hides the held trails. A curve sent once (as `feedback-test.lua`'s
  bezier) was wiped at the second camera frame.
- `lua_shape` and `lua_bezier` are now registered `is_static`: their geometry belongs to the cue and
  stays until new points replace it, through camera frames and processor changes. A cue that stops
  sending points keeps its last shape; hide it with `/lua_shape/enable 0` (both cues in `proj/` that
  use these already do).
- New points are applied once per draw in `lua_core`'s main loop (`applyLuaGeometry()`), not only
  when a camera frame arrives, so a shape updates without a camera too.
- `cvgl_tests`: `test_gl_chain` 24 (failed before the fix).

## 2026-11-27 (b) — `mix`: a dissolve or a wipe between two texes (G3-mix)

`mix` is an operation in `/chain` (no longer a reserved word): GLSL's `mix(a, b, w)` of two texes
into the tex `mix`, which a layer shows. Step G3-mix of `docs/compositing-framework-plan.md`.

- **OSC, new:** `/mix/a`, `/mix/b` (any tex name, default `""` = no data, each placed by its space);
  `/mix/amount` (0..1, default 0 = `a`; clamped in the shader, since an OSC set is not);
  `/mix/amount/mask` (any tex name, default `""` = no mask) and `/mix/amount/invert`. The weight is
  `amount` times the mask, which reads a tex as `/layer/N/mask` does (its alpha as a layer: a mask's
  value times its coverage, a colour tex's alpha, a mono tex's value), and no data is 0, so `a`
  shows.
- **Inputs are read as a layer at white shows them**, premultiplied: a colour tex as it is (a
  straight one times its alpha), a mono value v as `(v, v, v, v)`, a mask as white at alpha value x
  coverage, no data transparent. So inserting `mix` at `amount` 0 changes nothing a layer shows.
- One instance, without state, skipped when nothing reads it. Its output is `GL_RGBA16F` at the
  window's size, screen space, premultiplied; made when it first runs, freed when unlisted.
  `getTexture("mix")` returns it for tests. The tex dropdowns list `mix` after `feedback`;
  `/feedback/in` and the mask readers (`/feedback/pregain/mask`, `/feedback/fb/mask`,
  `/mask_combine/a|b`) do not take it.
- A dissolve: `/chain "ta tb mix"`, `/mix/a ta`, `/mix/b tb`, a layer showing `mix`, and ramp
  `/mix/amount` 0 -> 1. A wipe: draw a shape into a target listed before `mix`, `/mix/amount/mask`
  naming it, `amount` 1: `b` shows through the shape and `a` around it (`invert` swaps them).
- `cvgl_tests`: `test_gl_chain` 18-23; test 4 (`mix` accepted) and `test_gl_layers` 24 (the
  choices) changed. `proj/sc-dev/feedback-test.lua`: key `m` cycles off -> dissolve -> wipe.

## 2026-11-27 — `/chain`: targets, routing, and the loop as a stage (G3)

The frame is drawn through one ordered list of targets and operations, and every drawable is routed
into it by name. Step G3 of `docs/compositing-framework-plan.md`.

- **`/chain`** (new, a String, default `"input lumakey mask_combine"`): the targets and operations in
  run order, separated by spaces; the screen is implicit and last. A target is a free name
  (`[a-z0-9_]+`, up to 8): a `GL_RGBA16F` texture at the window's size, made when listed, freed when
  unlisted, cleared each frame it runs. The operations are `lumakey`, `mask_combine` and `feedback`.
  An entry reads only what is listed before it, and the sources (`camera`, `camera_<n>`, `cv_<name>`,
  `motion`) from anywhere; a name listed at or after the reader has no data there and warns once. An
  entry nothing reads is skipped, but `feedback` runs whenever it is listed. A refused word (`screen`,
  a repeat, a reserved name: `mix`, `motion`, `cv_*`, `camera*`; a ninth target; not a name) is
  ignored and warns once.
- **OSC, breaking: `/<prefix>/to` replaces `/<prefix>/feedback`** on every drawable: a String of
  `screen` and/or targets that `/chain` lists, default `"screen"`; `""` draws it nowhere. Migrate
  `feedback` 0 -> `"screen"`, 1 -> `"input"`, 2 -> `"input screen"`. Routing holds whether the loop is
  on or not: a drawable routed only into targets nothing reads is not drawn, and warns once. A word
  that is not a listed target is not drawn into, and warns once while the drawable is enabled.
- **OSC, breaking: the loop is the `feedback` stage.** Listing it in `/chain` switches it on
  (`/feedback/enable 1` -> `/chain "input lumakey mask_combine feedback"`); unlisting it frees its
  buffers, so listing it again starts with no trails. Its output is the tex `feedback`, which a layer
  shows: `/feedback/order 1` -> `/layer/4/tex feedback`, `/layer/4/enable 1`, `/layer/4/color 1 1 1 1`,
  `/layer/4/order 1` (a layer's alpha defaults to 0.8; at 1 it looks as the loop did). `/feedback/in`
  (new, default `input`) names the target the loop takes in, which must be listed before it; `""`
  takes in nothing. Gone: `/feedback/enable`, `/feedback/order`, the `feedback` drawable and the
  `composite` shader. `proj/sc-dev/feedback-test.lua` is migrated; `proj/*/logs/` are not.
- **Masks with the loop off:** `lumakey`, `motion`, `mask_combine` and the `cv_<name>` masks are made
  whenever something that runs reads them, loop or not. `/lumakey/in` (new, default `input`) keys any
  tex, placed by its space. **Breaking:** `/lumakey/target` is `/lumakey/luma`.
- **Texes:** `feedback` and the targets join the names a layer, a fill or `/lumakey/in` reads (screen
  space, premultiplied; layers and fills undo it). A layer showing a screen-space tex covers the whole
  window, not only the picture's rect. The tex dropdowns list `feedback` and the targets `/chain`
  lists.
- **`/layer/N/mask`** (new) crops a layer: its alpha is multiplied by what the named tex would show as
  alpha (a mask's value times its coverage, a colour tex's alpha, a mono tex's value), and no data
  hides. `/layer/N/mask/invert` flips it. `camera` crops to the picture's rect; a target crops to a
  shape drawn in it.
- Engine: `cvglScene::render(transform, aspect, windowHeight, glm::ivec2 screen_size, dt)` takes the
  window's framebuffer size (`cvglContext::framebufferSize()`, (0, 0) while minimised, when the
  passes are skipped and the targets kept). Gone: `cvglFeedbackTargets`,
  `cvglContext::feedbackTargets()`, `CompositeShaderSpec`, `Drawable::feedback`; `feedbackTexture()`
  and `maskTexture()` are `getTexture(name)`. `Parameter::choices` is a function the GUI asks on each
  draw; `param::Choice` takes a vector or a function.
- `cvgl_tests`: `test_gl_chain` (new, tests 1-17). `test_gl_feedback`, `test_gl_flow` and
  `test_gl_layers` are migrated; the assertions that changed with the behaviour are listed in the
  plan's "G3 as built".

## 2026-11-26 — Movie parameters: `/video/movie/*`, greyed out without a movie

- **OSC, breaking:** `/video/loop` and `/video/hold` are `/video/movie/loop` and
  `/video/movie/hold`, beside `/video/movie/frame`. No cue in `proj/` sent them.
- **Inspector:** the three are greyed out while the active camera is not a movie. They act on the
  active camera's movie player and do nothing without one, so a checkbox there used to untick
  itself on the next frame, which read as the setting switching itself off. Their tooltips still
  show. A message to them still reaches the setter, a no-op as before.
- `Parameter::available` (new, optional): whether the parameter does anything right now; the GUI
  is its only reader. Empty means always.

## 2026-11-26 — The mirrored GUI can be clicked

- **Fix:** with `/video/mirror_gui` on, clicks in the inspector missed their widgets, so the
  mirror could be turned on from its checkbox but not off again. The mouse was flipped after
  `ImGui::NewFrame()`, which had already picked the hovered window from the unflipped position,
  and the flip was applied to ImGui's persistent `io.MousePos`, so it flipped back every frame the
  mouse did not move. The queued mouse events are now flipped once each, before `NewFrame`
  (`cvglGUI::mirrorQueuedMouse`), and a toggle re-sends the current position mirrored so a click
  without moving first lands correctly. `m_mirror_x` is atomic, since OSC sets it from its thread.

## 2026-11-26 — Any tex in layers and fills, camera texes (G2-tex)

The drawing consumers name any tex: a CV tex, a GL mask or a camera frame. Step G2-tex of
`docs/compositing-framework-plan.md`.

- **OSC, breaking:** the `cvimage` layers are `layer`: `/cvimage/N/enable|order|feedback|color|
  invert|tex` become `/layer/N/...` (N 1-4), and the drawables `layer_1`..`layer_4`. Migrate every
  cue: `["/cvimage/1/enable"] = 1` becomes `["/layer/1/enable"] = 1`. `proj/*/logs/` are not migrated.
- **Fills:** `/contour/tex` and `/hull/filled/tex` (new) name a tex for the contour polygons and the
  filled hull, with `/contour/invert` and `/hull/filled/invert`. `""` (the default) is the solid
  `color`, as before; a layer with `""` draws nothing. Both moved from the `solid` shader to `fill`
  (`solid` stays for the defects).
- **Names:** `""`; `cv_<name>`, a CV tex (camera space); `lumakey`, `motion`, `mask_combine`, a GL
  mask (screen space); `camera`, the analysed frame (what `frame` shows); `camera_<n>`, camera n's
  newest frame (camera space), n from 0 to the number of configured cameras minus one. Names match
  exactly (`camera_01` is unknown); an unknown name draws nothing and warns once per address and name.
- **Masks drawn:** a mask shows as `color` with its coverage as alpha (no data is transparent), at
  the mask's screen position. Only while the loop is on; with it off a mask draws nothing, silently.
  A mask a layer or fill names is made even when no gain names it (`motion` there turns flow on).
  Masks are made in two phases around the loop's input pass: a mask that reads the input (`lumakey`,
  or a `mask_combine` fed by one) is refused for a drawable drawn only into the loop (`feedback` 1,
  and in the pass 1 of `feedback` 2): it draws nothing there and warns once.
- **Cameras:** `camera` is uploaded once per new analysed frame, only while `/video/enable` is on
  (off freezes it for every reader: `frame`, layers and fills). `camera_<n>` is camera n's newest
  frame at the camera's rate, kept only while an enabled layer or fill names it; `camera_<active>`
  is its own copy, not an alias of `camera`, so `/use/camera` shows no black or wrong frame.
- **Gone:** `/textured_contour/*` and the `textured_contour` drawable, `cvglScene::setTexture`
  (tests call `setDisplayFrame`), `cvgl_lua_MainProcess::uploadFrameTextures`, `cvimage.fs`.
- Engine: `FillShaderSpec` (`src/shaders/fill.fs`) replaces `CvImageShaderSpec`;
  `cvglFeedbackTargets::layer()` is `input()`; `cvglScene` gains `setCameraCount`, `setDisplayFrame`,
  `setCameraFrame`, `wantedCameras`, and `MaskNames` becomes `Names` under `m_names_lock`.
  `setCameraCount` runs beside `setCvTexNames`, after `init()` and before `getParameters()`.
- `cvgl_tests`: `test_gl_cvimage` is `test_gl_layers`, tests 23-33.

## 2026-11-25 (b) — CV texes as masks on the loop's gains (G2)

The active processor's texes join the mask table, so `/feedback/pregain/mask`, `/feedback/fb/mask`
and `mask_combine`'s inputs can name one. Step G2 of `docs/compositing-framework-plan.md`.

- **Names:** `cv_display` and `cv_mask`, as the cvimage layers name them. No new addresses: the four
  mask-name parameters list them among their choices. They come first in the table (`cv_display`,
  `cv_mask`, `lumakey`, `motion`, `mask_combine`), so `mask_combine` can read one.
- **Value:** the tex's grey level, mapped from camera space into the loop's screen space by a
  `cvmask` pass. A colour tex (GraphSeg's `display`) reads as its brightness (0.299/0.587/0.114).
  No data (reads as 1, the gain unmasked) outside the camera picture, with a zero-scale transform,
  and while the latest CV set lacks the tex (passthrough, a processor that does not publish it).
- **No settings of its own:** no `tol`, `fade`, `mix` or `invert`; each gain's own `invert` applies.
  On `fb`, a black-and-white mask keeps the trails where white and erases them at once where black.
- **Copied when needed:** with the loop enabled, a CV mask a gain needs (directly or through
  `mask_combine`) is copied by the camera thread, as a tex an enabled cvimage layer names already was.
- Engine: `src/shaders/cvmask.fs`, `CvMaskShaderSpec`; `cvglScene::MaskProducer` gains `shader` (the
  spec it runs, `cvmask` for a CV entry). **`setCvTexNames` must now run after `init`** (it builds
  the CV entries from the `cvmask` spec), and still before `getParameters`.
- `proj/sc-dev/feedback-test.lua` has no keys any more: `init` sends the starting state once and the
  rest is set from the ImGui panel (every key used to re-send the whole loop state, overwriting it).
- `cvgl_tests`: `test_gl_cvimage` 15-22.

## 2026-11-25 — CV texes and `cvimage` layers replace the mask overlay (C1)

Each CV processor publishes named images (texes) and four `cvimage` layers show them; the old
CV-to-GL mask path is gone. Step C1 of `docs/compositing-framework-plan.md`.

- **OSC, breaking:** `/mask/enable`, `/mask/color`, `/mask/invert` are now `/cvimage/1/enable`,
  `/cvimage/1/color`, `/cvimage/1/invert`; layers 2-4 have the same set. New `/cvimage/N/tex`
  (string choice): `cv_display` (default on layer 1, what `/mask` showed), `cv_mask` (the image the
  contours are found in), or `""` (default on 2-4). `cv_<name>` is the active processor's tex. Draw
  orders 2-5 (the loop is 1, the contours 6).
- **Texes:** `ICVProcessor::texNames()` and `publish()`; `run()` calls `process()` and publishes its
  output as `mask`. A tex is copied only while an enabled layer names it, and swaps with the display
  frame, so it always matches the frame under it. A colour tex (3 channels) shows as it is: its
  alpha is the layer's `color` alpha, `color` rgb and `invert` do not apply.
- **Behaviour changes:** passthrough (`/use/preprocess none`) shows no cvimage (was the resized frame
  in the mask colour); a layer updates with `/video/enable` off (it froze before); the staleness
  hide is gone, so a cue's `/cvimage/1/enable 0` is no longer re-enabled when geometry turns fresh.
- **Processors reset on activation:** a processor selected after another (or after passthrough)
  is `reset()` first, so Difference's first frame back is not compared against one from before the
  switch. DenseFlow's first-frame path also clears its threshold.
- Engine: `include/cv/CvTexSet.hpp`, `CvImageShaderSpec`, `src/shaders/cvimage.fs` (replaces
  `mask_overlay.fs`); deleted `cvglCV::cacheMaskFrameForDraw`/`getMaskFrame`, `ICVProcessor::setMask`,
  `object::Mask`.
- Cues migrated: `proj/basic-test`, `proj/apo-basic-send/apo-cue.lua`, `servers/tests/fixtures/cue_1.lua`.
- `cvgl_tests`: `test_cv_textures` (1-7) and `test_gl_cvimage` (8-13).

## 2026-11-24 (d) — `mask_combine`: two masks into one (G2-combine)

A third mask producer reads two masks and writes one, so a gain can take bright AND moving, bright
AND still, bright OR moving. Step G2-combine of `docs/compositing-framework-plan.md`.

- **Added, `/mask_combine/*`:** `a` and `b` (string, default `""` = none; `lumakey` or `motion`),
  `a/invert` and `b/invert` (bool, default 0: that input's value as 1 - value; coverage untouched),
  `op` (`multiply`, the default, `min` or `max`; an unknown string warns and leaves it unchanged).
  `multiply` and `min` are AND, `max` is OR, an input's `invert` is NOT. No `mix`: each input's own
  `mix` already fades its key. `mask_combine` joins the choices of `/feedback/pregain/mask` and
  `/feedback/fb/mask`.
- **An input with no data takes no part:** where one input's coverage is 0 the result is the other
  input's value, and the coverage is the greater of the two. So with one input `mask_combine` is that
  input (with its invert), and `max` does not turn 1 wherever one input has nothing to measure.
- **The mask table is ordered** (`lumakey`, `motion`, `mask_combine`) and a producer reads only masks
  before it. An input naming `mask_combine` itself, or an unknown name, warns once and has no data.
  A producer runs when a gain names it or a needed producer reads it, each once per frame, in table
  order; `motion` reached only through `mask_combine` still starts flow. The unknown-name warning
  now names the address (`/feedback/pregain/mask`, `/mask_combine/a`, ...).
- Engine: `MaskCombineShaderSpec`, `src/shaders/mask_combine.fs`, `cvglScene::neededMasks`.
- `cvgl_tests`: `test_gl_flow` 22 to 27 cover it.
- `proj/sc-dev/feedback-test.lua`: `j` pregain mask `mask_combine` on / off (`a` lumakey, `b`
  motion), `l` op, `p` `b/invert` (bright AND still).

```lua
outputBundle:add("/mask_combine/a", "lumakey")
outputBundle:add("/mask_combine/b", "motion")
outputBundle:add("/mask_combine/op", "min")             -- bright AND moving
outputBundle:add("/feedback/pregain/mask", "mask_combine")
```

## 2026-11-24 (c) — String parameters can declare choices (`param::Choice`)

- `Parameter::choices` and `param::Choice(address, description, choices, get, set)`: a STRING parameter
  with a choice list is drawn as a dropdown in the GUI instead of a text field (`""` shows as `(none)`
  and is sent as `""`). The list is only what the GUI offers; the setter still decides what is valid.
- `/use/preprocess`, `/feedback/pregain/mask` and `/feedback/fb/mask` use it. The GUI's
  `/use/preprocess` special case is gone.

## 2026-11-24 (b) — Masks on the feedback loop's two gains: `lumakey`, `motion` (G2-mask)

The luma key experiment becomes a mask producer, and a second producer keys the flow field on speed.
`feedback` names one mask per gain, by name. Step G2-mask of `docs/compositing-framework-plan.md`.

- **A mask** is a value and a coverage, both 0..1 (R and G of a `GL_RG8` target at the loop's size),
  made each active frame after the layer pass and only when an input names it. Coverage 0 means the
  producer had nothing to measure there (`lumakey`: nothing drawn; `motion`: outside the camera
  image), and a consumer reads such a pixel as 1 whatever it does with the value, `invert` included:
  no data is no effect.
- **Removed, with no shim:** `/feedback/key/{target,tol,fade,mix,erase}`.
- **Renamed:** `/feedback/in` -> `/feedback/pregain`, `/feedback/scalar` -> `/feedback/fb`. Meaning
  and defaults are unchanged.
- **Added on `feedback`:** `/feedback/pregain/mask` and `/feedback/fb/mask` (string, default `""` =
  none; `lumakey` or `motion`), `/feedback/pregain/invert` and `/feedback/fb/invert` (bool, default 0:
  the mask's value as 1 - value; the coverage is untouched).
- **Added, `/lumakey/*`:** `target` (0..1, default 0), `tol` (0..1, 0.1), `fade` (0..1, 0.1), `mix`
  (0..1, 1). It keys this frame's loop layer on luma: value 0 within `tol` of `target`, rising to 1
  over `fade`. `fade` 0 is a hard edge (the experiment's `smoothstep` with equal edges was
  undefined). A pixel with any alpha is keyed by its colour; a pixel with none has no data (in the
  experiment it had luma 0 and erase cleared it, letterbox bars included).
- **Added, `/motion/*`:** `tol` (0..2, default 0.05), `fade` (0..2, 0.1), `mix` (0..1, 1). It keys the
  flow field on speed in frame heights per second (width scaled by the field's aspect, so it is
  isotropic): value 0 below `tol`, rising to 1 over `fade`. A stale or missing field reads as still.
  The defaults are a starting guess; under hsflow the field is an edge signal, so the same `tol`
  means something else (`/flow/method`).
- **`mix` defaults to 1** (the experiment's key defaulted to 0): naming the mask is now the on/off,
  and `mix` fades the key in.
- **`pregain` mask:** the feed-in per pixel, `layer * pregain * m`.
- **`fb` mask:** the per-frame multiplier on the previous buffer (from `/feedback/fb` or `decay`)
  becomes `fb * m^(60 dt)` per pixel: `m` is the share of the trails that survives each 1/60 s, on
  top of the loop's own fade. Mask 0 clears at once, under a hold (`fb` 1) too; mask 1 leaves the
  loop unchanged. At 60 fps this is the experiment's `prev *= k * key`; at other frame rates it is the
  same fade per second, where the experiment's depended on the frame rate. 8-bit storage limits how
  slow a fade a mask gives (254/255 is about 2 dB/s); soft values only show near 1.
- **Naming `motion` turns flow on**, with `/feedback/displace/amt` at 0. Flow runs while the loop is
  on and `amt` is not 0 or an input names `motion`; otherwise it forgets its frames as before.
- **An unknown name** warns once per input and name (yellow, listing the known masks) and acts as no
  mask; the lookup runs every active frame, so a later producer is found without resending the name.
  `invert` with no mask or an unknown name does nothing.
- Both inputs may name the same mask; it is made once per frame and they share its settings.
  Engine: `cvglScene::maskTexture(name)`, `LumakeyShaderSpec`, `MotionShaderSpec`,
  `src/shaders/lumakey.fs` and `motion.fs`; `cvglFramebuffer` accepts `GL_RG8`. The two name
  parameters are the scene's own, copied under a mutex on the GL thread.
- `cvgl_tests`: `test_gl_feedback` (10 to 17) and `test_gl_flow` (18 to 21) cover the masks.
- `proj/sc-dev/feedback-test.lua` moves to the new addresses, with keys for each mask and invert.

Before and after, for a cue that used the old key:

```lua
-- before: key out luma near 0 on the feed-in, and clear the loop there too
outputBundle:add("/feedback/scalar", 1)
outputBundle:add("/feedback/in", 1)
outputBundle:add("/feedback/key/mix", 1)
outputBundle:add("/feedback/key/target", 0)
outputBundle:add("/feedback/key/tol", 0.35)
outputBundle:add("/feedback/key/erase", 1)

-- after
outputBundle:add("/feedback/fb", 1)
outputBundle:add("/feedback/pregain", 1)
outputBundle:add("/feedback/pregain/mask", "lumakey")  -- was key/mix 1
outputBundle:add("/lumakey/target", 0)
outputBundle:add("/lumakey/tol", 0.35)
outputBundle:add("/feedback/fb/mask", "lumakey")       -- was key/erase 1
```

## 2026-11-24 — Feedback loop experiments: DIS flow, feed-in luma key, route "both"

Three experiments on top of G1, kept because they look right live. Two of them depart from
`docs/compositing-framework-plan.md` (noted there under "As built"); the plan's shape is still the
target.

- `/flow/method 2`: OpenCV DIS (`PRESET_ULTRAFAST`) on the CPU, on the same `/flow/height` grey
  pair, written into the same field (camera texcoords per second). `/flow/radius` and `/flow/lambda`
  do not apply to it.
- Luma key on the loop's feed-in, `/feedback/key/{target,tol,fade,mix}`: new content whose luma is
  within `tol` of `target` (fading back in over `fade`) does not enter the loop, so the previous
  buffer shows there. `mix` 0 (default) is off.
- `/feedback/key/erase` (0..1, default 0): keyed pixels also clear the previous buffer. Because the
  key applies every frame, it acts as a fast luma-gated decay rather than a hole.
- `/<prefix>/feedback` is now an Int, not a bool: 0 screen, 1 loop, 2 both (into the loop and also
  drawn on the screen under it, so keyed or faded parts of the loop show the live source rather than
  black).
- `cvgl_tests`: `test_gl_flow` gains DIS shift cases. Route 2 and erase have no test yet.

## 2026-11-23 (d) — Flow-driven displace in the feedback loop (G1)

The trails can be smeared along the camera's motion: optical flow is computed on the GPU from the
last two camera frames and the previous loop buffer is resampled along it before it fades. Step G1
of `docs/compositing-framework-plan.md`; the CV analysis pipeline is unchanged.

- `/feedback/displace/amt` (float, -2..2, default 0): displacement along the field (1 moves the trails
  at the camera's own speed, negative against it). 0 leaves the loop as it was and stops flow: with
  it at 0, or the loop off, no flow work is done.
- `/flow/method` (0 hsflow, 1 normal flow), `/flow/radius` (fraction of frame height, default 0.01),
  `/flow/lambda` (regularizer, default 0.5; normal flow wants it far smaller, about 0.01),
  `/flow/height` (rows the frame is resized to for flow, default 270, never upscaled).
- Flow reads the camera frame, not the `Frame` drawable, so `/video/enable` and flow are independent.
  A field older than 1 s, or from a pair more than 1 s apart, is not used.
- Engine: `cvglCV::swapFrameBuffers()` returns whether it swapped and the display buffers carry the
  capture time (`displayFrameTime()`); `cvglScene::newCameraFrame`, `flowFieldTexture()`;
  `cvglFlowTargets`; `src/shaders/flow.fs` added, `flow_repos.fs` removed (the legacy
  `servers/animism` app, off by default, loaded it from disk).
- `cvgl_tests` gains `test_gl_flow` (direction, magnitude, rate independence, displace, staleness,
  letterbox, edge, forgetting, `Frame` untouched); prints `SKIP` without a display.

## 2026-11-23 (c) — GL feedback loop (trails), `/<prefix>/order`

Any drawable can be routed through a feedback loop that leaves fading trails; anything not routed
draws as before. Stage 1 of `docs/gl-feedback-plan.md` (stage 2, the flow smear, is still to come).

- `/<prefix>/feedback` (bool, every drawable but `feedback`): draw it into the loop instead of
  straight to the screen. The camera frame can opt in too (`/frame/feedback`).
- `/feedback/enable` switches the loop. Off, flagged drawables draw straight to the screen, so
  switching it off never hides anything; on again, the loop starts empty.
- `/feedback/decay` (s, default 1): time for the trails to fall to -60 dB, frame-rate independent.
  `0` empties the loop each frame. `/feedback/scalar` (default 0): a raw per-frame multiplier that
  overrides `decay` when above 0. `/feedback/in` (default 1): how much new content enters the loop;
  below 1 an opaque frame in the loop motion-blurs instead of covering the trails.
- `/<prefix>/order` (int, every drawable): settable stacking order. Equal orders now draw in name
  order instead of an arbitrary one. The loop buffer itself (`/feedback/order`) defaults to 1: above
  the frame, below everything else.
- Engine: `cvglFramebuffer` reworked (size and format arguments, float targets, linear filtering);
  `cvglShaderFramebuffer` deleted. `cvglContext::setupWindow` returns `bool` and takes `visible`;
  `lua_core` now exits from `init()` when the window or GLAD cannot be created instead of carrying on.
- `cvgl_tests` gains `test_gl_feedback`, which opens a hidden window and reads the targets back;
  it prints `SKIP` without a display.
- `proj/sc-dev/feedback-test.lua`: a manual dev cue (mouse-driven `lua_shape` trail; keys for decay,
  `in`, frame-in-loop and order). Not in the cue order.

## 2026-11-23 (b) — Settings dump, settings log, `/video/hold`; Esc no longer quits

`lua_core` prints the panel's settings as Lua for a cue's `init`. **Cmd+P** or the panel's
**Print settings** button prints an `outputBundle:set({ ... })` block to the console, copies it to
the clipboard and writes the run's log; bare `p` still reaches cues. Only what the panel shows is
printed (visible sections; no write-only parameters or triggers; a shared address once). A value
that differs from the baseline, the state once the current cue's `init` settings were applied,
carries `-- was <old>`, so the marks are what changed during this cue. Each run also keeps
`<project>/logs/cvgl-settings-YYYYMMDD-HHMMSS.txt`: autosaved every 2 s when the text changed,
written on print and first thing in `stop()`, so an accidental quit loses nothing. It is not a
`.lua` file because the cue watcher would reload the cue on every save. Design and rejected
alternatives: `docs/settings-dump-plan.md`.

- `/video/hold` (bool): the video player keeps delivering the same frame, so CV keeps analysing a
  still and every setting change shows. A seek while held shows the frame sought; release continues
  after it. Live cameras are not affected. The seek bound is now `< frames` (it was `<=`).
- `/video/movie/frame` has a real getter, the index of the last delivered frame, no longer read
  from `cap` on the caller's thread. It appears in the dump as a moving number with a `-- was` mark.
- `/model/path` no longer reloads the ONNX model when sent the path already loaded, so replaying
  settings is harmless.
- **Esc no longer quits; quit is `Cmd+Q`.** `Cmd+Q`, closing the window, Ctrl-C and SIGTERM do, all
  through `stop()`. The old `Cmd+Esc` shortcut is removed: on macOS that chord never reaches the
  key callback (measured), so it had only ever "worked" through the bare-Esc check. The legacy servers
  (`zhdk`, `basic`, `animism`) lose their Esc quit too. Removed the never-called `processInput`.
- Fixed: the cameras start before `initMainParamHandlers` builds the parameter registry, so a first
  frame could apply a cue's pending settings into it mid-build. They now wait on `m_paramsReady`.

## 2026-11-23 — Builds against OpenCV 5

Homebrew's `opencv` is now 5.x (`lib/cmake/opencv5`). Two source changes: the removed C-API
header `opencv2/core/types_c.h` is gone from `cvglConvexHull.cpp`, and `ICVProcessor.cpp` includes
`<opencv2/geometry.hpp>`, where `contourArea`, `arcLength`, `boundingRect` and `moments` moved
from `imgproc`. An existing build directory caches the old `opencv4` path, so after the upgrade
delete `build/CMakeCache.txt` and re-run `cmake -B build`. Camera and video capture
(`test_cv_camera_atomics`, `test_video_player_atomics`) have not been checked on 5.x.

## 2026-11-21 (b) — Lua sees analysis by processor generation, not by cue start

`CueRunner::frameDataToLua` used to drop every frame captured before the current cue started
(also after a hot reload, an SC-reset re-entry and the first cue's release), so a cue's `update`
missed the frames in flight across a switch whether or not anything about the analysis changed.
The drop never reached the snapshot the other ticks read, so `"timer"`, `"midi"`, `"osc"`,
`"key"` and `"mouse"` ticks went on seeing the previous cue's analysis anyway. Now Lua follows the
same rule as the overlay (entry below): a frame is stale only if a different processor has been
selected since it was preprocessed. A stale frame runs no `"frame"` tick, and a non-frame tick reads
empty analysis (`analysis:num_contours() == 0`) from a processor change until the new processor's
first frame. A cue change that keeps the processor now drops nothing. `CueRunner::setProcessorGeneration`
supplies the current generation (`lua_core` only; unset, every analysis counts as current).

`cvglCV::submitFrame` now loads the active processor once and passes it to both `preprocess` and
`triggerAnalysis`; a `/use/preprocess` from another thread between the two used to analyse what the
newly selected processor had left over (its last threshold, for TextureSynthesis), only to discard
the result.

Removed: `src/lua/ffi/cvgl_api_definitions.lua`, an unloaded `ffi.cdef` sketch whose
`analysis:get_num_contours()`-style names never existed, and the unreferenced
`servers/tests/lua/test_script.lua`. The bindings are the Lua C API (CLAUDE.md corrected); the
methods are `num_contours`, `centroid_x(i)`, `contour_points(i)`, ... as in
`lua-lib/cvgl_annotations.lua`. `proj/basic-test` and the `cvgl_tests` fixture cue called the
`get_` names (the fixture threw on every frame without failing the suite); they now call the real
ones. Detail: `docs/lua-core-health-check.md`.

## 2026-11-21 — the CV overlay no longer blanks on a cue change

`lua_core` used to hide the contour geometry and mask on every cue change, for 35-100 ms with a
live camera, even when both cues ran the same processor: results were dropped while the new cue
was loading or its CV settings were pending, and anything captured before the cue started was
treated as stale. Now geometry is hidden only when `/use/preprocess` actually selects a different
processor, until that processor's first result arrives. `cvglCV` counts processor changes
(`processorGeneration()`), each result carries the count it was made under
(`AnalysisData::processor_generation`), and the GL thread compares the two; re-sending the current
processor is not a change. Other CV parameters, `/analysis/resize` and `/camera/flip` never blank.
The first fresh result after a switch is no longer drawn as stale (the flag was computed before
the new result was taken). `CueRunner::isNewCue()` and `getCueStartTime()` are removed (no callers
left), so the render no longer takes `m_luaLock` per draw. A cue's `update` still skips frames
captured before the cue started (`frameDataToLua`), unchanged. Cause and measurements:
`docs/lua-core-health-check.md`, "Overlay flashes between cues".

## 2026-11-16 — named OSC destinations; `send_*`/`scsynth_*` config keys removed

`osc.destinations` maps a name to `{ip, port}`; each is one persistent socket. A cue's `/<name>/x`
goes to that destination as `/x` (with the bundle's timetag) and is removed from the bundle, whether
or not scsynth is configured. `scsynth` is reserved and keeps `/sc/`; `sclang` is where
`/getBuffers` goes. No prefix, or an unknown one, is warned once and dropped: there is no default
destination, so a cue that wanted sclang writes `/sclang/x`. `osc.status` (destination names) is
parsed and validated, and nothing sends status yet. `send_ip`, `send_port`, `scsynth_ip`,
`scsynth_port`, `sc_ip`, `sc_port` are now a startup error naming the replacement; every shipped
config is migrated. Design: `docs/osc-routing-plan.md`.

## 2026-11-16 — `m_osc_lock` removed from `lua_core` and `lua_cli`

The apps' `m_osc_lock` (around `receivedBundle` and the frame's Lua tick) duplicated
`CueRunner::m_luaLock`, which `oscToLua` and `frameDataToLua` already take around their whole Lua
section, as the key, mouse, MIDI and timer paths always relied on. No behaviour change except that
the OSC listener and an analysis thread no longer wait on each other outside Lua. Plan:
`docs/mainprocess-composition-plan.md` stage 4.

## 2026-11-16 — `lua_core` and `lua_cli` own the CV engine and UDP server instead of inheriting

`cvgl_lua_MainProcess` no longer derives from `cvglCV` and `cvglUDPServer`; it holds them as its
first two members, `m_udp` and `m_cv`, so they are still destroyed last. `LuaCliProcess` likewise
holds `m_udp`. The virtual hooks are gone: `cvglCV::processGeometry` / `processMapping` became
`setGeometryCallback` / `setMappingCallback`, and `cvglUDPServer::receivedBundle` is gone in favour
of `setReceiveCallback`. Each app wires its callbacks in `init()`, so every thread that enters it is
visible in one place. `cvglCV`'s frame buffers and `m_lock` are now private. The app's own
parameter list is `mainParameters()` (it was an override of `getParameters()`). The legacy servers
(`-DBUILD_LEGACY_APPS=ON`, already not building) still override the removed virtuals and were left
as reference. Plan: `docs/mainprocess-composition-plan.md` stage 3.

## 2026-11-16 — `cvglUDPServer::setReceiveCallback`

`cvglUDPServer` can hand a received bundle to a `std::function` set with `setReceiveCallback`,
called on the listener thread; set it before `start()`. The `receivedBundle` virtual stays and its
default body now calls the callback, so a subclass that overrides it is unaffected. Nothing uses
the callback yet: `lua_core` and `lua_cli` still override `receivedBundle` and move to the callback
when they stop inheriting from the server (`docs/mainprocess-composition-plan.md` stage 3).

## 2026-11-16 — frame gate and analysis shutdown move into `cvglCV`

`cvglCV::submitFrame(frame, timestamp, analyze)` now owns the try-lock that admits one frame at a
time, the preprocess, the display back-buffer write and the analysis queueing; it returns false when
a frame is dropped. `cvglCV::shutdownWorkers()` stops the analysis thread pools, and
`cvglCV::resizeFactor()` exposes the analysis resize factor. `lua_core`'s `processFrame` calls them
instead of reaching into `cvglCV`'s members, and its `m_cv_lock` is gone (now the private
`m_submit_lock`). One ordering change: `m_new_frame` is set after analysis is queued rather than
before the frame-ready signal; the GL thread reads it once per draw, so the worst case is the same
one-draw delay. No behavior change otherwise.

---

## 2026-11-15 — cue output with no destination is reported

With `osc.scsynth_port` set, a cue's output goes to scsynth (`/sc/...`) or to the general
destination (`/sclang/...`, prefix stripped), and anything else was discarded without a word. It
is still discarded, but `lua_core` and `lua_cli` now print one yellow line per address:

```
[osc] /max/foo has no destination: not /sc/, not /sclang/, not an engine parameter. Dropped (reported once per address).
```

Engine parameters a cue sets (`/hull/color`, `/contour/*`, ...) are consumed by `lua_core` itself
and are not reported. `lua_cli` has no engine parameters, so there a cue's visual parameters are
reported, once each. Projects without `scsynth_port` are unchanged: the whole bundle goes to the
general destination.

Routing that output somewhere (Max, a WFS server) is not built. The proposed `config.json` shape
is recorded in `docs/osc-routing-plan.md` item 1.

---

## 2026-11-15 — `cvglGUI::drawInspector` reads as a list of steps

Engine-internal, no intended behavior change. The 595-line function is now 26 lines that call
twelve private methods in the order the code already ran: `placeInspectorWindow`,
`keepInspectorOnScreen`, `drawConfigurationSection`, `drawParameterSections` (which calls
`drawParameterWidgets`, formerly a lambda), `drawPlotControls`, `extractObjectIds`,
`drawObjectLabels`, `updateMonitoredData`, `drawRawOscTable`, `drawLivePlots`, `drawOscLog`.

The code was moved, not rewritten or reformatted. Two things are not verbatim: the object-ID
list is returned by `extractObjectIds` and passed to the two functions that read it, and the
function-local `static ImVec2 target_pos` became a file-scope static, because it is written
after `ImGui::Begin` and read before it on the next frame.

---

## 2026-11-15 — `lua_core` and `lua_cli` share their startup and OSC routing

`LuaCliProcess::init` repeated `cvgl_lua_MainProcess`'s socket, SuperCollider and cue-runner
setup nearly line for line, both apps carried the same `sendOSCBundle` body, and the two
`main`s parsed `argv` identically. That code now exists once, in
`servers/lua_core/CueAppSetup.{hpp,cpp}` (namespace `cue_app`), compiled into both targets the
way `ConfigLoader` is:

- `projectPathsFromArgs` (project folder or config file from `argv[1]`)
- `openSockets`, `connectSuperCollider`, `createCueRunner`, `startDefaultCue`
- `sendCueOutput` (`/sc/` to scsynth, `/sclang/` to the general destination)

They are free functions taking the UDP server, the `SuperColliderManager` and the `CueRunner`
as arguments; neither app class changed what it owns or inherits. The one difference between
the apps at this level, that `lua_cli` loads no keyboard map, is the `KeyboardMap::Load` /
`Skip` argument to `createCueRunner`.

One visible change: `lua_core` no longer prints `[DEBUG] Routing to sclang: ...` and
`[DEBUG] sent bundle?` for every `/sclang/` message a cue sends. `lua_cli` never printed them.

Removed from `cvgl_lua_MainProcess`: `m_osc_send_ip`, `m_osc_send_port`, `m_scsynth_ip`, which
only carried config values from `init` to the setup steps.

---

## 2026-11-15 — `SwapBuffer<T>` replaces two hand-rolled front/back hand-offs

Engine-internal, no intended behavior change. `cvgl_lua_MainProcess` carried the same four
members twice (front value, back value, mutex, atomic "ready" flag), once for the analysis
results and once for the bundle the inspector shows, with the lock/move/flag sequence written out
at each of the five places that touched them.

- New `include/SwapBuffer.hpp`: `publish(value)` from the producer thread, `takeLatest()` once
  per frame on the consumer thread, `front()` to read. The header comment states which thread
  may call what.
- `m_analysis_results` (`SwapBuffer<AnalysisResults>`) and `m_inspector_bundle`
  (`SwapBuffer<MapOSC>`, was `m_unified_bundle_front`/`_back`) replace the eight members;
  `m_analysis_lock` and `m_bundle_lock` are gone.
- Not converted: `cvglCV`'s display-frame pair (`m_frame_front`/`m_frame_back`). Its back buffer
  is written in place by the camera thread under `m_frame_lock`, which is a different shape.

---

## 2026-11-15 — `cvgl_lua_MainProcess::init` and `draw` read as a list of steps

Engine-internal, no intended behavior change. The two longest functions of the app class are now
short bodies that call named steps, with the code moved rather than rewritten.

- `init()` (177 lines) calls `openSockets`, `connectSuperCollider`, `createCueRunner`,
  `startCamerasAndWindow`, `initGui`, then `initMainParamHandlers` and `cvglUDPServer::start()`.
  Each step's comment says what it needs from the ones before it.
- `draw()` (192 lines) calls `updateGeometryStaleness`, `takeNewFrame` (buffer swaps and scene
  geometry) and `uploadFrameTextures` (camera frame and mask).
- Removed along the way: `m_gl_lock`, which was locked at one site on one thread around
  `cvglCV::swapFrameBuffers()` (that function takes `m_frame_lock` itself); a second
  `m_gui.init()` call, which the GUI's own guard already ignored; and commented-out debug prints.

---

## 2026-11-15 — `lua_core` and `lua_cli` print which build they are

The first line either app prints is now

```
[build] lua_core 9951f7f+dirty, built 2026-11-15 20:08:23
```

- The hash is `HEAD` when the build ran. `+dirty` means tracked files differed from that commit;
  untracked files are ignored.
- The time is when the build last ran, not when a source last changed: the stamp is rewritten on
  every `cmake --build`, so the binary matches the source tree as of that moment. Compare it with
  the clock to tell whether you are running what you just edited.
- Cost: both apps relink on every build, also when nothing else changed. `libcvgl`, `cvgl_tests`
  and the probes do not.
- Pieces: `scripts/write_build_stamp.cmake` (run by the `build_stamp` target) writes
  `build/generated/BuildStamp.cpp`; `include/BuildStamp.hpp` declares `cvgl::buildStamp()`.

---

## 2026-11-15 — Dead code removed; CV processors need no CMake entry

- `CMakeLists.txt` no longer lists `src/cv/processors/*.cpp` by hand. The list repeated what
  `GLOB_RECURSE "src/*.cpp"` already collects (and named Canny twice). A new processor is picked up
  like any other source: add the file, re-run `cmake -B build`.
- Deleted `include/RendererTags.h` (nothing included it), two commented-out blocks at the end of
  `src/lua/LuaWrapper.cpp` (a table template and `table2bundle`), and six members of
  `cvgl_lua_MainProcess` that nothing read or wrote: `m_renderer`, `m_data`, `m_profile`,
  `objects_initialized`, `m_drawRange_x`, `m_drawRange_y`.
- Deleted `ICVProcessor::getPixStats` and its eight overrides. Nothing called it: pixel stats are
  filled on the analysis worker by each processor's `AnalysisJob::stats` callback.

---

## 2026-11-15 — `SuperColliderManager::processInputBundle`: one handler per address

Engine-internal, no behavior change. The 300-line function of consecutive
`if (bundle.addressExists(...))` blocks is now a table of address -> member function, run in the
same order as before, with each block moved unchanged into its handler: `onServerReset`
(`/sc/reset`), `onGroupList` (`/sc/groups`), `onChainBusPool`, `onNodeEndMessage` (`/n_end`, which
calls `onNodeEnd`), `onQueryTreeReply`, `onServerFail` (`/fail`), `onSampleMap`, `onEnvBufMap`.
Handling a new message from scsynth or the boot script is one handler plus one table row. The
`/n_go` block is gone: it read a node ID and did nothing with it. `/n_go` is still stripped before
a bundle reaches a cue.

---

## 2026-11-15 — CV processors: one `analyzeAsync`, in the base class

Engine-internal, no behavior change. Each of the eight processors carried its own copy of
`analyzeAsync`: check the pool, move buffers into locals, enqueue, find contours, fill stats, call
back. `ICVProcessor::analyzeAsync` is now the only one, and a processor supplies what differs:

```cpp
struct AnalysisJob {
  cv::UMat threshold;                        // contours are found in this; empty = nothing to do
  std::function<void(AnalysisData &)> stats; // fills pixel stats, runs on the worker
};
virtual AnalysisJob takeAnalysisJob() = 0;

// ProcessorBasic, whole implementation
ICVProcessor::AnalysisJob ProcessorBasic::takeAnalysisJob()
{
    if (m_threshold_output.empty()) return {};
    return {std::move(m_threshold_output), colorStats(std::move(m_src_color_sized), m_color_mode.load())};
}
```

`colorStats` is the shared "color channels + Sobel" callback (Basic, Difference, GraphSeg,
TextureEnergy). Canny, DenseFlow, TextureSynthesis and SEEDS keep their own stats code, moved into
the callback as it was. Which buffers are moved, cloned or copied is unchanged per processor. A
new processor implements `process`, `takeAnalysisJob` and its parameters, and nothing about
threading. See `ARCHITECTURE.md` §3a.

---

## 2026-11-15 — Drawables: registered by one struct, shader choices live in the `ShaderSpec`

Engine-internal, with one visible change:

- **The mask overlay now starts translucent magenta** (`1, 0, 1, 0.8`) instead of opaque white.
  That default was always written at its registration and silently dropped, because the scene's
  color setter only knew the solid and line shaders. A cue that enables the mask and wants white
  must send `/mask/color`.
- `cvglScene::registerDrawable` takes a `DrawableConfig` in place of eight positional arguments:

  ```cpp
  // before
  registerDrawable(object::AutoHull, DrawingStyle::LINE, LineExtrudeShaderSpec::tag::Name,
                   {1.0, 0.0, 1.0, 1.0}, true, false, 10, "hull");
  // after
  registerDrawable({.name = object::AutoHull,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f),
                    .enabled = true,
                    .draw_order = 10,
                    .osc_prefix = "hull"});
  ```

  The `DrawingStyle` argument is gone: it was stored and never read, and `LINE` only ever meant
  "uses the line-extrude shader". A drawable naming an unknown shader is now reported at startup.
- The scene no longer branches on a shader's name. `ShaderSpec::createMesh()` and `drawMode()` say
  which mesh type and primitive a shader draws with, and `Attributes::setColor()` takes a
  drawable's default color; only `LineExtrudeShaderSpec` overrides the first two.
- Removed `cvglScene::setColor` and `cvglScene::setLineWidth`, which nothing called. Color and
  line width are set as before, through each drawable's parameters (`/hull/color`, `/hull/width`).
- Draw order: the mask overlay and `auto_contour` were both 5, so which drew on top was left to
  chance. The mask stays at 5, `auto_contour` is 6 and `textured_contour` moves from 6 to 7, which
  keeps it above the plain contour as before.
- `cvglContourGeometryExtractor::build` takes a `DefectStyle` (line width, dot radius, minimum
  depth) in place of three positional floats.

## 2026-11-15 — `LuaShowRunner` is now `CueRunner`, with one tick path

Engine-internal; nothing a cue sees is meant to change.

- The class that runs cues is `CueRunner` (`include/CueRunner.h`, `src/lua/CueRunner.cpp`). The old
  name described neither half of it: it runs cues, and Lua is how. Re-run `cmake -B build` once,
  since the source files moved.
- The six entry points (`frameDataToLua`, `oscToLua`, `keyToLua`, `mouseToLua`, the MIDI callback,
  the timer thread) each repeated the same lock / snapshot / fill / tick / send sequence. They now
  build their event and call one private `runTick(event, [analysis,] source)`:

  ```cpp
  MapOSC output;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    output = runTick(event, "key");
  }
  sendOutput(output);
  ```

  A tick that is not a frame used to copy the analysis twice (snapshot to a local, local to the
  member Lua reads); it is copied once.
- Switching cue is one function, `enterCue(n)`, in place of seven copies of the same four lines
  across the OSC, MIDI, keyboard and startup paths.
- A MIDI map action must now be exactly `/cue <n>`, `/cue +<n>` or `/cue -<n>`. Before, a bare
  `/cue` threw `std::out_of_range` on the MIDI thread, and anything else beginning `/cue` went to
  `std::stoi`; both are now ignored. A non-numeric value after `/cue ` still throws.
- Removed, all unused: `m_tickCallback`, `m_package_paths`, `m_lib_watch_ids`, `m_dirty_lock`,
  `m_dirty_modules`, and the declared-but-never-defined `resolveModuleFromPath`.

## 2026-11-15 — OSC parameters: one way to declare them, one registry

Engine-internal; no OSC address, range or default is meant to change, with the exceptions listed
below.

- A parameter is declared with one `param::` call named for its type (`include/ParameterHelpers.hpp`):

  ```cpp
  // before
  params.push_back({"/canny/min", "Set Canny min threshold.",
                    [this](const auto &v) { m_min_thresh = v.getFloat(); }, ParamType::FLOAT,
                    [this]() { return m_min_thresh.load(); }, nullptr, 0.0f, 255.0f});
  // after
  params.push_back(param::Float("/canny/min", "Set Canny min threshold.", m_min_thresh, 0.0f, 255.0f));
  ```

  `Parameter` has one getter (a variant) in place of four typed slots, so its type and its getter
  cannot disagree.
- Shader specs declare parameters the same way. `ShaderSpec::getShaderParameterDefs()` and
  `ShaderParameterDef` (a factory returning a setter over a `void*`) are replaced by
  `bindParameters(Attributes &)`, which returns ordinary `Parameter`s for one drawable's attributes.
- A drawable carries its OSC prefix (`Drawable::osc_prefix`, the last argument of
  `registerDrawable`), and `/<prefix>/enable` is generated for every drawable. Drawables that had
  no enable address now have one, and every enable appears in the ImGui panel.
- All parameters are collected once into a `ParameterRegistry`. OSC dispatch, the ImGui panel and
  the printed API listing read it. Before, the panel rebuilt every parameter every frame, and the
  shared CV, strategy and active-processor setters were registered twice, so they ran twice per
  message.
- A boolean parameter is true for any number above 0 (was: integer part above 0, so `0.5` is now
  true).

---

## 2026-11-15 — screen shader: edge mask exposed, with a feather

The screen shader's `drawRange` crop now works in `lua_core` and is in the ImGui panel and on
OSC, per drawable that uses the `screen` spec (`/frame/...`):

- `drawRange/x left right` and `drawRange/y top bottom` are cut positions in 0-1 image
  coordinates (0 = left / top), default `0 1` (uncut). Outside the range is black. Use them for
  projector edge trims, curtains and swipes.
- `drawRange/feather` softens every cut inward from the cut line, default 0 (hard edge).

It had no effect before because the shader gated it on `is_video_frame`, which was always true
and never set. That uniform and attribute are removed. `vignette/xyr`'s getter now returns three
values, so the panel no longer shows a 4th slider that did nothing (the aspect is always taken
from the window). The vignette's feather is `vignette/fadeSize`.

---

## 2026-11-14 — control maths bodies: `clip`, `min`, `max`, `abs`, `log`, `round`, `linexp`, `change`

Eight new bodies in the SuperCollider repo, usable as `d.<def>` or `p.<def>`: `clip` (lo..hi,
defaults 0..1, no DC blocker), `min` / `max` (two inlets, or the inlet against `val`), `abs`, `log`
(natural, floored so 0 gives -46 and not -inf), `round` (to `step`; `floor = 1` snaps down),
`linexp` (0..1 onto lo..hi exponentially) and `change` (a trigger when the inlet changes). Listed
in `docs/sc-patch.md` section 3. Needs an SC boot.

## 2026-11-14 — `sc_lib.patch`: `%` and `^`; new bodies `mod`, `pow`, `exp`, `powCurve`

`a % b` and `a ^ b` build a `mod` / `pow` stage, with a signal or a number on either side (a
number goes in the stage's `num`/`den` or `base`/`exp` control). The bodies are new in the
SuperCollider repo, with `exp` (e to the inlet, as `p.exp(a)`) and `powCurve`
(`in ** exp(curve)`, a one-control transfer function for a 0..1 signal). None of them can put inf
or NaN on a bus: see the arithmetic table in `docs/sc-patch.md`. Needs an SC boot.

## 2026-11-14 — `sc_lib.patch`: `/` by a signal, `p:print()`

`a / b` between two signals now builds a `div` stage, and `2 / a` a `div` stage with `num = 2`
(both were errors). `div` is a new body in the SuperCollider repo (`synths/div.scd`):
`(in + num) / in2`, 0 where the denominator is exactly 0. A project needs an SC boot for the def
and for `p.div` in its `synth_types.lua`. `a / 0` with the number 0 is an error.

`p:print()` prints what a patch compiled to, one line per stage in spawn order, written as
`name = def(inlets){ args }  -> targets` with mapped controls and sums shown as the signals they
come from; `tostring(p)` returns the text. See `docs/sc-patch.md` section 9.

## 2026-11-13 — `sc_lib.patch` (prototype): a chain written as expressions; lib lists are vectors

`sc_lib.patch()` is a second way to write a chain's stages, for patches where values feed
controls (FM, envelopes scaling envelopes). A stage's output is a Lua value and using it makes the
connection: `p.<def>([name], [inlet signals...], [args])`, a control given a signal is mapped from
it, `*` `+` `-` `/` between signals and numbers make `mul` / `scaleOffset` stages (signal + signal
makes none: the reader gets a cable from each). `p:stages(out, "mainPre")` returns the ordinary
stage list for `sc_lib.chain`, so the planner is unchanged and the list mixes with `d.<def>`
stages. Prototype. See `lua-lib/lib/sc/patch.lua` and `docs/sc-patch.md`.

Editor support: the SC boot (`writeSynthTypes`) now also writes `SynthPatchDefs` into the
project's `synth_types.lua`, one `p.<def>(name?, in1?, ..., args?)` per loaded def, which
`SynthPatch` inherits: def-name completion, the def's controls in the args table at any position,
and the same hover as `d.<def>`. `SynthPatch` no longer accepts any def name on its own, so a
project shows "undefined field" on `p.<def>` until its `synth_types.lua` is rewritten.

`lib.table` / `lib.vector`: every list these return (`aseq`, `nfill`, `mapFn`, `concat`,
`flatten`, `sort`, `sortIDX`, `getByKey`, `nrand`, and so `mtof` etc. of a list) carries the vector
metatable, so `lib.aseq(0, 7) / 7` works. The comparison metamethods are gone: Lua turns the
result of `==` `<` `<=` into one boolean, so they always read as true. `==` on lists is identity
again; element-wise comparison is `lib.eq`, `ne`, `lt`, `le`, `gt`, `ge` (a number broadcasts).
The element-wise functions are annotated generic (number in, number out), which clears the
"number[] to number" warning on `lib.mtof(midi)`.

---

## 2026-11-13 — `Tracker`: `backward = "reverse"` and `"onset"` (scrubbing)

`seq:tracker{ backward = "reverse" }` lets time run either way. An event sounds exactly while
`t0 <= position < t1`: going backward it starts when time drops below `t1` and ends when time
drops below `t0`, with its phase falling. Events sounding at a turnaround stay the same object.
Each event has `dir` (1 or -1), the direction time last moved. In a loop, moving backward past a
cycle start enters the previous cycle at its end, below time 0 as well. The default is still
"reset". See `docs/sequence-redesign-plan.md`.

`backward = "onset"` is a second scrubbing mode: going backward a note starts when time crosses
its `t0` (not its end) and sounds from there down to `t0 - dur`, so the onset rhythm is the same
in both directions. A note that is turned around unwinds and ends back at its onset.

---

## 2026-11-13 — `Sequencer`, `Voices` and their tests removed; `Sequence` + `Tracker` replace them

`lib/Sequencer.lua` and `lib/Voices.lua` (and `test_sequencer.lua`, `test_voices.lua`) are gone,
replaced by `lib/Sequence.lua` (data and pure reads: `Sequence.steps`, `Sequence.times`, `seq:at`,
`seq:set`, `seq:toXY`, the combinators) and `lib/Tracker.lua` (`seq:tracker{}`: events with state
1/0/-1). `Cursor` and `from_array` are gone with them. Callers were moved in steps 1-3
(commit 1b7a22b); the docs now name the new modules. Tests: `test_sequence.lua`, `test_tracker.lua`.
See `docs/sequence-redesign-plan.md`.

Also: `sc_lib` keeps live chain bus claims when `/sc/chainBusPool` repeats with identical
geometry (60841c0).

---

## 2026-11-07 — Voices/SvgScore: event/onset vocabulary, one `curves` table, a fuller trace; `PhraseLang` split out

The export reads `{ {time=, events={ {type="note", ...}, ... }}, ... }`, so the code now calls each
inner entry an *event* and the time group an *onset*.

| before | after |
| --- | --- |
| voice record `.member` | `.event` |
| voice record `.event` (the time group) | `.onset` |
| `evIdx` / `memIdx` | `index` (position within the onset); the onset index is dropped -- `v.onset` is the onset itself, and `key` stays `"<onset>:<index>"` |
| `seq:voices{ members = "events" }` | `seq:voices{ events = "events" }` |
| `span(member, t0, event)`, `filter(member, event)` | `span(event, t0, onset)`, `filter(event, onset)` |
| SvgScore handler `r.member` | `r.event` |
| `Player:resolve(v)` | `Player:onset(v)` (`SvgScore:resolve(orch)` keeps its name) |

```lua
-- before
for _, v in ipairs(voices:at(t)) do
    if v.state == 1 and v.memIdx == 1 then play(v.member.midi, v.event.time) end
end
-- after
for _, v in ipairs(voices:at(t)) do
    if v.state == 1 and v.index == 1 then play(v.event.midi, v.onset.time) end
end
```

`SvgScore`:

- `contextCurves` / `standaloneCurves` / `contextLines` / `standaloneLines` are one table,
  `score.curves[inst][name] = { line, ... }`, a line being
  `{ buffer, t0, duration, entries = { {t0, duration, lookup}, ... } }`. Context vs standalone is
  `score:curveRole(inst)`. `score:curve()` builds an entry's `Lookup` on its first read (`entry.lk`)
  instead of one per curve at load.
- `SvgScore.new` / `load` no longer take `info.orch`; give `orch` to `:player{}` or `:resolve(orch)`.
- `sliceExpression`, `curveWindow` and `pitchOf` return `(param, desc)` with no `expr`/`curve`/`pitch`
  prefix on `desc`. `r.trace` is a table, `{ expr =, pitch = (a gliss only), curves = { [name] = } }`,
  not a list of strings. With `trace = true` the player prints one line per `on` and per `off`
  (score time first, so lifetimes show; `player:stop` included), and no longer only per onset.

`Sequencer.phraseLangLookup` / `phraseLangLookupIDX` move to `lib/PhraseLang.lua` as
`PhraseLang.at(phase, phrase, langDef, args)` / `PhraseLang.atIndex(idx, phrase, langDef, args)`,
same behaviour; nothing is left on `Sequencer`.

---

## 2026-10-31 — `~phraseLib` archived

`lib/PhraseLib.scd` (SC repo) moves to `z_backup/` with its two tests (`PhraseLib_phrase_test.scd`,
`PhraseLookup_test.scd`); boots and `dev_start.scd` no longer load it, so `~phraseLib` is undefined.
No synth body has called `~phraseLib.phrase` since 2026-09-30: phrases are `phraseDriver`/`phrase`
chain stages. `tests/sc/test_chain.scd` loses its section 5 (three assertions on `phrase(cfg)`'s
`doneAction`); `bench_phrase_chain.scd` loads the archived copy for its in-def comparison.

## 2026-10-31 — `phrase` reads beziers up to 4096 segments

The `phrase` body's `maxSegments` (SC repo, `synths/phrase.scd`) goes from 256 to 4096, so a curve line
joined across many systems is not clamped. The cap sizes a per-node real-time table, not the curve
buffer: about 32 KB per `phrase` node at 4096 (segment edges plus the step-queue ring). Past it the
UGen still clamps, printing in the sclang post window. Needs `~rebuildSynths.()` or a reboot.

---

## 2026-10-31 — starting the app against a running server waits for it before the first cue

Starting the app while SuperCollider was already running left the first cue silent: its `init` ran
on the first tick, before the server had answered the app's `/getBuffers`, so the chain bus pool,
envelope pool and sample/curve names were all still unknown — chains were refused ("Chain bus pool
not configured"), a curve resolved to bufnum 0 — and no `/sc/reset` was coming to re-enter it. The
runner now holds the first cue (no `init`, no `update`) until the envelope pool is mapped, the last
part of that answer, or 2 s have passed, after which it runs without the server and a later boot's
`/sc/reset` re-enters it as before (`[SuperColliderManager] No answer to /getBuffers after 2 s`).
`cueTime` starts when the cue is let go. Only the first cue waits; later cue changes do not.
Re-running `init` once the answer arrived was decided against: anything the first `init` did manage
to spawn would then play twice.

## 2026-10-31 — booting SuperCollider re-enters the running cue

An SC boot's `/sc/reset` makes the app clear the voice group, which frees every voice the running cue
made — chains included — and nothing rebuilt them: the cue stayed silent until it was left and
re-entered. The runner now does that re-entry itself: once the envelope buffer pool is mapped again
(or 2 s after the reset, for a project with no pool), it reloads the current cue, prints
`SC booted: re-entering cue N`, and runs its `init`. `cueTime` restarts, as on a file reload. The old
cue's `close` is **not** called — its voices are already gone, and a `release` of its keys would only
warn about unknown keys. This also covers starting the app before the server: the first boot's reset
re-enters the cue that was loaded into nothing. (The other order, the app started second, is the
entry above.)

The clear itself is now `/g_freeAll` instead of `/g_deepFree` (also on startup and clean quit).
`deepFree` freed synths but left each chain's group standing empty in the voice group, one per chain
alive at every clear. `freeAll` removes them and keeps the voice group. A boot script must not nest its
own groups under a clearable group (`~groupIDs[\source]`) — the clear would delete them. An app crash
sends no clear at all, so the server keeps sounding.

## 2026-10-31 — `SvgScore:curveWindow` replaces `SvgScore:sliceCurve`

`sliceCurve(inst, name, t0, t1, samples)` sampled a drawn curve over a note span into an x/y
`sc_lib.phrase` (17 points by default). It is deleted. Each exported curve member's `lookup.buffer` now
names a server buffer holding the curve's exact Bezier packing, and
`SvgScore:curveWindow(inst, name, t0, t1)` (score seconds) returns
`sc_lib.phrase{ bezier = <buffer>, window = { p0, p1 } }` plus a trace `curve <name> <buffer> [p0..p1]`.

- Staves sharing a `lookup.buffer` (a curve continuing across a system break) form one line; the window
  is over the whole line (`t0` = earliest stave, duration = sum). p0/p1 are not clamped, so a note
  outlasting the line holds the edge value (the server's loop-0 clamp).
- nil when no line overlaps, as before. `SvgScore.new` throws on a curve with no `lookup.buffer` (stale
  export): re-export with svg-parse-to-data (`export_all`).
- `r.curves[name]` in the player is now that bezier phrase. `curve()` (the Lua-side readout) is
  unchanged; `curveSamples` now only affects gliss pitch.

Before: `score:sliceCurve("fl", "breath", 2, 3, 16)` -> x/y phrase. After:
`score:curveWindow("fl", "breath", 2, 3)` -> `{ bezier = "p1~fl~breath", window = { 0, 0.5 } }`.

---

## 2026-10-31 — the `phrase` def's curve controls lose the `val_` prefix; `curve =` becomes `bezier =`

Two API changes, both only in what the engine and the def spell; a cue's `args = { val = sc_lib.phrase{...} }`
and the `d.phrase(name, spec)` short form are unchanged.

- **Unprefixed controls.** `Phrase:expand` used to derive a control prefix from the args key
  (`"ampEnv"` -> `amp_`, `"val"` -> `val_`). The `phrase` def is the only def with curve controls
  and is always driven under `val`, so the prefix carried nothing. The controls are now
  `offset`, `offsetLag`, `scale`, `scaleLag`, `xBuf`, `yBuf`, `cBuf`, `bezierBuf`, `interp`,
  `stepQueue`, `winOffset`, `winScale` (before: the same names as `val_offset`, `val_xBuf`, ...).
  `Phrase:expand(base)` keeps `base` for error messages only.
- **One family per args table.** Two Phrase values in one `args` now collide on the same controls, so
  `resolve_args` (and `sc_lib.describe`, hence a spawn or a chain stage) throws naming both keys.
- **`lib/sc/args.lua` recognises ONE unprefixed family**, by the def having both `xBuf` and `yBuf`
  (not `offset`/`scale` alone: `scaleOffset` has those bare and is not a phrase). The silent-default
  warning now reads "the curve is 0 for the whole phrase ... Send val = sc_lib.phrase{...}, or
  offset = <value>"; `describe` prints the family on a `val` line. `test_cue_args.lua` mirrors it.
- **SC repo:** `synths/phrase.scd` renames the controls; `FrameworkSynths.scd` adds
  `---@field val? PhraseSpec` to a def with bare `xBuf`/`yBuf`, and its `curveOwned` list is the bare
  names (keep in step with `CURVE_CONTROLS`); `SliderHelper.scd`'s skip pattern drops `val_.*Buf`.
  `~phraseLib.phrase` (PhraseLib.scd, no users) still emits `<name>_xBuf` etc. and is untouched.
  `proj/*/synth_controls.lua` and `synth_types.lua` pick the new names up on the next SC boot (or
  `~rebuildSynths.(); ~writeControls.();`); until then the arg check warns about them.
- **`sc_lib.phrase{ curve = <name> }` is `sc_lib.phrase{ bezier = <name> }`** (the loaded Bezier
  buffer; `window = { p0, p1 }` unchanged). Renamed with it: the `Phrase` field `.curve` -> `.bezier`,
  `Phrase:resolveCurve` -> `resolveBezier`, `Phrase:withoutCurve` -> `withoutBezier`, chain.lua's
  `drop_unloaded_curves` -> `drop_unloaded_beziers`, the error and `describe` wording. No alias
  for `curve =`: the key is now an unknown string key and would be taken as an `extra` control.

```lua
-- before: controls val_offset / val_scale / val_xBuf / val_yBuf, spec key `curve`
d.phrase("env", sc_lib.phrase{ curve = "page~stave~env", window = { 0.25, 0.75 } }, { to = "src.amp" })
-- after: controls offset / scale / xBuf / yBuf, spec key `bezier`
d.phrase("env", sc_lib.phrase{ bezier = "page~stave~env", window = { 0.25, 0.75 } }, { to = "src.amp" })
```

---

## 2026-10-30 — a bezier phrase reads a window: `window = { p0, p1 }`; `reverse` flips it

Piece 6 of `docs/score-curve-buffers-plan.md`. The `phrase` body (SC repo `synths/phrase.scd`)
gains `winOffset` / `winScale` (defaults 0 / 1, which change nothing): the curve is read
at `winOffset + phase * winScale`, so a note can play a span of a score curve without the
curve being sliced. Past 0..1 the body's `loop` flag decides (clamped at 0, wrapped at 1).

```lua
d.phrase("env", sc_lib.phrase{ bezier = "env-library~env-frame~env", window = { 0.25, 0.75 } },
    { to = "src.amp" })
```

- `window = { p0, p1 }` expands to `winOffset = p0`, `winScale = p1 - p0`;
  `p1 < p0` reads the span backwards, values past 0..1 are passed as given.
- Beziers only: a window on an x/y phrase, or on a phrase with no shape, throws, as does anything
  but two numbers.
- `Phrase:reverse()` on a bezier now swaps the window's ends (no window reads as `{ 0, 1 }`, so it
  becomes `{ 1, 0 }`) instead of throwing; the buffer is untouched. `resample` on a bezier still
  throws. `withoutBezier()` drops the window with the bezier.
- `synth_controls.lua` / `synth_types.lua` pick the two controls up on the next SC boot (or
  `~rebuildSynths.(); ~writeControls.();`); until then the arg check warns about them once.

---

## 2026-10-30 — `sc_lib.phrase{ bezier = <name> }`: a loaded Bezier curve, by name

Piece 5 of `docs/score-curve-buffers-plan.md`. A phrase can now name a curve buffer the boot
script loaded and shared (the `~curves` `SampleManager`, `/sampleMap`) instead of carrying x/y
points:

```lua
d.phrase("env", sc_lib.phrase{ bezier = "env-library~env-frame~env", offset = 200, scale = 4000 },
    { to = "src.freq" })
```

- It expands to `offset`/`scale` (defaults 0/1, as for an envelope) and
  `bezierBuf`, the bufnum looked up by `sc:getSampleBufferIdByName` **at spawn**, so a
  curve that arrives after the cue loaded is picked up by the next spawn. Nothing is pooled and
  no `/b_setn` is sent.
- An unknown name refuses a plain spawn: a red line naming the curve, nothing sent, its node ID
  handed back. In a `sc_lib.chain` it is a dangling connection like a `to` that points at nothing:
  one yellow line, that bezier dropped (the stage spawns without it and holds at its offset), the
  rest of the chain built. Never sampled as a fallback. `Phrase:expand` called directly throws;
  `Phrase:resolveBezier(base)` returns the bufnum or `nil, why`, and `Phrase:withoutBezier()` is the
  copy a chain plays instead.
- `bezier` with x/y points, a non-string or an empty name throws at construction; `resample` and
  `reverse` throw on a curve, whose shape is its buffer (`reverse` since flips its window, above).
- `sc_lib.describe` lists it as `bezier '<name>' (buf N)`, or `NOT LOADED` (counted as a problem),
  and the spawn-time "reads the null buffer" warning counts a sent `bezierBuf` as an envelope.

---

## 2026-10-30 — `lib.sc.param` is now `lib.sc.phrase`; `test_sc_param.lua` is `test_sc_lib.lua`

A naming cleanup, no behavior change. The module holding `Phrase` (built by `sc_lib.phrase{...}`)
was still named after its old `Param` name, and comments across `lib/sc/` called the object a
`Param`. Now:

- `lua-lib/lib/sc/param.lua` → `lua-lib/lib/sc/phrase.lua` (`require("lib.sc.phrase")`). The
  public API is unchanged: cues go through `sc_lib.phrase` / `sc_lib.is_phrase`.
- `servers/tests/lua/test_sc_param.lua` → `test_sc_lib.lua`. It covers all of `lib.sc` (phrases,
  buffer pooling, chains), so it is named after the module, not after `Phrase`.
- "Param" in comments now says `Phrase`. Lowercase "param" still means a def's
  `<name>_offset/_scale/_xBuf/...` control family, which a `Phrase` fills.

---

## 2026-10-30 — SC: a re-read curve reaches playing Bezier voices; `~curves` in the boot script

Pieces 3 and 4 of `docs/score-curve-buffers-plan.md`:

- `BezierEnv`, `BezierXY` and `PhraseLookup`'s Bezier mode (all `BezierCore.hpp`, SC repo `ugens/`)
  rebuild their segment-duration table when the server's write counter for their buffer changes,
  which every asynchronous buffer command bumps. A curve file re-read in place
  (`SampleManager.reload`, `/b_allocRead`) therefore reaches a running node with no message to it,
  same size or not. A `/b_setn` duration edit still needs `t_reload`, which stays. Rebuild the UGens
  (against the pinned 3.14.1 tree) and reboot the server to get it.
- Boot scripts (tzara, and `start_sc_server_example.scd` documenting it) load the score's
  `<score>-curves/` folder with its own manager, `~curves = SampleManager(~curvePath, server,
  checkRates: false)`, shared on `/sampleMap` and watched. Export the score before booting: a
  folder that does not exist yet is not watched. Curve buffers also join the app's sample INDEX
  list (`sampleIds()`, `getSampleBufferIdByIndex`); harmless until a project both loads curves and
  picks samples by index — plan §6 has the agreed fix.

Measured in `tests/sc/test_bezier_reload.scd` (fails on the stale-table case without the change).

---

## 2026-10-30 — SC: `SampleManager` reloads in place and can watch its folders

Piece 2 of `docs/score-curve-buffers-plan.md`, in the SuperCollider repo (`lib/SampleManager/`,
`lib/FrameworkBoot.scd`):

- `manager.reload(\name)` re-reads a loaded file into its **own** buffer (`/b_allocRead`): same
  bufnum, so names already sent to the app and nodes already reading it stay valid; the size may
  change.
- `manager.watch` / `.unwatch` (off by default; `freeAll` stops it). Polls the folders it was given
  every 0.1 s by content hash: a changed file is reloaded in place, a new one is loaded, a removed
  one stays loaded.
- `SampleManager(path, server, checkRates: false)` skips the sample-rate warning, for folders of
  data rather than sound.
- `shareSamples` re-sends a manager's map whenever it loads new files, and **throws** when a name
  is already shared under the same address by another manager, at share time or on a later add.
  The app keeps one bufnum per name, so this used to leave one of the two unreachable, silently.

Measured in `tests/sc/test_sample_watch.scd`.

---

## 2026-10-30 — Lua: `SvgScore.load` takes the sequence and score by name (breaking)

svg-parse-to-data now writes a score as two files: `<score>-sequence.lua` (the flat stream) and
`<score>.lua` (the score: `info`, `systems`, `modules`). The `-info.lua` sidecar is gone, folded
into the score's `info`. `SvgScore.load` no longer derives any file from one base name:

```lua
SvgScore.load("exported-score-sequence", { score = "exported-score" })
SvgScore.load("exported-score-sequence", { bpm = 50 })   -- no score file
```

The first argument is the sequence's module name, exactly. `score` is optional, and only its
`info.tempo.bpm` is read. A stated `bpm` wins over it, and with neither, `load` errors. A named score
file that is not on the package path is an error too (before, a missing sidecar was swallowed by
`pcall`). Update any `SvgScore.load("<score>")` call; `proj/svg-score-player/score.lua` is done.

---

## 2026-10-30 — Lua: `sc_lib.chain` drops dangling connections instead of refusing the chain

A `to` that points at nothing no longer aborts the whole chain, so a cue can be developed
stepwise. Each of these now prints one yellow `[sc.lua] chain:` warning (once per distinct
message, so a cue that calls `chain` every frame does not flood the console), drops just that
connection, and builds the rest: a target that is not declared (`to = "typo"`, or `"typo.freq"`),
`stage.control` for a control the def does not have, a named output key the def has no `<k>Out`
for (`to = { done = ... }`), and a `{ bus = }` that has no `to` or that no stage writes (the bus
is dropped, and so is each writer's target into it). A writer that loses all its targets behaves
like a stage with no `to`: it writes nothing and its `out` stays -1. Malformed syntax, name
collisions, `to` with `args.out`, ordering violations, width mismatches and fade errors still
refuse the chain.

## 2026-10-30 — Lua: `sc_lib.param` is now `sc_lib.phrase`; `d.phrase` short form

`phrase` is the only SynthDef with curve buffers, so the curve constructor takes its name.

- **Renamed:** `sc_lib.param{...}` -> `sc_lib.phrase{...}`, `sc_lib.is_param` -> `sc_lib.is_phrase`, the
  `Param` class -> `Phrase`; LuaLS types `SynthParam`/`SynthParamSpec`/`SynthParamOpts` ->
  `PhraseSpec`/`PhraseSpecInput`/`PhraseSpecOpts`. No alias for `sc_lib.param`. The file is still
  `lib/sc/param.lua`.
- **Removed:** the legacy `sc_lib.phrase(cfg)` driver helper (in-def phrase controls, which no body has).
  `flatten_args` still splices array-part sub-tables.
- **Pass-through keys:** any non-curve string key on the spec (`modDepth`, `loop`, `mod`, `t_reload`,
  `val_offsetLag`, `val_scaleLag`, `val_stepQueue`) is stored as `extra`, kept by `:resample`/`:reverse`
  and not emitted by `:expand`.
- **`d.phrase` short form:** `d.phrase("env", sc_lib.phrase{...}, { to = "pick" })` wraps to
  `{ val = ... }` and lifts the spec's extras into a new args table. Keys are checked against the generated
  `phrase` controls (unknown or curve-owned keys warn and are dropped; no manifest, no check); an explicit
  arg beats an extra. The table form still works.
- **Types:** `writeSynthTypes` now emits `PhraseSpecControls` (the `phrase` def's pass-through controls),
  which `PhraseSpecInput` inherits, and types `d.phrase`'s args as `SynthArgs.phrase|PhraseSpec`.
  Regenerate `synth_types.lua` (boot the SC server) to pick it up.

---

## 2026-10-26 — `animism-dev`: per-session status bar applies again

On tmux 3.7c, `set-option -t "=<session>"` fails with `no such session` (a bare `=name` no longer
resolves as a session target there, though `has-session` still accepts it). Every status line in
`bin/animism-dev` failed, its error flashing past before attach, so sessions kept the global clock
instead of the per-pane CPU segment and the two-line rule. Those lines now target `"=$SESSION:"`.
Re-running `animism-dev` on an existing session re-applies them without touching its panes.

## 2026-10-26 — `lib.DataTracker`: value history, smoothing, velocity, gestures

New `lua-lib/lib/DataTracker.lua`. A `DataTracker` follows one numeric stream (a controller,
an analysis feature, anything) in seconds rather than per event, since controller events
arrive irregularly:

- `tr:push(v, t)` records a value; `tr:tick(t)` advances between pushes, so call it every update.
- `smoothed` is a one-pole toward the last value, time constant `smooth` (s, default 0.05;
  0 = off). `velocity` (units/s, of `smoothed`, itself smoothed by `velSmooth`) decays to 0
  once pushes stop; `accel` is its rate of change; `rate` is the raw rate between the last two
  pushes. Time constants make the result independent of tick and event rate.
- A ring of the last `size` pushes (default 64): `prev(n)`, `delta()`, `mean(n)`, `range(n)`,
  `rangeWithin(secs, t)`, `each(n, f)`; also `speed()`, `idle(t)`, `reset()`.
- Gestures by time gap: `tr.gesture` is `"start"` on a push after `gap` seconds of quiet
  (default 0.25), `"move"` on later pushes, `"end"` on the tick where the gap runs out, else
  nil, for that update only. `tr.active`, `gestureCount`, `gestureStart`, `gestureFrom`,
  `gestureTime(t)`, `gestureDelta()`.
- `onGesture(tr, phase, ctx)` in the config fires on each push and on the ending tick. `ctx` is
  the last argument of `push` / `tick` / `update`, passed through untouched; pass the cue's
  `output` on every call and the callback can spawn and set synths in that update's bundle (the
  bundle is cleared between calls, so do not keep it).

`DataTracker.Bank` keys trackers by name and creates them on first push, with a shared config;
each tracker gets `tr.name` and `tr.bank`. Format adapters keep the tracker itself
format-agnostic:

- `Bank:newMidi(device, config, { raw? })` accepts only that `/midi/device`. Names come from
  `/midi/name`, else `ch<channel>/<type><number>` (`ch1/cc7`, `ch1/note60`, `ch1/nrpn130`,
  `ch1/rpn0`); values from `/midi/normalized`, or `/midi/value` with `raw`.
- `Bank:newOsc(addresses, config)` tracks the listed addresses (a MapOSC cannot list its own);
  a multi-value address becomes `<address>/1`, `<address>/2`, ...
- `bank:update(event, t, source, ctx)` pushes the event if it is the bank's, then ticks. One call
  per bank per cue update; every bank can see every event.

```lua
local DataTracker = require("lib.DataTracker")

local function onGesture(tr, phase, output)
  print(tr.bank.device, tr.name, phase, tr.value)   -- e.g. spawn on "start", set on "move", release on "end"
end
local ec4 = DataTracker.Bank:newMidi("Faderfox EC4", { smooth = 0, gap = 0.2, onGesture = onGesture })

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  ec4:update(event, cueTime, source, output)
end
```

Cost at the default 1 kHz clock: about 0.6 µs per update for 60 trackers (LuaJIT, one control
moving), no allocation per tick. Computing lazily on read was considered and left out: it saves
little at that cost, puts an `exp` on every read, and turns fields into methods that need `t`.

---

## 2026-10-24 — `lib.print` works outside Max

`lib.print` (`lib/utils.lua`) used to call `oluajit.max_print` unconditionally, so in cvgl it
threw on the first call. It now falls back to the standard `print` when `oluajit` is absent,
still stringifying through `obj2string`. Note that a `cvgl.MapOSC` (a cue's `event`, `output`,
`state`) is userdata, so `obj2string` prints only its address. Use `event:print()` for its contents.

---

## 2026-10-25 — MIDI: NRPN and RPN

A map channel can now have `nrpn` and `rpn` sub-tables beside `cc` and `note`, keyed by the full
parameter number 0..16383 (`(MSB << 7) | LSB`). Entries take the same fields as `cc` (`type`,
`name`, `action`, `bits` = 7 or 14).

```lua
[1] = { nrpn = { [130] = { type = "knob", name = "knob_1", bits = 14 } } }  -- MSB 1, LSB 2
```

The parser tracks the selection per channel (CC 99/98 for NRPN, CC 101/100 for RPN; the selects
emit no event) and turns Data Entry (CC 6 MSB, CC 38 LSB) into one event: `/midi/type` is `"nrpn"`
or `"rpn"`, with `/midi/nrpn` or `/midi/rpn` holding the parameter number, plus `/midi/channel`,
`/midi/value`, `/midi/normalized` and, when mapped, `/midi/name` and `/midi/control_type`. A 7-bit
parameter emits on CC 6; a 14-bit one holds CC 6 and emits on CC 38 (value 0..16383). An
**unmapped** parameter still emits, as 7-bit, so its number can be read before it is mapped. A
127/127 selection is the null selection: CC 6/38 are plain CCs again.

A `cc` entry on 98/99/100/101 keeps that CC a plain CC on that channel and it does not select.
A channel that declares `nrpn` entries and also maps cc 6, 38, 98 or 99 (or `rpn` entries and cc 6,
38, 100 or 101) is a load error in red, and the whole map is refused (the device then produces raw
events only). Data Increment/Decrement (CC 96/97) are not implemented and stay plain CCs.

---

## 2026-10-24 — MIDI: per-device maps, `/midi/device`, 14-bit CC

Every device's map file used to be merged into one parser keyed by channel and CC, and messages
carried no device identity, so two controllers on the same channel/CC collided and a cue could
not tell them apart. Now each `midi` config key gets its own parser, and every MIDI event carries
`/midi/device` (the config key, e.g. `"EC4"`, not the full port name). A device with no map still
delivers the raw `/midi/*` fields. `LuaShowRunner::loadMidiMap` takes the device as its first
argument.

A control can be 14-bit with `bits = 14` in the map file: MSB on CC n (n in 0..31), LSB on CC
n+32. The MSB produces no event (no cue tick); the LSB produces one event as CC n with
`/midi/value` 0..16383 and `/midi/normalized` = value/16383.

```lua
[0] = { type = "knob", name = "enc_1", bits = 14 },  -- CC 0 (MSB) + CC 32 (LSB)
```

Removed the unused `MidiParser::loadConfig` (JSON). `MidiParser::getAction` is folded into
`parse`, which now returns `std::optional`.

---

## 2026-10-24 — `/use/preprocess` selects a CV processor by name

`/use/preprocess` now takes a processor's key rather than its index: `"basic"`, `"difference"`,
`"canny"`, `"denseflow"`, `"texturesynthesis"`, `"graphseg"`, `"seeds"`, `"textureenergy"`, or
`"none"` for passthrough (was `-1`). An index depended on the order `cvglCV`'s constructor added
processors in, so inserting one silently changed what every later number meant. A number is now
an unknown name, and it prints the valid keys and leaves the processor unchanged.

```lua
-- before                         -- after
["/use/preprocess"] = 2,          ["/use/preprocess"] = "canny",
```

The GUI shows it as a dropdown of keys instead of an int slider. The `basic-test` cues and the
test fixture are migrated. TextureSynthesis's default model path is now
`models/mobilenet_v3_features.onnx` resolved against `$ANIMISM_ROOT` (set by `launch_animism.sh`),
replacing an absolute path into one home directory.

## 2026-10-24 — `animism-dev --cpp`: the workspace for engine work

`animism-dev --cpp <project-name|folder>` opens the same layout rooted in the repo instead of the
project folder: clangd finds `compile_commands.json` from there, and claude starts with the repo's
`CLAUDE.md`. The project is nvim's second tab (`tcd`'d to the project folder, its own Neotree),
so its cues and `config.json` are one `gt` away. Every pane has `$ANIMISM_PROJ` set to the project
folder, so the strip's loop is `cmake --build build -j && ./launch_animism.sh "$ANIMISM_PROJ"`.
The session is `<name>-cpp`, so it can be open beside the project's own session.

In both modes `gf` on a `require("lib.sc")` in a cue opens the library file:
`scripts/nvim/animism-dev.lua` sets a Lua `includeexpr` that resolves `<root>/<module>.lua` under
`lua-lib/` and `lua-lib/lib/`, the roots every config's `package_paths` lists. Vim's own `'path'`
search cannot do this, because it matches the `lua-lib/lib/sc/` folder before trying `sc.lua`.
Panes also get `$ANIMISM_ROOT`, as `launch_animism.sh` exports it.
The same file builds the `--cpp` tabs and sets a tabline that labels them `animism-cvgl` and the
project folder's name, followed by the focused file, instead of `[No Name]`. Each tab's Neo-tree
opens the first time the tab is entered, because two async Neo-tree opens issued at startup clash.

---

## 2026-10-23 — `bin/animism-dev`: the tmux workspace for any project

`bin/animism-dev <project-name|folder>` opens (or reattaches to) the nvim / claude / app-strip
tmux layout for a project, resolving the argument like `launch_animism.sh` (a bare name is
`proj/<name>`, a path is a project folder anywhere on disk). The session is named after the
project folder. It generalizes the per-project `dev.sh` that lived in one external project.

`bin/` holds only commands meant to be typed, so it can go on `PATH`
(`export PATH="$HOME/Documents/dev/animism-cvgl/bin:$PATH"`); `scripts/` stays build internals.

---

## 2026-10-15 — `sc_lib.bus` for a chain's named buses

A chain's `{ bus = }` entry had no constructor beside the `d.<def>` ones, so a stage list mixed
calls with a bare table literal. `sc_lib.bus(name, opts?)` returns the same entry. It lives on
`sc_lib`, next to `sc_lib.param`, rather than on `d.`, because a bus is not a SynthDef.

```lua
d.sawtooth("saw1", { amp = 1 }, { to = "harm" }),
sc_lib.bus("harm", { to = { "xsynth.in2", "vocoder.in2" } }),
-- was { bus = "harm", to = { "xsynth.in2", "vocoder.in2" } },
```

---

## 2026-10-14 — `samplePick` is now `lookupTable`

Nothing in it was specific to samples: it maps an index onto a value from a table, and buffer
numbers are one kind of table. Renamed so any index source (`randomIndex`, a phrase) can feed
it, rather than each growing its own lookup.

```lua
d.lookupTable("pick", { tableBuf = ids, count = #ids }, { to = "src.buf" }),
-- was d.samplePick("pick", { idsBuf = ids, count = #ids, normalized = 0 }, ...)
```

- `samplePick` → `lookupTable`, `idsBuf` → `tableBuf`.
- **`normalized` now defaults to 0**: the inlet is an entry number (rounded). A cue that relied
  on the old default of 1 (a 0..1 position across the list) must now pass `normalized = 1`.
- Still not interpolated. `randomIndex`'s -1 ("no pick") is looked up like any index: the last
  entry with `wrap = 1`, the first with `wrap = 0`.

The generated `sc_send_map.lua`/`synth_controls.lua`/`synth_types.lua` pick up the new name on
the next boot. Test: `tests/sc/test_lookup_table.scd` (was `test_sample_pick.scd`).

---

## 2026-10-13 — inlet vs. control; `samplePick` takes an inlet; `phraseDriver` `latchDur`

**The rule for `to`:** a bare `"stage"` feeds the signal the stage processes (its inlet);
`"stage.control"` maps onto one of its parameters. Sources have no inlet. `samplePick` was the
exception: it transforms an index into a buffer number, like `mtof` transforms a note, but took
the index as a mapped control. It now reads it from its inlet:

```lua
d.phrase("env", { ... }, { to = "pick" }),        -- was { to = "pick.index" }
```

The `index` control is gone; unconnected, the inlet reads 0 (the first entry). A bare name into a
stage with no inlet was already refused; the message now lists the controls that can be mapped
(`driver.dur, driver.incr, driver.pos, ...`).

**`phraseDriver`:** `dur` is audio-rate, and new controls `incr` (audio-rate rate multiplier,
default 1) and `latchDur`. With `latchDur = 1`, `dur` is sampled at spawn, at each wrap and on
`t_jump`/`pin`, then held, so a noise source mapped onto `driver.dur` gives one held length
per cycle (gen~ ShotPhasor without `@phasecycle`). Default 0 keeps the speed following `dur`
mid-cycle. Implemented as ScrubPhasor's new last input, `latchDur`.

---

## 2026-10-11 — launcher runs projects from any folder

`./launch_animism.sh /path/to/project` now works for a project outside `proj/` (a bare name
still means `proj/<name>`). The launcher exports `ANIMISM_ROOT` (the repo root), and
`ConfigLoader::rebasePath` tries it after the project folder and `../..`, before the cwd, so
`lua-lib/?.lua` and similar paths in an external config.json resolve to the repo's source
`lua-lib`. Paths resolved via `ANIMISM_ROOT` or the cwd are logged at startup.

---

## 2026-10-10 — unit-conversion stages: `mtof`, `ftom`, `dbtoa`, `atodb`

Four new bodies (`synths/mtof.scd` etc.), each a pure per-channel conversion, N in and N out.
They're meant for shaping a control between a source and a mapped control (`"stage.freq"`).
A phrase interpolates linearly, so a sweep written in Hz spends most of its time at the top
of the range. Written in MIDI and converted afterwards, it moves evenly in pitch:

```lua
d.phrase("note", { val = sc_lib.param{ x = {0, 1}, y = {36, 84} } }, { to = "hz" }),
d.mtof("hz", {}, { to = "lowpass.freq" }),
d.biquadRBJ("lowpass", { q = 4, type = 0 }, { to = "pan" }),
```

These are separate stages, not modes of `scaleOffset`. Whether scale/offset should happen
before or after the conversion depends on the case, so you put a `scaleOffset` stage on
whichever side you need: before `mtof` to transpose in semitones, after `ftom` to transpose a
tracked pitch.

Guards: `atodb` is floored at -120 dB, so silence, an unconnected input and negative values
come out as -120. `ftom` floors its input at 1e-6 Hz only to keep the output finite (about
-275) instead of -inf/NaN. `mtof` and `dbtoa` are not clamped. Test:
`tests/sc/test_unit_convert.scd`.

---

## 2026-10-10 — `granubuf`/`granScrub` play with nothing on their input

Both read their per-grain gains on `in`. Unconnected (`in` = -1), those gains are now 1
instead of 0, so a bare mono `granubuf` plays and is panned downstream like any other
source. Feeding gains from a `gainsMode = 1` pan body still places each grain.

```lua
d.granubuf("src", { buf = b, trigRate = 0.05 }, { to = "pan" }),
d.panStereo("pan", { pos = 0 }, { to = "mainPre" }),
```

This differs from the framework's "unconnected reads silence" only for an input that carries
gains, not audio. Before: the bare voice was silent. Test: `tests/sc/test_gran_gains.scd`.

Also: a chain control mapped with `to = "stage.control"` no longer triggers the
"'buf' was not sent" warning on the stage it feeds.

---

## 2026-10-10 — `d.<def>(name, args, opts)`: the stage name comes first

`lib.sc.defs` constructors take the stage name as their first argument, so a chain reads
top to bottom by the names its `to`s point at. The old form put the name at the end, often
several lines below the args, after the args table. The name is now required. Passing a table
first, or a `name` in the options table, throws. `to` stays in the trailing options table.

```lua
-- before
d.granubuf({ rate = 0.5, amp = 0.5 }, { name = "src", to = "lowpass" }),
-- after
d.granubuf("src", { rate = 0.5, amp = 0.5 }, { to = "lowpass" }),
```

`SynthStageOpts` loses `name`. The generated `synth_types.lua` signatures are now
`fun(name: string, args?, stage?)` (`writeSynthTypes` in the SC repo's `lib/FrameworkSynths.scd`).
The checked-in copies were edited to match, and `~writeControls.()` regenerates them.
Examples in older entries below use the old form.

---

## 2026-10-10 — Narrower writes are allowed

A writer narrower than its destination now fills the destination's first channels, as
SuperCollider's own `Out.ar(bus, mono)` does, instead of refusing. A dim note
(`'<def>' writes w of d channels of '<dest>' (from channel 0)`) prints once per
(def, destination) per Lua session. Wider writers still refuse (they would run into the next bus).

- `sc_lib.spawn`/`chain` `to = "<~sends>"` (`resolve_to`), a `k->` cable into a wider `~sends` bus, `~nodes` `to: 'k->send'`, and `adaptWidth` (`link`).
- Several chain stages of different widths may write one `~sends` bus (`panStereo` and a mono
  filter both `to = "mainPre"`); each is checked against the destination on its own. Writers into
  one chain-internal bus must still agree.
- A chain stage reading wider than its writer is allowed inside the writer's pool slot (the rest is its own, silent); refused past the slot or on a `k->` cable.
- Unchanged: a `~nodes` `readsBus:` read wider than its bus still throws (the extra channels are the neighbouring bus), and `~nodes` node-to-node `to:` links still need equal widths.

Before: `biquadRBJ` (mono) with `to = "mainPre"` (2 wide) refused the whole chain. Now it writes channel 0, with the note.

---

## 2026-10-10 — `samplePick`: a buffer number from a list, for mapping

New SC body `synths/samplePick.scd` (SC repo): a source that outputs one audio channel carrying a
buffer NUMBER chosen from a list, so a phrase or LFO can drive `granubuf`'s `buf`. Controls:
`idsBuf` (mono buffer of bufnums; a Lua table becomes a pooled 128-frame buffer), `count` (valid
entries; below 1 outputs 0), `index` (ar, mappable), `normalized` (1: `index` is 0..1, entry =
`floor(index * count)`; 0: entry = `round(index)`), `wrap` (1: modulo `count`; 0: clamp). The read
is not interpolated. `sc_lib.sampleIds()` returns every sample buffer number in the app's index
order (truncated, with a warning, past 128).

```lua
d.phrase({ val = sc_lib.param{ x = {0, 1}, y = {0, 1} } }, { name = "sweep", to = "pick.index" }),
d.samplePick({ idsBuf = ids, count = #ids }, { name = "pick", to = "src.buf" }),   -- ids = sc_lib.sampleIds()
d.granubuf({ ... }, { name = "src", to = "lowpass" }),
```

Test: `tests/sc/test_sample_pick.scd`.

## 2026-10-10 — `d.<def>` completes phrase-param keys

The generated `synth_types.lua` now gives every def with a `<p>_xBuf`/`<p>_yBuf` control pair a
`<p>` field typed `SynthParam`, the key an `sc_lib.param{...}` is written under, so
`d.phrase({ val = sc_lib.param{ x = {0, 1}, y = {200, 2000} } })` completes `val`. `SynthParam`
is a new hand-written class in `lua-lib/lib/sc/types.lua`, and `sc_lib.param`, `:resample` and
`:reverse` are annotated to return it. `sc_lib.param`'s own argument is typed too
(`SynthParamSpec`, `SynthParamOpts`), so `x`/`y`/`offset`/`scale`/`interp` complete inside
`sc_lib.param{ }` and a wrong type there is flagged. Generator: `writeSynthTypes` in the SC repo's
`lib/FrameworkSynths.scd`; regenerate with `~writeControls.()`.

LuaLS annotations across `lua-lib/lib/` (comments only, no runtime change): option tables, return
types and instance classes for `easing` (`EasingFn`, now the type of every `ease` argument),
`ScalePlayer`, `WFS`, `KeyboardTracker`, `RandomWalk`, `Voices`, `random`, `osc`, `utils` and
`lib.sc`'s `core`/`sends`/`nodes`/`args`; `types.lua` gains `SynthSetParams`, `SynthGroupParams`,
`SynthOrderOpts` and `SynthDone`. The `sc:clearPersistentID` stub in `cvgl_annotations.lua` now
takes the string key the C++ takes, not a node ID.

## 2026-10-09 — `lua_cli`: a windowless cue runner with a REPL

New CMake target `lua_cli` (`servers/lua_cli/`): runs cues, MIDI, OSC in/out, the timer and cue
hot-reload without opening a window or camera, for SuperCollider work. `lua_core` is unchanged.
The terminal takes `<int>` (go to cue), `n`/`p` (next/previous, previous clamps at 1), `r`
(reload), `.<key> ...` (press and release each named key, delivered to the cue as `"key"` events
as the window would: `.a`, `.g space`, `.A` adds shift), `h` (help), `q` or EOF (quit); any other line is evaluated as Lua with `output` and `state` set, so
`sc_lib.spawn(output, {...})` works from the prompt. New `LuaShowRunner::evalLua`, `currentCue`
and `reloadCue` (the keyboard `reload_cue` now calls it); `KeyboardParser::luaKeyToGlfw` is public.
Install `rlwrap` (`brew install rlwrap`) for history and line editing; it is optional. `launch_animism.sh` reads `CVGL_BIN`
(default `lua_core`):

```bash
CVGL_BIN=lua_cli rlwrap ./launch_animism.sh sc-dev
```

Usage: `docs/lua-cli.md`. Plan and rationale: `docs/lua-cli-plan.md`.

---

## 2026-09-28 — `sc_lib.chain`: a `map` key wires a stage's bus straight onto a control

A chain stage can now carry `map = { freq = "freqP", amp = "ampP" }` alongside (or instead of)
`from`: each entry resolves an EARLIER stage exactly like `from` does (name or index), gets it a
pooled link bus same as a `from` reader, and sends one `/n_mapa` right after the stage's `/s_new`
to map that bus straight onto the named control -- for a control the def reads directly rather
than through `in`. `from` still governs the stage's audio input and defaults to the previous
stage, so a stage that reads nothing but maps controls onto itself needs its own `from = false`:

```lua
stages = {
    { name = "drv",  def = "phraseDriver", args = { dur = 2 } },
    { name = "freqP", def = "phrase", from = "drv", args = { val = sc_lib.param{...} } },
    { name = "ampP",  def = "phrase", from = "drv", args = { val = sc_lib.param{...} } },
    { def = "sine", from = false, map = { freq = "freqP", amp = "ampP" } },
}
```

A control named in both `map` and that stage's `args` is refused (the map would silently override
the value); mapping to a later stage, an unknown name, or a stage's own index is refused the same
way `from` refuses them, before anything is spawned. Note that `/n_mapa` is a one-way street:
scsynth UNMAPS a control on any later plain `/n_set` of it, so a cue that sets a mapped control
directly silently disconnects it from the phrase driving it.

## 2026-09-20 — `lib.SvgScore`: a drawn `gliss~` is the note's pitch, `r.pitch`

Every note `r` now carries **`r.pitch`**, a `Param` of the note's pitch over its own span in MIDI —
`sc_lib.param(r.midi)` for an ordinary note, the drawn curve where a `gliss~` is. An instrument
writes `freq = r.pitch` once (`instr/{fl,cb}.lua` do) and never branches on the gliss.

```lua
-- before                                  -- after
freq = sc_lib.param(r.midi),                freq = r.pitch,
```

The other half is in `svg-parse-to-data`: until today the `gliss~` gave its note a duration and
the trajectory was dropped at the Lua export. The note member now carries `gliss = { <Lookup
table>, semitones = { x, y } }` — x phase 0..1 over the note (a flat lead-in where the path starts
clear of the head), y in **staff steps from the head**, and the diatonic ladder beside it.
`SvgScore.pitchOf(m, samples)` samples the Lookup at `curveSamples` and takes each sample's steps
through the ladder, so E→F is one semitone over one step and F→G two — the staff the gliss was
drawn on, not 12/7 semitones per step. Applied per sample rather than to the control points
because the ladder is nonlinear and would bend the curve. `docs/score-to-sound.md` §2.3a; the
export contract is that repo's `REFERENCE.md` §1.3.

`proj/svg-score-player/exported-score*.lua` regenerated (the page carries one gliss). The trace
line gains `pitch <- gliss 72.00..82.45 (sampled 17)` where a gliss is drawn.

Also today: **`niente = 0` and `sfz = 1.0` in every instrument's `dyn`** (`instr/*.lua`). A
hairpin end the `dyn` table cannot name resolves to the *held* level — the library warns — so
`niente → sfz` was a flat 0.5 → 0.5 and every `niente` wedge on the page was inaudible. Not a
library change: `dyn` is the instrument's, and `niente` is a dynamic like any other.

## 2026-09-20 — `lib.SvgScore`: the instrument definition owns the notation→synth mapping

**Breaking, `lib.SvgScore`.** `:player{}` no longer takes `dyn`/`handlers`/`start`; it takes
`orch` alone, and every `orch` entry is now a complete **instrument definition**:
`{ dyn, on, hold?, off? }`. `dyn` and `on` are required and `:player{}` errors naming the
instrument if either is missing; `dyn` is now per instrument (the old single global `dyn` option
is gone — a flute's `ff` and a noise generator's `ff` are not the same level). There is no default
`on` and no `def`/`args`/`send`/`amp`/`curves` on an entry — `SvgScore.handlers`, `mergeHandlers`
and `SvgScore.spawnArgs`/`spawnResolved` are deleted along with them. `SvgScore.defaultOff` is the
only default, used when an entry has no `off` of its own. Handlers are `(v, r, tick)`: `tick` is
the cue's own `update` arguments by name, plus `scoreTime` — `player:tick(event, analysis, output,
state, scoreTime, pieceTime, source)` now mirrors `cue.update` argument for argument, and the
player's own transport (`start`) is gone; the cue owns the clock.

`r` is renamed for what things are in the *notation*, never for a synth arg — `expr` (the
resolved dynamics/hairpin level, a `Param`), `dynamics` (the authored marks/hairpins, symbolic),
`curves.<drawn name>` (every curve on the stave, 0..1 as drawn — an instrument ranges it by
setting the Param's public `offset`/`scale`), `midi`, `dur` (seconds), `key`, `score`, `trace`.
There is no `r.params`: an instrument writes its own `args` table to `sc_lib.spawn`/
`spawn_persistent`, nothing is hidden. A `hold` on the **entry** (not a per-type handler) is what
makes that instrument's voices persistent. All public readers (`expression`, `curve`,
`sliceExpression`, `sliceCurve`) now take **score seconds**, converting to beats internally; new
`score:dynamics(inst, t0, t1)` returns the authored marks/hairpins over a span, in seconds.

Before (2026-09-19 shape):
```lua
local ORCH = { fl = { def = "sinewave", args = { freq_mode = 1 }, curves = { breath = "amp" } } }
local player = score:player{ orch = ORCH, dyn = DYN }
```
After:
```lua
-- proj/<name>/instr/fl.lua
return { dyn = DYN, on = function(v, r, tick)
    v.data.node = sc_lib.spawn(tick.output, { def = "sinewave",
        args = { sc_lib.phrase{ dur = r.dur, params = { freq = sc_lib.param(r.midi),
                                                          amp = r.curves.breath or r.expr } },
                 freq_mode = 1 } })
end }
local player = score:player{ orch = { fl = require("instr.fl"), ... } }
```
`proj/svg-score-player/instr/` has the four instruments; `instr/held.lua` is the persistent
one — `spawn_persistent` under `r.key`, `hold` reading the score at `tick.scoreTime` and pinning
the node with `set_persistent`, `off` freeing by key. A held voice needs `loop = 1`, or the phrase
frees the node at `dur` and the engine reclaims the key under `hold`'s feet.
`docs/score-to-sound.md` §1–§3 is the design and the rejected alternatives.

---

## 2026-09-19 — `sc_lib.param` follows PhraseLookup: `_xBuf`/`_yBuf`, an end mark instead of a hold point

**Breaking, `lib.sc`.** The SC repo's `aa2c338 feat(PhraseLookup)` rebuilt `~phraseLib.phrase` on
the `PhraseLookup` UGen and renamed every phrase param's buffer controls `<name>_timeBuf` /
`<name>_valBuf` → `<name>_xBuf` / `<name>_yBuf` (adding `_cBuf`, `_bezierBuf`, `_stepQueue` per
param and one per-def `t_reload`). `sc.lua` still sent the old names, so the first real run of
`proj/svg-score-player/score.lua` warned `sinewave has no arg 'amp_timeBuf'` and every envelope
was dropped. `Param:expand` now emits `_xBuf`/`_yBuf`; `describe`, the spawn-time null-buffer
warning and `test_cue_args.lua` recognise the eight-control family. The `time_key`/`val_key`
overrides are unchanged.

**How the x table ends changed with it**, in the UGen and the client together
(SC repo `c686228`). `PhraseLookup` had read a table's length off the *buffer's* length — the
whole 128-frame pool slot — so a 3-point envelope played its slot's stale tail (measured: a
triangle in a slot read 0 at every phase with `loop = 0`; a recycled slot played the previous
occupant past its last point). Now the table ends at the **first strict decrease in x** (equal x
is a step). A recycled slot's tail can continue non-decreasingly from the new table's last point,
so `Param:expand` appends one x frame of `-1` after the data — the end mark — in place of the old
`1.001` hold point, and y is sent as given. Consequences:

- **`loop = 1` wraps at the last real x**, not at 1.001. An envelope whose x ends at 0.6 loops
  every 0.6 of the phrase; before, it held its last value to 1.0 and then wrapped. With `loop = 0`
  nothing changes: the UGen clamps and holds `y[last]`.
- **A decreasing x is an `error` from `Param:expand`**, naming the param and the two points, and
  so is a negative first x — the UGen would read the decrease as the end and play the truncated
  envelope with no report anywhere a cue can see. Checked at expand time, after any `p.env.x`
  manipulation.
- **`set_persistent` rewriting an envelope in place sends `t_reload = 1`** in the same `/n_set`:
  `PhraseLookup` re-reads values live but caches the table's length, so a shorter or longer
  envelope into a slot the node already owns was invisible until a reload (`resolve_args`, on any
  Param landing on an owned slot). A tick that only rewrote buffers used to send no `/n_set`.
- `describe` counts the points the cue wrote (`env 2 pts`, not 3).

`proj/sc-dev/synth_controls.lua` was refreshed to the new names (identical to what the next boot
writes). `servers/tests/lua/test_sc_param.lua`, `test_cue_args.lua`; the UGen side is
`ugens/source/PhraseLookup/PhraseLookup_verify.scd` cases 9 and 9b in the SC repo. The bezier
param form (`_cBuf`) is still `docs/score-to-sound.md` §4.2, not this.

---

## 2026-09-19 — `lib.SvgScore`: a drawn score becomes synth parameters

**New module.** `SvgScore.load("exported-score"):player{ orch = ORCH, dyn = DYN }` plays an
svg-parse-to-data export through `lib.sc`. The cue holds three decisions — which score, which
instrument is which synth (`ORCH`: `def`, `send`, `curves`, `amp`, `args`), what the drawn
dynamics mean (`DYN`) — and the library does the rest: per voice, dynamics and hairpins fold into
one piecewise-linear expression BPF at load (a hairpin ramps to its drawn tip and the arrival
holds; a written `cresc.` ends at its `toTime`); a drawn curve on a voice with notes is context
for them, sliced under its own name as the synth arg; a curve on a voice with no notes is a
sound of its own. Each note's onset slices what covers it into `sc_lib.param`s and spawns. A
dynamic that steps mid-note stays a step in the slice (two points at the knot), where
`score-2.lua` had rendered it as a ramp from the previous knot.

Handlers `{ note = { on=, hold=, off= }, curve = {...} }` on `:player{}` merge per function over
`SvgScore.handlers` and receive resolved material (`r.inst`, `r.orch`, `r.params`, `r.dur` in
seconds, `r.key`). **A `hold` handler on a type is what makes that type persistent** — the player
spawns it with `spawn_persistent` and fills `r.key`, so `hold` can `set_persistent` against the
baked envelope (a scalar `sc_lib.param(x)` pins, `{ offset, scale = 1 }` shifts), and the default
`off` frees it if it is still registered at the note's end — the release for a note `hold` kept
alive; one that ended itself is left alone. `trace = true`
prints where every param came from at each onset; `SvgScore.spawnArgs(r)` is the args table the
default spawn sends, for `sc_lib.describe`. `score:expression(inst, beat)`,
`score:curve(inst, name, beat)`, `sliceExpression`/`sliceCurve` and `resolve(dyn)` are public.
Design and rejected alternatives: `docs/score-to-sound.md`.

`proj/svg-score-player/score.lua` is the cue (replacing `score-1.lua`/`score-2.lua`);
`drive.lua` runs it headless with the engine globals stubbed, printing every `/s_new`.
`servers/tests/lua/test_svgscore.lua` is the resolver test — `luajit`, from the repo root, like
its siblings. Not yet heard on a booted server.

---

## 2026-09-13 — `lib.Lookup`: the env solve is bracketed, and the result field is `y`

**`Lookup:at(phase).val` is now `.y`.** A trajectory reads as the `x`/`y` pair it is, and an
envelope's value is its y; one name for the same thing in both readings. Every consumer in the
repo is renamed (`test_lookup.lua`, `sequencer_examples.lua`, the `svg-score-player` cues,
`docs/voice-state-plan.md`); nothing else about the result table changes.

**`_bezierSolveY` is a bracketed Newton (rtsafe), moving together with the UGen's
`BezierSolveY` in `~/Documents/SuperCollider`'s `BezierCore.hpp`.** The four unrolled,
unbracketed iterations it ports failed on geometry Illustrator emits routinely: a handle pulled
straight up gives `x'(0) = 0`, the slope guard turned the first correction into a jump to
`t = 1`, and the returned value was that segment's *end anchor* -- 1-3 wrong samples per 401 on
every envelope of a real page, up to 0.19 of a 0-1 range. Because the clipped `t` seeded the
next sample, a fold in x stalled the solve for 18-40 samples. Now: `f(0) = x0 - target` and
`f(1) = x3 - target` always straddle zero, so a root is guaranteed inside `[0, 1]`; a Newton
step that would leave the bracket, or converge slower than bisection, bisects instead; up to 24
iterations, stopping at a step below 1e-6 in `t`; a target sitting exactly on an anchor is
pinned to it with the loop skipped, so every segment seam is exact. On a segment whose x
doubles back with several roots the bracket keeps whichever the sign test leaves on its side --
deterministic, never stalling, not a promise of continuity across the fold.

`test_lookup.lua` §9b pins it against a double-precision bisection reference: vertical handles
at either and both ends, a descending segment, and a fold on which every returned `t` is a true
root with no run of repeated samples. `svg-parse-to-data`'s `test/lookup_checks.js` check 2 now
asserts its real envelope layer **by value** against that repo's own BezierEnv model (it was a
hull bound while the solve was wrong), and its three unclamped fixture envelopes render to
4e-10 (this port) / 4.4e-6 (the float32 UGen) against the drawing at every one of 2001 phases.
Their PLAN.md row 3 is closed by this; their env control-point clamp, kept only because of the
stall, is reopened as a decision there.

## 2026-09-11 — `lib.Lookup` reads a `bezier` table two ways: `path_mode = "env"` or `"xy"`

`Lookup` had one bezier reading, the `BezierEnv` one: pick the segment by cumulative
duration, then *solve* y from x at the local target. A `BezierXY`-shaped table (a drawn
trajectory, durations = arc length, x free to double back) went through that same solve and
came back as one y-from-x scalar with its x coordinate gone -- plausible numbers, since the
duration column still picked the right segment, and no error.

`path_mode` is now an option, `"env"` (the default; byte-identical to before) or `"xy"`.
In `"xy"` the last step is `BezierXY_next`'s: no solve, `t` is the local phase `u`, and both
cubics are evaluated at it. The result carries `x` beside `val` (= y) and reports
`mode = "bezierxy"`; every other mode sets `x = nil` explicitly, so reading a coordinate
off an envelope fails loudly rather than returning something stale. A value that is neither
is refused at `set`. The key is spelled `path_mode` because `mode` is already the result's
representation word -- and because the SVG score exporter (`svg-parse-to-data`) has put that
exact key on every curve's `lookup` table since its B5 delta 3, so an exported trajectory now
reads correctly with no change to the export:

```lua
local lk = Lookup:new(member.lookup)   -- path_mode = "xy" rides on the table
local r = lk:at(phase)                 -- r.x, r.val (= y), r.mode == "bezierxy"
```

`servers/tests/lua/test_lookup.lua` section 4b covers it (a non-monotone-x segment against
the Bernstein form, unequal durations, the seam, loop wrap, `env` leaving `x` nil, `:set`
flipping a live object). `loop` still defaults to 0 -- `BezierXY.sc` defaults its own to 1
because a spatial path usually cycles, but that is the UGen's argument default, and the
option is the caller's here.

---

## 2026-09-02 — `lib.Lookup`: the PhraseLookup UGen's evaluation core, in Lua

The client and the server disagreed about what a curve *is*. `PhraseLib` interpolated
linearly, so `sc.lua`'s `Param:resample` baked curves into extra breakpoints to approximate
them server-side; meanwhile a `Cursor` could only interpolate linearly with an optional
`_ease`, and reported one index per tick -- so a fast cursor silently dropped steps. The
`PhraseLookup` UGen fixed the server half. This is the client half.

`lua-lib/lib/Lookup.lua` is a standalone port of that UGen's evaluation core -- XY lookup
in four modes (stepped, linear, and exponential either way), Bezier evaluation with the
same flat 9-per-segment control-point format `BezierEnv`/`BezierXY` take, and the step
queue. It takes flat arrays rather than Sequencer's event map, so it has no dependency on
anything else in `lib/`, and it is re-exported as `Sequencer.Lookup`:

```lua
local lk = Sequencer.Lookup:new{ x = {0, 0.5, 1}, y = {0, 1, 0}, interp = 1, c = 4 }
local r = lk:at(phase)        -- { val, relPhase, stepIndex, delta, mode, crossed }
```

`x`/`y`/`c` are re-read on every `at()` call, so mutating them in place is heard
immediately, exactly as the UGen re-reads its buffers every sample. `stepIndex` is
**1-based**, diverging from the UGen's 0-based output, so `y[r.stepIndex]` works directly.

The step queue has two modes over one crossing rule. `"stream"` is the UGen's own -- a ring
of indices, one popped per call, so the live result lags by however many are pending.
`"burst"` never lags: `at()` reports where the phase landed and `crossed` lists what it
stepped over. Both are bit-for-bit the no-queue output until a step is genuinely skipped.

`Cursor` gains three back-compatible options, and every existing cursor keeps its exact
behaviour:

- **`interp` now accepts `0`/`1`** as well as booleans. Not cosmetic: `0` is truthy in Lua,
  so the previous `if opts.interp` read `interp = 0` as "yes, interpolate" -- the opposite
  of its meaning everywhere else.
- **`curve`** (a number, Env-style), with per-event **`_curve`**, resolved through
  `Lookup.curveEase` and dropped into the existing ease slot. Precedence is per-event before
  cursor-wide and `_ease` before `_curve`: `_ease` > `_curve` > `ease` > `curve`.
- **`stepQueue`** (0/1/-1/2), in burst mode -- a cursor tick is a frame, and a script wants
  every skipped note now, not trickled out over later frames. It delegates to a bare
  `Lookup` rather than restating the admission rule.

The result table also gains `delta` (the active segment's width -- its `_dur`, else the gap
to the next event) and `relPhase` (`phase` clamped to 0..1). `phase` itself stays raw and may
still exceed 1 in a gap, because existing callers depend on that.

Bezier is deliberately **not** wired into `Cursor`: a per-event `_bezier` control-point set
is speculative and no caller has asked for it. Bezier reaches a sequence through
`Lookup:new{ bezier = ... }` directly.

Direction filtering interacts with looping in a way worth knowing rather than fixing: a wrap
is one large *reverse* crossing, so `stepQueue = 1` ignores it (correct for a forward
sequence that loops) while `stepQueue = 2` emits the whole table backwards on every wrap.
Use 2 for scrubbing.

New suite `servers/tests/lua/test_lookup.lua` (56 checks) ports the 20 assertions of the
UGen's own `PhraseLookup_verify.scd`; `test_sequencer.lua` gains a cursor block for the new
options, and passing unchanged otherwise is what proves the wiring is additive. The two
implementations were also cross-checked against each other for real: 1440 frames of the
running UGen's output captured off the server and compared to Lua's on the same tables --
exponential agrees to 8.7e-08, Bezier exactly. Examples in section 5 of
`lua-lib/lib/examples/sequencer_examples.lua`.

---

## 2026-08-26 — `Sequencer:toXY`'s `n` is now optional

Resampling onto an evenly-spaced grid only earns its keep when a per-segment `_ease`
needs extra points baked in to approximate a curve server-side -- `PhraseLib` interpolates
linearly by default, and points added ON an already-straight segment change nothing about the
sound. `n` omitted now samples once per *event*, at its own native time (`self:length()` points),
instead of a fixed grid -- exact for linear playback and the common case:

```lua
sc_lib.param(mySeq:toXY("freq"))              -- one point per event (new default)
sc_lib.param(mySeq:toXY("freq", 64))          -- still available: resample for a curve
```

`n` given still resamples exactly as before. New error message for the native path specifically
(a sequence needs >= 2 events to sample without an explicit `n`, distinct from the `n < 2` message
for the explicit path). `test_sequencer.lua` covers both the exact-events shape on an uneven
sequence and that a native sample reproduces each event's own value unperturbed by `_ease`
(`ease(0) == 0` for every function in `lib/easing.lua`, so the segment boundary is exact either
way). `docs/sc-sequencing-plan.md` updated in place, not left to drift from the code.

---

## 2026-08-26 — `sc_lib.param`'s `opts` gains `interp`

Setting a playback-interpolation flag on a `toXY`-sampled envelope (`sc_lib.param(seq:toXY("freq",
N), { interp = 0 })`) had no one-liner: `toXY` returns a bare `{x=, y=}` table, and `interp` only
ever came from `spec.interp`. First attempt put `interp` on `toXY`'s own `opts` instead and
threaded it into the returned table -- wrong layer: `toXY`'s job is sampling a
`Sequencer`, and playback interpolation is a `sc_lib.param` concern, not a sampling one. Reverted;
`M.param`'s existing `opts` (previously only `time_key`/`val_key`, for the same "supplement a spec
that can't carry this itself" job) now also accepts `interp`, used only when `spec.interp` is nil
-- `spec.interp` always wins if both are given. `toXY` is untouched, still returns only `{x=, y=}`.

Distinct from -- and unrelated to -- `toXY`'s own client-side resampling, which always
interpolates to bake curves; `interp` only controls whether `PhraseLib` plays the resulting
breakpoints back linearly (default) or stepped/held on the server (`lib/PhraseLib.scd`'s
`makeXYParam`: `Select.ar(interp, [Index.ar(...), IndexL.ar(...)])`).

---

## 2026-08-26 — Sequencer: `phraseLookup`/`phraseLookupIDX` renamed back to `phraseLangLookup`/`phraseLangLookupIDX`

Reverts half of the 2026-07-25 (b) rename. `Sequencer.phraseLookup`/`phraseLookupIDX` look up a
character in a phrase *string* against a `langDef` table (char -> event-generating function) --
a small pattern language, unrelated to `_dur`/`_ease` sequencing or to the envelope sense of
"phrase" this same file's `toXY` (above) and `sc_lib.phrase`/`PhraseLib` use. That collision
didn't exist in July; it does now, and the `Lang` qualifier is what told them apart -- without a
`langDef`, this is just a `Sequencer`.

No alias kept for `phraseLookup`/`phraseLookupIDX` (the interim 2026-07-25..2026-08-26 name) --
existing pieces already call `Sequencer.phraseLangLookup` directly, the name this rename restores,
so there was nothing for a compat shim to bridge. `lib/examples/sequencer_examples.lua` and
`test_sequencer.lua` updated to the canonical name.

---

## 2026-08-26 — `Sequencer:toXY`: bridge Lua sequences into SC phrase envelopes

`lua-lib/lib/Sequencer.lua` gains `Sequencer:toXY(key, n, opts)`, closing the gap
`docs/sc-sequencing-plan.md` item 5 named: a phrase built with the `Sequencer` combinators
(`reverse`, `mapTimes` for swing, `concat`, ...) had no way to reach a server envelope. It samples
`key` at `n` evenly-spaced phase points across one cycle (`[0, self:duration())`), baking in
per-segment `_ease` the same way `Param:resample` already does for a hand-authored envelope, and
returns a plain `{x = {...}, y = {...}}` table -- which is already one of `sc_lib.param{}`'s
accepted input shapes, so the two compose with no glue code:

```lua
args = { freqEnv = sc_lib.param(mySeq:toXY("freq", 64)) }
```

`toXY` always samples exactly one cycle -- no `loop` option -- and takes no dependency on
`lib.sc`, so it stays usable from a non-SC (e.g. Max-backed) piece too; repetition-with-variation
is a fresh `toXY` call per trigger from Lua, per item 4's existing decision, not something baked
into the sampler. Errors, not silent wrong answers, for `n < 2`, a zero-duration sequence, a
non-numeric key at some sampled phase, and `n` overflowing the 128-frame pool-buffer ceiling
`Param:expand`'s buffers land in. See the plan doc's item 5 for the full design writeup, what was
rejected, and what's still open (a real cue has not yet been heard through this path).

---

## 2026-08-26 — synth-inspector: generic multi-band EQ, export/freeze, routing-graph click-to-inspect

`~/Documents/SuperCollider/tools/synth-inspector` picks up three of `docs/eq-editor-spec.md`'s
remaining open items:

- **`\graphicEQ`** (`public/graphic-eq.js`), the multi-band generalization of `\rbjBiquad`: a new
  body, `synths/biquadCascade.scd`'s `\biquadCascade`, chains a fixed ceiling (8) of the same
  raw-coefficient stage `\biquad` uses (`b0_0`..`a2_0`, `b0_1`..., each defaulting to an
  identity/pass-through filter). Fully generic on purpose — no `metadata.uiBands` needed, since
  the view infers which bands exist by scanning for `b0_N`-named controls, and each band gets an
  independently-chosen RBJ filter type client-side (the server never sees a "type," only five
  numbers per stage). `proj/sc-dev/start_sc_server.scd` gets a `\graphicEQ` trio (`~sends`/
  `~synths`/`~nodes`) mirroring the existing `\biquad` one, for manual testing.

  **Considered and rejected: co-locating `\biquadCascade` inside `synths/biquad.scd`.** It's an
  unusually tight relationship (one is literally a repeated application of the other), which made
  co-location tempting, and `~serverFramework.loadBodies` would need generalizing to support it —
  it loads exactly `<synthPath>/<key>.scd` per key a `~synths` entry names, so two `~synthBodies`
  keys in one file only works by accident (whichever key's own file happens to get requested first
  registers both, as a side effect). Decided against: `synths/_exampleBody.scd`'s own header
  comment states "one body per file, named after the body" as a deliberate rule, not a coincidence
  — `ls synths/` staying a true, tooling-free index of what's loadable was judged worth the small,
  constant, per-body labor of one extra file, especially for a library meant to grow to "wrap any
  interesting UGen" — a cost that's flat per body forever, versus a readability tax that compounds
  with library size and would need a generated index to claw back. `\biquadCascade` got its own
  file instead; no `ServerFramework.scd` changes were needed.
- **Export/freeze**, generic across every panel kind: a new button opens a modal with the panel's
  current values as JSON and as a paste-ready `Synth(\defName, [...]);` snippet, prefixed with a
  human-readable band/filter description when a specialized view is mounted.
- **Routing-graph click-to-inspect**: `lib/ServerFramework.scd`'s `writeGraphSVG` tags each
  `\node`-kind box that resolves to a live `~nodes` entry with an inert `data-node-name` attribute
  (cross-checked against `~nodes.keys`, so a `~decoders` box — same `\node` kind, no
  `~openInspector` target — isn't tagged) — no `<script>` added, so the SVG stays
  self-contained/JS-free per its documented design. The inspector's own page (a new "routing" tab)
  fetches and inlines that SVG and supplies the click behavior itself: a new
  `/inspector/openRequestByName` message, mirroring the existing tree-click `/inspector/openRequest`
  exactly. Needs no setup: `~setupInspector.()` already knows `~projDir` and tells the relay where
  `routing.svg` lives over OSC (`/inspector/routingSvgPath`) — the same "learned from sclang, no
  env var to type in" pattern the relay already uses for sclang's own OSC port. First shipped
  requiring `INSPECTOR_ROUTING_SVG_PATH` set by hand every time; fixed same-day once that turned
  out to be exactly the kind of thing sclang already knows and can just say.

  **The pane's layout was wrong on first landing: it lived inside `#tree-pane`, a fixed 260px
  sidebar, so a wide diagram (2770px in `proj/sc-dev`'s case) rendered unreadably small.**
  `#routing-pane` moved to be a sibling of `main#panels` in `#layout` instead — same flex slot,
  full main-content width, only one of the two visible at a time. Caught a real CSS trap doing
  that: `main#panels[hidden] = display:none` from the browser's default `[hidden]` rule loses to
  `main#panels { display: flex }` on specificity (id+tag beats a bare attribute selector), so
  `panelsEl.hidden = true` alone would have silently done nothing — needed an explicit
  `main#panels[hidden] { display: none }` override.

`rbj-biquad.js`'s coefficient math (RBJ Audio-EQ-Cookbook + the freq/dB/Q pixel mappings) moved
into a new shared `public/rbj-cookbook.js`, so `\graphicEQ`'s per-band curve is computed by the
exact same code as `\rbjBiquad`'s, not a second copy.

## 2026-08-26 — synth-inspector's first specialized view (`\rbjBiquad`), plus three body-writing gotchas

`~/Documents/SuperCollider/tools/synth-inspector` gets its first non-generic browser view:
`\rbjBiquad` (`public/rbj-biquad.js`), for a def whose controls ARE raw biquad coefficients
(`b0/b1/b2/a1/a2` — `synths/biquad.scd`'s `\biquad`, the test case). A filter-type + freq/Q(or
S)/gain UI computes the RBJ Audio-EQ-Cookbook coefficients client-side and pushes them via the
existing `/inspector/set` traffic — no wire-protocol change. The response curve is drawn from
those same coefficients. Draggable (a handle on the curve: x is always freq, y is gain for
peaking/shelf or Q/S for the rest, since those have no gain to tie a y-position to) and
scroll-adjustable (plain scroll on the canvas always adjusts Q/S, reaching it even for
peaking/shelf where the drag axis is taken by gain; every numeric field takes over its own wheel
too, log-scale for freq/Q and linear for gain/sample-rate, one shared direction convention instead
of the browser's native per-field spin behavior).

Where a def's `metadata` (the `uiType` this dispatches on) is declared was worth deciding
explicitly: on the BODY (`~synthBodyMeta[\biquad] = ( uiType: \rbjBiquad )` in
`synths/biquad.scd`, a twin registry of `~synthBodies`, both in `lib/ServerFramework.scd`, wired
through `loadOrBuildSynths`/`tryBody`'s new `metadata:` argument to `SynthDef.add`) rather than
per-`~synths`-instance — what kind of data a body's controls hold is a property of the DSP graph,
same reasoning `~synthBodies` itself is keyed by body. `~openInspector`'s `uiType` argument now
defaults to the def's own `metadata.uiType`, so the common case names no `uiType` at all.
`loadOrBuildSynths` and `tryBody` both gained a `bodyMeta` parameter for this — every call site
(`~rebuildSynths` here, `proj/sc-dev/start_sc_server.scd`'s `~bootServer`) had to be updated.

**Three things worth knowing when writing a new synth body**, found wiring `\biquad` and a
`\pinkNoise` test source up to it:

- **A `render:` offer's `sig` must already be MONO** (or match its destination's exact width) —
  a body reading `inChans: 2` and placing the result with a single `pos:` has to fold it down
  first (`sig = sig.asArray; sig = sig.sum / sig.size;`, same pattern `\lpMoog`/`\delay` already
  use), or the SynthDef fails to compile with `"[HoaUGen] In number of channels (2) does not
  match expected numInputs (1)"` (or the equivalent for whichever method the render uses).
- **`~phraseLib.phrase`'s `doneAction` is a literal `2` unless the body explicitly makes it a
  control** (`doneAction: \doneAction.kr(2)` in the `phrase()` call, same as `\delay`) — `loop`/
  `trig`/`start`/`end` all default to a real control automatically, but `doneAction` doesn't. A
  body missing this can't be started as a persistent `~nodes` entry: it plays its default 1-second
  phrase once and frees itself, gone from the node tree before you'd notice it existed.
- **`\ring` needs an evenly-spaced, full-circle speaker array** — it wraps `PanAz`, which has no
  notion of where speakers actually are; it just divides 360° by channel count. Fine for `main`
  (8 speakers every 45°), wrong for `monitor` (a close ±30° pair, 60° of arc): `pos: 0` landed
  dead on channel 0 instead of splitting both, because `ring` assumed the pair was 180° apart. Use
  `\vbap` for any array that isn't genuinely evenly spread around a full circle — it's the method
  that actually reads `~speakers`' positions.

Also new: a body offering `render:` needs a matching `~renders` entry (`~synths` `renders:` list)
or `routeRenders` throws at compile time ("would be placed nowhere") — this was already true, not
new, but came up enough this session to be worth restating. Whether that should instead be a
silent no-op for a body meant to be reusable render-or-aux-only is an open question, deliberately
left unresolved — see the "Future improvements" note below.

## 2026-08-25 — `~bootServer` fails fast, and by name, on a taken server port

## 2026-08-25 — `~bootServer` fails fast, and by name, on a taken server port

`proj/sc-dev/start_sc_server.scd`'s `~bootServer` now calls
`~serverFramework.checkPortFree(m)` before `waitForBoot`. scsynth's own failure
("`*** ERROR: failed to open UDP socket: address in use.`") names no port, which reads
as ambiguous between the AUDIO SERVER port (`~udpPort` here, 9999 for this project) and
sclang's own `-u`/langPort — a different number entirely and never what that error is
about. The new check runs `lsof` on the server's actual port first and throws
immediately, naming the port and what's holding it, instead of via scsynth's unlabeled
stderr line. It takes the Server, not a bare port, and is a no-op when
`server.serverRunning` — the same guard `Server:waitForBoot` itself uses before
attempting a real bind — so a repeat `~bootServer.()` reusing a server that already
legitimately owns that port doesn't flag itself. Same two lines added to
`start_sc_server_example.scd` (~/Documents/SuperCollider).

Also new in `~/Documents/SuperCollider/tools/synth-inspector`: a browser-based generic
Synth GUI inspector (Node.js OSC<->WebSocket relay + slider UI), wired into both boot
scripts via `~setupInspector.()`. See its README.md; design doc is
`~/Documents/SuperCollider/docs/eq-editor-spec.md`.

## 2026-08-25 — `sc_id_bus_defs.lua` is gone; `mix()` moved into `lib.sc`

**BREAKING for cues.** `proj/<name>/sc_id_bus_defs.lua` is deleted. Everything it exposed is now
on `lib.sc` itself:

```lua
-- before
local sc_lib      = require("lib.sc")
local id_bus_defs = require("sc_id_bus_defs")
outAmpBuf = id_bus_defs.mix{ encoded = 1.0, reverb = 0.5 }
node_id   = id_bus_defs.bformatReverb.id

-- after
local sc_lib = require("lib.sc")
outAmpBuf = sc_lib.mix{ encoded = 1.0, reverb = 0.5 }
node_id   = sc_lib.node("bformatReverb").id
```

Every cue in `proj/sc-dev/` is migrated; drop the `package.loaded["sc_id_bus_defs"] = nil` /
`require("sc_id_bus_defs")` pair, which `lib.sc`'s own force-reload line already covers.

**Why.** Nothing in the file was project-specific -- it was a generic reader over the generated
`sc_send_map.lua`, and it was the *second* such reader: `lib.sc` already required, cached and
overrode that same file for `dynamic_input`/`report_unused_sends`, with its own separate cache
variable. Two modules parsing one generated file, and a cue had to require both to route a voice.
There is now one `load_send_map()` and one `set_send_map()` behind all of it.

The routing layer is being built to carry **many** projects, not just `sc-dev`; anything generic
belongs in `lua-lib/lib/` where a new `proj/` directory gets it for free, rather than in a file
each project would have to copy and then keep in step. Copying this one would have meant copying
its hardcoded fallback too -- see below.

**The pre-boot fallback is gone, deliberately.** The old file shipped a hand-typed slot map
(`reverb=1, delay=2, aux1=3, aux2=4, main=5, verbOut=6`, `total_slots=6`) plus `reverb`/`delay`
node IDs, for the case where the server had never booted in a checkout. Measured against the
current generated map, one of those six entries was still correct:

```
fallback total_slots = 6      real total_slots = 17

NAME       fb_idx  that idx REALLY is   verdict
reverb     1       reverb               ok
delay      2       delaySend1           slot no longer exists
aux1       3       delaySend2           slot no longer exists
aux2       4       example_fx1          slot no longer exists
main       5       example_fx2          slot no longer exists
verbOut    6       lpMoog               WRONG (really 17)

fallback reverb = 2000  ->  real reverb = 2006   (2000 is actually bformatReverb)
fallback delay  = 2001  ->  real delay  = nil    (2001 is actually delay1)
```

So on that path `mix{ verbOut = 1.0 }` put full level on **lpMoog's aux send**; `mix{ main = 1.0 }`
put it on **example_fx2** and raised no "unknown slot" warning, because the fallback's own table
vouched for the name; the array came out **6 long where the server unrolls 17**, leaving 11 slots
reading whatever the pooled buffer held before; and `id_bus_defs.reverb.id` aimed `/n_set` at the
**B-format reverb**. None of it errored. That is precisely the failure the generated map exists to
prevent, reintroduced by the branch meant to cover for its absence.

Without a map now: `sc_lib.mix{}` warns and returns `{}`, which `alloc_buffer` then warns about and
drops, which trips spawn's `SILENT_BUF` check for a third warning -- **three warnings and a silent
voice**, instead of a plausible wrong routing. `sc_lib.node()` throws, listing the known names.

The real fresh-checkout fallback already existed and is better: `sc_send_map.lua` is **committed**,
so a clone gets a map that was generated rather than guessed.

**`node()` guards the name**, matching the boot script's `~speakerArray.()` / `~sendNamed.()`:
an unknown name throws and lists the known ones, rather than returning nil and surfacing later as a
`/n_set` that silently reaches nothing. It also carries `def` and `reads`, not just `id`.

`sc_send_map.lua` itself is unchanged in shape -- only the generator's header comment moved on
(`ServerFramework.writeSendMap` in the external SC repo).

---

## 2026-08-24 — sclang REPL: line editing/history, and `~reload.()`

Both in the external `~/Documents/SuperCollider` repo (`sclang-run.sh`, the two `start_sc_server*.scd`
boot scripts) -- noted here because they change how you run and iterate on the SC side of this
project day to day.

**`sclang-run.sh` now gives the REPL real line editing and history**: arrow keys, backspace, and
up-arrow to recall a previously typed line, persisted across restarts in `.sclang_history` next to
the script. Not a drop-in `read -e`: bash's readline+timeout combination silently drops whatever
you had typed on every idle-second poll, so the "is sclang still alive" check was moved to a
background watcher that signals the wrapper via `SIGUSR1` instead of a `read -t` loop. Measured
against this box's bash (3.2.57): a caught signal does not interrupt a blocked `read` -- what makes
this work is that the signal's trap handler ends with `exit`, which tears down the whole process
regardless of what builtin was blocked. Detail and the measurement in `running-headless.md`.

**`~reload.()` reloads the whole boot script from disk**, not just `~bootServer.()`: an edit to
`~sends`/`~speakers`/`~decoders`/`~hardware`/etc -- anything outside `~bootServer`'s own body --
now needs no sclang restart to pick up. Safe to call repeatedly, same as `~bootServer.()`: every
one-time registration the file makes along the way already frees its own prior instance first
(`registerBootOSC`, `setupCmdPeriod`, the body watcher). While tracing this, found and removed a
stale warning in `start_sc_server.scd`'s header telling you to keep its `~bootServer.()` call
commented out to avoid the var-must-precede-every-statement trap -- checked with `.compile`
against the file as it now stands, and that no longer applies there (it does still apply to the
*example* template's pre-block placeholder line, which is a different, still-hazardous spot, and
was left as-is).

## 2026-08-24 — routing overview, as text, as a graph, and as SVG -- server-side

`mix{}`'s names are deliberately one flat namespace mixing two different things: a *gain slot*
(a `mix{}` name -- either an auxBus destination or a `~renders` rendering) and a *destination*
(a `~sends` bus a slot lands in). That is staying as-is; it is what a def-writer wants. But
telling them apart by eye gets hard once there are enough of them -- `\bRevSend` (a slot) versus
`\bRev` (the bus it targets) is exactly that shape. Three new globals in the external
`~/Documents/SuperCollider` repo (`~printRouting.()`, `~printGraph.()`, `~writeRoutingGraph.()`)
answer it: which slot feeds which `~sends` destination and by what method, which node reads or
writes it, and -- for the graph forms -- the whole multi-hop chain from a voice synth to the
master output as a path, rather than something reconstructed by flipping between per-bus
sections. `~writeRoutingGraph.()` writes an actual box-and-arrow SVG (self-contained, no JS,
opens in any browser/image viewer); `~printGraph.()` is the same graph as text, a layer legend
plus an edge list, since ASCII cannot lay out arbitrary fan-in/fan-out without lines crossing
text. All three run automatically on every `~bootServer.()`/`~reload.()`, alongside
`~writeSendMap`/`~writeVenue`; `routing.svg` lands in `~projDir`, next to `sc_send_map.lua`.

**This went through a Lua-side version first (`id_bus_defs.print_routing/print_graph/
save_graph_svg`) and was moved server-side the same day.** Two reasons, both real: the SVG write
defaulted to a relative path with no reliable way to know the running app's cwd, so the file
genuinely could not be found; and every one of these was reconstructing, in Lua, from
`sc_send_map.lua` as last exported, a graph that already exists in memory the moment
`~sends`/`~renders`/`~nodes`/`~decoders`/`fedSlots` are built -- accurate only as of the last
reload, in a second language, for no reason. `sc_id_bus_defs.lua` is back to just `mix()`/
`slot_names()`, its original job. `ServerFramework.writeSendMap` still gained one field this
session (`nodes` entries now carry `def`, defaulting to the node's own name, the same rule
`startNodes` already uses) -- not for this feature, which never needed to leave sclang, but on
the general principle that a node instance sharing a def with another (`delay1`/`delay2` ->
`\delay`) should still resolve its own output slots correctly wherever the map is read.

**`~writeRoutingGraph.()`'s SVG also colors each edge by its render METHOD** (`\hoa`, `\aux`,
`\direct`, `\vbap`, ...) rather than one uniform gray line -- distinct from the three box colors
(def/bus/node) and from each other, with a swatch legend under the title. A plain reads-edge (a
node reading a bus, not a rendering) stays neutral gray on purpose.

**Decided against: routing edges as elbows through the inter-column gap.** Tried first, to stop a
straight diagonal from visually crossing through an unrelated box sitting at an intermediate row
in the same column pair -- verified geometrically (parsed the SVG, checked every segment against
every box rect) that it genuinely eliminated that collision, including a second real case a
stress test surfaced: a box with predecessors at more than one layer's depth (`ambi`, fed both
directly by voice synths and by `bformatReverb`'s wet return) produces an edge that skips several
columns, which needed its own routing so its vertical stubs didn't clip a wider neighbor in
either endpoint's own column. **Reverted anyway** -- straight lines read better once there is
real fan-out; a routed cable trades "a line crosses a box" for "a line crosses a line," which
loses. The complaint about crossing boxes turned out to be a red herring for what was actually
wrong: labels sitting on top of each other, unrelated to which routing style drew the line
underneath them. Fixed at the label level instead -- `placeLabel` nudges a colliding label along
its own line (14px steps, out to +-168px) until it clears every label already placed, falling
back to the furthest offset tried (not the original, already-known-colliding position) if a
cluster is dense enough to exhaust the search. Verified the same way: 0 label-rect overlaps
across a synthetic stress topology with heavier fan-out than the real project graph.

**That verification was checking the wrong thing.** On the real project graph -- not the
synthetic stress topology, which happened not to have this shape -- `placeLabel` still produced
labels up to 88px from the line they belonged to: 0 overlapping rects is not the same claim as
"every label sits near its own line," and the real graph's every-voice-sends-aux-to-every-fx
fan-out gave it ~30 near-identical `<dest>:aux` labels converging on the same handful of points,
enough to exhaust the +-168px search repeatedly. The actual fix is upstream of placement: most of
those labels carried no information the picture didn't already have. A label is exactly
`"<slot>:<method>"`, and once `<slot>` equals the destination box's own name (every plain aux
tap -- `bufPlayer -> reverb` labeled `"reverb:aux"`, arrowhead already sitting on a box that says
`reverb`) or the whole label is just the bare method name (every decoder edge saying `"decode"`,
already shown by the line's color per the legend), the text adds nothing. `writeGraphSVG` now
skips drawing that label (the line and its color stay); only a slot with its own distinguishing
name (`bRevSend` feeding `bRev`, `encoded` feeding `ambi`) still gets text. On the real project
graph this drops labels from 59 to 18, and -- as a direct consequence, not a separate change --
brings every remaining label's collision offset to at most 14px, most exactly 0: decluttering
turned out to be the actual fix for "not colocated with its line" that nudging alone couldn't
reach.

**Still not quite right, on direct review: readable text isn't the same as legible composition.**
A red `encoded:hoa` label was sitting visually on top of a grey plain-reads line a few rows over --
not the label's own line, which was fine, but the two happened to run collinear for the width of
the label's own text, reading as if the grey line carried it. Four more changes, same file:

- **A bus box's name IS the width every cable into or out of it carries.** Rather than restoring a
  dropped-per-edge `reverb:aux` label, the channel count moved onto the BOX -- `reverb (2ch)` --
  once, not once per source, since every cable into one destination carries the same width by
  definition. An informative edge label (kept from the pass above) gained the same info, reformatted
  `"<slot> (<method>, <N>ch)"` instead of `"<slot>:<method>"` so the method and width read as
  qualifiers on the slot, not three tokens glued together -- `encoded (hoa, 16ch)`, `bRevSend (hoa,
  4ch)`. Channel width for a slot is `(order+1)^2` when the render declares an `order` (any method,
  not only `\hoa` -- see the short-write case in CLAUDE.md), else the destination's own `chans`;
  `slotDestinations` now returns this alongside `to`/`method` so nothing re-derives it per renderer.
- **A destination's own name is colored purple when it is a plain `auxBus` destination** -- the
  same purple as the `aux` legend swatch -- so "this bus is nothing but a dry-tap width" is stated
  once, on the box, rather than repeated on every incoming line the way the suppressed labels used
  to. Explained in a small caption under the method legend (not the title line, which has to fit a
  two-column graph as well as an eight-column one).
- **Column headers** ("sources" / "buses" / "processing") above a layer, but only when every box in
  it shares one kind -- the layering is a derived topological sort, and a mixed column (a decoder
  node next to a hardware-out bus) has no one honest caption, so those stay blank rather than guess.
- **A def that reads a private, off-graph bus draws a dashed "in" stub now**, rather than looking
  identical to a true no-input source. `distortStage` (a chain stage, fed by `sc_lib.chain`'s
  generated `linkIn` at spawn time, never a `~sends` destination) was indistinguishable from
  `bufPlayer` otherwise -- both plain `\def` boxes with nothing arriving. Detected from `~synths`
  itself (a `\def` box's entry declares `inChans` but has no `~nodes` entry), which `flowGraph` now
  takes as an optional trailing argument for exactly this.
- **The actual collinear-label fix: `placeLabel` now avoids every OTHER edge's line, not only other
  labels' rects** -- computed once as `edgeGeom` before the drawing pass so a label can be checked
  against edges the drawing loop hasn't reached yet. First cut used one bounding box per candidate
  (does the obstacle line's y-range, sampled at the label's own left/right x, overlap the candidate
  rect) and over-blocked badly: a normal corner-to-corner edge is steep enough that its bounding box
  across a 120px-wide label spans most of a row's height, so it read as "obstructing" every position
  in a whole dense fan-out region -- measured pushing a label 88px from its own line trying to escape
  a crossing it was never actually near. Fixed by point-sampling the obstacle across the label's
  width and requiring MOST samples (5 of 7) to land inside the candidate rect, not one: a crossing
  only satisfies that near its single intersection point, while a genuinely parallel/overlapping run
  satisfies it almost everywhere -- which is the actual distinction between "a normal X in the
  diagram" and "this text could be misread as labeling that other line." Same-colored lines are
  still exempt, as before. A bus box's own rect is now an obstacle too, for the same reason: making
  bus boxes wider (the channel-count suffix above) let one reach far enough into the column gap to
  sit under, and paint over, a same-row label that used to clear it.

**That was still wrong, caught on a direct look at the rendered picture, not by re-running the
placement check.** Every self-check up to this point asked "does this label overlap a box or a
different-colored line" and answered yes -- correctly -- but never asked "how far is it from the
line it's actually labeling," so a label that escaped every obstacle by drifting straight off its
own line into empty space still counted as a clean placement. Measuring point-to-segment distance
(not distance to a precomputed, possibly-wrong midpoint, which is what the FIRST such measurement
in this file's own history used and which is why it under-reported) found several `encoded (hoa,
16ch)` labels 38-70px from their line -- boxed out of their natural midpoint by the channel-count
suffix from two entries up, with nowhere to go but further away, because `placeLabel` could only
nudge a candidate up or down at a FIXED x. A long edge's exact geometric midpoint routinely falls
inside whatever column it happens to cross over, not in a gap, so vertical nudging alone was
walking the label through more of that column looking for clearance that was never there at that x.
Fixed by giving `placeLabel` the freedom to slide along the edge itself first (fractional offsets
either side of the midpoint) before falling back to a vertical nudge at whatever point it lands on
-- points near the middle, with small nudges, tried before points further out with larger ones.
Re-verified with the corrected distance-to-segment measurement: worst case 22.7px (was up to 70),
15 of 18 within 4px of their line (the built-in text-baseline offset). The lesson worth keeping:
"no known obstacle overlaps this" and "this is near the line it labels" are different claims, and
only checking the first one twice in a row is how the same class of bug shipped as fixed twice.

**Fourth pass, from direct visual review plus two concrete user suggestions ("angle the labels with
their lines" and "spread the left column out more").** Three real, separate problems, not one:

- **Two renders sharing a source AND a destination drew as the exact same line.** `noiseSynth`'s
  `\linear` and `\vbap` renders both land on `mainPre`, so both edges had identical (x1,y1,x2,y2) --
  whichever was drawn second (vbap) painted directly over the first, so the `\linear` line was
  never visible at all. Reported as "mainFlat's label is blue but there's no blue line" -- the line
  was there, exactly under the vbap one. Fixed structurally: every box's attachment points are now
  fanned across its height (ordered by the OTHER end's row, so the fan doesn't cross itself right at
  the box) instead of every edge meeting at the box's exact vertical center. Two renders between the
  same pair of boxes can no longer be pixel-identical. Verified by coordinate dedup: 60 lines, 60
  unique coordinate sets (was 59 of 60 before this).
- **A same-colored crossing is still a crossing a label could be misread as belonging to.** The
  exemption for same-colored obstacle lines (added two passes up, reasoning "overlapping a line
  that reads as the same kind of edge is not confusing") was wrong once a method has four or five
  edges in play, not two -- reported as "the labels cross several red lines." Removed; every other
  edge is an obstacle now regardless of color, relying on `lineHitsRect`'s existing majority-of-
  samples threshold to keep this from over-blocking on ordinary crossings the same way the
  different-color version already didn't.
- **Text sitting square on the page while its line ran diagonally was its own source of "which
  line" ambiguity**, on top of, not instead of, physical distance. Edge labels are now wrapped in
  `<g transform="rotate(...)">` at the edge's own angle (flipped 180° when that would print upside
  down), so a label visually rides its line rather than merely sitting near it.

Also widened `rowH` (64 -> 92, the user's second suggestion) and `colW` (280 -> 340) for more room
between rows and between columns, and reworked `placeLabel`'s failure path: it used to keep
whichever (position-along-line, vertical-nudge) combination the search happened to visit LAST when
nothing was fully clear -- an arbitrary corner of the grid, not the least-bad option, which is how a
label ended up sitting squarely on top of a box instead of merely near one (measured 21-23px off on
two `encoded` labels boxed out of their natural midpoint with nowhere clear to land in the searched
range). Now scores every candidate (lines hit + boxes hit + labels hit, small tie-break toward the
natural midpoint) and keeps the best one seen even on total failure. Re-verified after all of the
above: worst case 4.0px (exactly the built-in text-baseline offset) across all 18 labels, down from
22.7px -- the whole remaining gap closed, not just reduced again.

**Fifth pass -- one real bug in the verification, one real bug in the scoring.** Reported as
"mainRound is on one of the delayOut lines," and the every-label-within-4px claim above did not
catch it: that check matched a label to the NEAREST same-colored line, and `mainRound` (`\vbap`)
sits near two `delayOut` renders (also `\vbap`, same destination `mainPre`) that happen to run
close and near-parallel to it for most of their length -- so the check kept reporting a small
"distance to a matching-color line" even though it was the WRONG line, 19.5px from `mainRound`'s
own. Re-measured correctly (the line immediately preceding a label in the SVG source is that
label's own edge -- true by construction, not by proximity) and found it for real. Two independent
causes:

- **The scoring had no special penalty for a same-colored obstacle**, so it weighed "near another
  vbap line" the same as "near a grey plain-reads line" -- backwards, since a same-method neighbor
  reading as this label's own line is the actually-confusing case (which is the entire reason the
  same-color exemption got removed one pass up; removing the exemption without weighting what it
  used to exempt just made every hit count equally instead of counting for nothing). Same-colored
  hits now score 6x a different-colored one.
- **The tie-break term had the geometry backwards.** `dt` (sliding a candidate ALONG its own edge)
  costs nothing toward "distance from this label's own line," by construction; `vo` (nudging OFF
  it) is exactly that distance. The scoring weighted `dt` twenty times heavier than `vo`
  (`dt.abs * 2` vs `vo.abs * 0.02`), which discouraged the cheap move (slide along the line to find
  clear space) in favor of the expensive one (drift off it) -- the opposite of the stated goal.
  Flipped to `dt.abs * 0.1` / `vo.abs * 0.15`. `mainRound` moved from a 20px vertical drift at its
  untouched natural midpoint to sliding to a clear stretch of its own (very long) line, 3.9px off.

Both are geometric-shape fixes, not numbers fitted to this one graph, which matters more than the
result on this file: a same-color-weighted score and a slide-is-free/drift-is-not cost model should
hold for any routing graph this generates, not only the one it happened to be tuned against here.

**Sixth pass -- the labelHits weight from the fifth pass fixed one symptom (`mainFlat`/`mainRound`
stacked exactly on top of each other) by trading it for the SAME bug the fifth pass had just fixed**
("mainRound floating up again, now on top of one of the delayOut lines"): pushed off `mainFlat`'s
spot, it landed on a third same-colored line instead of its own. The actual defect was upstream of
placement entirely. `mainFlat` and `mainRound` are two renders from the same source (`noiseSynth`)
to the same destination (`mainPre`) -- exactly the shape the box-fanning fix (two passes up) exists
for -- but fanning sorts by the OTHER end's row, and both share the SAME other end, so they sort as
a tie and land in ADJACENT fan slots: 1 step apart at both ends, meaning the two lines ran only
3-4px apart for their ENTIRE length, not just near the box. No amount of retrying the label search
fixes two lines with nowhere between them to put two 12px-tall labels; every "fix" was just handing
the same too-small gap to a different pair of edges. Fixed at the actual source: a tied run in
`fanPoints` -- edges whose sort key is identical, the signature of a same-pair duplicate -- is now
spread across the box's FULL rank range instead of left adjacent, so a genuinely ambiguous pair
gets real separation (7-8px here, versus 3-4px before) instead of a search endlessly relocating the
label to wherever the ambiguity happened to be smallest that attempt. `mainRound` now sits 11.7px
from its own line (nudged off by one nearby-label step, since 7-8px of line separation still isn't
quite enough room for two full-height labels centered on each) -- worse than the 3.9px this file
briefly showed, but for a real reason: two structurally near-identical renders drawing close
together is the correct picture, and a label a few px off a tightly-packed line reads far better
than one parked on an unrelated line 19px away ever did.

Also added, on request: a second caption line under the legend making explicit that a `def` box
means "not a persistent `~nodes` entry," not "takes no input" -- `distortStage` draws as a `def`
with a dashed input stub despite being a genuine processor, and `lpMoog` is a persistent node here
only because `~nodes` says so; either could have been written the other way.

## 2026-08-23 — `~synths`: every synth is a registered, width-parameterized body

Implements `docs/synth-templates-plan.md`. Touches every file in
`~/Documents/SuperCollider/synths/`, plus both boot scripts.

**BREAKING: no file in `synths/` calls `SynthDef(...).add` any more.** Each registers a
width-taking BODY instead, and the framework compiles it:

```supercollider
// before -- synths/reverb.scd
SynthDef(\reverb, {
    var sig = ~synthInputWrapper.value(( reads: 1, chans: 2 ));   // 2 is a literal, here
    ...
}).add;

// after
~synthBodies[\reverb] = { |inChans|
    var sig = ~synthInputWrapper.value(( streams: 1, chans: inChans ));
    ...
};
```

**Why: `In.ar`'s channel count must be a build-time literal**, so a width can never be a control —
which meant a filter that had to run at two widths meant two copies of the file. Moving the number
into config makes a second width a config line:

```supercollider
~synths = [
    ( name: \mainComp, def: \outputStage, inChans: { ~chansOf.(\main) },
      renders: [ ( name: \mainCompOut, method: \direct, to: \mainOut ) ] ),
    ( name: \monComp,  def: \outputStage, inChans: { ~chansOf.(\monitor) },
      renders: [ ( name: \monCompOut,  method: \direct, to: \monOut ) ] )
];
~renders = ~serverFramework.extractRenders(~synths);
```

**Every synth is a body, with no exceptions** — sources that read nothing (`sineSlider`,
`bufPlayer`, `granubuf`, `granScrub`, `noiseSynth`) take `inChans` and ignore it. One shape always,
because a two-shape split makes "this effect now needs a second width" a structural rewrite; one
shape means it never is.

**`~synthList` and `~renders` are replaced by one `~synths` array.** `~renders` is now *derived*
from it (`extractRenders`), so a rendering naming a def that does not exist is structurally
impossible rather than something `validateRenders` catches afterwards. `~nodes` is **unchanged** —
`reads:`/`in:`/`out:` still point a persistent instance at a real bus exactly as before, and
`packNodes`/`startNodes`/`gainSlots` needed no edit at all.

**BREAKING: both `~synthInputWrapper` offer keys renamed.**

| before | after | why |
|---|---|---|
| `reads: 1` | `streams: 1` | `reads:` is *also* a `~nodes` key, where it is a LIST OF DESTINATION NAMES rather than a count — two halves of one wiring, spelled the same. **The `~nodes` `reads:` key is untouched.** |
| `from: [-1]` | `linkIn: 1` | every real usage was a one-element placeholder array whose only content was its length; `sc_lib.chain` sets the real bus at spawn time, so the numbers in it were never read |

**`~reloadSynths` → `~rebuildSynths`**, and it reloads the body FILES before rebuilding, so it picks
up an edit on disk rather than rebuilding from what is already in memory. `~rebuildSynths.([\name])`
takes BODY names now, and rebuilds every `~synths` entry compiled from them.

**`~synthWatcher` → `~bodyWatcher`** (`lib/SynthWatcher.scd` → `lib/BodyWatcher.scd`). It watches
BODIES, not defs: one file can back several entries, so one save rebuilds all of them — a def-keyed
watcher would have rebuilt one instance and left the other on its old graph, silently. Everything
else about it is unchanged (content hashes not mtimes, per-file try, no `m.sync`).
`test/SynthWatcher_test.scd` → `test/BodyWatcher_test.scd`, 18/18 — including the "bufPlayer in lib"
check that failed on a clean tree before, which turned out to be the test setting
`~synthOutputWrapper` before `ServerFramework.scd` overwrote it.

**New: `~serverFramework.tryBody(\key, chans [, name])`.** A bare body registration is not playable
— selecting and running it only defines a function — so this compiles any registered body into a
named, immediately testable `SynthDef` in one call. It restores "select, run, `Synth(...)`, listen"
for the one phase where it would otherwise be lost: sketching something new, before it has a
`~synths` entry. Pass a third name to build a second width alongside the first and A/B them.
`synths/_exampleBody.scd` walks the whole loop, block by block.

**New: `\outputStage` and `\delay` bodies.** `outputStage` is a linked compressor (detector on
`sig.sum`, one gain broadcast over N channels — so the array ducks together and its internal
balance is untouched, which is the only correct answer on an ambisonic bus) plus a peaking EQ band.
Standalone `compressor.scd` stays what it is, a chain stage. `delay` is one def run as two
persistent instances on two sends, and exposes `doneAction` as a CONTROL — default 2 so a spawned
voice frees itself with its phrase, overridden to 0 by a `~nodes` entry so a persistent instance
survives it. Same def, both lifetimes, no duplication.

**New `~sends` destinations `\mainPre` / `\monPre`** in both boot scripts: everything that wrote to
`\mainOut`/`\monOut` (renderings and decoders alike) now writes to these, and the output stages read
them and write on. A node cannot read and write one bus — that is a loop — so an insert anywhere
needs a bus in front of it. `\delaySend1`/`\delaySend2` replace the unread `\delay` destination.

Also fixed, because the files could not compile otherwise: `bufPlayer.scd`'s `-\transpose.kr(0)`
(a negative Symbol, which makes sclang reject the whole file), `downsampFilter.scd`'s undefined
`src` / doubled `var sig` / duplicated filter block, and `autoTune.scd`, which had never compiled
and is now a pass-through stub in the correct contract with its TO DO intact.

---

## 2026-08-17 — Generic input reads: a def says HOW MANY buses it reads, never WHICH

Implements `docs/generic-input-defs-plan-v2.md`. SC suite green (294 assertions), including a new
end-to-end assertion that two `~nodes` entries of ONE SynthDef run on two different buses at two
different levels — the thing that was structurally impossible before.

**BREAKING: `~synthInputWrapper` no longer takes a `~sends` name.** A def declares how many sources
it reads and how wide they are; the destination is named by whoever *starts* the node.

```supercollider
// before -- \reverb baked into the def at SynthDef.add time
var sig = ~synthInputWrapper.value(( from: [\reverb] ));

// after -- the def names nothing
var sig = ~synthInputWrapper.value(( reads: 1, chans: 2 ));
```

The gain slot was the half that made the old shape a dead end. `inAmpBuf` is indexed by `~sends`
POSITION, and that index was baked at compile time — so repointing a def's `in` control at another
bus still multiplied by the original destination's slot, which is silently wrong rather than an
error. It is now a `gainSlot` control alongside the bus, and a def reading N sources gets
`in`/`gainSlot`, `in2`/`gainSlot2`, … Both default to −1 and 0, and **−1 is "not connected"**, read
through `linkRead`, so an unpointed reader is silent rather than hearing hardware output 0.

**Nothing is summed, and there is no flag to ask for it.** One source returns the bare signal — so
every single-source def is written exactly as before — and N return an array of N, `taps[0]`,
`taps[1]`, … Summing would have no caller: sources meant to blend into one signal already summed
*before any reader saw them*, on the shared `~sends` destination they were written to, which is what
a bus does. Every remaining reason to read two at once is asymmetric — ducking, an envelope
follower, a modulator — and needs them apart. The `duckedVerb` example in the plan doc is the worked
case: one tap is the audio path, the other is never heard at all, only measured with `Amplitude.kr`.

`chans:` is now REQUIRED (there is no destination to derive a width from), and **`order:` on a read
is gone** with the name it needed — it meant "read this many harmonics off *that* bus", checked
against that bus's real width, and there is no bus to ask. Write `chans: ~hoaChans.(1)`.
`from:` survives for the private chain-bus case only, by NUMBER, unchanged; `from:` and `reads:`
together throw.

**`~nodes` entries take `reads:`** — an ordered list of `~sends` destination names, the first
filling the def's `in`, the second `in2`, and so on. A list rather than an Event because that order
is the whole point and Event key order is not stable in sclang. Two entries of one def is now the
way to run an effect twice:

```supercollider
~nodes = (
    reverbA: ( group: \fx, reads: [ \reverb ], in: ( reverb: 1.0 ), out: ( verbOut: 1.0 ) ),
    reverbB: ( group: \fx, reads: [ \delay ],  in: ( delay: 1.0 ),  out: ( delayOut: 1.0 ) )
);
```

A name in `reads:` that is not a `~sends` destination throws, and so does one with no matching `in:`
level — the two lists sit side by side and are meant to agree entry for entry, so a name in one and
not the other is a typo, not a piece half-built.

**`validateReaders` reads `~nodes` instead of observing compiled defs.** `self.pulled`/`pulledBy`
are gone: a def names no destination, so there was nothing left to observe, and the name simply
moved to the entry that starts the node — which is config, readable at boot exactly like the
`~hardware`/`~decoders` routes beside it. The boot-time check is as strong as it was for a
persistent node. Its call site takes `~nodes` as a sixth argument. `startNodes`' "reads a bus and
declares no `in:` levels" warning is gone too, superseded by the `reads:`-without-`in:` throw.

**`sc_lib.dynamic_input(name, level)`** points a SPAWNED reader, filling all three of `in`,
`gainSlot` and `inAmpBuf` — splice it into `args` the way `sc_lib.phrase()` goes in:

```lua
sc_lib.spawn(output, { def = "reverb",
                       args = { sc_lib.dynamic_input("reverb", 1.0) } })
sc_lib.dynamic_input{ {"liveIn", 1.0}, {"reverb", 0.4} }   -- a def declaring reads: 2
```

The level is REQUIRED, not defaulted to 1.0: an unset input gain reads the zeroed null buffer and
is silence, deliberately, and a spawned reader is declared at its spawn. An unknown destination or a
missing level prints red and resolves to nothing, so the voice is silent rather than wrongly routed.

**`sc_lib.report_unused_sends()`** lists which destinations a spawned voice has actually read this
session. It covers only that: config-declared readers are `validateReaders`' business at boot, and
this cannot see config any more than that can see a spawn. Session-observed, so a cue branch that
has not fired yet reads as unused — "worth a look", not "broken". The record lives on a global, not
in the module, because a cue save clears `package.loaded["lib.sc"]`.

**The def and the destination are still checked against each other — later, and by `startNodes`.**
`~synthInputWrapper` used to throw at build time when a def read more channels than its bus was
wide; a def that names no destination cannot. So `routeInput` records what each def read as it
compiles — `~serverFramework.readWidths[def]`, one width per source, the same observed-at-compile
pattern `placedBy` and `fedSlots` use — and `startNodes` reads it back, which is the first moment
both halves exist. Three throws come out of it:

- a `reads:` destination NARROWER than the def reads there (`In.ar` would run off the end of that
  bus into whichever one `packSends` put next, at full gain and silently),
- a `reads:` list whose length is not the number of sources the def reads (an unnamed source stays
  at bus −1 and is silent; a name past the last one reaches no control at all),
- a `reads:` on a def that reads no `~sends` destination — one that reads nothing, or reads a
  private chain bus, which takes no name and no level.

A SHORT read is still fine and always was: a prefix of a wider bus is how a lower-order effect
works. `~reloadSynths` clears the record for the defs it is about to rebuild — all of them on a full
reload, only the named ones on a partial — so an edited width cannot leave a stale entry behind.
Still unchecked: a SPAWNED reader's width, since `sc_lib.dynamic_input` is not told the def. That
would need the widths exported alongside the controls in `synth_controls.lua`.

## 2026-08-15 — B-format reverb: a lower-order write onto an ambisonic bus, `~nodes` `args:`, PartConv buffers

Implements `docs/bformat-reverb-plan.md`. SC suite green (289 assertions), and a first pass through
`proj/sc-dev/breverb-test.lua` confirmed it makes sound. Not yet confirmed by ear: that the tail
tracks the source's **direction**, which is the whole point of the design. Every `\bRevSend` gain
slot starts at 0, so it is silent until a cue raises one.

**A `~renders` entry may now declare `order:` on any method, and a lower order than its destination
writes a PREFIX of the bus.** This is the mirror of the prefix *read* `~synthInputWrapper` already
had. ACN is order-nested, so writing harmonics 0..3 of the order-3 `\ambi` bus and leaving 4..15
alone *is* the correct order-1 contribution on a bus that sums — nothing is dropped, and it costs 12
fewer channel writes than padding with silence. `adaptWidth`'s previous rule (one channel fills a
wider bus, anything else must match exactly) is otherwise unchanged, and its refusal of a *narrowing*
short write stands; this is not that. The destination's width goes through
`~panLib.hoa.orderFromChans`, which throws for anything that is not `(order+1)²` — an 8-speaker
array is not order 2, and a short write there really would leave speakers silent.

```supercollider
// the B-format reverb returns an order-1 tail onto the order-3 bus
bformatReverb: [ ( name: \bRevOut, method: \direct, order: 1, to: \ambi ) ]
```

**`~nodes` entries take `args:`** — a *function* returning a flat `[ \key, value, ... ]` list of
extra **creation** arguments, evaluated by `startNodes`. A function for the same reason a `~sends`
`chans:` is one: the buffers it names do not exist when the config block at the top of the boot
script is read. This exists because start-then-set is not always available — see below. Ordinary
controls do not belong here; `/n_set` reaches those, and a level belongs in `in:`/`out:`.

**`SampleManager` prepares and owns PartConv's frequency-domain buffers.**
`preparePartConv(fftsize, reserveFrames)` builds a parallel spectral buffer per file (`specAt`,
`specArray`), `freeAll` frees them, and `swapPartConv(path)` re-prepares them in place from another
directory — for auditioning rooms while building, not for changing room mid-piece (use a second
convolver and crossfade its gain slot; that can actually be faded). It also **warns, and still
loads**, when a file's sample rate is not the server's, because `Buffer.read` does not resample.

Three facts from the plugin source that shape all of the above, detail in the plan doc:

- **PartConv reads its IR bufnum once, in its constructor**, caching `buf->data`. An `/n_set`
  afterwards does nothing, so IRs must be creation arguments — hence `~nodes` `args:`. A
  buffer-of-bufnums with `Index.kr` cannot work either: no control-rate UGen has a value yet at
  constructor time.
- **The buffer cannot be resized under a running node.** `/b_alloc` is a fresh allocation plus a
  `zfree` of the old block, and PartConv is holding a pointer into it. Reserve the length up front
  with `reserveFrames` instead.
- **`PreparePartConv` has no bounds check and does not zero.** A longer IR overruns the destination;
  a shorter one leaves the previous room's tail live. `swapPartConv` refuses the first, zeroes for
  the second.

**The server now asks for 48 kHz** (`m.options.sampleRate = 48000`), and the four B-format IRs were
resampled offline to match — they were the only 44.1k files, the 808 library already being 48k. For
a played sample a rate mismatch is just pitch and `BufRateScale` corrects it; for an *impulse
response* nothing corrects it, and a 44.1k IR at 48k is a room ~8% smaller with every feature shifted
~8% up, with no error anywhere.

**A def may now place SEVERAL of its own renderings, and `render:` may be keyed by rendering
name.** `~renderSlot` takes the rendering name (`~renderSlot.(\encoded)`) so a def with more than
one entry can say which it is answering for; `placedBy` holds a list; and when the `render:` offer
is an Event with no `sig` of its own, its keys are `~renders` entry names and each gets its own
signal. The old "a def that places its own signal may have exactly one `~renders` entry" limit was
a lookup limitation, not a physical one, and is gone.

```supercollider
// granubuf: \encoded is the per-grain order-3 encode, \bRevSend is harmonics
// 0..3 of that SAME array -- which is that source at order 1, for free
render: ( encoded: ( sig: sig ), bRevSend: ( sig: sig[0..3] ) )
```

Boot-script config gained `\bRev` (a 4-channel, *non*-`auxBus` destination — the aux tap is the
unplaced source, so an aux-fed B-format reverb would reverberate everything as if it were straight
ahead), a `\bRevSend` rendering on all four voices, and `~irACN`/`~irFFTSize`. New cue
`proj/sc-dev/breverb-test.lua` fires identical bursts wet-only and dry-only at four azimuths, which
is how to hear whether the reverb preserves direction rather than just reverberating.

Also fixed: `~writeVenue` emitted `"chans"` **twice** in every `sends` entry of `venue.json`
(duplicate JSON key; parsers took the last, so nothing was broken).

---

## 2026-08-15 — `method:` is required on every `~renders` entry; new `\direct`; `\placed` gone

Implements `docs/direct-render-method-design.md`.

**`method:` was the one field in the routing config whose ABSENCE carried behavior.** A `~renders`
entry with no `method:` silently took a sum-and-gain write-through path, while every other required
field (`name`, `to`, `chans`, `speakers`, `order`) throws with a specific message. It now throws
too, and **`\direct`** is the explicit name for what the absence used to mean: a signal already
shaped for its destination, written through at its gain. Checked in two places on purpose —
`validateRenders` at **boot**, from the config, before any def compiles; `routeRenders` at build
time, for a map that never went through validation.

`\direct` is a real `renderMethods` entry with a passthrough `sig` and **no `needs`**, rather than a
marker the dispatcher special-cases: `needs` absent means "places nothing", so the geometry
resolution and the `pos`-required check are guarded on it and `\direct` goes down the same dispatch
line as `hoa` and `vbap`. That removes a branch from `routeRenders` rather than adding one.

**`\placed` is gone — offer keys are now `\aux`, `\render`, `\link`.** A def that places its own
signal (granubuf, which applies gains per grain *inside* the granulator where a panner on the output
cannot reach) offers an ordinary `render` with no `pos:`. What marks it is that it asked
`~renderSlot` for the geometry — that call now records the def in `~serverFramework.placedBy`, and
`routeRenders` writes its signal through at the render's gain instead of placing it a second time.
Observed rather than declared, like `pulled`/`fedSlots`/`pulledBy`, and cleared by a full
`~reloadSynths`.

Note this is **not** `\direct`: such an entry still names the real method (`method: \hoa, order: 3`),
because that is exactly what `~renderSlot` hands back — `method[\gains]` for the per-grain gains and
`method[\needs]` to choose harmonic 0 (W) over the channel sum for the reconstructed aux tap
(`probe_hoa_w.scd`). `\direct` means there is no method to apply; `~renderSlot` means there is one
and the def already applied it. The def gets simpler either way: it no longer builds an Event keyed
by a rendering name the config had just handed it.

**Migration:** none for project config — every `~renders` entry in `proj/sc-dev/start_sc_server.scd`
already named a method. `synths/granubuf.scd` swaps `placed:` for `render: ( sig: )`. Test fixtures
that relied on the implicit path now say `method: \direct` (`test_renders.scd` +5 assertions,
`test_sends.scd` +2, `test_chain.scd`'s fixture).

## 2026-08-15 — a persistent node that reads a bus and declares no `in:` is now reported

**`routeInput` records which DEF read a destination**, in `~serverFramework.pulledBy`, alongside the
existing flat `pulled` set — the same shape `routeRenders` already uses for `fedSlots`, cleared by a
full `~reloadSynths`. `pulled` answers "has anything read this bus" (what `validateReaders` needs);
it cannot answer "does *this* def read a bus", which is what the new check needs.

**`startNodes` warns** when a `~nodes` entry whose def does `In.ar` declares no `in:` levels: with
`inAmpBuf` defaulting to bufnum 0, that node hears silence, and nothing said so — the node starts,
the tree looks right, and the bus it reads is full of signal it multiplies by zero. This is the
mirror of the `out:` check `packNodes` already does, and it has to live in `startNodes` because
whether a def reads a bus is decided in the def body: `packNodes` runs before any def has compiled.
Warns rather than throws, like `validateReaders` — declaring a node before wiring its levels is
normal while building.

**`sc_lib`'s unset-buffer warning now names `inAmpBuf`'s consequence** ("every input gain is 0, so
this reads its bus and hears SILENCE") instead of the generic "(all zeros)". It deliberately does
**not** point at `id_bus_defs.mix{}`: that pads against the GAIN SLOT order for `outAmpBuf`, while
`inAmpBuf` is indexed by `~sends` POSITION. Using the wrong builder lands a level on the wrong bus
silently, which is the whole class of bug the generated map exists to stop.

**Docs corrected, no behavior change.** `ARCHITECTURE.md`, `CLAUDE.md` and `ServerFramework.scd`'s
`packNodes` docstring all claimed input gains default to **1** via an all-ones buffer. They default
to **0**. `allocOnesBuffer` was removed deliberately on 2026-08-13 (`00675e1`) once `~nodes` gave a
node somewhere to declare `in:` levels — "a level belongs where the node is declared, not in a
default that quietly makes an unset buffer audible". `docs/sc-routing-plan.md` already recorded this
in its "what is actually true" table; the three stale spots were written from the superseded Stage 2
note. `tests/sc/test_receives.scd` is the authority and has asserted the real behavior throughout.

## 2026-08-15 — runtime synth chains: `sc_lib.chain`, the `\link` offer, a chain-bus pool

Implements `docs/synth-chaining-plan.md`. A cue can now assemble several SynthDefs into one
logical voice at spawn time — source → distortion → filter — with private buses between the
stages, one group owning the whole thing, and a lifetime the audio graph decides.

**New: `sc_lib.chain(output, cfg)`.** `cfg.stages` is a list of `{ def=, args=, duration=, name=,
from= }` in SIGNAL order; `group`/`before`/`after`/`action` place the chain's group exactly as on
`spawn`. Returns `group_id, stage_ids` (indexed by position **and** by any `name` a stage was
given), or `nil`. Every stage is spawned to the TAIL of one fresh group, so list order is execution
order and a stage reads what it needs in the same block. Failure is all-or-nothing: a malformed
stage list, an exhausted bus pool, an unresolvable `before=`/`after=`, or a stage whose buffers the
pool cannot serve leaves **nothing** in the bundle and hands back the group ID and every bus
already claimed. `sc_lib.spawnGroup(output, params)` is the bare `/g_new` underneath, also new,
for a cue that wants a group without a chain.

**A chain is not only a line.** `from` names the EARLIER stage a stage reads — by `name` or index —
so one source can feed several effects in parallel. That costs **one** bus, not one per reader,
because `In.ar` does not consume a bus; buses are allocated per *writer that someone reads*, so a
leaf gets no `linkOut` at all. Absent `from` means the previous stage (a plain list is still a
plain chain); `from = false` means no input, for a second source sharing one group's lifetime.
Restricting `from` to earlier stages makes list order a topological order — a feedback loop cannot
be written down, and spawning to the tail always lands a reader after what it reads. Parallel
readers share a gain *slot number* but have their own `outAmpBuf` buffers, so `mix{}` per stage
still sets their levels apart.

**`chain` never touches a level.** Those are the cue's, per the rule that an instrument's choices
stay at the call site — so chaining a source into an effect and giving both the source's own
rendering and the effect's a level is parallel dry/wet, not a series insert. Zero the source's own
slot (`outAmpBuf = id_bus_defs.mix{}`) for a true insert. `proj/sc-dev/chain-test.lua` is a worked
example of both shapes, on keys `c` (series), `v` (fan-out) and `b` (kill).

**Nothing frees a chain automatically**, the same rule as a persistent voice. Either
`sc_lib.kill(output, group_id)` — freeing a group frees every node in it — or let one stage end it
from the server: `~phraseLib.phrase` now takes `doneAction:`, and a stage set to
`sc_lib.done.freeGroup` takes the whole chain with it when its phrase finishes. The default is
unchanged at 2, so no existing def is affected. **New: `sc_lib.done`**, mirroring SuperCollider's
`Done` class by name so a cue and a SynthDef read alike, and throwing on an unknown name — nil is
the one wrong answer that stays quiet, since `doneAction = nil` drops the argument and leaves the
chain running. Not 7 and not 13, despite the plan doc originally saying 7:
7 is `freeSelfToHead` (only the nodes *before* it) and 13 is `freeAllInGroup` (frees the siblings,
leaves the group behind, so every chain would leak a group and a bus slot). Measured in
`tests/sc/test_chain.scd`, which also confirms scsynth sends `/n_end` for every child of a freed
group **and for the group node itself** — the whole client-side design rests on that.

**New SynthDef contract, both directions.** `~synthOutputWrapper` takes a fourth offer key,
`link: ( sig:, chans:, to: )` — one direct write to a private bus, with **no gain slot and no
`~renders` entry**, because a link is plumbing rather than a rendering and a level between two
halves of one instrument is not something a cue should be able to set. `chans:` is required (there
is no `~sends` entry behind a chain bus to read a width from) and `adaptWidth` applies as usual, so
a mono stage fills the pool width and a mismatched one throws while the def compiles. On the read
side, `~synthInputWrapper`'s `from:` now accepts a **number** as well as a `~sends` name: a private
bus, needing `chans:` and taking no `inAmpBuf` gain.

**Both ends default to bus -1, "not connected", and read/write as silence.** Bus 0 is hardware
output 0, so the alternative was a stage auditioned on its own arriving at a speaker unplaced and
ungained, or reading the main outs back into itself. `~serverFramework.linkWrite`/`linkRead` clamp
the index and mute the signal, which costs one comparison and one multiply and cannot be done as a
build-time branch because the bus is a control. Setting either control back to -1 disconnects a
running stage.

**New: the chain-bus pool.** `~serverFramework.packChainBusPool(sends, width, count, server)` in
the boot script, after `packSends`, derives `base` above everything `~sends` claimed and throws if
the pool would run past `numAudioBusChannels`. The three numbers ride to the app as
`/sc/chainBusPool` alongside `/sc/reset` **and are re-sent in the `/getBuffers` responder**, the
same handshake the envelope-buffer map uses — the server is started by hand, so an app that
launched *after* it would otherwise never hear them and every `sc_lib.chain` would silently refuse.
`~chainBusPool` is therefore a declared `\optional` row in `~serverFramework.requirements`.
**`/sc/groups` now rides the same handshake**, having had the identical bug since it was added: an
app that started second got `sc:groupID(name) == -1` for everything, so every `group:` a cue named
resolved silently to the voice group instead. Both are now also stripped from the bundle handed to
a cue's `update()` — `/sc/groups` was reaching it, firing a spurious `"osc"` tick on every server
boot. `SuperColliderManager` does the rest client-side —
`bus = base + slot * width`, no server allocation, ownership tracked exactly as the envelope-buffer
pool tracks `(node, arg) → slot`. New FFI: `sc:poolChainBusFor(nodeID, name)`, `sc:chainBusWidth()`,
`sc:chainBusesInUse()`. A chain's buses are owned by its **group**, so `onNodeEnd` releases them
with no group-aware bookkeeping anywhere; `clearAllNodes` drops the claims but keeps the geometry,
which is still the boot script's truth after a voice-group clear.

**New def `synths/distortStage.scd`**, and `noiseSynth` gained a `link` offer so a chain has
something to start with. `distortStage` also offers an ordinary `render`, whose gain starts at 0
(the null buffer), so a MIDDLE stage costs nothing by offering one and which stage of a chain you
hear stays a cue's `mix{}` choice. Its `doneAction` is a **control**, not the constant 14: baking
the constant in would make every instance end its chain, so a three-stage chain would live only as
long as its shortest phrase and a fan-out would be killed by whichever leaf finished first. It
defaults to 2 (frees itself) and the cue sets 14 on the one stage whose ending should take the
chain with it. Measured that `EnvGen` reads a control-valued `doneAction` exactly as it reads a
literal (`tests/sc/test_chain.scd` §5).

**`test_cue_args.lua` now scans `chain` stages**, since a chain stage is a spawn like any other and
its `args` reach `/s_new` unchanged. Same literal-only limitation as `spawn`, and it bites harder
here — a stage list is exactly where you factor a repeated stage into a helper, and a stage arriving
from a function call has no table to read.

## 2026-08-14 — `PhraseLib`/`Param`/`sc_lib.phrase`: three renames, `Env` merged into `Param`

Implements `docs/phrase-param-design.md`, which supersedes `docs/macroParams-design.md`.

**Renamed, mechanically, both repos: `lib/SeqLib.scd` → `lib/PhraseLib.scd`, `~seqLib` →
`~phraseLib`, `~seqLib.macroParams` → `~phraseLib.phrase`.** Same signature and behavior —
`makePhasorDriverAndParams`/`makePhasorDriver`/`makeXYParam` are untouched. Every reference
(boot scripts, `synths/*.scd`, `lib/ServerFramework.scd`'s requirements table, `lib/SynthWatcher.scd`,
`lib/MouseTestLib.scd`, both `CLAUDE.md`s, `ARCHITECTURE.md`) moved in the same pass. The test
`test/SeqLib_macroParams_test.scd` → `test/PhraseLib_phrase_test.scd`.

**New: `Param` in `lua-lib/lib/sc.lua`, replacing `Env` entirely.** `Env` predated the
offset/scale system and only described an x/y breakpoint pair; `Param` folds offset/scale/interp
in too, so a phrase param's whole state — constant, plain offset/scale, or an envelope — is one
object instead of an envelope plus separately hand-written `_offset`/`_scale` keys. `M.env`/
`M.is_env` are removed; every call site is now `M.param`/`M.is_param`. Four constructor shapes:
a bare number (a constant, `scale = 0`), a plain `{offset=, scale=, interp=}` table, an envelope
(`{x=,y=}`, `{time=,val=}`, or a list of `{phase,value}` pairs — offset/scale default to 0/1
unless given alongside x/y, for a modulation-depth-around-a-base shape), or an existing `Param`
(passthrough). `Param:expand(base)` always returns `_offset`/`_scale` (and `_interp` if given),
plus `_timeBuf`/`_valBuf` only when an envelope is present — **unconditionally**, unlike the old
buffer-only `Env:expand`, so **re-sending a Param via `set_persistent` now always emits an
`/n_set` for its offset/scale, even when only the envelope's shape changed** (only the buffer
pointers are skipped on a repeat update, per the existing pooling rule). Deliberate, and not a
perf concern: a handful of lagged floats on a control bundle that is going out that tick anyway,
re-arriving unchanged is a no-op sonically, and it is what makes a Param the single source of
truth for a param's whole state instead of an envelope plus a separately-tracked offset/scale that
could silently disagree. `resample`/`reverse` moved onto `Param` and now `error()` — not a silent
no-op — when called on a Param with no envelope.

**New: `sc_lib.phrase(cfg)`**, mirroring `~phraseLib.phrase(cfg)`'s shape: `dur` (or `durName` for
a def like `granubuf` whose macro clock isn't called `dur`) plus `loop`/`trig`/`start`/`end` and a
`params = { name = sc_lib.param(...), ... }` table, all expanded into one flat control map. Makes
the shared clock structural instead of one more sibling key in a flat `args` table.

**New: array-part splicing in `M.resolve_args`.** A `sc_lib.phrase(...)` result combines with
plain scalar/buffer args by sitting in the ARRAY part of `args`: `args = { sc_lib.phrase{...},
outAmpBuf = ... }`. `resolve_args` flattens the array part (each sub-table's keys) together with
`args`'s own string-keyed part in one pass before its existing per-arg loop, warning once per key
(not per call — this runs at frame rate) rather than silently overwriting on a collision between
sources. No standalone `merge()` — a caller combining two arg-maps built programmatically just
hands `{ tableA, tableB }` to `args`.

Rewrote the four cue files that used the old convention: `proj/sc-dev/sc-1.lua`, `sc-2.lua`,
`sc-3.lua`, `noise-test.lua` now use `sc_lib.phrase`/`sc_lib.param`/array-part splicing instead of
hand-written `_offset`/`_scale` pairs and `sc_lib.env(...)`.

**Bug found and fixed while merging `Env` into `Param`: `M.describe`'s `sent` map was storing the
source object, not the expanded value.** `for arg_name in pairs(v:expand(k)) do sent[arg_name] = v
end` pointed every expanded key (`_offset`, `_scale`, `_timeBuf`, `_valBuf`) at the `Env`/`Param`
object itself rather than at that key's own value. This only ever *worked* for `Env`, and only by
accident: `describe` read `env.y` back out of the very object it had just stashed under
`base.."_valBuf"`, so the two mistakes cancelled for that one field. `Env` had no offset/scale, so
nothing ever exercised the same trick for those keys. The moment `Param` added them, `describe`
started printing the Lua table address in place of the number (`rate  env 2 pts, y 100..4000 *
table: 0x… + table: 0x…`) — caught by `test_sc_param.lua`, not by inspection. Fixed to store the
per-key expanded value (`for arg_name, val in pairs(v:expand(k)) do sent[arg_name] = val end`).

**`servers/tests/lua/test_sc_env.lua` → `test_sc_param.lua`**, rewritten for `Param`'s four
constructor shapes, `sc_lib.phrase`, and `resolve_args`'s array-part splicing + collision warning.
`test_cue_args.lua` (the static cue-args checker) gained `phrase_call_keys`, which digs into an
`sc_lib.phrase{...}` call sitting in the array part of `args` — otherwise invisible to it, since a
function call there isn't a plain sub-table — and treats a bare key assigned `sc_lib.param(...)`
directly (no `Env` suffix) the same as an `Env`-suffixed key, since `Param:expand` uses the key
as-is when there's nothing to strip. Known limitation, same shape as the file's existing "literal
tables only" caveat: it finds one `sc_lib.phrase{...}` per `args` block and reads its `params{}`
table structurally — a param built from a variable, or a second `phrase()` call spliced in
alongside it, is invisible to it the same way a non-literal `def`/`args` already is.

## 2026-08-14 — `lib.sc`: named groups and node ordering (`group`, `before`/`after`, `M.order`)

**New: `sc_lib.spawn`/`spawn_persistent` take `group` (a name from the boot script's `~groups`, or
a raw group ID) and `before`/`after` (a node ID or `spawn_persistent` key, placing the new synth
immediately before/after another node instead of into a group).** `before`/`after` override `group`
if both are given (warned, not an error). An unresolvable `before`/`after` target aborts the spawn
entirely — there is no safe fallback placement — while an unknown group *name* warns once and falls
back to the voice group, same shape as the existing `sc:voiceGroup()`-unavailable fallback.

**New: `sc_lib.order(output, id, { before=, after=, group=, tail= })`** repositions an
already-running node via `/n_order` — the spawn-time params only place a node at creation, this
moves one that is already playing, with no rebuild and no gap in sound.

**Breaking: `group_id` is renamed `group`, no dual-convention fallback** (no external call sites;
the project is pre-release). `group` accepts everything `group_id` did (a raw group ID) plus a
name, resolved through the new `sc:groupID(name)`.

**Plumbing this needed, both repos:** the boot script (`proj/sc-dev/start_sc_server.scd`) now sends
an `/sc/groups` bundle (every `~groups` name -> ID pair) alongside the existing `/sc/reset`, kept
separate from `/sc/reset`'s clearable-groups list on purpose — most named groups (`fx`, `decode`,
`master`) hold persistent nodes that `reset()` must never empty. `SuperColliderManager` gained
`m_groupIDs` / `setGroupIDs()` / `groupID(name)`, exposed to Lua as `sc:groupID(name)`. No
`lib/ServerFramework.scd` change was needed — `~groupIDs` already existed from `buildGroups`, the
boot script just broadcasts it now.

Tests: `servers/tests/lua/test_sc_env.lua` covers group resolution (known/unknown name, numeric
passthrough), `before`/`after` (including the abort-on-unresolvable-target path, and `before`/`after`
winning over `group`), and `M.order`'s four target shapes.

## 2026-08-14 — `~scopeBus`/`~meterBus`: monitor a named bus from the REPL

**New: `~scopeBus.(\name)` and `~meterBus.(\name)`** in `lib/ServerFramework.scd`, resolving any
`~sends` destination through the existing `~sendNamed` guard rather than taking a bus number --
`~scopeBus.(\reverb)` opens a waveform scope, `~meterBus.(\reverb)` opens per-channel peak/RMS
bars, both at the bus's full width by default (an optional second arg narrows it), which is what
makes a panned array's per-speaker channels visible rather than just the first two.

`~scopeBus` is a thin wrapper on stock `Stethoscope`, whose own tap synth already targets
`RootNode(server) \addToTail` — placed after every group regardless of clientID, so the node-order
trap documented elsewhere in this file (a meter added with `Synth.tail(nil, ...)` landing before
the voices) does not apply. `~meterBus` needed its own small window: `m.meter` (`ServerMeter.sc`)
only watches the fixed hardware in/out bus ranges, so an internal `~sends` bus like `\reverb` or
`\ambi` is invisible to it — `~meterBus` rebuilds the same `SendPeakRMS`/`LevelIndicator` idiom
parameterized by an arbitrary bus, placed the same `RootNode`-relative way. Both self-clean: closing
the window frees the synth (and, for the meter, its `OSCFunc`), so neither needs a registry.

## 2026-08-14 — `~seqLib.macroParams`, and the five-suffix param names are now snake_case

**New: `~seqLib.macroParams` in `lib/SeqLib.scd`.** One call replaces one
`makePhasorDriverAndParams` call plus N hand-typed 5-tuples — `TimeBuf`/`ValBuf`/`Interp` were
always `.kr(0)`/`.kr(0)`/`.kr(1)` in every existing def, never configured differently, so restating
them per param per file was pure boilerplate. `synths/{lpMoog,noiseSynth,granubuf,sineSlider}.scd`
are migrated to it — every def in `synths/` using the SeqLib phrase-param pattern now goes through
it; `bufPlayer`, `reverb` and `autoTune` use no phrase params and are unaffected either way.
`granubuf.scd` keeps everything past its param-unpacking block (`~renderSlot`, `amps:`, `placed`)
unchanged. `makePhasorDriverAndParams` itself is untouched, for the edge case the factory doesn't
cover. Design and rationale: `docs/macroParams-design.md`.

**Breaking: the five per-param controls are now snake_case, with no old-convention fallback.**
`freqOffset`/`freqScale`/`freqTimeBuf`/`freqValBuf`/`freqInterp` are now `freq_offset`/`freq_scale`/
`freq_timeBuf`/`freq_valBuf`/`freq_interp` — the underscore makes the split between the param name
and which of the five fixed slots this is unambiguous, without needing to know the param name's own
spelling rules. Every phrase-param def in the manifest uses this convention now, so
`lua-lib/lib/sc.lua`'s `FAMILY_SUFFIXES`/`phrase_params`/`Env:expand` hardcode it directly, same
shape as before this change, just with the new suffix strings — no dual-convention detection, no
`def`-aware lookup. (An intermediate version of this change carried both conventions
simultaneously via a per-def manifest lookup; dropped once every phrase-param def was migrated, on
the reasoning that a second convention with nothing left to serve is pure cost.)

Lua call sites renamed in lockstep: `proj/sc-dev/sc-1.lua` (`sineSlider`), `sc-2.lua`, `sc-3.lua`
(`granubuf`), `noise-test.lua` (`noiseSynth`). `lpMoog` has no live Lua call site yet (not in
`proj/sc-dev/synth_controls.lua`, not loaded on the dev server). `servers/tests/lua/test_sc_env.lua`
and `test_cue_args.lua` (the static cue-args checker, which necessarily duplicates `sc.lua`'s
suffix logic since it runs without the engine globals `lib.sc` needs) both updated to match.

New test: `test/SeqLib_macroParams_test.scd` — headless, boots no server (`SynthDef.add` populates
`SynthDescLib` in-language), asserts the generated control names and that a param name colliding
with a real Event method (`stop`) throws at build time.

`proj/sc-dev/synth_controls.lua` is stale until the dev server reboots or `~reloadSynths.();
~writeControls.();` runs — `test_cue_args.lua` fails against the old manifest in the meantime,
same as the 2026-08-13 `auxAmpBuf` rename hit on its first run.

## 2026-08-14 — `dry`/`src` are now `aux`/`render`

**Breaking: the `~synthOutputWrapper` offer keys `dry:` and `src:` are renamed `aux:` and
`render:`.** Pure rename, no behavior change. `aux` names what it does — it feeds the
`auxBus: true` destinations from the previous rename, rather than reading as a generic audio
term. `render` pairs with the `placed` key it sits beside (pending vs. done placement) and with
the `~renders` block that consumes it, rather than a generic "source."

Every reference renamed in lockstep: `~/Documents/SuperCollider/lib/ServerFramework.scd` (the
`dryTap` key `~renderSlot` returns is now `auxTap`; every "dry tap" in a comment or error string
became "aux tap"), `synths/{bufPlayer,noiseSynth,lpMoog,reverb,granubuf,sineSlider}.scd`,
`~/Documents/SuperCollider/CLAUDE.md`, this project's `tests/sc/{test_renders,test_sends}.scd`
and `tests/sc/README.md`, plus `ARCHITECTURE.md`, `CLAUDE.md` and `docs/sc-routing-plan.md`. The
2026-08-13 entry below keeps its original `dry`/`src` examples as the record of that day's
decision.

## 2026-08-13 — `inputMatrix:` is now `auxBus:`

**Breaking: the `~sends` flag `inputMatrix: true` is renamed `auxBus: true`.** Pure rename, no
behavior change — `dry`-offering voices still feed every flagged destination automatically, at
their own gain slot, exclusive with being a `~renders` destination. `inputMatrix` read as "the
input side," which collides with the actual input mechanism (`~synthInputWrapper`'s `from:`) — the
flag is about a def's *output* dry tap, not anything it reads. `auxBus` says what it is: a
traditional aux-send bus every voice can reach for free.

Every reference renamed in lockstep: `~/Documents/SuperCollider/lib/ServerFramework.scd` (the
`fromMatrix` internal variable is now `fromAux`, and the boot-print's `"   matrix"` tag is now
`"   aux"` — the unrelated ambisonic/VBAP decode-matrix terminology elsewhere in that file is
untouched), `start_sc_server_example.scd`, `synths/reverb.scd`, `synths/noiseSynth.scd`, this
project's `proj/sc-dev/start_sc_server.scd`, the generated `sc_send_map.lua` (regenerates
identically on next boot), `sc_id_bus_defs.lua`, `tests/sc/{test_receives,test_sends,test_renders}.scd`
and `tests/sc/README.md`, plus `ARCHITECTURE.md`, `CLAUDE.md` and `docs/sc-routing-plan.md`.

## 2026-08-13 — The deferred fixes

Five items filed while the routing work landed, all done.

**Breaking: `auxAmpBuf` is now `outAmpBuf`.** `aux` named nothing once `inAmpBuf` existed beside it —
they are simply the output and input gain vectors. A clean rename rather than a deprecation shim,
because every consumer is in these two repos and `test_cue_args.lua` catches a miss. It did catch
one: the first run failed against a stale `synth_controls.lua`, which a re-boot regenerated.

**Breaking: azimuth is positive CLOCKWISE** — 90 is RIGHT — as in Spat, ICST and IEM. Almost nothing
had to change for it: speaker positions and source positions pass through the same library, so the
sense cancels and a source at azimuth A still lands on the speaker declared at azimuth A. The one
place it did *not* cancel was a real defect — `positionsOf` converted `xy`/`xyz` with `atan2(y, x)`,
counter-clockwise-positive, so the same physical array declared as `azim` and as `xy` came back
mirrored with nothing to say so. It negates now, axes unchanged. Four new assertions in
`tests/sc/test_pan_methods.scd` pin the two spellings together.

The Python toolkit is unchanged and still correct for the same cancellation reason; its plots are
mirrored with respect to the room, which is now said in `python/spatial/positions.py`. A `\panto`
decoder derives its own ring in ATK's sense and ignores your positions, so it mirrors on a
clockwise-ordered rig — use `\modeMatch` or `\projection`.

**`def_slots` is observed, not derived.** `routeRenders` records the slots each def actually fed as
it compiled, so `reverb` — which offers no `dry` tap — no longer claims the effect-send slots it
never feeds.

**`~bAuxBusMap` and `makeSendBusMap` are gone**; nothing read either.

**`~soloDecoder` takes its target bus by name** (`~soloDecoder.(\monDec, \mainOut)`) instead of
assuming the first `~hardware.out` entry, and warns when a narrow decode lands on a wide bus — 2
channels on an 8-speaker ring is a front pair, not a stereo image. `startDecoders` also checks a
decoder's array width against the bus it writes. Promoted to `tests/sc/test_solo_decoder.scd`.

## 2026-08-13 — Conformed to `docs/sc-routing-plan.md`

The routing work landed in stages, and several of those stages departed from the plan without
being asked about. They are now conformed to it — the plan is the spec, and where a stage note in
that document disagrees with its config block, the config is right.

**Breaking, throughout the boot script.**

```supercollider
~speakers = ( main: ( chans: 8, azim: [...] ) );              // chans:, was channels:
~sends    = [ ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),
              ( name: \ambi,             chans: { ~hoaChans.(3) } ) ];
~renders  = ( noiseSynth: [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ] );
~decoders = ( mainDec: ( from: \ambi, speakers: \main, to: \mainOut,
                         method: \modeMatch, group: \decode ) );
```

- **A `~sends` destination is a WIDTH and nothing else.** `chans:` is a number or a **function**
  resolved at pack time — the helpers a width derives from do not exist while the block is read.
  `speakers:` and `hoaOrder:` are gone from a destination; what a bus carries is decided by whoever
  writes and reads it, so nothing in `~sends` can disagree with anything elsewhere.
- **The render carries the geometry**: `speakers:` for the panning methods, `order:` for `\hoa`.
- **`~speakers` uses `chans:`**, not `channels:`. An old config gets a named migration error.
- **`~decoders` uses `from:` / `to:` / `method:`**, replacing `ambi:` / implicit output / `kind:`.
  A decoder now names the destination it writes rather than having it looked up.
- **Destinations are `\mainOut` / `\monOut`**, distinct from the `~speakers` names they serve.
- **The settings blocks are in the plan's order**: `~hardware`, `~speakers`, `~sends`, `~groups`,
  `~synthList`, `~nodes`, `~renders`, `~decoders`. `~groups` gained `\master`.
- **IDs are assigned**, not written: `~nodes`, `~hardware` and `~decoders` entries take an optional
  `id:` and get one in name order otherwise, exported either way.

An ambisonic bus's ORDER is now derived from its width by `~panLib.hoa.orderFromChans` — a width
that is not `(order+1)²` was never B-format. `~ambiFormat` and `~sendForSpeakers` are gone with the
keys they read; `~chansOf` and `~hoaChans` are new.

**Cue change:** `mix{ main = ... }` becomes `mix{ encoded = ... }`, since the render every voice
uses is now named `\encoded`. `noiseSynth` additionally carries `\mainFlat` and `\mainRound` — two
renderings to one bus, as a proof of concept that they get two gain slots and crossfade. No cue
uses those.

## 2026-08-13 — Spatialisation leaves the SynthDefs: `~renders`

**Breaking, in the boot script and in every SynthDef.** A def no longer names a speaker array, an
ambisonic format, a panning method or a bus. It offers a **source and where it is**; the new
`~renders` block says how that source is placed and onto which destination. The same def is now
VBAP'd across a house rig in one piece and encoded to B-format in another with no edit to it.

```supercollider
// before -- in noiseSynth.scd, a shared library file
~synthOutputWrapper.value((
    mono: sig,
    hoa:  ~panLib.hoa.encode(sig, panSig * (360 / ~panLib.chansOf(~speakerArray.(\main))),
                             ~ambiFormat.(\ambi))
));

// after -- in noiseSynth.scd
~synthOutputWrapper.value(( dry: sig, src: ( sig: sig, pos: panSig ) ));

// after -- in the boot script, per piece
~renders = ( noiseSynth: [ ( name: \main, method: \hoa, to: \ambi ) ] );
```

This reverses the previous rule that *"a SynthDef names its own speaker array"*, which was an
inference that accumulated authority rather than a decision.

**Offer keys are `dry` / `src` / `placed`, and nothing else.**

- `dry` — the unplaced source. Goes to every `auxBus: true` destination, at that
  destination's own gain slot. One channel or an array (`sineSlider` offers its real pair, so
  FreeVerb2 still gets the two oscillators decorrelated). A def **opts out of the effect sends by
  not offering one** — which is how `reverb` avoids feeding the bus it reads.
- `src` — `( sig:, pos: )`, or an **array** of those for a source made of sub-sources at their own
  positions. Each is placed and the results summed; every method is linear, so that is just
  addition.
- `placed` — `( <renderName>: signal )` for a def that did the placing itself. `granubuf` is the
  only one: it applies gains per grain *inside* the granulator, and asks the config what it needs
  through the new `~renderSlot.()` (width, gains, and the right dry tap for the method).

**Positions are DEGREES now, everywhere** — 0 ahead, the same convention `~speakers` is written in.
They have to be method-independent once the config picks the method: a channel-index position would
silently change meaning the moment a piece re-routed an instrument. `\linear` and `\ring` convert
internally. Defaults moved with it: `panOffset` 0.5 → 0, and `sineSlider`'s `\width` 1.0 → 45
(one speaker apart on an even 8-channel ring, which is what 1.0 meant there). No cue in `proj/`
sent a pan value, so nothing needed migrating.

**Gains fold in ahead of the panner**, which the old shape could not do — a def handed over an
already-placed array, so its level could only ever multiply afterwards. One multiply per
sub-source instead of one per output channel: 1 rather than 16 on an order-3 encode. Asserted
structurally in `tests/sc/test_renders.scd` §4.

**`~sends` says what a bus CARRIES, in one key**, replacing `accepts:`:

```supercollider
( name: \main,   bus: 0,   speakers: \main )              // feeds; width from the array
( name: \reverb, bus: 100, chans: 2, auxBus: true )  // every voice's dry tap
( name: \ambi,             hoaOrder: 3 )                  // B-format; width derived
```

`auxBus: true` is declared once on the bus rather than listed per synth, so adding a rig-wide
effect send is one line and no SynthDef edit.

**`mix{}` is unchanged for cues, but it addresses SLOTS, not sends.** A slot is an `auxBus`
destination or a *rendering* name; a destination receiving only placed signals (`\main`, `\ambi`)
has no slot of its own, because the renderings writing to it each have one. `mix{ main = 1.0,
reverb = 0.5 }` still works — `main` is now the rendering's name. `sc_send_map.lua` exports
`slot_map` / `total_slots` (was `send_map` / `total_sends`) plus `def_slots`, and
`sc_id_bus_defs.lua` follows; the `mix()` signature did not change.

**No more B-format truncation on write.** A lower-order consumer reads the **first 4 channels of
the order-3 bus** instead of receiving a truncated copy on its own destination. Encoding is linear
and buses sum, so those channels already are the whole scene at first order — no second write per
voice, no second bus, no gain slot. What it costs is per-voice wetness, making such an effect an
insert rather than a send; one that genuinely needs per-voice wetness gets its own destination and
its own `~renders` entry encoding at that order.

Other signature changes: `packSends(sends, speakers)` and `validateSends(server, sends)` (it no
longer needs `~speakers` — `packSends` resolves the array), `validateReaders(sends, decoders,
synthList)`, `writeSendMap(..., renders)`, new `validateRenders(renders, sends, synthList)`,
`~sendFor` → `~sendForSpeakers` (it only ever meant speaker feeds), and `startPersistentSynth`
takes an optional `target` group. `routeOutput` is gone, replaced by `routeRenders`. The `reverb`
SynthDef lost its `out` argument.

Fixed on the way: `~switchDecoder` called `~sendFor.(cfg[\ambi])` with a destination *name* against
a function that matched on `accepts`, so it could only ever have thrown — an untested path, since
it needs a `matrixFile` bank the shipped config does not have.

### The pull side (stage 2)

A def names the bus it **reads**, the same way it no longer names the bus it writes:

```supercollider
var sig = ~synthInputWrapper.value(( from: [\reverb] ));   // reverb.scd
```

The bus becomes an `in` control defaulting to that destination, so a boot script or a cue can still
point an instance somewhere else or move it while it runs; the **width** bakes in, because `In.ar`'s
numChannels must be a build-time literal while its bus may be a UGen (measured). `chans:` or
`order:` read a **prefix** — `order: 1` off the order-3 bus reads channels 0..3, which is how a
lower-order effect works with no second encoder and is why nothing truncates on write.

**Input gains default to 1.** `inAmpBuf` keeps the same shape as `auxAmpBuf`, but its default bufnum
is a new all-ones buffer rather than the zeroed null buffer at bufnum 0. Zero is the right default
for a *sender* — a voice that never said where to go should go nowhere — and exactly wrong for a
*reader*: gating a send is the sender's job, and an fx should hear what it is pointed at. Without
this the reverb, which is a persistent node the boot script starts rather than something a cue
spawns, was silent with no error.

**`reader:` is gone from `~sends`,** with nothing replacing it in config. `routeInput` records which
destinations it read as each def compiles, so `validateReaders` moved after `~reloadSynths` and
observes the defs instead of trusting an annotation that could drift. `~reloadSynths` clears that
record only on a full reload, never a partial one.

New: `~serverFramework.routeInput` / `readWidth` / `allocOnesBuffer`, `~synthInputWrapper`, and
`tests/sc/test_receives.scd`. The `reverb` SynthDef no longer takes a bus argument of any kind.

### Execution order and the converter patch (stages 3–4)

```supercollider
~groups   = [ \source -> 1500, \fx, \decode, \hwOut ];
~nodes    = ( reverb: ( group: \fx, id: 2000, out: ( verbOut: 1.0 ) ) );
~hardware = ( out: [ ( from: \main, startCh: 0, id: 2100 ) ] );
```

**`~groups` is execution order as config** — an ordered list, `\name -> id` pinning where the app
has to agree (`\source` is the group it clears). It routes nothing; it decides only what runs
before what. Groups are children of group 1 for now, because `ensureVoiceGroup` still asserts
`/g_new 1500 0 1`; that moves at stage 6.

**`~nodes` replaces `~id_bus_defs`** and says which group each persistent synth runs in, plus its
gain vectors. `id:` is still accepted and assigned in name order when absent.

**Fixes a defect the stage-1 entry above introduced.** Routing every write through `routeRenders`
meant each was scaled by `auxAmpBuf` — and a persistent node is not spawned by a cue, so nothing
ever set it. Bufnum 0 is the zeroed null buffer, so **the reverb's return was silent**. Measured at
0.0 against a meter reading 0.6 for a known signal, then 3.46 once `~nodes` gave it
`out: ( verbOut: 1.0 )`. `packNodes` now warns for any node with renderings and no `out`.

**`~hardware` is the converter patch, and the only place hardware channel numbers appear.** `\main`
moved off bus 0 to a private bus; a generated wrapper carries it to channels 0..7. Nothing else
writes to an output channel, so every stream has one place to be gained, muted, metered or
recorded. Wrappers use a fixed form — literal bus, literal width, **no gains buffer**, since an
unset buffer would silence the whole rig with no error — plus a lagged `gain` and an instant
`mute`. Moving the rig to different converter channels is now one number.

**`~hardware.in` is the way in** (stage 5): a wrapper reads hardware input channels into a private
destination, in a `\hwIn` group that runs first. Hardware inputs are **not** buses 0.. — they sit at
`NumOutputBuses + channel`, and reading `In.ar(0, 2)` for the first two inputs gets the first two
*outputs*, which on a working rig is a feedback path rather than silence. The wrapper owns that
arithmetic so nothing else has to.

`~soloDecoder` means "the destination the first wrapper reads" rather than "outs 0..", via the new
`~hardwareOutBus`; pointing a decoder at bus 0 would now write underneath the wrapper.

### The C++ boundary (stage 6)

**Breaking, in `config.json`: `osc.voice_group` is gone.** The SC boot script assigns that ID
(`~groups` pins `\source`) and sends the clearable list with `/sc/reset`, so the app corrects itself
rather than mirroring a number that had to match. `ConfigLoader` still reads the key as the value
used before that message arrives, and as an override for a server booted without a boot script.

Three changes, all of which *reduce* what C++ knows about the node tree:

- **`/g_deepFree` instead of `/g_freeAll`.** `freeAll` on a parent deletes its sub-groups; `deepFree`
  frees synths recursively and leaves groups standing — the difference between emptying a room and
  demolishing it. `tests/sc/test_group_clear.scd` asserts both directions.
- **A list of clearable groups**, not one, so a piece can have more than one spawnable region.
  Declared by `~spawnGroups` in the boot script.
- **`ensureVoiceGroup` removed.** It sent `/g_new 1500 0 1` — the only place C++ asserted anything
  about topology, and it asserted something `~groups` now decides. A missing group is reported and
  never repaired.

After this, C++'s entire knowledge of the node tree is "a list of IDs to empty on reset".

Not done, deliberately: **azimuth sign is still IRCAM Spat's** (positive counter-clockwise) and
should become positive *clockwise*. Recorded in `docs/sc-routing-plan.md` under "Deferred".

## 2026-08-12 — Ambisonic buses are `~sends` destinations; the library contract is declared

**Breaking, in the boot script.** `~ambi` is gone. An ambisonic bus is a `~sends` destination
declaring `hoaOrder:`, and its `chans` is **derived** — `(order+1)²` — so the width and the
harmonic count cannot disagree.

```supercollider
// before
~ambi     = ( ambiMain: ( order: 3 ) );
~sends    = [ ..., ( name: \ambi, accepts: \ambiMain, chans: 16 ) ];
~decoders = ( mainDec: ( ambi: \ambiMain, speakers: \main, ... ) );

// after
~sends    = [ ..., ( name: \ambi, accepts: \hoa, hoaOrder: 3 ) ];   // chans derived
~decoders = ( mainDec: ( ambi: \ambi, speakers: \main, ... ) );      // names the destination
```

Why: order fully determines an ambisonic format — any order-3 ACN/N3D signal is interchangeable
with any other — so a second set of names discriminated nothing. `~speakers` is the opposite case
and stays: `house` and `subs` can be the same width and utterly different things, so there the
name carries what the width cannot.

Signatures that lost their `ambi` argument: `validateSends`, `writeVenue`,
`~panLib.hoa.decodeMatrix`, `~panLib.hoa.buildDecoders`. Read an order through
`~panLib.hoa.orderOf` (new) or `nHarm`, never `cfg[\hoaOrder]` directly. `~ambiFormat.(\name)`
resolves a destination and asserts it is ambisonic.

**A `hoa:` offer truncates to a lower-order destination**, and only downward. ACN is order-nested,
so the first 4 channels of an order-3 signal *are* the order-1 signal — measured against spaudiopy
at exactly 0.0 difference. One encode therefore feeds a first-order effect send with no second
encoder, at 16 convolutions rather than 256 for a convolution reverb. Offering narrower throws.

**All four defs now encode**, offering `hoa:` and reaching the speakers through `~decoders`, with
the direct `~panLib.linear(...)` version kept commented out beside each. Offer one or the other,
never both — `main:` and a decoded `hoa:` land on the same speakers, so a def offering both is
heard twice. **Cue values are unchanged**: each def converts channel-index to degrees itself
(`* (360 / chansOf(main))`) rather than reinterpreting the number. `granubuf`'s fx tap moved from
`sig.sum` to `sig[0]` (W), because W's gain is 1.0 in every direction while the harmonic sum is
direction-dependent — both measured, `tests/sc/probe_hoa_w.scd`.

**New: `~soloDecoder.(\name)`** — hear one decoder on outs 0.., muting the rest, for A/B-ing
several renders of one bus. Points the soloed decoder at bus 0 *and* mutes the others in one call,
because doing only the first sums two decodes into the same outs. No rebuild, unlike
`~switchDecoder`. `proj/sc-dev` now ships a `monitorDec` stereo downmix alongside the 8-channel
`mainDec`.

**Lua-facing:** `sc_send_map.lua`'s `sends` entries now carry `hoaOrder`, and the ambisonic
destination's `accepts` reads `"hoa"` rather than a format name. Both are generated every boot;
nothing branches on `accepts` today.

### Also: the library/project contract is declared rather than documented

`~serverFramework.requirements` lists every global `lib/` reads, what each is for, and whether it
is `\required` / `\default` / `\optional` / `\written`. `~bootServer` checks it **before**
`waitForBoot`, so a missing setting costs no server start and every one is reported at once.
`tools/audit_globals.py` cross-checks the table against a text scan of `lib/` and fails in either
direction, including if the table is renamed out from under it.

New guards: `~speakerArray.(\name)` and `~ambiFormat.(\name)` throw with the known names instead
of returning nil (adopted in all four panning defs — no def indexes `~speakers` directly any
more), and `validateReaders` warns when nothing reads a `~sends` destination. `~sends` entries may
declare `reader: \someDef` to name the SynthDef doing `In.ar` on that bus; a destination accepting
a `~speakers` array is read by the hardware, and an ambisonic one by whichever `~decoders` entry
names it. `\delay`, `\aux1` and `\aux2` currently have no reader, and now say so at boot.

Rationale and the measurements behind it: `docs/sc-library-contract-plan.md`.

---

## 2026-08-12 — Spat naming for speaker positions, and an 8-channel test rig

**Breaking, in the boot script's `~speakers`.** Two renames and one deletion, in both the
boot script and the Python side. Old spellings do not silently keep working — `nChans` and
`directions` each throw with the replacement named.

```supercollider
// before
main:  ( nChans: 8, dim: 2, directions: [0, 45, 90, 135, 180, 225, 270, 315] )

// after
main:  ( channels: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] )
subs:  ( channels: 2, ad:  [-90, 3.5, 90, 3.5] )                    // with distance
dome:  ( channels: 4, aed: [0, 30, 2,  90, 30, 2,  180, 30, 2,  270, 30, 2] )
room:  ( channels: 2, xy:  [1, 0,  0, 1] )                          // cartesian
```

- `nChans` → **`channels`**.
- `directions` → one of **`azim` / `ad` / `aed` / `xy` / `xyz`**, IRCAM Spat's names, flat and
  interleaved, angles in degrees and distances in metres. Cartesian is x front, y left, z up,
  so 90° is the left speaker in either spelling.
- **`dim` is gone.** Everything is 3D: elevation and z are zero unless set. VBAP still needs a
  ring-vs-dome distinction, but it is now *derived* (`~panLib.dimOf`, 2 when every elevation is
  zero) rather than declared, so it cannot contradict the positions beside it.

`~panLib.positionsOf(cfg, name)` returns `[azimuth, elevation, distance]` triples whichever key
was used, so no consumer branches on the spelling. Distance is carried but unused: a decoder
places by direction, and the radial half of the panning law is the `radius:` on the `~decoders`
entry. Generated matrix files use the same keys — a ring writes `azim`, a dome `aed`.

**Azimuth may be signed or unsigned.** `-135` and `225` are the same speaker and the two can be
mixed within one array; nothing normalises, because angles go through `degrad` into sin/cos.
Measured on both sides — the decoder matrices differ by 1.1e-16, and ATK and `VBAPSpeakerArray`
agree. `xy`/`xyz` return azimuths in ±180 (`atan2`), so compare modulo 360 rather than expecting
a branch.

**`channels` and the positions must agree.** A mismatch throws in either direction, naming both
counts, rather than truncating or padding. Omitting `channels` is fine — the position count is
the channel count. `~bootServer` runs `positionsOf` over every array via `buildSpeakerBuffers`,
so a mismatch fails the *boot*, not a later silence on a channel that never sounds.

### The shipped config is now an 8-channel ring

`~speakers.main` was a bare stereo width with the interesting arrays commented out, which meant
nothing in the ambisonic path could actually be run. It is now the test rig:

```supercollider
~nOuts   = 8;
~speakers = ( main: ( channels: ~nOuts, azim: [0, 45, 90, 135, 180, 225, 270, 315] ) );
~ambi     = ( ambiMain: ( order: 3 ) );
~decoders = ( mainDec: ( ambi: \ambiMain, speakers: \main, kind: \modeMatch, id: 2010 ) );
```

`~ambi` and `~decoders` had shipped empty because two speakers cannot resolve azimuth from
B-format; eight can, so they are populated and a 16-channel `\ambi` destination is added to
`~sends`. `\modeMatch` rather than a `matrixFile` so the boot depends on no generated file —
the comment beside it shows how to design an AllRAD bank and switch to it.

**`m.options.numOutputBusChannels = ~nOuts` is now set**, which it never was. It defaulted to
2, so `~sends` putting `\main` at bus 0 meant anything past the second channel was writing to
a private bus — silence rather than an error.

**The device does not need 8 outputs.** scsynth boots whatever it is asked for — measured at 2,
8 and 64 on a 2-channel built-in output, all of which start cleanly — and simply allocates
buses the hardware never reads. So an 8-channel piece is workable at a stereo desk, which is
the point. What was missing is any indication of it, so `~serverFramework.checkOutputChannels`
now runs at boot:

```
WARNING:   AUDIO OUT: 8 channels requested, but "MacBook Pro Speakers" has 2.
Channels 2..7 exist as buses and reach no speaker. Fine for working; pick a wider
device to hear them all.
```

It warns rather than throwing, because the config is not wrong — only partly audible. sclang
cannot ask for a device's channel count (`ServerOptions` lists names only), so this shells out
to `system_profiler` on macOS, ~0.2 s, wrapped so any failure degrades to printing the
requested width. `validateSends` already covers the *config* half: a `~speakers` destination
running past `numOutputBusChannels` still throws.

Back to stereo is `~nOuts = 2` plus a two-entry `azim` (or no positions at all).

### `~venueDir` is now declared, and the globals are inventoried

`~venueDir` was read by `lib/` and set by no boot script — it had a fallback so nothing broke,
but it was invisible in the SETTINGS block, which is the one place the project is meant to be
described. Both boot scripts now declare it.

That came out of an audit, kept as `~/Documents/SuperCollider/docs/globals-inventory.md` and
regenerated by `tools/audit_globals.py` (no SuperCollider needed, ~0.1 s; exits non-zero if
`lib/` reads a global no boot script sets). Headline numbers: `lib/` requires **14** globals,
`synths/` require **4** (`~speakers`, plus `~panLib`/`~seqLib`/`~synthOutputWrapper` from
`lib/`), and **`~nOuts` is project-local** — nothing outside the boot script reads it, so it is
free to rename.

The audit is scripted rather than eyeballed because the obvious version is wrong: a `~name`
inside a **string** is not a reference, and `ServerFramework.scd`'s help banner contains
`"does the device have ~nOuts outs?"`, which made `~nOuts` look like a library dependency in
the first pass. The scan strips comments *and* double-quoted strings.

Open, deliberately not decided: whether `~speakers[\name]` should go through an accessor like
`~sendNamed`/`~sendFor` (a misspelled array currently reports "no speaker config passed" and
then suggests what you meant), and whether def load order should be enforced rather than
assumed. Both are written up at the end of the inventory.

---

## 2026-08-11 — audition a bank of decoders in the room

Follow-on to the entry below, closing the two things that made that workflow awkward: it needed
SuperCollider booted before you could design anything, and comparing decoders meant editing
`~decoders` and reloading for each one.

### Designing needs no SC run

```bash
uv run python design_decoder.py --from-scd proj/sc-dev/start_sc_server.scd \
    --array house --order 3 --bank
```

`--from-scd` reads the `~speakers` block straight out of the boot script. `venue.json` is still
written on every boot; nothing has to wait for it now.

It is a tokenizer, not a regular expression, for a measured reason: the shipped block has
`house`, `subs` and `front` commented out in leading-comma style, and a pattern match returns all
three as live arrays. Designing a decoder for a rig that does not exist, silently, is worse than
not parsing — so `//` comments are stripped first. `nChans: ~nOuts` is skipped with a printed
reason and costs nothing, since an array with no `directions` has no geometry to design against.
`/* */` block comments are not handled.

### A bank, switched live

`--bank` writes every candidate into one file with the comparison table in its header. A
`~decoders` entry names the file and a key; naming a bank *without* a key errors with the list.

```supercollider
houseDec: ( ambi: \ambiMain, speakers: \house,
            matrixFile: "house_bank.scd", matrixKey: \allrad, id: 2010 )

~switchDecoder.(\houseDec, \epad);   // live, music playing
```

`~switchDecoder` rebuilds that one decoder's def and respawns its node at the same fixed ID,
fading the old one first — a **~50ms dip, not a click**. It re-reads the file each time, so a
bank regenerated in Python is picked up with no reboot. The dip exists because the matrix bakes
into the SynthDef when it compiles (as the VBAP buffer does) and a node already playing keeps the
graph it started with.

A gapless version was probed and deliberately not built: coefficients in a buffer with the bank
index as an offset measures **bit-exact** against `HoaDecodeMatrix.ar` (`max |diff| = 0.0` at
four azimuths), at 429 UGens against 126. It is written up in `docs/panning-plan.md` for the day
decoder position becomes a performance parameter rather than a choice.

Tests: `tests/sc/test_hoa_matrix.scd` grows to 36 assertions; `python/tests/` to 65.

---

## 2026-08-10 — decoders can be designed in Python

Nothing Lua-facing changed. This is boot-script and tooling behavior: a `~decoders` entry can now
take a **matrix designed outside SuperCollider**, and every boot writes one more generated file.

### `matrixFile:` instead of `kind:`

ATK builds only the decoders it ships constructors for. A new Python toolkit in the SuperCollider
repo (`~/Documents/SuperCollider/python/`, on [spaudiopy](https://spaudiopy.readthedocs.io))
designs them instead — most usefully **AllRAD**, the standard decoder for irregular and
horizontal-only arrays, which ATK has no equivalent for — and plots them so the choice is made by
looking rather than by reading a manual.

```supercollider
// ATK builds it, as before
ringDec: ( ambi: \ambiMain, speakers: \ring, kind: \modeMatch, id: 2010 )

// ...or load one designed in python/. Both keys together is an error, not a
// precedence rule.
ringDec: ( ambi: \ambiMain, speakers: \ring, matrixFile: "ringDec.scd", id: 2010 )
```

Measured on an 8-channel ring at order 3 — `rE` is energy concentration, higher is tighter
localisation: `allrad` 0.9152, `allrad2` 0.8868, `mad` 0.8571 (= ATK's `newModeMatch`), `epad`
0.8547, `sad` 0.8378 (= ATK's `newProjection`).

The workflow, in `python/README.md`:

```bash
brew install uv && cd ~/Documents/SuperCollider/python && uv sync
uv run python design_decoder.py --array ring --order 3 --compare      # look first
uv run python design_decoder.py --array ring --order 3 --method allrad
```

### `~writeVenue`, and a new generated file

`~bootServer` now also writes `venue/venue.json` — `~speakers`, `~ambi`, `~decoders` and `~sends`
as the running server sees them — beside the existing `synth_controls.lua` and `sc_send_map.lua`.
It goes in the SuperCollider repo's `venue/`, **not** `~projDir`, because nothing on the Lua side
reads it and `~projDir` is watched by the cue hot-reloader. Its only consumer is the Python
toolkit, which reads it and never writes back: geometry stays described in the boot script alone.

Matrices travel the other way as `.scd`, not JSON. sclang has no JSON writer (it does have a
reader, `parseJSONFile`), while a `.scd` Event literal is evaluated natively by `.load` — so
importing a matrix depends on no parser and yields real Floats rather than Strings.

### Conventions were measured, not assumed

ATK and spaudiopy both claim ACN/N3D real spherical harmonics and differ by exactly one scalar:
spaudiopy returns the orthonormal mathematical SH (`Y_00 = 1/(2√π)`), ATK normalises so a unit
plane wave gives `W = 1`. Factor `2√π`, no sign flips and no permutation, verified elementwise
against matrices ATK wrote itself — agreement to 1.8e-15 through order 3. `uv run python
compare_atk.py fixtures/*.json` re-checks it after an atk-sc3 update; don't re-derive it by
reasoning.

Also corrected a claim in `docs/panning-plan.md`: the harmonics that vanish on the horizontal
plane are those with `l − |m|` **odd** (6 of 16 at order 3), not all the non-sectoral ones. ACN 6,
11 and 13 carry real signal there, and ATK's `dim: 2` decoders discard them deliberately.

New tests: `tests/sc/test_hoa_matrix.scd` (28 assertions, end to end through scsynth) and
`python/tests/` (46, run with `uv run pytest`).

---

## 2026-08-10 — sends have types, and ambisonics arrives

### A SynthDef now says what it produced, and what it produced it *for*

`~synthOutputWrapper` used to take a bare signal and write it to every bus in `~sendIDs`, spaced
by 2. It now takes an **offer Event**, and each destination in the new `~sends` takes the offer
matching what it `accepts`:

```supercollider
// before -- one signal, sprayed at five buses
sig = ~panLib.linear(sig, panSig, ~speakers[\main]);
~synthOutputWrapper.value(sig);

// after -- what it is, and what it is for
~synthOutputWrapper.value((
    mono: sig,                                            // -> the fx sends
    main: ~panLib.linear(sig, panSig, ~speakers[\main])   // -> the main array
));
```

```supercollider
// start_sc_server.scd SETTINGS -- replaces ~sendIDs = [0, 100, 102, 104, 106]
~sends = [
    ( name: \main,   bus: 0,   accepts: \main,   chans: ~nOuts ), // hardware out
    ( name: \reverb, bus: 100, accepts: \stereo, chans: 2 ),      // anchors the private block
    ( name: \delay,            accepts: \mono,   chans: 2 ),      // -> 102
    ( name: \aux1,             accepts: \mono,   chans: 2 ),      // -> 104
    ( name: \aux2,             accepts: \mono,   chans: 2 )       // -> 106
];
```

`accepts` is `\mono` or `\stereo` — unrendered source taps, which is what an fx input wants — or the
**name of a `~speakers` array or `~ambi` bus**.

**`bus` is optional**, and one rule fills it in: a destination without one starts where the
previous one ended, at `previous bus + previous chans`. The list reads downward as the bus map, and
widening an array or inserting a send shifts everything after it instead of being arithmetic to
redo by hand. It stays deterministic — a pure function of the list, identical on every boot — so a
bus number still means something in a node tree or a `dumpOSC` trace.

An explicit `bus:` is an **anchor**: it sets that destination *and* re-bases everything after it,
which is how a group of destinations gets its own region. `\main` anchors at 0 because it is the
hardware output, `\reverb` at 100 to clear the hardware range. Anchor anything whose number matters
outside the boot script, since reordering renumbers what follows.

**`\stereo` prefers a def's real L/R pair and falls back to duplicating its mono tap**, so a mono
def needs no special case while a genuinely stereo one stops arriving as dual mono. `\reverb` now
accepts `\stereo` — `FreeVerb2` is a true stereo reverb, and `sineSlider`'s two detuned oscillators
reach it decorrelated instead of summed. A `\mono` destination takes only `\mono`: summing a pair
down would be a decision made silently, in the wrong place. The boot line names the tap taken when
it is not the one asked for, so the fallback is visible:

```
-> main, reverb, delay, aux1, aux2          <- sineSlider: real stereo pair
-> main, reverb(mono), delay, aux1, aux2    <- noiseSynth: duplicated mono tap
``` The array name *is* the type: `\main` and `\front` can both
be 2 channels wide and still not be interchangeable, because a signal panned for one room is not a
signal panned for another. An offer that no destination accepts (a typo, or an array with no
destination) and a width that disagrees with its destination both **throw while the def compiles**,
rather than producing a voice that is quietly inaudible or audible in the wrong place.

**`auxAmpBuf` indices are unchanged**, so no cue needs touching: `id_bus_defs.mix{ main = 1.0,
reverb = 0.5 }` still means what it meant.

**Audible change: fx sends are now taken pre-pan, in mono.** A hard-left voice used to reverb
hard-left-ish, because the reverb was fed the already-panned signal; now it is fed the source and
the stereo return sits wide for every voice. This is what lets a voice on *any* array — or an
ambisonic one — feed the same fx with no special case. `granubuf` has no pre-pan tap to give (it
applies pan gains per grain, inside the granulator), so it offers the sum of its placed channels,
which for `linearGains` reconstructs the source exactly.

Two bugs died with the old shape:

- `Out.ar(bus, sig)` writes `bus … bus+N-1`, so a voice on a 4-channel array wrote its reverb send
  over buses 100–103 while the delay read 102–103.
- Nothing noticed that a voice rendered for `~speakers[\house]` still landed on bus 0. Destinations
  carry their own bus now.

`~serverFramework.validateSends` checks the whole map at boot — overlapping bus ranges, a width
that disagrees with the array it claims to serve, a private destination inside the hardware range,
duplicate names — and prints the map it accepted. `chans` is declared rather than derived on
purpose: a derived number cannot be wrong, but it also cannot catch a mistake.

### `sc_id_bus_defs.lua` is generated, not typed

That file used to carry the send order under a comment saying "nothing checks it", which matters
because `auxAmpBuf` is indexed by **position** — a map one entry out of step turns a cue's reverb
level into its delay level, silently. The server now writes `proj/<name>/sc_send_map.lua` on every
boot (`~writeSendMap.()` to regenerate by hand), and `sc_id_bus_defs.lua` reads it while keeping
the same public API. Node IDs come along, including generated decoders. Cues are unaffected; the
fallback for a checkout that has never booted the server is still there.

### Ambisonics: `~panLib.hoa`, over the Ambisonic Toolkit

Encoding is per instrument, like every other panning method, in **degrees** with the same sense as
`vbap` — so a def moves between the two without rewriting cue values:

```supercollider
~synthOutputWrapper.value((
    mono:     sig,
    ambiMain: ~panLib.hoa.encode(sig, panSig, ~ambi[\ambiMain])
));
```

Decoding is not per instrument: it is venue infrastructure. `~ambi` names B-format buses by format
(`( ambiMain: ( order: 1 ) )`, width `(order+1)²`) and `~decoders` names the nodes that render them
to a `~speakers` array. `~bootServer` generates one SynthDef per decoder entry and starts it as a
persistent fixed-ID node at the tail of group 1 — after the voice group, which is what a decoder
requires. `kind: \panto` needs no geometry; `\modeMatch`, `\projection`, `\directions` and
`\diametric` reuse the same `directions` key VBAP already reads. Several decoders can read one
bus, several buses can exist at different orders, and `~decoders[\x][\def]` names a hand-written
def instead when a decoder needs something this shape cannot say.

**Both configs ship empty and the stereo boot is unchanged.** Deliberately: first order carries W,
X and Y, so **fewer than three speakers cannot resolve azimuth at all** — measured end to end, an
encoded voice swept 0/+90/−90° leaves a 2-speaker decode at an identical level either side while
the B-format bus behind it moves correctly. Use `linear` or `vbap` on a stereo pair.

ATK's two "kernels/matrices not installed" warnings are irrelevant here — they back the FOA
file-based decoders, while every HOA matrix used is computed in the language. What *is* required is
the quark class path: a bare `sclang` has no ATK at all, so `tests/sc/run.sh` now passes
`-l ~/Documents/SuperCollider/config.yaml` (override with `SCLANG_CONF`).

### Decoder settings, and the radial half of the panning law

Every ATK decoder parameter is reachable from a `~decoders` entry: `kind`, `beamShape`, `match`,
`orientation`, and now `radius` — the physical speaker distance, which inserts `HoaNFCtrl` ahead
of the decode matrix. ATK's own `HOA-2D-Decoding` guide does both halves; we were doing only the
angular one. Omit `radius` and no filters are added; at `AtkHoa.refRadius` it is exactly unity.

Also settled by that guide: **ATK has no 2D/circular-harmonic format**, and neither does
sc3-plugins' HOAUGens. "2D decoding" in ATK means full 3D harmonics rendered to a horizontal
array — which is what `~decoders` already does. On a ring the vertical harmonics are idle rather
than wrong (they encode to exactly zero at elevation 0), costing 9 of 16 channels at order 3.
Accepted; see `docs/panning-plan.md`.

### The test harness was hiding a skipped assertion

Worth more than the feature. **sclang discards a pending call frame when an exception is thrown and
caught deep inside one of its arguments** — so `~ok.(name, tryHelper.({ throws }).contains("x"))`
evaluates the condition, catches correctly, and then never calls `~ok`: nothing printed, nothing
failed, the suite just got shorter. It bites at two Event-dispatch frames deep and not at one, so
it stays hidden until a library grows a level. `test_pan_methods.scd` had been reporting 32
assertions with 33 written.

Fixed by sequencing rather than nesting (assign the try's result, then assert on it), and `~report`
now takes an expected assertion count — pass it in any file that asserts on thrown errors. Both
this and the `\%`-in-a-format-string trap (which silently eats one substitution and shifts every
argument after it) are recorded in `CLAUDE.md`.

New: `tests/sc/test_sends.scd` (21 assertions) and `tests/sc/test_hoa.scd` (25). Full suite: 141.

## 2026-08-09 — every synth pans, and the panner is chosen in one place

`~panLib` was one function, `makeLinearPan`, called by `granubuf` alone. `bufPlayer` and
`noiseSynth` are mono and went straight to `~synthOutputWrapper`, which means
`Out.ar(0, sig)` wrote **channel 0 only** — they were audible on the left and nowhere else.
`sineSlider` produced a hardcoded stereo pair with a `// this is stereo, not sure how to
deal with this, to do` comment. Nothing but `granubuf` could follow `~nOuts`, and there was
no notion of a speaker layout anywhere.

`lib/PanLib.scd` is now a namespace of independent methods, and **each SynthDef names the one
it wants, in its own file** — which panner suits an instrument is a musical decision, so one
voice can be VBAP'd across the room while another stays on a stereo line:

```supercollider
// noiseSynth.scd -- method AND speaker array, both chosen here
sig = ~panLib.linear(sig, panSig, ~speakers[\main]);
// ...or, for a real speaker layout, on its own array:
sig = ~panLib.vbap(sig, panSig, ~speakers[\house]);      // degrees

// granubuf.scd -- GAINS, not a panned signal: GranuBuf applies `amps:` per
// grain inside the granulator, where a panner on the output cannot reach
ampArray = ~panLib.linearGains(panSig, spk) * ampSig;

// sineSlider.scd -- two sub-sources, placed and summed
sig = ~panLib.widen([sigL, sigR], [panSig - halfWidth, panSig + halfWidth],
    { |s, p| ~panLib.linear(s, p, ~speakers[\main]) });
```

Two things stay explicit at every call site, because both vary per instrument: **the method**
and **the speaker array**. There is deliberately no project-wide pan wrapper and no single
output width — a piece can be VBAP'd over a 4-channel house ring while another plays a stereo
pair and a third feeds differently-ordered subs. What the boot script owns is the *venue*:

```supercollider
~speakers = (
    main:  ( nChans: ~nOuts ),
    house: ( nChans: 4, dim: 2, directions: [-135, -45, 45, 135] ),
    subs:  ( nChans: 2, dim: 2, directions: [-90, 90] )
);
```

`~bootServer` calls `~panLib.buildSpeakerBuffers`, which gives every config that declares
`directions` a VBAP `buffer` — before `~reloadSynths`, since bufnums and channel counts are
baked in when a def compiles. A config with no `directions` needs no geometry at all;
`linear` and `ring` only ever read `nChans`.

**Naming:** `xGains` returns the per-channel gain array, bare `x` applies it and returns the
signal. Every method has both (`linearGains`/`linear`, `ringGains`/`ring`,
`vbapGains`/`vbap`). Prefer the signal form: for `linear` the two are identical arithmetic,
and for the UGen-backed panners the gains form costs one extra `DC` UGen plus n multiplies,
because `ring`/`vbap` would otherwise let PanAz/VBAP do the multiply themselves. Reach for
`xGains` when the consumer genuinely needs the numbers — `GranuBuf`'s `amps:` is that case.

Methods available (`linear` and `ring` both take **channel-index** positions — 0 is
channel 0, 1 is channel 1 — so switching between them does not change what any cue's pan
values mean):

| | |
|---|---|
| `~panLib.linear(sig, pos, cfg)` / `linearGains(pos, cfg)` | a **line** of channels, no wraparound, amplitude-preserving. Needs only `nChans`. |
| `~panLib.ring(sig, pos, cfg)` / `ringGains(pos, cfg)` | a **ring** of **equidistant** speakers, equal-power. Wraps `PanAz` (SC core). Needs only `nChans`. |
| `~panLib.vbap(sig, azi, cfg)` / `vbapGains(azi, cfg)` | explicit, possibly **uneven** speaker angles, in degrees. The real Pulkki VBAP UGen from sc3-plugins. Needs a cfg with `directions`. |
| `~panLib.hoa.encode/decode` | ambisonics. Stub that throws; ATK also needs `Atk.downloadKernels`. |
| `~panLib.widen(sigs, poss, panFn)` | the sub-signal decompose-and-sum helper, for defs whose source is more than one signal. |

**VBAP is the only method that handles unevenly spaced speakers** — `ring` assumes an
equidistant layout and `PanAz` has no notion of where the speakers actually are. Give its
`~speakers` entry a `directions` list (azimuths in degrees, one per channel, in channel order)
and `dim` (2 = ring, 3 = dome), and the boot script builds its buffer.

**Build that buffer with `~panLib.makeVbapBuffer`, never `VBAPSpeakerArray`'s own
`loadToBuffer`.** The latter crashes scsynth. For 2D, `vbap.sc` writes 10 floats per speaker set
(`list_length = amount * 10 + 2`) while `VBAP.cpp` both reads and strides **6**
(`counter = (numvals - 2) / ((dim*dim) + dim)`, then 2 ints + `dim*dim` floats, the extra matrix
block read only when `dim == 3`). The plugin therefore believes there are more sets than exist —
a 4-speaker ring: 6 claimed, 4 real — and parses later "sets" out of the middle of earlier ones.
Those garbage floats become speaker *indices*, and an index past the output count writes outside
the array. Measured: as-shipped crashes 4- and 8-speaker rings on the first synth; repacked to 6
it pans correctly all the way round. The 3D path is self-consistent at 21 and is passed through
untouched. Checked against sc3-plugins `main`, the 3.14.0 release, 3.13.0 and the 2018 tree —
identical throughout, so this is not a regression and no plugin version avoids it.

**An as-shipped buffer that seems to work is not evidence it is safe.** scsynth draws unit output
buffers and `RTAlloc` data from the same real-time pool, so the overrun corrupts allocator
metadata and nothing notices until something is freed — a crash log from the field lands in
`AllocPool::Free` ← `VBAP_Dtor` ← `Group_DeleteAll` ← `meth_g_freeAll`, i.e. on Cmd-., long after
and far from the write. It plays fine, then dies on cleanup. Whether it dies at all depends on
heap layout, so the same code survives in a warm IDE session and crashes headlessly, and
"stable after restarting" is just a reshuffled heap.

`tests/sc/test_vbap.scd` covers the whole chain (`~speakers` → `buildSpeakerBuffers` →
`~panLib.vbap`/`vbapGains`, and `widen` over them) and lives in its own file so a VBAP crash
can only cost that one suite. `tests/sc/probe_vbap.scd` is the by-ear/scope version.

### What this changes in existing cues

New arguments, all additive — a spawn that omits them gets the default:

- **`bufPlayer`** — `pan` (plain control, default `0.5`; no phrase driver in this def).
- **`noiseSynth`** — a full `pan` phrase family, so `panEnv = sc_lib.env{...}` works.
- **`sineSlider`** — the same `pan` family, plus `width` (default `1.0`).
- **`granubuf`** — unchanged; it already had `pan`, and now names its method explicitly.

**Two defs get louder in one channel and quieter in another.** `bufPlayer` and `noiseSynth`
were writing to channel 0 at full gain; centred on a 2-channel array they are now on both
channels at 0.5 each. That is the fix, not a regression, but a cue mixed against the old
left-only behaviour will sound different. `sineSlider` is **unchanged at its defaults**:
`width` 1.0 puts its two detuned oscillators exactly on channels 0 and 1, which is what it
did before — narrowing is opt-in.

Measured in `tests/sc/test_pan_methods.scd` (31 assertions): that `PanAz` is a pure
per-channel gain, so `ringGains`/`vbapGains` are the panner itself rather than a model of it; that
orientation 0 is what makes `ring` and `linear` agree on position units; and that
`ring`'s `width` below 2 **drops a source between speakers into silence**, which is the one
way to configure it into no sound.

## 2026-08-09 — `describe` lists plain controls, not only phrase params

`sc_lib.describe` printed three things: phrase-param families, buffer args, and the
`[driver]` line. Anything else a SynthDef declared — `t_trig`, `bufPlayer`'s `rate`, a mode
switch you just added — was dropped silently, and a def with no phrase params at all
(`reverb`) described as a row of dashes. Adding `henon_freq_mode` to `noiseSynth` and not
seeing it is indistinguishable from a manifest that never regenerated, which is exactly the
question `describe` exists to answer.

Every argument in `synth_controls.lua` now appears exactly once, under one of four headings:

```
[sc.lua] noiseSynth -- what this spawn will do
           amp              HARD 0  (scale 1 wants a buffer, none sent)
           lpHz             constant 1000  (scale 0, buffer never read)
           auxAmpBuf        NOT SENT -> buffer 0, the null buffer -- synth is routed nowhere, silent
           henon_freq_mode  sent 1          <- new: plain controls, sent or default
           t_trig           default 1
           [driver]         dur 3  loop 0  phrase 0..1
```

Nothing is filtered, so **an argument missing from the listing is missing from the manifest**
— regenerate with `~writeControls.()` (or just save the SynthDef). Plain controls have no
null-buffer failure mode, so they are never counted in the verdict line; the count still means
what it did.

## 2026-08-09 — editing a SynthDef can drive the whole loop by itself

The SC boot script now starts a watcher over the files in `~synthList`. On save it runs
`~reloadSynths.([whatChanged])` and `~writeControls.()`, and writing `synth_controls.lua`
reloads the cvgl cue on its own — so the gesture is now just Cmd-S, instead of switching to
sclang and typing both commands.

**On by default**, started at the end of `~bootServer` so a boot that fails earlier never
leaves one polling. `~autoWatchSynths = false` near the top of the boot script turns it off:
the cost is not the polling (~80µs/s) but that saving a SynthDef rewrites the manifest, which
reloads the cue and resets `cueTime` — fine while building, not something to risk mid-piece.

```supercollider
~watchSynths.();            // start by hand -- prints what it watches, and what it does not
~synthWatcher.unwatch;      // stop.  NOT .stop -- see below
```

`~watchSynths` swallows its own failures, so a missing, unparseable or throwing
`SynthWatcher.scd` warns and the boot carries on — verified against all three.

**`start_sc_server.scd` is now two blocks: SETTINGS then MECHANICS.** Everything that makes
the project what it is — ports, paths, `~projDir`, `~synthList`, `~voiceGroupID`,
`~id_bus_defs`, `~sendIDs`, `~autoWatchSynths` — sits in one labelled block at the top instead
of being interleaved with the code that uses it. `~projDir` in particular was buried at
line 119; it has to stay at *file* scope (`thisProcess.nowExecutingPath` is nil when you
evaluate a selection in the IDE) but nothing required it to be down there.

`~reloadSynths`, `~writeControls`, `~watchSynths` and `~help` moved out of the project script
into `ServerFramework.scd`, which defines them when it loads. They are API, not configuration
— they read the settings above at *call* time, so a project sets those and gets all four.
`~help` is now `~serverFramework.printHelp(~helpExtraRows, ~helpFooters)`: the generic rows
live once in the framework, and a project contributes only its own rows and closing lines.
`start_sc_server_example.scd` in the SC repo follows the same shape, and both were verified
by booting a real scsynth, not just by compiling.

Lives in the SuperCollider repo (`lib/SynthWatcher.scd`, loaded on demand), with
`test/SynthWatcher_test.scd` next to it — 15 checks, headless, no server, exits 0/1.

Worth knowing:

- **A no-op save does nothing.** It compares a hash of the file contents, not `File.mtime`.
  That was to close a real hole — mtime has whole-second resolution, so a second save inside
  the same second is indistinguishable from the first and would be missed for good, not just
  delayed. Re-saving with no edit costing no cue reload is a free consequence.
- **A def that fails to compile says so.** The old SynthDef stays loaded and the manifest keeps
  describing it, which is the safe outcome but a silent one — the def you just edited is simply
  not the one running. The watcher posts `NOT reloaded: [name]` when a reload does not take.
- **Only the changed def is reloaded**, not all of `~synthList`, so an unrelated half-finished
  file does not re-post its error on every save. This assumes each file in `synths/` holds one
  self-contained def, which is true today; if one ever depends on another, that is the line to
  change.
- **`~synthWatcher.unwatch`, never `.stop`.** These SC libraries are Events of Functions
  dispatched via `doesNotUnderstand`, and `Event:stop` is a real method, so a `stop:` key never
  runs and reports nothing. `free`, `play`, `halt` and `release` are taken too.

The same trap turned out to be live in `MouseTestLib.scd`: `~mouseTestLib.stop(bundle)` had
never run, silently leaking a synth, a driver and two control busses per call. Renamed to
**`~mouseTestLib.stopTest(bundle)`**, which pairs with the existing `test`. Nothing else called
it, so there is nothing else to update.

Latency is one 0.1s poll plus one cvgl frame. Rationale, the measurements behind the interval,
and the two silent hazards that shaped the implementation: `docs/synthdef-watcher-plan.md`.

## 2026-08-08 — `lib.sc`: `describe` tells you what a spawn will actually do

New `sc_lib.describe(params)` takes the same table you are about to hand `spawn` and
prints, per parameter, where its value comes from — and counts the ones that will be
silent. Plus one automatic warning at spawn time for the single unambiguous defect.

```lua
local params = {
    def = "noiseSynth",
    args = { dur = 5, ampEnv = sc_lib.env{ x = {0, 0.1, 1}, y = {0, 1, 0} } },
}
sc_lib.describe(params)             -- check it
sc_lib.spawn(outputBundle, params)  -- send the same table
```

```
[sc.lua] noiseSynth -- what this spawn will do
           amp              env 3 pts, y 0..1  * 1 + 0
           downSamp         HARD 0  (scale 1 wants a buffer, none sent)
           henonFreq        constant 20000  -- env sent but IGNORED (scale 0)
           lpHz             constant 20000  (scale 0, buffer never read)
           auxAmpBuf        NOT SENT -> buffer 0, the null buffer -- synth is routed nowhere, silent
           [driver]         dur 5  loop 0  phrase 0..1
           -> 2 things will be silent or frozen
```

Also accepts `("noiseSynth", args)`, and a bare `("noiseSynth")` to see the def's
resting state — what its defaults alone would do, which is the fast way to read a
SynthDef you have just written. Returns the problem count.

**Why.** `check_args` catches an argument the SynthDef does not have. The mirror-image
bug is an argument the SynthDef *does* have and the cue never sends, and for a SeqLib
phrase param that is not "leave it alone" — it is an active value assembled from three
defaults at once:

```
value = IndexL(yBuf, IndexInBetween(xBuf, phase)) * scale + offset
```

With `<name>ValBuf` at its default of 0 the read hits buffer 0, the 128-frame zeroed
null buffer (`ServerFramework allocNullBuffer`), so the buffer term is 0 and the
parameter is pinned at `<name>Offset`'s default however elaborate the SynthDef looks.
Where that default is also 0 the parameter is a hard zero — and a hard zero into a rate
input is not a quiet version of the sound. `noiseSynth` spawned without `downSampEnv`
gives `Impulse.ar(0)`, which fires exactly once, so `Latch.ar` freezes on a single
sample and the voice is a DC click. Nothing reported it.

`auxAmpBuf` is the same trap outside the phrase families, and worse: `~synthOutputWrapper`
reads every send amplitude with `Index.kr(\auxAmpBuf.kr(0), i)`, so forgetting it means
each `Out.ar` gets `sig * 0`. The synth spawns, runs its envelopes and frees on schedule,
routed nowhere. `bufPlayer`'s `bufNum` fails identically. Buffer 0 being the null buffer
is a project invariant, so a buffer arg defaulting to 0 reliably means "reads silence";
a non-zero default is a deliberate sentinel (`granubuf`'s `envBuf` is `-1`) and is
reported neutrally.

**What warns on its own, without a `describe` call.** Two cases, both of which are
unconditional — there is no reading of either that produces sound, so neither can be a
deliberate choice. First, a phrase param whose `scale` wants a buffer when none was sent
and `offset` is 0, so it is exactly 0 for the whole phrase. Second, an unsent buffer arg
whose default is 0: `auxAmpBuf` above all, which routes the voice to no bus at all. Once
per `(def, arg)`, on the transient `spawn` path.

A non-zero default on a buffer arg is a sentinel rather than a null-buffer read
(`granubuf`'s `envBuf` is `-1`, meaning "no envelope") and is reported neutrally.

Deliberately *not* warned about, because both are how you narrow a param down by ear:
`scale = 0` with an offset (a constant, on purpose), and `scale = 0` with an envelope
still attached (the env is ignored, also on purpose — pinning a param to a constant
while leaving its envelope in place is how you check whether the envelope was what you
were hearing). `describe` states that second one as a fact — `env sent but IGNORED` —
which is confirmation when you did it deliberately, rather than a warning to tune out.
`spawn_persistent` is exempt entirely: spawn-bare-then-drive-with-`set_persistent` is
the normal pattern there, so an unset param is expected.

**Static half.** `servers/tests/lua/test_cue_args.lua` reports the same defects offline,
as an advisory `unset` count rather than a failure — a param can legitimately be left
unset at spawn and driven afterwards by `/n_set`, and a source scan cannot see that
happen. Name mismatches still fail the run.

It also learned the hoisted call shape. `describe` makes it natural to lift the table
into a variable so both calls can share it, and the scanner only understood inline
literals — so adopting `describe` silently dropped the checked-arg count from 38 to 30
with no other symptom. It now resolves `params = { ... }` from the same file, and the
inline search is bounded to the call's own parentheses (previously it took the next `{`
anywhere in the file, which could have attributed an unrelated table to the call).

`describe` reads only the generated manifest. No server round-trip, and no side effects
— it touches neither the buffer pool nor an output bundle — so it is safe to call from
`init`. It therefore describes the SynthDefs from the last `~writeControls.()`, not the
running server; the green `[sc.lua] checking…` line names which defs those are.

## 2026-08-08 — app: Ctrl-C in the terminal quits gracefully

`SIGINT` and `SIGTERM` now leave through the same shutdown path as `Cmd+Esc` and the
window close button. Nothing about cue code changes; what changes is what survives a
quit from the terminal.

Before, there was no handler, so Ctrl-C killed the process where it stood and `stop()`
never ran. That skipped `freeVoiceGroup()`, so a persistent voice — a `granubuf` with
`loop = 1`, anything spawned without a `doneAction` — kept sounding on scsynth with no
client left to free it; and it skipped `/notify 0`, leaking the registration until the
server restarted.

The handler itself only sets an atomic that the run loop already polls beside
`context.shouldClose()`. It has to stay that thin: it can run on any thread at any
instant, so freeing SC nodes or printing from it can deadlock against a lock the main
thread is holding — the exact failure the graceful path exists to avoid. Everything
real happens back on the main thread in `stop()`.

A **second** Ctrl-C restores the default disposition and re-raises, so a shutdown that
wedges (a camera thread that will not join) is still killable without reaching for
`kill -9`:

```
^C
[cvgl] interrupt -- shutting down (Ctrl-C again to force quit)
cameraLoop end
...
```

`launch_animism.sh` now `exec`s the binary rather than calling it, so the script's
shell is replaced instead of waiting behind the app — Ctrl-C reaches the handler with
nothing in between, and the app's exit status becomes the script's. Detail in
`ARCHITECTURE.md` §2a.

---

## 2026-08-08 — cues: keyboard and mouse input

`cue.update`'s `source` gains **`"key"`** and **`"mouse"`**, and two globals —
`mouseX()` / `mouseY()` — expose the cursor. Plan and rationale in
[`docs/keyboard-mouse-input-plan.md`](docs/keyboard-mouse-input-plan.md).

Before this, keystrokes never reached a cue at all: they were consumed in C++ for
cue navigation, and anything unmapped was dropped. Now everything not claimed
arrives as an event, press *and* release:

```lua
if source == "key" then
    if event:get("/key/name", "") == "space" and event:get("/key/state", 0) == 1 then
        sc_lib.spawn(output, { def = "bufPlayer", args = { ... } })
    end
end
```

Addresses are `/key/{code,name,state,mods}` plus `/key/{shift,ctrl,alt,cmd}` as
0/1, and `/mouse/{button,name,state,x,y,px,py}` with the same modifier flags.
`x`/`y` are normalized, `px`/`py` pixels. Auto-repeat is not forwarded — holding
a key would otherwise flood the cue with presses no finger made.

**Position is polled, not dispatched.** Continuous cursor movement never calls
`update`; the GLFW callback stores two atomics and cues read them when they tick:

```lua
elseif source == "timer" then
    local mx, my = mouseX(), mouseY()   -- current no matter what woke the cue
```

This is the division SuperCollider already makes with `MouseX.kr` (a per-block
poll, no event dispatch), and it means a fast drag costs nothing whether or not
anything is reading. Clicks dispatch because they are rare and carry intent;
movement does not because it is neither. Consequence worth knowing: **on a
`"timer"` tick `event` is empty** — `timerLoop` clears it — so reading
`/mouse/x` there yields the default, not the cursor. Use the poll.

`mouseX()`/`mouseY()` are normalized over the **window**, not the screen. A window
covering half the display leaves the other half off its edge, pinned at 0 or 1;
and with the cursor outside the window no move events arrive, so the last value
simply holds.

**Some keys never arrive**, by design. Those `keyboard_map.lua` claims for cue
navigation are eaten on release as well as press — they call `loadCue()`, tearing
down the very cue the event would go to — as are the window's shortcuts, now all
`Cmd` chords (`Cmd+C` capture, `Cmd+A` inspector, `Cmd+F`/`Cmd+W` fullscreen,
`Cmd+Esc` quit) so the bare letters stay available. Each layer prints its claimed
set once at boot, since a binding that silently never fires is otherwise
indistinguishable from a broken one:

```
Keyboard reserved for cue nav: -=cue_prev, 1=cue 1, ..., ==cue_next, r=reload_cue
Keyboard reserved by the window: cmd+c=capture frame, cmd+a=inspector, ...
```

The inspector also takes precedence while it wants input, so typing a value into
a drag field or clicking a widget does not double as a show trigger.

`proj/sc-dev/input-test.lua` is a runnable demo of all three paths. LuaLS users:
`mouseX`/`mouseY` are declared in `lua-lib/cvgl_annotations.lua` and listed in
`.luarc.json`'s `diagnostics.globals`.

---

## 2026-08-07 — sc: SynthDef arguments are checked against the server

scsynth silently ignores an `s_new`/`n_set` argument a SynthDef does not have.
A typo, or an argument renamed on the SC side, costs a pool buffer and changes
the sound with no error anywhere. Now caught, named, and pointed at what the
synth does accept:

```
[sc.lua] sineSlider has no arg 'fOffset' -- the server will ignore it.
         known: ampInterp, ampOffset, ampScale, ampTimeBuf, ampValBuf,
                auxAmpBuf, dur, freqInterp, freqOffset, freqScale, ...
```

**`proj/<name>/synth_controls.lua` is generated on every server boot** by
`ServerFramework.writeSynthControls`, from the SynthDefs actually loaded — so it
cannot drift from the server being talked to. Regenerate without a full boot
with `~reloadSynths.(); ~writeControls.();`.

`spawn` and `spawn_persistent` check after `env` expansion, so the check sees
the real buffer names (`freqTimeBuf`, not `freqEnv`). Warned once per
`(def, arg)`, since these run in per-contour loops at frame rate — measured at
3.6ns per `resolve_args` call, against an FFI call and a `/b_setn` per buffer arg
in the same function. Fails open: no manifest, no checking, just a one-time note.

`set_persistent` is checked too: `spawn_persistent` records the def against the
node ID, and `set_persistent` looks it up. Only persistent voices are tracked
(they are killed explicitly, so the entry can be removed); a plain `spawn`
clears any stale entry for the ID it is handed, since node IDs are recycled. A
node with no recorded def — a hand-supplied `node_id` like the static reverb, or
anything after a module reload — is simply not checked.

**Read once per `lib.sc` load, which means once per cue load** — every cue file
starts by clearing `package.loaded["lib.sc"]`. So after rebooting SC with changed
SynthDefs, change or re-save a cue to pick up the regenerated manifest; until
then the checks run against the previous server's definitions, which can warn
about arguments that are now valid.

`sc.lua` says at load which state it is in, so "no warnings" is not ambiguous
between "nothing wrong" and "checking never ran":

```
[sc.lua] checking SynthDef args against synth_controls.lua
         (4 defs: bufPlayer, granubuf, reverb, sineSlider)
```

Note `rate` in the manifest is the *control's* rate, not the meaning of its
value. `reverb`'s `in` is `rate = "control"` and carries an audio bus number;
buffer numbers, bus numbers and frequencies are indistinguishable there.

Lua rather than JSON because the only consumer is Lua and LuaJIT has no built-in
JSON parser. Note the generator emits `["name"] = ...` for every key: `reverb`
has an argument called `in`, which is a Lua reserved word and made the first
version of the file fail to parse.

`M.set_synth_controls(tbl)` overrides the manifest, for tests.

`servers/tests/lua/test_cue_args.lua` runs the same check **statically**, over
the cue source. That catches what the runtime check structurally cannot: a call
that has not run. Any mismatch fails — no allowlist, since an argument the
server discards is a bug whether or not the block it sits in currently runs.

It found four argument names `sineSlider` does not have —
`fOffset`/`fScale`/`aOffset`/`aScale`, versus
`freqOffset`/`freqScale`/`ampOffset`/`ampScale` — all in `sc-1.lua`'s
`if nil and source == "frame"` block. **Renamed.** Nothing audible changed since
that block does not run, but when it is re-enabled it will now behave as
written: `freqScale = 0.0`/`ampScale = 0.0` take effect, where the misspelled
names had left the SynthDef defaults of `1.0` in place.

---

## 2026-08-06 — sc: unknown persistent keys, and reclaiming abandoned spawns

Follow-ups to the two changes below, from running cue 2.

**`M.kill` never detected an unknown key.** It tested the second return of
`sc:persistentID(key, false)`, but that is `false` whether or not the key was
found — the *id* is what says (`-1`). So the guard never fired and `/n_free -1`
went to the server. `M.set_persistent` had the same dead branch, though its
second check caught the case.

**The error names the key now, and prints once per key.** It used to report only
the resolved id — always `-1`, so it told you nothing about which voice was
missing — and it printed on every call, which inside a per-contour loop at frame
rate means every frame. Two causes are worth distinguishing, and the message
says both: the key's `spawn_persistent` never ran (a cue that takes over
mid-gesture never saw the note-on, which is what cue 2 hits on a cue change), or
the spawn was skipped because the pool could not serve it.

**Abandoned spawns hand their resources back** via the new `sc:releaseNode(id)`.
`resolve_args` pools per arg, so a synth with three buffer args that fails on the
third was still holding two slots for a node that will never exist and will
never send `/n_end`. For `spawn` the Janitor would have reclaimed them
eventually; for `spawn_persistent` — not Janitor-tracked — they leaked for the
life of the process. A caller-supplied `node_id` is left alone.

**The app frees its voice group on quit.** Synths with a `doneAction` free
themselves, but a persistent voice (`granubuf` with `loop = 1`) ran on after the
app that was controlling it exited.

**scsynth `/fail` replies are logged instead of swallowed.** The app was already
receiving them, and acted only on the one it repairs. Everything else is now
reported in red, throttled to once per distinct failure per 5s, so a spawn the
server rejected is visible without switching to the SC post window.

A `/s_new` failing on a missing voice group is deliberately **not** repaired,
though scsynth reports it in enough detail to make that possible. Mid-session the
group can only have gone because something removed it after boot — a bare
`m.freeAll` is the realistic way — and that wants attention rather than
self-healing. `proj/sc-dev/quick_cmds.scd` now leads with
`/g_freeAll <voice_group>` (voices only, fx and group left standing) and notes
that a full `m.freeAll` wants `~bootServer.()` after it.

---

## 2026-08-06 — sc: voices spawn into their own group, not group 1

`M.spawn` / `M.spawn_persistent` now default `group_id` to `sc:voiceGroup()`
(`config.json` `osc.voice_group`, default 1500) instead of to 1. Passing
`group_id` explicitly still wins; nothing else in cue code changes.

Group 1 is shared with the SC boot script's persistent synths — `reverb` is
created there with `newMsg(1, args, \addToTail)`. The app clears its voice group
at startup to drop leftovers from the previous run, and while that group was 1
it deleted the fx chain along with them. Because `reset()` runs at *launch*, the
damage showed up as "start the app with the server already running → silence",
one launch after the quit that seemed to cause it.

Requires the matching boot script, which creates the group after its own
`m.freeAll` and now sends `/sc/reset` last rather than first. If the group is
missing anyway, scsynth's `/fail` reply drives `ensureVoiceGroup()` and the app
creates it.

Do **not** pass `group_id = 1` in new cue code — that puts the voice back in
with the fx.

Measured in `tests/sc/test_group_topology.scd`; analysis in
`docs/sc-sequencing-plan.md` item 6. Two incidental findings there: the extra
group in `plotTree` is scsynth's per-login default group 2 and stays empty, and
`m.defaultGroups[0]` under clientID 1 is node `(1 << 26) + 1`, so
`quick_cmds.scd`'s `g.set(...)` was addressing a group with nothing in it.

---

## 2026-08-06 — sc: **breaking** — breakpoint envelopes are a type, and pool buffers are owned

Two defects, both silent, both now measured. See `docs/sc-sequencing-plan.md`
for the full analysis and `tests/sc/` for the measurements.

### Breaking: hand-written `fooTimeBuf` / `fooValBuf` pairs are replaced by `sc_lib.env`

```lua
-- before
args = {
    freqTimeBuf = {0.0, 0.5},
    freqValBuf  = {12500, 100},
    freqSlideBuf = {1.0, 0.0},   -- not a sineSlider argument at all
}

-- after
args = {
    freqEnv = sc_lib.env{ x = {0.0, 0.5}, y = {12500, 100} },
}
```

`<name>Env` expands to `<name>TimeBuf` + `<name>ValBuf`. The raw form still
works, so this is migrate-when-convenient, but it is the only form that gets
the termination below. All 18 pairs in `proj/sc-dev/sc-{1,2,3}.lua` were
migrated; that migration also dropped `freqSlideBuf` / `ampSlideBuf`, which are
not `sineSlider` arguments — each was consuming a pool buffer to set a
parameter that does not exist.

**Why a type rather than a helper you remember to call:** `IndexInBetween.ar`
sizes its scan from a buffer's *allocated* length (128 frames for a pool slot),
not from how many values `/b_setn` last wrote. An x table that stops before the
maximum phase leaves the scan reading whatever the slot held before. Measured
(`tests/sc/test_index_in_between.scd`), with `sc-1.lua`'s own numbers:

| | phase 0.25 | phase 0.75 |
|---|---|---|
| index, unterminated x | 0.5 (correct) | **127.0** — the end of the buffer |
| freq, fresh slot | correct | **0 Hz** (reads the zeroed tail) |
| freq, recycled slot | — | **85.76 Hz** — the previous occupant's envelope |
| freq, terminated x | correct | 100 Hz (holds last value) |

The recycled case is the dangerous one: no error, no silence, just a different
and entirely plausible envelope depending on who used the slot last.

`env` appends a terminator past max phase on **expansion, not construction**, so
manipulating `x` (`e.x = e.x * 0.5`) cannot silently rescale it and reintroduce
the out-of-range scan.

It also keeps both halves in one OSC bundle. That matters:
`tests/sc/test_xy_bundle_atomicity.scd` measured 0 mismatched samples when both
`/b_setn` go in one bundle and 120 when sent separately — every one of them
reading the new x table against the old y table, which is a wrong lookup rather
than a blend.

### `env` stays thin

`x` and `y` are plain arrays carrying `lib.vector`'s metatable, so elementwise
manipulation needs no new API:

```lua
local e = sc_lib.env(percEnvs.amp[0])   -- {x=, y=} loads directly
e.y = e.y * 0.8
e.y = vec.clip(e.y, 0, 1)
```

Accepts either `{x = {...}, y = {...}}` or a list of `{phase, value}` pairs.
Only three methods, the ones `lib.vector` structurally cannot express because
they involve the x/y relationship: `:expand(key)`, `:resample(n, ease)`,
`:reverse()`. Anything richer belongs in `lib.Sequencer` — `resample` is also
how curves are supported, since `SeqLib` only interpolates linearly, so a curve
is baked into extra points client-side rather than needing anything server-side.

For a synth that does not follow the `TimeBuf`/`ValBuf` convention:
`sc_lib.env(data, { time_key = "envX", val_key = "envY" })`.

### One pooling choke point

`M.resolve_args(output, node_id, args)` replaces `M.process_args` (kept as a
shim) and `M.get_pool_buffer` (removed). `spawn`, `spawn_persistent` and
`set_persistent` all route through it — previously `set_persistent` had its own
duplicate pooling loop, so any fix applied to `process_args` missed the live
voice update path entirely.

### Pool slots are owned, and rewritten in place

`sc:nextRingID("buf_pool", ...)` was a bare counter with no idea who was still
reading a slot. A `granubuf` with a full envelope set takes 21 buffers, so the
512-slot ring wrapped after ~24 spawns — and the server reads those buffers at
audio rate, so a long-held voice would silently start playing another voice's
envelope.

Now `sc:poolBufferFor(node_id, argName)` gives one slot per **(node, synth arg
name)** pair for the lifetime of the node, released on `/n_end` (and by the
Janitor fallback). Consequences:

- A repeat update sends only `/b_setn` — no new slot, and no `/n_set` at all
  when nothing but buffer contents changed. Per-frame envelope updates cost
  nothing in pool terms.
- A voice's holding set is bounded (one slot per buffer arg, however many
  updates), so exhaustion is bounded by *concurrency* rather than update rate,
  and it reports (`Buffer Pool 100% Full!`) instead of corrupting.
- Safe because `/b_setn` does not tear against a UGen reading the same buffer —
  measured in `tests/sc/test_bsetn_atomicity.scd` (400 writes across 750
  control blocks, exactly 2 distinct values, never an intermediate one). No
  double-buffering needed.

`M.configure_pool(count)` now also calls `sc:configurePool(count)`. Three places
must agree and nothing cross-checks them: `m.options.numBuffers`,
`makeEnvBufPool`'s `size`, and `M.configure_pool`. All three default to 512.

### Startup diagnostics

The old `get_pool_buffer` silently fell back to buffer 0 when the pool was
unmapped, so running before the server was up produced no output and no
warning. It now says so once, in colour, and reports completion:

```
[SuperColliderManager] Envelope buffer pool not mapped yet -- buffer args are being dropped ...
[SuperColliderManager] Envelope buffer pool mapping arriving from scsynth.
[SuperColliderManager] Envelope buffer pool ready: 512 slots mapped (6 buffer args were dropped
                       while waiting for the server).
```

Server startup is manual, so both boot orders are expected and both recover on
their own: booting the server pushes the whole map (`makeEnvBufPool`), and the
app's startup `/getBuffers` makes sclang re-send it. What is *not*
self-correcting is packet loss inside that ~512-message burst — a slot whose
mapping never arrived is unusable forever — so a short map now warns once.
Measured on a real boot: 512 of 512, no loss.

### Also fixed

`onNodeEnd` returned early for node IDs outside the allocator range
`[4000, 10000]`, before releasing pool slots. `sc_id_bus_defs.lua` defines
static IDs (`reverb = 2000`, `delay = 2001`) and `set_persistent` against them
with a table-valued arg is legitimate — those slots leaked permanently. Found
by writing the test, and the test was confirmed to catch it by reverting the fix.

### Tests

- `servers/tests/lua/test_sc_env.lua` — 43 assertions on construction,
  expansion/termination, resample/reverse, and that a second update to the same
  node claims no new slot and emits no `/n_set`. Run with
  `luajit servers/tests/lua/test_sc_env.lua`.
- `servers/tests/test_main.cpp` — `test_supercollider_pool` (claim, reuse,
  release, exhaustion, static node IDs, `clearAllNodes`) and
  `test_supercollider_pool_startup` (degrades and recovers across server boot;
  a claim refused while unmapped succeeds once the map arrives, so a persistent
  voice spawned early picks up its buffers on its next update).
- `tests/sc/` — a new headless sclang harness for server-side assumptions; see
  `tests/sc/README.md`. Note it has three outcomes, not two: `HAZARD` marks an
  assertion that a known defect is *still present*, and a hazard that stops
  holding becomes a `FAIL`.

---

## 2026-07-25 (d) — sc: envelope buffer pool addressed by slot, not absolute bufnum

The pool used to hand out **absolute** bufnums from an assumed free range
(`pool_start = 512`, `pool_end = 1024`), so `nextRingID("buf_pool", 512, 1024)`
returned a bufnum the client had guessed was unused. That only held if sclang's
own buffer counter never landed in the same range.

It is now addressed by **logical slot index** (`0..pool_size-1`). sclang
allocates the real buffers wherever its counter happens to be and reports the
mapping over OSC as `/envBufMap <slot> <bufnum>`; `SuperColliderManager` stores
that in `envBufIdMap` and exposes it to Lua as `sc:getEnvBufId(slot)`, which
returns 0 (the silent null buffer) for a slot the server hasn't reported yet.

- `M.configure_pool(count)` now takes a slot count, not `(start_id, count)`.
- `M.get_pool_buffer` resolves slot -> real bufnum before writing.
- C++ side: `SuperColliderManager::getEnvBufId`, the `/envBufMap` handler, and
  the `getEnvBufId` FFI binding.

*(Written from the code after the fact — correct the framing if the motivation
was something other than the bufnum-collision risk.)*

---

## 2026-07-25 (c) — sc: `spawn` no longer silently ignores a mis-spelled SynthDef

`M.spawn` reads `params.def`, but its own docstring documented the key as
`name`. Six call sites across `proj/sc-dev/sc-1.lua`, `sc-2.lua` and `sc-3.lua`
followed the docstring and passed `name = "sineSlider"` — so `params.def` was
nil, the `or "default"` fallback kicked in, and those spawned SuperCollider's
`default` synth instead. Silently: the cue looked correct and the wrong synth
played.

- Fixed all six call sites to `def = "sineSlider"`.
- Fixed the docstring, which was the source of the mistake.
- `spawn` now warns instead of falling back quietly. A `name` key is accepted
  and used, with a red warning pointing at `def`, so existing cues recover
  rather than break; a missing SynthDef entirely still warns before using
  `"default"`. This matches `spawn_persistent`, which already errored loudly on
  a missing `def`.

Found while converting `cue_3.lua` to the wrapper in (b) below.

---

## 2026-07-25 (b) — Sequencer: **breaking** API cleanup

Follows the entry below, which added the composition layer while keeping the
old surface intact. With the original file recoverable
(`git show HEAD:lua-lib/lib/Sequencer.lua`), the back-compat layer was dropped
in favour of one coherent interface. Both consumers — `proj/basic-test/cue_3.lua`
and `proj/basic-test/cue_seq_test.lua` — were migrated and verified.

### Breaking: metadata keys are now `_`-prefixed

Keys beginning with `_` are the sequencer's; everything else is payload and is
never touched.

| Was | Now |
| --- | --- |
| `dur` | `_dur` |
| `easeFn` | `_ease` |
| `val`, `phase`, `idx`, `EasedPhase`, `scaled_t` injected into payloads | gone — the cursor result carries them as separate fields |

This removes the collision that made a SynthDef argument named `dur` silently
change a sequence's length. `Sequencer.isMeta(k)` and `Sequencer.payload(event)`
are provided for filtering when splatting an event out as OSC —
`cue_seq_test.lua`'s `addr ~= "dur"` special case is gone.

`_ease` is also no longer stringly-typed: a cursor picks it up automatically, so
`ease = "easeFn"` becomes nothing at all. The cursor's `ease` option is now
strictly a function, used as the fallback when an event has no `_ease`.

### Breaking: the legacy lookup family is removed

Removed: `update`, `lookup`, `lookupInterp`, `lookupInterpClipTime`,
`lookupInterpTimeClipRetrigger`, `triggerLoopLock`, `getEvents`,
`getEventsFast`, `unwrapEvent`, `phraseLangLookup`, `phraseLangLookupIDX`.

Replaced by two calls that share one result shape:

- `seq:at(t, opts)` — stateless one-off query, binary search, O(log n).
- `seq:cursor(opts):at(t)` — stateful playhead, O(1) amortized, plus
  `changed`/`wrapped`.

`unwrapEvent` is gone because the `{val=, phase=}` wrapper no longer exists —
`event` is always the event. This also retires the three-different-return-shapes
problem and the `getEventsFast` aliasing hazard on the default path.

`phraseLangLookup`/`phraseLangLookupIDX` are now `Sequencer.phraseLookup` /
`Sequencer.phraseLookupIDX` (module functions; they never used `self`).

### Added

- **`Sequencer.fromSteps(step, events)`** — lays entries out end to end, each
  advancing the timeline by its own `_dur` and falling back to `step`. `step` is
  a *default, not a grid*, so rhythms can be uneven: a dotted note pushes what
  follows it, a bare number is a rest of that length, and `false` is a rest of
  one step. Because every event ends up with a `_dur`, the result loops and
  concatenates flush — which removes the footgun that produced
  `loopDur = 8 * step` in `cue_3.lua`. For explicit absolute times,
  `:from_array` is unchanged.
- **`seq:mapTimes(fn)`** — remaps event times (swing, humanize, warping);
  returning nil drops the event, and collisions shallow-merge.
- **`seq:at(t, opts)`** — stateless lookup, described above.
- **`Sequencer.isMeta(k)` / `Sequencer.payload(event)`** — metadata filtering.

### Migration

```lua
-- before
local seq = Sequencer:new()
seq:from_array({ { time = 0, note = 60 }, { time = 0.1, note = 64 } }, "time")
local loopDur = 2 * 0.1
-- in update():
local t = cueTime % loopDur
local res = seq:update(t)
if res and cue.last_idx ~= res.idx then
    cue.last_idx = res.idx
    local evt = Sequencer.unwrapEvent(res.event)
    ...
end

-- after
local seq = Sequencer.fromSteps(0.1, { { note = 60 }, { note = 64 } })
local play = seq:cursor{ loop = true }
-- in update():
local res = play:at(cueTime)
if res and res.changed then
    local evt = res.event
    ...
end
```

Other substitutions: `seq:lookupInterp(t, "easeFn")` →
`seq:at(t, { interp = true })` with `_ease` on the events;
`seq:triggerLoopLock(trig, t)` → `cursor{ oneshot = true }` plus
`cursor:trigger(t, opts)`; `seq:lookupInterpClipTime(t)` →
`cursor{ interp = true, clip = true, resolve = true }`.

### `cue_3.lua` now goes through the `lib.sc` wrapper

It was hand-rolling SuperCollider messages — three `sc:allocBuffer` calls, three
raw `/sc/NN/b_setn` sends, and a literal `/sc/NN/s_new` — with hardcoded
sequence numbers in the OSC addresses. That is now one `sc_lib.spawn` call:
table-valued args are written to **pooled** buffers and passed to the synth as
buffer numbers, which is what the wrapper exists for and avoids the async
`/b_alloc` race its own comments warn about. Address ordering is handled by the
wrapper's counter instead of being typed in by hand.

While converting, the node duration hint went from `sc:nextID("seq_grain", 1)`
to `duration = 300`. That argument is `durationMs`, but it matters less than it
first looks: reclamation is driven by `/n_end` from scsynth, so with
`doneAction: 2` the synth releases its own ID and buffers when the envelope
ends. The Janitor is only the fallback for a *lost* `/n_end`, and it does not
send `/n_free` — it just reclaims client-side IDs and buffer reservations after
`duration` + a 500 ms safety margin. So `1` meant "recycle this ID ~501 ms after
spawn if nothing was heard back", which was harmless for a ~130 ms envelope;
`300` is simply a less tight margin. Not the unit bug it resembles.

### Verified

Both cues were driven through a stubbed engine (`sc`, `printc`, output bundle)
rather than only parsed: `cue_3.lua` fires exactly 24 triggers over 3 cycles of
its (now uneven) pattern, emits only wrapper-generated `/sc/<n>/…` addresses
with none hardcoded, and ignores non-timer sources; `cue_seq_test.lua` emits its
state changes at 0/1/2/3/4s with no metadata leaking into OSC addresses.
`test_sequencer.lua` was rewritten for the new API — 104 assertions covering the
metadata namespace, uniform and non-uniform `fromSteps`, `mapTimes`, stateless
`at`, and cursor behaviour. `sequencer_examples.lua` is now 17 demos.

---

## 2026-07-25 (a) — Sequencer: composition layer, cursors, bug fixes

> Historical: this entry predates the metadata rename above. Where it says
> `dur` and `easeFn`, current code uses `_dur` and `_ease`, and the legacy
> methods it preserved were removed in 2026-07-25 (b).

Motivation: sequence-building logic lived in the cues rather than the library.
`cue_3.lua` and `cue_seq_test.lua` both hand-rolled step-change detection, and
`cue_3.lua` additionally hand-rolled looping (`cueTime % loopDur`) — the library
had retrigger logic, but only welded onto the interpolating path, so a discrete
step-trigger loop had to be rebuilt at the call site.

Everything below is additive. All pre-existing methods still work and are
covered by tests; no cue changes are required.

### Added — combinators

Sequences are now composable as values. Each of these is **pure**: it
deep-copies events and returns a *new* `Sequencer`, leaving the receiver
untouched, so a phrase can be built once and reused in larger forms without the
pieces aliasing each other.

| Method | Effect |
| --- | --- |
| `seq:shift(dt)` | offset all events in time |
| `seq:scale(f)` | stretch/compress time (scales `dur` too) |
| `seq:slice(t0, t1)` | extract `[t0, t1)`; chain `:shift(-t0)` to rebase |
| `seq:map(fn)` | transform payloads; return `nil` to drop an event |
| `seq:filter(fn)` | keep events matching a predicate |
| `seq:reverse()` | mirror in time about `duration()` |
| `seq:concat(b, …)` | play back to back, offset by each `duration()` |
| `seq:merge(b, …)` | layer on a shared timeline; same-time events shallow-merge |
| `seq:repeatN(n)` | repeat end to end |

`concat` and `merge` also work as module functions
(`Sequencer.concat(a, b, c)`).

**`dur` defines where a sequence ends**, and therefore how the combinators space
things. `duration()` is the largest `time + dur` across all events. An 8-step
0.1s pattern ends at 0.7 unless its events carry `dur = 0.1`, in which case it
ends at 0.8 — which is what makes it loop and concatenate on the beat. Verified
that with `dur` set, the endpoint survives every combinator with no extra
bookkeeping: `repeatN(3)` → 24 events / 2.4s, `concat` → 16 / 1.6s, `slice` and
`filter` both correct.

> An explicit `period` field was prototyped for this and **removed** — `dur`
> already carries the endpoint, and it travels with the events automatically
> instead of needing propagation through nine combinators.

### Added — cursors (playheads)

`seq:cursor(opts)` returns an independent playhead holding all per-reader state,
so one sequence can feed several readers — audio and visuals at different
offsets or rates — without them interfering.

This collapses the previous six lookup methods (a sparse, arbitrary slice of
their own cross product) into one call whose behavior is set by orthogonal
options: `interp`, `ease`, `loop`, `clip`, `oneshot`, `resolve`, `resolveArgs`,
`rate`, `offset`, `copy`.

`cursor:at(t)` returns `nil`, or **one** normalized result shape:

```lua
{ idx, event, phase, changed, wrapped, t }
```

- `event` is always unwrapped — no `{val=, phase=}` wrapper to handle.
- `changed` is true only on the tick the active step changed. This is the
  discrete-trigger primitive both cues were reimplementing.
- `wrapped` is true on the tick a loop came around.

Also: `cursor:trigger(t, opts)` (one-shot playthrough, replacing
`triggerLoopLock`, with `scalar` and `callback`), `cursor:reset()`,
`cursor:set(opts)`, `cursor:isPlaying()`.

The `cue_3.lua` scenario now runs as `pat:cursor{ loop = true }` with no
`cueTime % loopDur` and no `last_idx` tracking — verified at exactly 24 steps
over 3 cycles with no drift.

### Added — misc

- `Sequencer.unwrapEvent(event)` — unwraps the `{val=, phase=}` wrapper the
  legacy methods return. Both cues had this check inline; now shared.
- `seq:setEvent(t, ev)` / `seq:removeEvent(t)` — mutate `times` while keeping
  the derived `sortedTimes` index in sync.
- `Sequencer.phraseLookup` / `Sequencer.phraseLookupIDX` — module-level forms of
  the phrase-language lookups, which never used `self` and previously forced you
  to construct a dummy instance. The `:phraseLang*` methods remain as aliases.
- `Sequencer:new{ times = … }` now indexes automatically; `:init()` is only
  needed after writing into `seq.times` by hand.

### Fixed

- **`callAllFunctions` dropped `args` in recursion**, and no call site ever
  supplied it — generator functions in event tables always received `nil`. Now
  threaded through, and reachable via the cursor's `resolveArgs`.
- **`duration()` only inspected the last event's `dur`**, so an earlier event
  with a long `dur` under-reported the end. Now takes the max of `time + dur`
  across all events — which is also what makes `slice`/`filter` land correctly
  when they drop the final event.
- **`easeFn` crashed the clip/loop/retrigger paths.** `callAllFunctions` invoked
  every function-valued field, including an `easeFn` that survived
  interpolation, calling it as a generator. It's now treated as the reserved key
  it is.
- **`lookupInterp` crashed on scalar events** (`attempt to index a number
  value`) when a time key held a non-table. Now returned as-is.
- **Combinator time arithmetic left float dust.** `reverse` computed
  `0.8 - 0.7 - 0.1` = `-1.1e-16` rather than `0`, so the resulting key no longer
  matched the time you'd look it up by. Computed keys are now snapped to
  nanoseconds — far below any musical resolution, and it lets abutting events
  collide (and therefore merge) as intended.
- **`phraseLookup` at `phase == 1.0`** indexed one character past the end and
  silently fell through to `default`. Now clamped.

### Docs and tests

- `lua-lib/lib/examples/sequencer_examples.lua` — 14 runnable, engine-free demos *(at the time; rewritten in (b), now 17)*
  organised as Building / Composing / Playing / Phrase language / Legacy API.
  Run with `luajit lua-lib/lib/examples/sequencer_examples.lua`.
- `servers/tests/lua/test_sequencer.lua` — ~80 assertions *(at the time; rewritten in (b), now 104)* covering combinators,
  cursors, and back-compat for every legacy method. Standalone, not yet wired
  into `cvgl_tests`; exits non-zero on failure:
  `luajit servers/tests/lua/test_sequencer.lua`.

### Known, deliberately unchanged

- `getEventsFast` (and therefore `:update()`) returns a **live reference** into
  `seq.times`; mutating a returned event corrupts the sequence. Copying would
  defeat the method's purpose — the cursor's `copy = true` is the safe path.
- The legacy lookup family still returns three different result shapes.
- Reserved keys still share the user's payload namespace (see below).

---

## Future improvements

Roughly in priority order within each group. Items resolved by the
2026-07-25 (b) entry have been struck from this list. Items resolved or overtaken
since are struck in place, one line each, so that the numbers other docs cite stay
put (checked against the code 2026-12-09).

### Ergonomics

1. **`seq:quantize(grid)`** — snap events to a musical grid. Pairs naturally with
   the nanosecond snapping already in the combinators, and would cover the
   "round rather than floor" trap that `t / step` division sets for callers
   writing their own `filter` predicates.
2. ~~**A `snapshot()` helper on cursor results.**~~ — overtaken: cursors and their
   reused result table are gone; `seq:at` is a pure read returning plain values.
3. **Audit the other cues for hand-rolled SC messages.** `cue_3.lua` was
   building `/b_setn` and `/s_new` by hand with literal `/sc/NN/` prefixes when
   `lib.sc` already covers that. `grep -rn '"/sc/' proj` is the quick check; on
   2026-12-09 the one live hit was `proj/basic-test/cue_2.lua`, three `/b_setn`.

### Envelopes and the SC bridge

4. ~~**`Sequencer:toXY(key, n)` returning an `env`.**~~ — done: `Sequence:toXY`
   (2026-08-26, `docs/sc-sequencing-plan.md` item 5).
5. **Phase read-back.** The server knows where it is in a gesture and Lua does
   not, which matters for audio-visual sync. Either `SendReply.kr` on
   `driver.phase`, or the `toXY` route where both sides run the same
   breakpoints.
6. **Content-addressed pool buffers.** N voices spawned with identical
   envelopes each get their own copy, so the same data is re-sent per voice.
   Memory is irrelevant; it is N x the OSC traffic. Hashing the table to share
   a slot would fix it, at the cost of refcounting slot ownership. An
   optimisation, not a correctness issue.

### Performance

7. **The `interp` path builds a fresh table every read.** `seq:at` with `interp`
   on returns a new interpolated segment per call; at the 1000Hz clock rate that's
   real GC churn. It could interpolate into a reusable scratch table instead.
8. ~~**`duration()` is recomputed on every `Cursor:at`**~~ — overtaken: cursors are
   gone and `Sequence:duration()` is O(1) (last onset plus its `_dur`).

### Coverage and follow-through

9. **Run the migrated cues against the real engine and SuperCollider.** The
   2026-08-06 entry verified the pool and envelope plumbing on a real boot
   (512/512 slots mapped), but the cues' actual *sound* after the `env`
   migration is still unheard. In particular `sc-1.lua`'s `freqEnv` previously
   collapsed to 0 Hz for the second half of every note and now holds 100 Hz
   under the fading amp — audibly different, and possibly not what was wanted.
10. **The leak sweep is only partly covered by tests**, and is easy to misread —
   it does not force-free stuck synths (it sends no `/n_free`; it only reclaims
   client-side IDs and buffer reservations when `/n_end` goes missing). Its gate
   is tested (`test_sc_leak_sweep_gate`: when the `/status` reply raises the
   `/g_queryTree` request); what the tree reply then reclaims is not. Worth a test
   that a node whose `/n_end` never arrives, and which the tree no longer lists,
   has its ID and pool slots returned.
11. **Wire the Lua tests into a runner** — the `servers/tests/lua/` suites are
   standalone `luajit` scripts run by hand. Either into the `cvgl_tests` binary
   or one script beside `tests/run_cvgl_tests.sh`.
12. **Give the other lib modules the same treatment.** `ScalePlayer`,
   `RandomWalk`, `WFS`, and `KeyboardTracker` have no examples and haven't been
   reviewed for composability.

### Open after the 2026-08-15 routing/chaining work

13. ~~**`~sends[\lpMoog]` is `chans: 1`, which BREAKS THE BOOT.**~~ — overtaken: the
   `aux:` offer and `auxBus:` went (2026-10-01); `lpMoog` is a `~synthDefs` entry at
   `inChans: 2`.
14. **Nothing has been heard yet.** Everything from this work is verified by
   test and by build-time probe; no chain, no `distortStage` and no `lpMoog` has
   been listened to. `proj/sc-dev/chain-test.lua` is the way in (`c` series,
   `v` fan-out, `b` kill).
15. ~~**Should `adaptWidth` fold N→1?**~~ — overtaken: the `auxBus` coupling it
   was raised for went with `aux:` (item 13).
16. ~~**The example boot script documents chains but demonstrates none.**~~ —
   overtaken: chains are built by cues (`sc_lib.chain`), not the boot script, and
   `~synthList`, `~renders` and `from:` are gone; `proj/sc-dev/chain-test.lua`
   is the demonstration.
17. ~~**B-format reverb**~~ — done: `convBFormat` on the `\bRev` destination;
   `docs/bformat-reverb-plan.md` is "built, and it makes sound".
18. ~~**`synths/reverb.scd` carries an unfinished edit**~~ — done: committed, and
   `reverb.scd` is now width-agnostic with no `posL`/`posR` defaults left to settle.

### Open after the 2026-08-26 synth-inspector `\rbjBiquad` work

19. ~~**Should an offered `render:` with no matching `~renders` entry stop
   throwing?**~~ — overtaken: the `render:` offer and `~renders` were removed
   (2026-10-01) and now throw naming their replacement.

### Open after the 2026-08-26 synth-inspector multi-band/routing-graph work

20. **A server-wide mute would be genuinely useful.** Raised while testing the
   `\graphicEQ` work live — wanted repeatedly, not designed yet. Candidates worth
   weighing when this gets picked up: a hardware-output gain on the `~hardware`
   `out:` wrapper (mutes what leaves the machine, voices keep running/metering),
   vs. a master-group `\amp` control (mutes the actual DSP, cheaper on CPU while
   muted), vs. both as separate controls. Whichever, it should be reachable from
   the synth-inspector web UI too, not just the REPL.
   *Since then:* the first candidate exists — every `~hardware` output wrapper has a
   lagged `gain` and an instant `mute` (`~hardwareNodes[\mainOut].set(\mute, 1)`).
   Not built: one call that mutes them all, a control for it in the inspector.
21. **Visualizing SC data (levels, not audio) in the synth-inspector web UI — wanted, not
   built.** Scoped down from an initial "monitoring" ask: not audio playback in the
   browser (a much bigger lift -- a real streaming bridge from scsynth to a browser tab
   -- for uncertain payoff on a tool running on the same machine as the real speakers;
   ruled out) but VU/peak-style meters per `~sends` destination or node. Cheap relative
   to that: fits the existing poll-free, `SendReply`-driven pattern the live node tree
   already uses, and the OSC-plumbing precedent from this session (sclang pushing a fact
   to the relay unprompted, e.g. `/inspector/routingSvgPath`) is the same shape a meter
   feed would take.
   *Since then:* the terminal client (`tui/client.js`) has output meters and a spectrum
   analyser, pointed at a synth from the tree (`SynthInspector.scd`, "OUTPUT METERS +
   SPECTRUM"). Per-destination meters in the web UI are not built.

### Open after the 2026-11-21 CV-staleness work

22. **Revisit empty analysis after a processor change if it causes trouble.** Non-frame ticks now
   read empty analysis from a `/use/preprocess` change until the new processor's first frame
   (option (a)). The alternative, (b), only skips the stale frame tick and lets non-frame ticks keep
   reading the last analysis, stale or not. Chosen on reasoning; not yet heard in a show that
   switches processors mid-cue. `docs/lua-core-health-check.md`.
23. **Should `cvgl_tests` fail when a fixture cue throws?** The fixture cue threw on every frame
   tick for as long as its stale `get_num_contours` call existed, and the suite still passed.

### Open after the 2026-12-09 parameter-thread work

24. **Cue output from two ticks can arrive out of order.** Every tick sends after releasing
   `m_luaLock` (`CueRunner::sendOutput`; the frame path in `LuaCoreProcess::processMapping`), so a
   tick on one thread can send after a later tick on another. A parameter can end on the older
   value, and on the SC side a later `/n_free` can reach scsynth before an earlier `/s_new`,
   leaving a synth running that nothing frees. The window is the few microseconds between the
   lock's release and the send. A possible fix: take a send-order lock before releasing
   `m_luaLock` and hold it through the send, so sends keep tick order while the next tick runs Lua.

### Open after the 2026-12-14 build portability work

25. **Recording works on macOS only.** `Recorder` pipes frames to an `ffmpeg` it spawns, with
   VideoToolbox encoders, and refuses outside macOS. A cross-platform recorder could write through
   OpenCV's `cv::VideoWriter`, or keep the `ffmpeg` pipe with an encoder chosen per platform.
26. **No camera probe outside macOS.** `camera_probe` reads device names from AVFoundation. A
   Linux one would list the V4L2 devices (`/dev/video*`) with their names and formats.
27. **Linux is not built or tested.** The code has Linux paths (GL context, frame pacing without a
   display link, DeckLink's Linux SDK), but no recent Linux build. Expect missing standard
   `#include`s that Apple's library supplies transitively. The Linux GL branch asks for 4.6 where
   every shader is `#version 330 core`; 3.3, as on macOS, would run on more machines.

### Resolved

- ~~Reserved keys collide with event payloads~~ — metadata is `_`-prefixed.
- ~~Legacy lookup family / three return shapes~~ — removed in favour of
  `seq:at` and `cursor:at`.
- ~~`getEventsFast` aliasing hazard~~ — method removed; `copy` opt on cursors.
- ~~Step-pattern constructor~~ — `Sequencer.fromSteps`.
- ~~`map` can't remap time~~ — `seq:mapTimes`.
- ~~O(n) `seqLookup` scan~~ — `seq:at` binary-searches; cursors walk in O(1).
- ~~Migrate the cues~~ — both done and verified.
- ~~Pool buffers are not tracked in `nodeResources`, so the Janitor's buffer
  reclamation doesn't apply to them~~ — pool slots now have their own ownership
  map, released in `onNodeEnd` and therefore by the Janitor too (2026-08-06).
