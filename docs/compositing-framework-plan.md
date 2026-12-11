# Compositing framework (fields, targets, operations; analysis stages) — plan

Status: **in progress** (design from 2026-11-23). Built: G1, G2-mask, G2-combine, C1, G2, G2-tex,
G3, G3-mix, G4 (2026-11-23 to 2026-11-27), G5 (2026-12-10), C2 and C3 (2026-12-11); see each "as
built". W's first part, the GL patch, is built too (2026-12-11). Next: the rest of W, then C4 (several
analyses). Replaces stage 2 (flow smear) of
`docs/gl-feedback-plan.md`, which becomes step G1 here.

Renamed 2026-12-06, after this plan was written: "wanted" became "in use" in the code
(`wantedCvTextures` -> `cvTexturesInUse`, `wantedCameras` -> `camerasInUse`, `flowWanted` ->
`flowInUse`, `setWantedTextures` -> `setTexturesInUse`, `m_wanted` -> `m_textures_in_use`,
`m_publish_wanted` -> `m_publish_in_use`, `m_camera_wanted` -> `m_camera_in_use`). The text below
keeps the old names.

Changed 2026-12-10, after G5: **a target's name in `/gl/chain` starts with `_`** (`_input`,
`_strokes`), and any other word must be an operation, else it is ignored and warned about. Before, a
misspelt operation became an empty target silently, and a new `.fs` file took over any target of its
name. Decided against: marking the operations instead (as G4 item 2 already decided), because an
operation's name is also its address (`/gl/feedback/decay`), while a target has none. The text below
keeps the unmarked names.

Moved 2026-12-10: `src/gl/Scene.*`, `StandardShaderSpecs.hpp` and `IsfOperation.*` are in
`src/gl/scene/` (with `Scene.cpp` split by area, `docs/scene-split-plan.md`); `GLWindow`, `Views`
and `Recorder` are in `src/gl/window/`. Four areas of `Scene` became classes there: `ShaderLibrary`
(specs, shader files, reload), `UserOperations` (`m_ops`, `loadOperations`'s body, the draw half of
`runUserPass`), `FlowField` (the flow pass) and `Sources` (camera and CV textures, placements).
Paths and names below are as written.

## Goal

A framework for many pieces, not one effect:
- Optical flow pushing material around: Andrew Benson's `ab.hsflow`/`ab.repos`, datamosh.
- Analysis masks opening views into another target, and the inverse.
- Several analyses of one frame, merged into one result or side by side.

## Decided (in discussion, 2026-11-23)

- Design the whole framework before building stage 2, so stage 2's interfaces are the framework's.
- All flow sources are wanted: GPU normal flow on camera-frame pairs, on loop targets, and the CPU
  DIS field from `ProcessorDenseFlow`.
- **Staleness (decision 3):** a vector field reads zero once it is older than one fixed timeout,
  **1 s**, whatever its source's rate. Not 0.25 s: the processor runs inside the camera submit lock,
  so the displayed frame updates only as fast as the active processor, and a heavy one can fall
  under 4 fps. A stopped source stops pushing; the image does not
  jump, only further motion stops. `/video/movie/hold` never triggers it, because a held video re-delivers
  the same frame and that pair's flow is zero anyway.
- **Stage-2 parameters (decision 4):** `displace` has one `amt` (the 2021 `hsflow_scale *
  repos_amt`); `flow` has `radius` and `lambda`; `repos_scale`, `repos_bias` and `flow_mix` are
  dropped. `radius` is a fraction of the flow input's **height**, so the gradient offset is
  isotropic: `radius` texcoords vertically, `radius * h / w` horizontally. It does not depend on
  the flow's working resolution.
- **G1 parameters accepted** (2026-11-23). `/flow/height` added after, on the question of the
  hard-coded 270, and accepted as specced before the build. The legacy `servers/animism` show will be ported onto this
  framework, so `flow_repos.fs` goes; the 2021 version stays in history for the port.
- **Per-processor masks to play with**, 1-2 processors at a time (2026-11-23). Every processor
  already makes one mask (`setMask`), but only the active one runs and its mask only reaches the
  `Mask` overlay. This is C1 (each processor's mask published as a field) plus C3 (several
  running at once). One or two at a time is the **typical** case, not a cap: a general N-stage
  graph stays in scope for multilayered analysis, though it is harder to work with in practice.
  So: build and test the one-or-two case first, keep the graph general, and make the common case
  short to write (decision 1).
- **Both flow formulas (G1):** `flow` has a `method`: Benson's hsflow (an edge signal: brightness
  change times edge direction, so edges push and flat areas do not) or true normal flow (a
  displacement, bounded by `radius`, on the same scale as DIS). See the G1 spec.

## Decided (in discussion, 2026-11-24)

- **"Mask", not "matte"**, everywhere in this plan: one word with the CV side's mask products.
- **`feedback` has two mask inputs, one per gain, both optional (absent = 1).** The gains are
  renamed: `/feedback/in` -> `/feedback/pregain`, `/feedback/scalar` -> `/feedback/fb`; each mask
  and its `invert` sit under the gain they scale (`/feedback/fb/mask`, `/feedback/fb/invert`). The
  `fb` mask is not a second multiplier: it is the existing per-frame `k` (from `decay` or `fb`)
  varied per pixel.
- **Erase becomes a mask on `fb`.** How hard the edge is and what triggers it (luma, motion)
  belong to the producer, not to `fb`.
- **The `fb` mask has its own time base, and no second fade** (design A): `fb * m^(60 dt)` per
  pixel, the mask being what survives each 1/60 s. Mask 0 clears at once, under a hold too; at
  60 fps it is the experiment, at other rates the same per second. The clock is the render `dt`,
  as for `decay`. A second fade time for the masked areas (design B) is deferred to To explore
  later: its one gain, a slow erase, was not a good enough reason for a second fade now.
- **Where a producer has nothing to measure, the mask has no effect.** Nothing drawn, for
  `lumakey`; outside the camera image, for `motion`. A separate producer can key on presence later.
- **`invert` per input**, so one mask serves both senses. The value flips; "no data" does not
  (G2-mask spec: coverage).
- **`motion` is in G2-mask** (was Open decisions 7).
- **The parameter registry plays the SynthDef manifest's part** (`synth_controls.lua`): it lists
  each operation's controls, and running instances are addressed like nodes, which the chain and
  `patch.lua` system already models. Open decisions 8 stays deferred to W.
- **Selection before W: string parameters naming the mask.** An unknown name warns once and acts
  as no mask. The luma key becomes a producer with fixed addresses; `/feedback/key/*` is removed,
  with no shim. (The addresses themselves were left to the spec.)
- **W's target shape is `lua-lib/lib/sc/patch.lua`'s:** expressions build a stage list, which
  becomes messages. An ordered "create, then connect" in one bundle is possible, as SC does it
  (Wiring, below).
- **The target-blend operation is `mix(a, b, mask)`**: it is GLSL's `mix`, per pixel, on all four
  premultiplied channels; the operation is the routing (which targets, which mask, where to).
  `lumakey`'s `mix` parameter is no clash: parameter names belong to each operation.
- **GL operations read as SynthDefs** (Model, below): shader program = def, pass instance = node,
  texture = bus.

## What exists (read 2026-11-23)

GL:
- Stage 1 loop (`cvglScene::render`): drawables flagged `/<prefix>/feedback` are drawn into layer
  `L`; `feedback.fs` puts `L * in` over `fb[n-1] * k`; then the screen pass. Two destinations
  only: the screen and `L`.
- Drawables are registered at scene init only; Lua draws through fixed drawables (`LuaShape`,
  `LuaBezier`). Nothing creates a drawable or target at runtime.
- The camera frame is uploaded every render frame (`uploadFrameTextures`) into one texture, which
  the next upload overwrites. The `Frame` quad flips Y (`cvglScene.cpp:108`). The GL thread is not
  told when a new camera frame arrived: `swapFrameBuffers` reports nothing, and no timestamp travels
  with the display frame.
- The processor's mask is cached as 8-bit BGR (`cacheMaskFrameForDraw`) and drawn only as the
  `Mask` overlay drawable; nothing samples it.

CV:
- One active processor (`/use/preprocess`, with a generation counter for stale geometry).
- `cvglCV::processFrame` runs on the camera thread behind a try-lock, so one frame is in
  preprocess at a time and the rest are dropped. `process()` runs synchronously there.
- Contour analysis goes to a 4-thread pool, which drops a frame's analysis when 4 are queued.
- `ICVProcessor` fuses five roles:
  - image-to-image analysis;
  - choosing which image contours are found in;
  - the display mask;
  - the per-contour stat layers;
  - tracking state (`m_prev_data` and `m_id_used` live in the processor).
- Anything else a processor computes is dropped. DenseFlow's DIS field (CV_32FC2, at analysis
  resolution) is split into `flow_x`/`flow_y` for per-contour stats, then discarded.
- Delivery has two paths:
  - The geometry callback publishes to GL through a `SwapBuffer`.
  - Then tracking runs, and the mapping callback calls `CueRunner::frameDataToLua` under the Lua
    lock: **one `"frame"` tick per analysis result**. Other ticks read the latest result
    lock-free.
- `AnalysisData::frame_time` is `system_clock::now()` at submit.
- Lua reads stats by layer name or index (`layer_name(i)`, per-contour mean).
- Two processors carry state across frames: Difference (background model, a clone of the
  previous frame) and DenseFlow (the previous frame).
- Pending CV settings from a cue's `init` are applied on the camera thread before the next
  preprocess. That is the precedent for applying a graph change on a frame boundary.

## Model

### GL: fields, targets, operations

- **Field**: a texture that operations read and nothing draws. Three kinds:
  - *mask*: 1 channel, 0..1;
  - *vector*: 2 channels, a velocity (see Timing);
  - *image*: RGBA.

  A field comes from the camera frame, a CV product, or a GL operation that writes a field.
- **Target**: a render target that drawables are drawn into, premultiplied RGBA32F like stage 1's
  (RGBA16F from G3 item 8: only the accumulating loop pair needs 32F).
  A drawable names its target, which generalizes the `/<prefix>/feedback` on/off flag. `screen` is
  the implicit final destination. Called "layer" until 2026-11-26 (G2-tex item 11, which gave
  "layer" to the drawables that place a tex); sections written before keep the old word, meaning
  the loop's input (`input()` in code from G2-tex) or a G3 target.
- **Operation**: a fullscreen pass that reads fields and targets and writes a target or a field.
  The first set:
  - `feedback(in, pregain, fb, decay)`, each gain with an optional mask (absent = 1): stage 1.
    The loop's buffer pair belongs to the operation, so there can be several loops. The `pregain`
    mask gives a per-pixel feed-in, the `fb` mask a per-pixel `k` (G2-mask spec).
  - `lumakey(in, target, tol, fade, mix)`: writes a mask, 0 where `in`'s luma is near
    `target` (G2-mask spec; `target` renamed `luma`, G3 item 9).
  - `motion(field, tol, fade, mix)`: writes a mask, 0 where the field's speed is below `tol`
    (G2-mask spec).
  - `displace(target, field, amt)`: Benson's repos. The target is resampled at
    `x - amt * v * dt`. Applied to a feedback operation's previous buffer, this gives smear and
    datamosh; it can also be applied to any target.
  - `flow(a, b, radius, lambda)`: GPU normal flow (`ab.hsflow`) between two images; writes a
    vector field. It runs when its input changes (a new camera frame), not every render frame.
  - `mix(a, b, mask)`: a mask opening a view into another target. Swapping `a` and `b` gives the
    inverse. GLSL's `mix`, per pixel (named `matte` before the rename). G3 item 7 makes the weight
    an `amount` with an optional mask, for a dissolve.
- Every operation names its own inputs. There is no global flow source and no global mask.
- Datamosh, in these terms: a feedback loop that never fades (`fb` 1), with `pregain` 0 except
  for a moment to bring in a fresh image, and a `displace` by the live flow every frame. With
  `pregain` masked by `motion`, fresh image enters only where there is movement (or only where there
  is none).

### GL operations read as SynthDefs (discussed 2026-11-24)

The GL side has the SC layer's shape, which this plan already borrows from (`sc_lib.chain`'s
earlier-only and dangling-connection rules; W's target is `patch.lua`):

| SC | GL |
|---|---|
| SynthDef, preloaded at boot (`~preloadAllSynthDefs`) | shader program, compiled once per `ShaderSpec` at scene init |
| node: one instance with its own controls | pass instance: its own `Attributes` (`createAttributes()`) |
| control, set by `/n_set` | uniform, set from a parameter |
| the def's controls (`synth_controls.lua` manifest) | `bindParameters()`: relative names, ranges, descriptions |
| bus; the chain bus pool, allocated at boot | texture; a pool of render targets |
| chain group: list order = execution order | pass order within a frame |
| `linkCopy`, added by the framework where one bus cannot serve | a mapping pass where a camera-space field feeds a screen-space operation |

- `ShaderSpec` already has the split: drawables sharing a spec share one program (the renderer
  looks programs up by spec name), and each drawable has its own `Attributes`. Operations need no
  change to what `ShaderSpec` is.
- Where it does not carry over:
  - A pass costs more than a node: it writes and re-reads a full-screen target. Probably a
    fraction of a millisecond at 1080p (not measured), so tens per frame are affordable; a pass
    per `*` and `+` of a `patch.lua`-style expression is not.
  - Per-pixel operations (`mix`, a key, a multiply) could be fused into one generated shader, as
    UGens are inside one SynthDef. Operations that read neighbouring pixels (`displace`, `flow`, a
    blur) need their input finished first, so they are pass boundaries, as a delay needs a
    buffer. Proposal: one pass per operation; fuse only if measured.
  - A width bakes into a SynthDef; a shader samples any texture format as a `vec4`, so the field
    kinds are a convention to check, not something compiled per width. Space (camera or screen)
    has no SC counterpart.
- What W then needs is narrow (Open decisions 8):
  - instances created from Lua at runtime: `createAttributes()` plus the textures in and out;
    nothing compiles;
  - render targets from a pool allocated up front, like the chain bus pool, but reallocated on a
    window resize, which buses never are;
  - controls addressed per instance, the instance named in the message as `/n_set <id>` names a
    node. That is not a workaround for the registry being built once: the registry is the defs'
    manifest (`bindParameters()`, like `synth_controls.lua`), and instances are nodes, which the
    chain and `patch.lua` system already models.

### CV: stages, products, contour sets

- **Stage**: turns an image into named **products**, once per analyzed frame. This is today's
  processors with the contour role taken out. A product has a name and a kind:
  - mask: 8U;
  - scalar: 32F;
  - vector: 32FC2, camera texcoords per second (fractions of the frame's width and height) between
    this analyzed frame and the previous one, converted by the stage that measured it. (Was pixels;
    changed 2026-11-25, C1 item 4, so `/resize` and the frame rate do not change what it says);
  - labels: 32S.

  A stage can read earlier stages' products (DIS magnitude becomes a motion mask), with the same
  earlier-only rule as `sc_lib.chain`: list order is execution order, so a cycle cannot be
  written. State a stage keeps across frames is its own, not a graph edge.
- **Mask algebra**: `and`/`or`/`minus`/`max` of masks into a new mask product, before contours.
- **Contour set**: contours found in one mask product, stats measured over any products, and
  tracked, with IDs per set. It takes over the tracking state that lives in `ICVProcessor` today.
- A CV product that a GL operation reads becomes a field of the same name.

### Merging analyses: three meanings, one factoring

1. **A combined threshold:** contours of motion AND foreground. Mask algebra, then one contour set.
2. **Features from other stages:** contours from Basic's threshold with stats over the DIS flow,
   which gives per-blob velocity. DenseFlow measures flow per contour today, but only on its own
   motion blobs.
3. **Side by side:** body contours and motion blobs as two tracked sets, and each set's mask is
   also a GL mask field.

The alternative is a composite processor (one `ICVProcessor` running child processors). It gets
(1) cheaply, but each combination is C++, it keeps one contour set, and the products stay trapped
inside. It is open whether to build it as a step on the way (decision 5).

### Spaces

- CV products are in camera-image space at analysis resolution; targets are in screen space.
- A camera-space field is sampled through the `Frame` quad's mapping (letterbox plus the Y flip),
  held in one uniform, so an analysis lines up with the frame wherever the frame is drawn. Vector
  components are rescaled and y-negated in the same step.
- GPU `flow` on camera frames runs in camera space too, at a reduced resolution. That makes it
  a `displace` input in the same space as DIS (with the `amt` scale caveat under Timing).
- Flow on targets (loop content) is in screen space and needs no mapping.

### Timing of vector fields

Every vector field is a **rate per second**, in its own space's texcoords (camera space for camera
flow and DIS, screen space for flow on targets). `displace` maps it to screen texcoords
(y up) and applies `amt * v * dt` every render frame, where `dt` is stage 1's render frame time.
DIS and normal flow are true velocities, so `amt` 1 means "content follows the measured motion".
The hsflow method is an edge signal per second, not a displacement, so its useful `amt` is on a
different scale (about 0.1 reproduces 2021).

| Source | Converted to velocity by dividing by |
|---|---|
| DIS | the time between the two analyzed frames (`frame_time` difference; it varies, because frames drop) |
| GPU flow on camera frames | the time between the two camera frames. The GL side has to learn when a new frame arrived; it is not told today. |
| GPU flow on targets | the render `dt` |

- A field is held until it is replaced. Motion then stays smooth at render rate between updates,
  at any frame rate. `amt` is a plain gain; nothing like `computeK` is needed.
- It is approximate: normal flow is a heuristic, not a calibrated displacement, and it saturates
  once motion per interval exceeds `radius`.
- **A held velocity outlives its source.** If the camera stops or a stage is removed, displacement
  would continue forever, so a field older than a fixed timeout reads zero (decision 3, Decided).

### CV threading

- A frame's stages run in parallel on the pool. Each stage stays serial with itself, because the
  stateful ones need frames in order. Contour sets then run in parallel, followed by one join.
- One **result bundle** per analyzed frame: every contour set, the GL-bound products, `frame_time`
  and the interval. One `"frame"` tick per bundle, not one per contour set.
- `every: N` on an expensive stage (MobileNet) holds its last product on the other frames. A stage
  slower than the frame interval still stalls the join; a fully separate rate per stage is later.
- To measure before trusting parallelism:
  - OpenCV already parallelizes internally (`cv::parallel_for_`), so stages on our pool may
    compete for the same cores.
  - Whether UMat actually uses OpenCL on this Mac.
  - DIS cost at analysis resolution.
  - The cost of uploading an RG32F field every frame.

### Wiring (decision 1)

- Proposal: both graphs are data. Lua tables are set from a cue's `init` and applied whole at a
  frame boundary, like pending CV settings today. `config.json` may hold a default.
- Names are `[a-z0-9_]`, because they become OSC addresses (`/target/<name>/...`).
- An operation naming a missing field or target is a dangling connection: warn once, drop that
  connection, build the rest (`sc_lib.chain`'s rule).
- **W's target shape** (decided 2026-11-24): like `lua-lib/lib/sc/patch.lua`, expressions build a
  stage list, which becomes messages. Not built. G3's `/chain` string is the hand-written form of
  that list, as `p:stages` builds `sc_lib.chain`'s (2026-11-26).
- **Ordering.** A graph change is "create, then connect", in that order, in one bundle. `MapOSC` is
  an unordered map (the same address twice in one tick keeps the last), so it orders nothing
  itself. SC has the same problem and solves it: `core.lua`'s `prefix()` numbers each message
  (`/sc/<00000>/<addr>`) and `processSCMessages` collects and sorts by that number. W's wiring
  would be ordered `/gl/<n>/...` batches with their own GL-thread consumer. Live values of the
  fixed operations (`/feedback/*`, `/flow/*`, `/lumakey/*`, `/motion/*`) stay plain registry
  parameters. An instance created at runtime is addressed as SC addresses a node: its def's
  controls are the registry's manifest, and the message names the instance (Open decisions 8).

What W has to live with (read 2026-11-24):
- A cue's `out:add` and external OSC reach the same registry setters (`sendOSCBundle` is
  `setMainParams`, then `routeCueOutput`: `/sc/` to scsynth, `/<destination>/` over UDP, anything
  else dropped with a warning).
- The registry is built once, before the UDP reader starts, and read-only after: no address can be
  named at runtime. So `/target/<name>/...` needs fixed named slots, or the name as an argument;
  the SynthDef reading (Model) points to the argument.
- Setters run on any thread (analysis worker, UDP, MIDI, timer, key, ImGui). A string or a
  structure handed to the GL thread goes through a lock, as Lua geometry does
  (`m_lua_geometry_lock` and a dirty flag in `cvglScene.cpp`).
- A cue's `init` output is applied twice (as pending CV settings, then in the tick), and cues
  hot-reload, so every setter must be idempotent.
- A new top-level prefix (`/gl/`, `/lumakey/`) must not be an `osc.destinations` name.

## Staging

Each step is usable on its own.

- **G1.** `displace` plus GPU `flow` on camera frames, inside the existing loop, with no CV change.
  This is the refactored stage 2. It needs: the GL side knowing when a new camera frame arrived and
  the interval since the last one; the previous camera frame kept on the GPU; the camera-space
  mapping.
- **G2-mask.** GL side only, ahead of C1: mask fields, two producers (`lumakey`, the luma-key
  experiment reshaped; `motion`, from the G1 flow field), and `feedback`'s `pregain` and `fb`
  reading masks by name. No CV change. See the G2-mask spec. Built 2026-11-24 (G2-mask as built).
- **G2-combine.** A `mask_combine` producer (two masks, an op), and the mask table made an ordered
  list with earlier-only reads. See the G2-combine spec. Built 2026-11-24 (G2-combine as built).
- **C1.** Products come out of processors: named texes, and the active processor's texes reach GL's
  four cvimage layers. Still one active processor. DenseFlow's field does not go to GL (item 7); GL's own
  OpenCV DIS (`/flow/method 2`, run in `cvglScene`'s flow pass) is unaffected. In discussion: see
  C1 (in discussion). Specified: see the C1 spec. Built 2026-11-25 (C1 as built).
- **G2.** The step after C1 (C1 item 8, 2026-11-25): CV texes into the scene's mask table through a
  mapping pass, so the loop's `pregain`/`fb` can name one. CV's DIS field into `displace` is deferred
  (C1 item 7): GL's own DIS on the display frame (`/flow/method 2`) stays the effect's DIS.
  Specified 2026-11-25: see the G2 spec. Built 2026-11-25 (G2 as built).
- **G2-tex** (name provisional; added 2026-11-25 from the C1 discussion, item 5). Every tex in one
  lookup: GL masks and camera texes join C1's CV texes. A consumer places a tex by its space
  (camera or screen), so a `/layer/N/` drawable can show a GL mask. Camera texes: `processFrame` keeps every
  wanted camera's latest frame, uploaded as a tex; a crossfade is a `mix` of two (what the legacy
  Animism app's `/overlap/cameras` did on the CPU). Shapes filled with a tex, a shader option on
  the shape drawables. In discussion: see G2-tex (in discussion). Specified 2026-11-26: see the
  G2-tex spec. Built 2026-11-26 (G2-tex as built).
- **G3.** Named targets plus `mix`; drawables are routed by target name, replacing the on/off flag.
  Shapes rendered into a tex are these targets. Targets and operations in one ordered list,
  `/chain`; drawables routed by `/<prefix>/to`; the loop a stage shown by a layer. Agreed
  2026-11-26: see G3 (in discussion), item 10. Specified 2026-11-26: see the G3 spec. Built
  2026-11-27 (G3 as built).
- **G3-mix.** `mix(a, b, amount)`, on top of G3 (G3 item 7). Specified 2026-11-27: see the G3-mix
  spec. Built 2026-11-27 (G3-mix as built).
- **G4** (name provisional; added 2026-11-27 from To explore later, user shader operations). Fragment
  shaders loaded from folders at boot, each an operation in `/chain` with its parameters from its
  ISF header; the built-in shaders read from those folders too, nothing embedded. Discussed: see
  G4 (in discussion). Specified 2026-11-27: see the G4 spec. Built 2026-11-27 (G4 as built).
- **G5** (name provisional; added 2026-12-10, G4 item 8). Persistent buffers for user operations: a
  file reads its own last frame, so a trail or echo is a shader file beside the loop. Discussed:
  see G5 (in discussion). Specified 2026-12-10: see the G5 spec. Built 2026-12-10 (G5 as built).
- **C2.** Contour sets separated from stages: tracking moves out of `ICVProcessor`; stats can come
  from any product. Specified 2026-12-11: see the C2 spec. Built 2026-12-11 (C2 as built).
- **C3.** Several stages per frame, mask algebra, several contour sets; the Lua API for named sets.
  Starts (chat, 2026-12-11) with separate OSC addresses per processor, because `/cv/thresh` sets
  five at once (Basic, Canny, Difference, DenseFlow, TextureEnergy); built 2026-12-11, see "C3 spec,
  addresses". Then Basic's contours with DenseFlow's flow stats: built 2026-12-11, see "C3 spec,
  several processors". Closed there (chat, 2026-12-11): several contour sets became C4, and mask
  algebra waits for a depth camera.
- **W.** Wiring from Lua. Next (chat, 2026-12-11): before C4, because it settles how instances are
  named and addressed. Starts with the GL patch, over one of each operation; several of one are
  parked. See "W: the GL patch" and "GL patch spec".
- **C4** (name provisional; added 2026-12-11). Several analyses in parallel, each a camera with its
  own processors, settings, contours and tracking. See "C4 (in discussion)".
- **Output** (added 2026-11-28): a fixed-size screen the window only shows, then a fit per source
  ("Several video sources") and recording ("GPU-to-CPU readback"), both from To explore later.
  Its own doc: `docs/output-plan.md`.

Later: a separate rate per stage; several cameras as stage sources (now C4; today only the `/use/camera`
camera reaches `cvglCV::processFrame`: `processFrame` drops every other camera's frame; corrected
2026-11-25, this line said they race for the submit lock); relations between contour sets.

## G1 spec

Status: **landed** (2026-11-23), `cvgl_tests` green including tests 1-9 below; the manual dev-cue
check on a live camera is not yet done. Builds on stage 1 as built (`docs/gl-feedback-plan.md`).
See "G1 as built" at the end of this section.

### What it does

Inside the stage-1 loop, the previous buffer is resampled along a vector field before it is faded.
The field is computed on the GPU from the last two camera frames the GL thread displayed, each
downsampled to luma on the CPU. The CV analysis pipeline is unchanged; `cvglCV`'s display double
buffer gains a capture time. Flow does not read the `Frame` drawable's texture, so `/video/enable`
(which only stops that upload, freezing a still-enabled frame) and flow do not affect each other.

### Parameters

| Address | Type, range | Default | Read by |
|---|---|---|---|
| `/feedback/displace/amt` | float, -2..2 | 0 | feedback pass; `amt` != 0 is also what makes flow run |
| `/flow/method` | int, 0..1 | 0 | flow pass: 0 hsflow, 1 normal flow |
| `/flow/radius` | float, 0.001..0.1 | 0.01 | flow pass: gradient offset, fraction of the frame height |
| `/flow/lambda` | float, 0..2 | 0.5 | flow pass: regularizer, in contrast² (edges of contrast below √λ are damped) |
| `/flow/height` | int, 32..2160 | 270 | flow size: rows the frame is area-resized to, capped at the frame's own height (never upscaled) |

- `height` trades detail for noise, not reach: `radius` is a fraction of the height, so how far
  the flow sees does not change with it. Lower averages away sensor noise, which normal flow
  amplifies (it divides by the gradient); higher gives sharper flow boundaries. The GPU cost is
  small at any size; the CPU side is a resize and grey conversion plus an 8-bit upload (about
  2 MB at 1080p). 270 is a starting guess, not measured. Changing it reallocates the targets and
  forgets the frame pair.

- `amt` 0 leaves stage 1 exactly as it is. `amt` lives in `FeedbackShaderSpec::Attributes`
  (`bindParameters` name `displace/amt`). `method`/`radius`/`lambda` live in a scene-owned
  `FlowShaderSpec::Attributes` bound under `flow/`, like `feedback/`.
- `lambda` 0.5 is 2021's 2 rescaled to the averaged gradient below (Benson sums two frames'
  differences unaveraged; the two forms are identical with λ/4). Normal flow usually wants it much
  smaller (around 0.01). One `lambda`, one meaning, for both methods.
- `/flow/*` moves under the operation's name when operations are named (W).

### Flow (GL thread, in `cvglScene::render`)

Targets, scene-owned (`cvglFlowTargets` in `cvglFramebuffer.hpp`; scene, not context, because they
are sized by the camera frame, not the window): luma textures `cur` and `prev`, `GL_R8`, uploaded
from the CPU, no mipmaps; field, a `cvglFramebuffer` at `GL_RG16F`. Size: height
`min(/flow/height, frame height)`, width rounded to the frame's aspect. Reallocated when the frame size
changes, which also forgets the previous frame and the field.

Camera space: texcoords of the frame texture, `(col/w, row/h)`, row 0 = the image's top. A field's
+y is toward the image's bottom.

On arrival (`newCameraFrame`, below), when flow wants the frame:
1. `cv::resize` to the flow size (`INTER_AREA`; none when the frame is already that size), then
   `cvtColor` to grey (0.299/0.587/0.114). Resize first: fewer pixels to convert. Rows unflipped.
2. Swap `cur`/`prev` **with their capture times and valid flags** (a texture and its time never
   part), upload the grey frame into `cur`, `cur` time = this frame's, `cur` valid, mark pending.

When flow does not want the frame: `cur` and `prev` invalid (forgotten), nothing pending.

In `render`, a pending frame is consumed on every call:
3. Loop active and ready, both valid, and `0 < cur time - prev time <= 1 s`: flow pass
   (`flow.fs`) into the field; record the field's write time. Otherwise no field from this pair.
4. Loop not active or not ready: `cur` and `prev` invalid, so a later pair never spans frames flow
   did not see.

Flow pass, at each texel `u` (I0 = `prev`, I1 = `cur`; offsets `ox = (radius * h/w, 0)`,
`oy = (0, radius)` in texcoords, so both span `radius` of the height):
```
c = I0(u) - I1(u)
g = 0.5 * ( (I1(u+ox) - I1(u-ox)) + (I0(u+ox) - I0(u-ox)),
            (I1(u+oy) - I1(u-oy)) + (I0(u+oy) - I0(u-oy)) )   // contrast across the stencil
method 0 (hsflow): d = c * g / sqrt(dot(g,g) + lambda)
method 1 (normal): d = 2 * radius * c * g / (dot(g,g) + lambda), length clamped to radius
                   // (for a ramp shifted by delta with lambda -> 0, d = delta)
a zero denominator gives d = 0, never NaN
field = vec2(d.x * h/w, d.y) / interval        // camera texcoords per second
```
`d` is in frame-height units per interval, which is what makes `radius` and the field isotropic.
Sign: an image moving right gives field x > 0; moving toward its bottom row, field y > 0.

### Arrival (when the GL thread learns of a new frame)

- `cvglCV`: `processFrame` stores `frame_timestamp` with `m_frame_back` under `m_frame_lock`;
  `swapFrameBuffers` swaps it with the frames and **returns whether it swapped**;
  `analysisFrameTime()` returns the front frame's capture time (GL thread only, like
  `analysisFrame`). The interval is measured between capture times, not on the GL thread: GL
  sees frames only at render-frame boundaries, so a 30 fps camera at 60 Hz would read as 17 and
  50 ms alternately.
- `takeNewFrame` returns what `swapFrameBuffers` returned.
- `void cvglScene::newCameraFrame(const cv::UMat &frame, double captureSeconds)`: decides once,
  here, whether flow wants the frame (loop enabled and `amt` != 0), then steps 1-2 or the forget
  above (`getMat` only after the resize). Accepts what `cvglTexture::setTexture` accepts (BGR or
  single-channel 8-bit). Its upload sets `GL_UNPACK_ALIGNMENT` 1 and restores it.
- `draw()`: inside the `!m_draw_black && m_scene` block, before `render`, when `takeNewFrame`
  reported a swap: `m_scene->newCameraFrame(m_cv.analysisFrame(), seconds)`, `seconds` being
  `analysisFrameTime()` as `duration<double>` since its epoch. Frame and mask uploads unchanged.
- `draw()` swaps at most once and renders once, so one arrival per render. If two ever arrived,
  the pair would still be consistent (the second with the first), since times travel with
  textures.

### Displace (in the feedback pass)

```
u = screen_to_cam * vec3(Texcoord, 1)         // mat3 uniform
p = Texcoord
if (step != 0 && u inside [0,1]^2)
    p = Texcoord - step * (vel_to_screen * texture(field, u).rg)   // mat2 uniform
prev = p inside [0,1]^2 ? texture(prev_tex, p) * keep : vec4(0)
FragColor = layer + prev * (1 - layer.a)       // unchanged
```
- `step = amt * dt`, set by the scene each active frame, and **0** when there is no field or it
  is older than 1 s (scene time: `dt` summed on every `render` call). The field is forgotten
  whenever the frames are (not wanted, step 4) and on the first active frame after an inactive
  one, as stage 1 clears its buffers: an old field never comes back when `amt` is raised again.
- `screen_to_cam`: screen texcoords to `p = 2s - 1`, through the inverse of `transform`'s 2D
  affine part (its x/y columns and translation: what the renderer applies to the `Frame` quad),
  to the `Frame` quad's texcoords `((q.x + 1)/2, (1 - q.y)/2)` (the Y flip). `vel_to_screen` is
  the inverse of its linear part. Computed in C++ each active frame from `render`'s `transform`.
- Outside the frame (letterbox bars), nothing is displaced. A displaced read from outside the
  buffer is transparent, not edge-clamped: clamping would drag the border colour inward.
- Field texture unit 2. Field and luma targets `GL_LINEAR`, clamp to edge.

### Code touched

- `include/cvglCV.hpp`, `src/cv/cvglCV.cpp`: capture time beside the display buffers,
  `bool swapFrameBuffers()`, `analysisFrameTime()`.
- `servers/lua_core/cvgl_lua_MainProcess.{h,cpp}`: `takeNewFrame` returns swapped; `draw()` as
  above.
- `include/cvglFramebuffer.hpp`: `cvglFlowTargets` (two `GL_R8` textures, `GL_LINEAR`, clamp to
  edge, each with its capture time and valid flag; one `GL_RG16F` `cvglFramebuffer`);
  `cvglFramebuffer`'s format comment widened to the RG format.
- `src/gl/StandardShaderSpecs.hpp`: `FlowShaderSpec` (registered in `defineShaderSpecs`);
  `FeedbackShaderSpec` gains `amt` and the per-frame `step`, `screen_to_cam`, `vel_to_screen`,
  field unit.
- `src/gl/cvglScene.{hpp,cpp}`: flow state, `newCameraFrame`, the flow pass in `render`,
  `flowFieldTexture()` (read-only, for tests, like `feedbackTexture()`), `flow/` params.
- `src/shaders/flow.fs` new; `feedback.fs` edited; `flow_repos.fs` deleted (the legacy
  `servers/animism` app, off by default, loads it from disk; it stays in history). Re-run
  `cmake -B build`.
- The flow pass draws with blending off; pass 1's `bind()` re-enables it.

### Tests (`cvgl_tests`, beside `test_gl_feedback`, same hidden-window harness)

Frames go in through `newCameraFrame(frame, t)`, then `render`. Patterns are integer luma ramps
(r = g = b) shifted by whole pixels, at most 270 rows so nothing is resized: 8-bit upload and grey
conversion add no error. Tolerance 10%.
1. **Direction**, both methods: a ramp shifted right gives field x > 0 at the centre; shifted
   toward the bottom row, field y > 0.
2. **Normal flow magnitude**: `radius` 0.05, `lambda` 1e-6, shift 4 px at 1/30 s: field x =
   (4/w) * 30 texcoords/s. On a non-square frame (e.g. 320x180) a shift of (3, 3) px gives
   (3/w, 3/h) * 30: equal in pixels, i.e. isotropic.
3. **Rate independence**: 2 px per 1/30 s and 4 px per 1/15 s give the same field, both methods
   (a ramp keeps hsflow linear).
4. **Displace**: a ramp put in the loop once (`scalar` 1 to hold it), then a known field: after
   N frames at `dt` the loop value at the centre has moved by `amt * v * dt * N` times the slope
   (normal method). A frame moving toward its bottom row moves loop content toward the bottom of
   the screen (the Y flip). `amt` < 0 moves it the other way; `amt` 0 changes nothing.
5. **Staleness**: no new frames after a field: content keeps moving until 1 s of scene time after
   the field was written, then stops. A pair 1.5 s apart writes no field.
6. **Letterbox**: `transform` scaling y by 0.5: content inside the frame area moves, a pixel in
   the bar does not.
7. **Edge**: a rightward field empties the leftmost columns to 0 (not edge-clamped).
8. **Forgetting**: a frame arriving while `amt` is 0, then `amt` set: the next frame writes no
   field, the one after does. A frame of a different size, or a changed `/flow/height`, writes no
   field.
9. **`Frame` untouched**: with flow running, `newCameraFrame` leaves the `Frame` drawable's
   texture as it was (read it back), which is what keeps `/video/enable` meaning what it does.

Manual (dev cue): does it look right; hsflow vs normal on a live camera; `amt` on both.

### Not in G1

A blur of the field; flow on layers; DIS as a field (G2); choosing a field by name; frames from a camera switch or a video cut are flowed like any pair
(one frame of displacement from unrelated images).

### Docs on landing

`CHANGELOG.md`; `ARCHITECTURE.md` (scene and cvglCV summaries in §2, the display buffer's
capture time); `docs/gl-feedback-plan.md` stage 2 marked landed as G1; this doc's G1 as built.

### G1 as built

Built to the spec. Where the code says more than the spec did:
- `render` forgets the frames and the field whenever `amt` is 0, even with a frame pending (the
  spec's "not wanted", checked again at render time as well as on arrival).
- The field is also forgotten when the loop's targets are reallocated (a window resize), because it
  sits in stage 1's clear condition. One frame without displacement after a resize.
- A pair more than 1 s apart writes no field and leaves an earlier field in place; that field is
  then about as old in scene time, so the 1 s rule stops it.
- `newCameraFrame` also takes 4-channel 8-bit frames (BGRA to grey); an empty frame counts as not
  wanted.
- The field is not cleared on allocation: nothing reads it before a flow pass writes every texel,
  and `cvglFramebuffer::clear` binds, so clearing in `newCameraFrame` would leave the field's
  framebuffer and viewport bound ahead of `render`'s inactive path, which draws to whatever is
  bound.
- With no field yet, unit 2 gets a placeholder (the layer texture), not texture 0: `feedback.fs`
  never reads it then, but macOS's GL checks every sampler the program declares and logs texture 0
  as "unloadable" (seen on the first feedback pass, stage-1 tests included). It logs once per
  process, so `test_gl_flow` also keeps `Frame` disabled until it has a texture: one harmless
  warning would hide the next.
- Test 9 reads the `Frame` drawable back through the screen (drawn unflagged), since the scene has
  no texture accessor.

Measured (tests 2-4): normal flow, 4 px at 1/30 s on 128 px: 0.3748 against 0.375 texcoords/s;
(3, 3) px on 320x180: (0.2810, 0.4998) against (0.28125, 0.5). Rate independence exact to the
printed digits for both methods. Displace over 8 frames: 0.3739 against 0.3752 (amt 1), 0.6259
against 0.6248 (amt -1); the Y flip as specced.

Observed live (2026-11-23, ImGui only): "getting there". The trails smear more than they follow
the motion (the liquid look is also wanted, so keep it reachable). `/video/hold` has no effect on a
camera source. Wanted later: grab the current image and use it as the colour field the flow moves
(datamosh).

Not tested: a `transform` with a flip or a translation (only identity and a y scale of 0.5). Two GL
tests in one process print `Error: The GLFW library is not initialized` while the second one
re-runs `glfwInit` after the first one's `glfwTerminate`; the tests are unaffected.

## As built: experiments past G1 (2026-11-24)

Committed because they look right live; two are departures from this plan, recorded here rather
than written into it.

- **DIS on the CPU, `/flow/method 2`** -- departure. The plan reaches DIS through C1 -> G2 (CV-side
  flow handed to GL). Built instead inside the G1 flow pass: OpenCV DIS `PRESET_ULTRAFAST` on the
  same grey pair, uploaded into the RG16F field. Seen live: the motion character wanted, where
  hsflow/normal flow were not.
- **Luma key fused into `feedback.fs`, `/feedback/key/*`** -- departure. The plan's shape is a mask
  field into the loop's `in`, with per-source keys on the drawable once there are several
  sources. Built as a single key on the whole feed-in. The G2-mask spec reshapes it.
- **Route "both", `/<prefix>/feedback` 2** -- extension of G1's bool: the drawable goes into the loop
  and is also drawn on the screen under it.
- Not tested: route 2 and erase.

## G2-mask spec

Status: **built 2026-11-24**; see G2-mask as built, below the spec. GL side only, ahead of C1: the committed luma-key experiment (`/feedback/key/*`) becomes a
mask producer, `lumakey`; a second producer, `motion`, keys the G1 flow field; `feedback` names a
mask on each of its two gains. DIS stays in the G1 flow pass.

### What it does

- A **mask** is a value and a coverage, both 0..1 (`GL_RG8`: R the value, G the coverage).
  Coverage 0 means the producer had nothing to measure there, and a consumer reads such a pixel as
  1 whatever it does with the value, `invert` included. In this step every mask is in screen-layer
  space at the loop's size, made each active frame after pass 1 and before pass 2, and only when an
  input names it.
- `lumakey` keys this frame's layer (the drawables routed into the loop) on luma, as the
  experiment did. No data where nothing is drawn.
- `motion` keys the G1 flow field on speed: 0 where still, rising to 1 where moving. No data
  outside the camera image.
- `feedback` names one mask on each gain, absent = 1:
  - `pregain` (renamed from `in`): the feed-in per pixel, `layer * pregain * m`. The experiment's
    key did this.
  - `fb` (renamed from `scalar`): the per-frame multiplier on the previous buffer, from
    `/feedback/fb` or from `decay`, becomes `fb * m^(60 dt)` per pixel. The mask is the share of the
    trails that survives each 1/60 s, on top of the loop's own fade. It replaces `key/erase`.
  - Each input has its own `invert`: the value becomes 1 - value; the coverage is untouched.
- `/feedback/key/*` and the `key_*` uniforms are removed, and `/feedback/in` and
  `/feedback/scalar` renamed, with no shim.

### Parameters

| Address | Type, range | Default | Read by |
|---|---|---|---|
| `/feedback/pregain` | float, 0..1 | as `in` now | renamed from `/feedback/in`; meaning unchanged |
| `/feedback/fb` | float, 0..1 | as `scalar` now | renamed from `/feedback/scalar`; meaning unchanged (per-frame multiplier on the trails; above 0 it overrides `decay`) |
| `/feedback/pregain/mask` | string | `""` | feedback pass: the mask on `pregain`, by name; `""` = none |
| `/feedback/fb/mask` | string | `""` | feedback pass: the mask on `fb`, by name; `""` = none |
| `/feedback/pregain/invert` | bool | 0 | feedback pass: the `pregain` mask's value as 1 - value |
| `/feedback/fb/invert` | bool | 0 | feedback pass: the `fb` mask's value as 1 - value |
| `/lumakey/target` | float, 0..1 | 0 | lumakey pass: the luma keyed out |
| `/lumakey/tol` | float, 0..1 | 0.1 | lumakey pass: luma distance from `target` that is fully keyed (value 0) |
| `/lumakey/fade` | float, 0..1 | 0.1 | lumakey pass: luma range over which the value rises to 1; 0 = a hard edge |
| `/lumakey/mix` | float, 0..1 | 1 | lumakey pass: 0 = value 1 everywhere |
| `/motion/tol` | float, 0..2 | 0.05 | motion pass: speed, in frame heights per second, below which the value is 0 |
| `/motion/fade` | float, 0..2 | 0.1 | motion pass: speed range over which the value rises to 1; 0 = a hard edge |
| `/motion/mix` | float, 0..1 | 1 | motion pass: 0 = value 1 everywhere |

- Each mask and its `invert` sit under the gain they scale. `fb`, not `scalar`, for the mask: it
  scales the multiplier whether that comes from `/feedback/fb` or from `decay`.
- `/lumakey/*` and `/motion/*` are top level, like `/flow/*`; all three move under the operation's
  name with W. Not `/mask/<name>/*`: `/mask/` is already the `Mask` overlay drawable's prefix
  (`/mask/enable`, `/mask/color`, ...). Nothing in `src/`, `include/`, `servers/lua_core/` or
  `lua-lib/` registers `/motion/`, `/feedback/fb` or `/feedback/pregain`, and no
  `osc.destinations` entry in `proj/*/config.json` is called `lumakey` or `motion` (checked
  2026-11-24).
- `mix` defaults to 1, not the experiment's 0: choosing the mask is now the on/off, and `mix` fades
  the key in.
- Both inputs may name the same mask; it is made once per frame, and they share its settings. Each
  inverts on its own, so one `motion` pass serves fresh image where moving on `pregain` and erase
  where moving on `fb` (inverted). The experiment's separate erase amount (`key/mix * key/erase`)
  has no equivalent: a different key on `fb` would be a second producer.
- `invert` with no mask, or with an unknown name, does nothing: the absent texture's coverage is 0.
- `motion`'s `tol` and `fade` defaults are a starting guess, not measured. Under hsflow
  (`/flow/method` 0) the field is an edge signal per second, not a velocity (Timing of vector
  fields), so the same `tol` means something else there.
- Names: any string, matched exactly against the scene's mask table (names `[a-z0-9_]`; in this
  step `lumakey` and `motion`). An unknown name reads as no mask and warns once per input and name,
  in yellow, listing the known masks. The lookup runs on the GL thread every active frame, so a mask
  added later (G2, W) is found without the name being sent again.

### Lumakey pass

```
c = texture(layer_tex, Texcoord)             // premultiplied, unit 0
if c.a == 0: out = (1, 0)                    // nothing drawn: no data
else:
    luma = dot(c.rgb / c.a, vec3(0.299, 0.587, 0.114))
    d = abs(luma - target)
    key = fade > 0 ? smoothstep(tol, tol + fade, d) : step(tol, d)
    out = (mix(1, key, mix), 1)
```
- `a == 0` has no data. In the experiment an empty pixel had luma 0, so with `target` near 0 it was
  keyed: harmless on the feed-in (nothing enters there anyway), but erase then cleared the loop
  wherever nothing was drawn, the letterbox bars included. A pixel with any alpha is keyed by its
  colour, not by its opacity.
- `fade` 0 is a hard edge (`step`). GLSL's `smoothstep` with equal edges is undefined, and the
  experiment allowed it.

### Motion pass

```
if !mapped: out = (1, 0) everywhere          // C++ clears the target instead of drawing
u = (screen_to_cam * vec3(Texcoord, 1)).xy   // the Frame quad's texcoords, G1's mapping
if u outside [0,1]^2: out = (1, 0)           // outside the camera image: no data
else:
    v = fresh ? texture(field_tex, u).rg : vec2(0)   // camera texcoords per second, unit 0
    speed = length(vec2(v.x * aspect, v.y))          // frame heights per second
    key = fade > 0 ? smoothstep(tol, tol + fade, speed) : step(tol, speed)
    out = (mix(1, key, mix), 1)
```
- `fresh` is displace's condition: a field exists and was written within the last 1 s
  (`m_field_valid` and the age check in `render`). A stale or missing field reads as still, the
  zero velocity displace then uses. With no field texture, unit 0 gets the 1x1 texture.
- `aspect` is the field's width over its height. The field's x is per frame width, so this makes
  speed, and `tol`, isotropic, as `radius` is.
- `mapped`: the transform's 2D part is invertible. `screen_to_cam` is computed today only inside
  the fresh-field branch; it moves out, computed every active frame when `mapped`. `step` keeps its
  condition (`amt`, a fresh field).
- The field is held between camera frames, so the mask is remade each render frame from the same
  field until the next pair. That is what lets staleness and a changed transform show without a
  new frame.
- **Flow must run for this mask.** Flow is wanted today when the loop is enabled and `amt != 0`
  (checked in `newCameraFrame`, and in `render`, which forgets the flow when `amt == 0`). Both
  checks become one helper, `flowWanted()`: loop enabled, and `amt != 0` or an input names
  `motion`. It reads the names under the names lock; `render` uses its own copy from step 1 of
  the render order.

### Targets

- Each producer: a scene-owned `GL_RG8` `cvglFramebuffer` at the loop layer's size, reallocated
  when that size changes (checked each time the pass runs). Blending off; drawn with the scene's
  feedback quad.
- The absent mask: a scene-owned 1x1 `GL_RG8` texture holding (1, 0). It is also the complete
  texture macOS wants on every declared sampler (G1 as built).
- 8 bits: the largest value below 1 is 254/255, so the slowest fade a mask gives on `fb` is about
  2 dB/s (30 s to -60 dB), and the steps near 1 are coarse (253/255 is about 4 dB/s). If a soft
  edge shows as bands, the fix is `GL_RG16F`.

### Feedback pass

```
pm = texture(pregain_mask, Texcoord).rg      // unit 3
fm = texture(fb_mask, Texcoord).rg           // unit 4
mp = mix(1.0, pregain_invert ? 1.0 - pm.r : pm.r, pm.g)
mf = mix(1.0, fb_invert ? 1.0 - fm.r : fm.r, fm.g)
layer *= pregain * mp
s = (mf >= 1.0 || fb_mask_exp <= 0.0) ? 1.0 : (mf <= 0.0 ? 0.0 : pow(mf, fb_mask_exp))
prev = (the displaced read, as G1) * (fb * s)
FragColor = layer + prev * (1.0 - layer.a)   // unchanged
```
- The uniform `fb` (was `keep`) is `computeK(decay, fb, dt)`, as now. `fb_mask_exp` is `60 * dt`,
  written by the scene each active frame; 0 when `dt <= 0`, so no time passing means no fade, as
  `computeK` does. The guards keep `pow` away from 0^0.
- Mask 1 leaves the loop unchanged. Mask 0 clears at once, under a hold (`fb` 1) too: the mask has
  its own time base, so it does not depend on the loop's fade being above zero. Between, the mask
  is what survives per 1/60 s. At 60 fps this is exactly the experiment (`prev *= k * key` every
  frame); at other frame rates it gives the same fade per second, where the experiment's depended
  on the frame rate. Under `/feedback/fb` the loop's own part stays per frame, as `fb` is.
- Soft values only show near 1: 0.99 fades about 5 dB/s, 0.9 about 55 dB/s, and 0.5 is gone in a
  few frames. On `fb`, a soft key edge is therefore a thin band that fades a little slower, and
  `mix` is an erase speed concentrated near 0 (`mix` 0.01 gives a keyed value of 0.99).
- The `fb` mask is read at the destination (`Texcoord`), not at the displaced source `p`: it
  describes this frame's content.

### Render order (`cvglScene::render`, loop active and ready)

1. Copy both names under the names lock; look each up (warn once if unknown).
2. `screen_to_cam`, when `mapped`.
3. Flow: run the flow pass if `flowWanted()`, else forget it; `step` as G1.
4. Pass 1 as now (the layer).
5. Run each distinct, known, named producer once into its target.
6. Pass 2 with the masks, or the 1x1 texture, at units 3 and 4.
7. Pass 3 as now.

With the loop inactive or not ready, no producer runs and flow is forgotten as now; the names stay
set.

### Threading

The two names are written by their setters on any thread and read on the GL thread: a
`std::mutex` beside them on the scene, held only to copy a string. Setting the same name again
changes nothing, so a cue's `init` output applied twice is harmless. The getter returns the name
as set, so ImGui shows a misspelt name rather than hiding it. The two `invert`s are plain
attributes, like `amt`.

### Code touched

- `src/shaders/lumakey.fs` and `src/shaders/motion.fs` new. `feedback.fs`: key and erase out;
  `feed_in` -> `pregain`, `keep` -> `fb`; `pregain_mask`, `fb_mask`, `pregain_invert`, `fb_invert`,
  `fb_mask_exp` in. Re-run `cmake -B build`.
- `src/gl/StandardShaderSpecs.hpp`: `LumakeyShaderSpec` and `MotionShaderSpec` (registered in
  `defineShaderSpecs`, attributes scene-owned like `FlowShaderSpec`'s, bound under `lumakey/` and
  `motion/`). `FeedbackShaderSpec`: `key_*` removed; `in` -> `pregain` and `scalar` -> `fb`
  (attributes, parameter names and descriptions, `computeK`'s argument); `pregain/invert` and
  `fb/invert` (`param::Bool`); the scene-written `fb_mask_exp`; mask units 3 and 4. `displace/amt`'s
  description: it no longer stops flow on its own when `motion` is named.
- `include/cvglFramebuffer.hpp`: `GL_RG8` accepted (format comment).
- `src/gl/cvglScene.{hpp,cpp}`: the mask table (name to producer pass and target: `lumakey`,
  `motion`); the 1x1 texture; the names with their lock and the warned set; `flowWanted()`, used by
  `newCameraFrame` and `render`; `screen_to_cam` out of the fresh-field branch; the render order
  above; `maskTexture(name)` (read-only, for tests, like `flowFieldTexture()`; 0 for an unknown name
  or before the pass has first run). The two name parameters are the scene's own (`param::String`,
  get/set under the lock), not shader attributes, because a string must not cross threads
  unlocked.
- `proj/sc-dev/feedback-test.lua`: `/feedback/scalar` -> `/feedback/fb`, `/feedback/in` ->
  `/feedback/pregain`; its key controls move to `/lumakey/*`; `k` toggles `/feedback/pregain/mask`
  between `""` and `lumakey`, `e` toggles `/feedback/fb/mask` likewise; keys for `motion` on each
  input and for the two `invert`s, from the unclaimed keys in the boot list; the header comment
  follows.
- `servers/tests/test_main.cpp`: the tests below; `setParam` gains a string overload. The existing
  `test_gl_feedback` and `test_gl_flow` cases that set `/feedback/scalar` or `/feedback/in` (and
  their report labels, "4 scalar 0.5 ...") move to the new names.

### Tests (`cvgl_tests`, `test_gl_feedback`'s and `test_gl_flow`'s harnesses)

Content: the `Frame` drawable filling the screen with a two-tone texture, left half grey 51 (0.2),
right half grey 204 (0.8), read at x 0.25 and 0.75. Tolerance 10% unless said.
1. **No mask**: with both names `""`, the stage-1 tests pass unchanged; with both `invert`s 1 as
   well, still unchanged.
2. **lumakey** (`maskTexture("lumakey")`, `/feedback/pregain/mask lumakey`): `target` 0.2, `tol`
   0.1, `fade` 0.1: value 0 left, 1 right, coverage 1 both. `mix` 0.5: left 0.5. `fade` 0: a grey
   just inside `tol` reads 0, just outside 1. `Frame` on the left half only, `target` 0: the empty
   right half has coverage 0.
3. **`pregain`**: an empty loop, the left half keyed: after one frame the loop holds 0 on the left
   and 0.8 on the right. With `/feedback/pregain/invert 1`: 0.2 on the left, 0 on the right.
4. **`fb` under a hold**: `/feedback/fb 1`; white into the loop once; then the two-tone `Frame`,
   `pregain` 0, `/feedback/fb/mask lumakey` keying the left. The left is 0 after one frame; the
   right is exactly 1 after 30 frames. With `/feedback/fb/invert 1`: the right is 0 after one frame,
   the left exactly 1.
5. **`fb` with a decay**: `fb` 0, `decay` 1, the same mask: the left is 0 after one frame; the right
   reaches -60 dB at 1 s, as without a mask.
6. **Frame-rate independence**: the `Frame` a uniform grey 158 with `target` 0.2, `tol` 0.1, `fade`
   0.4 gives a value near 0.9. A hold, white in the loop, `pregain` 0, `/feedback/fb/mask lumakey`:
   after 0.25 s the loop holds `m^15`, with `m` read
   back from `maskTexture` (8-bit storage rounds it), at `dt` 1/60 and 1/120 both.
7. **No data stays no effect under `invert`**: a hold, white in the loop, `pregain` 0; `Frame` grey
   204 on the left half only, `target` 0.8 keying it; `/feedback/fb/mask lumakey`, `/feedback/fb/invert 1`.
   After 30 frames the left (keyed, inverted to 1) and the empty right (coverage 0) are both 1.
8. **motion** (`test_gl_flow`'s `pair`, normal flow, `/feedback/pregain/mask motion`, `amt` 0): 4 px
   at 1/30 s on 320x180 is 0.667 frame heights per second. `tol` 0.3, `fade` 0: value 1 at the
   centre; `tol` 1.0: 0. A still pair: 0. Coverage 1 inside the frame.
9. **motion, no data and staleness**: a transform drawing the `Frame` quad at half width: coverage 0
   in the bars. After a moving pair, renders spanning more than 1 s with no new frame: value 0 at
   the centre (still), coverage 1.
10. **motion turns flow on**: `amt` 0 and `/feedback/fb/mask motion`: a pair writes a field
    (`flowFieldTexture()` non-zero, moving at the centre). Both names `""` and `amt` 0: no field (G1's
    forgetting, unchanged).
11. **Two names**: `/feedback/pregain/mask lumakey` and `/feedback/fb/mask motion` in one frame:
    each `maskTexture` holds its own producer's result (tests 2 and 8's values).
12. **Unknown name**: `/feedback/pregain/mask nope` behaves as test 1's no mask. The warning is
    printed, not asserted.

Manual (`feedback-test.lua`): the key on `pregain` as before; erase under a hold and with a decay;
`motion` on `pregain` (fresh image only where moving) and inverted on `fb` (erase where moving).

### Not in G2-mask

- CV masks as fields (C1, then G2). They are camera space at analysis resolution, so they are
  read through `screen_to_cam`, with coverage 0 outside the frame; whether the consumer or a mapping
  pass does that is G2's to decide.
- A slow erase: a second fade time for the `fb` mask's 0 areas (To explore later).
- Several luma keys, a per-source key on a drawable, a presence (alpha) producer (To explore
  later), `mix(a, b, mask)` (G3), choosing a producer's input (W).

### Docs on landing

`CHANGELOG.md` (addresses removed, renamed and added; the no-data rule and coverage; `fade` 0; the
`fb` mask's 1/60 s reference). `docs/gl-feedback-plan.md` is a landed plan: a one-line note at its
top that `/feedback/in` and `/feedback/scalar` are now `pregain` and `fb`, its text left as agreed.
`ARCHITECTURE.md`: the `render(...)` summary near line 50 (it names `/feedback/in` and
`/feedback/scalar`), the scene summary in §2, and three stale points
found while reading for this spec, to verify before editing: §4c omits the input path and the
cue-output path; the pending-CV-settings mechanism is undocumented; around line 363 it says status
destinations are not sent yet, but `AppStatus` exists (`CueAppSetup.cpp:60-80`). This doc:
G2-mask as built, Staging.

### G2-mask as built

Built to the spec, with three corrections found when the spec was checked against the code before
the build (the first two below, and the left-half `Frame` in tests 2 and 7, which needed
`test_gl_feedback`'s `step` to take a transform). Where the code says more than the spec did:
- The producers' uniform for `mix` is `amount`: a uniform called `mix` hides GLSL's `mix()` and the
  shader does not compile. The parameters are still `/lumakey/mix` and `/motion/mix`.
- Test 10's observable: `flowFieldTexture()` stays allocated, and the texture keeps its data after
  flow forgets, so neither tells the two cases apart. The test reads the `motion` mask at the centre
  instead: 1 with `motion` named before a moving pair, 0 when it is named only after a pair that ran
  with no names (the forgotten field reads as still).
- The mask table is a list of producers, found by name; the motion pass's unmapped case (clear the
  target) is chosen by name. The absent mask is a 1x1 `cvglFramebuffer`, used only as a texture.
- `motion`'s `screen_to_cam` is copied from the feedback attributes. `aspect` and `fresh` are
  scene-written attributes of the motion spec, `aspect` 1 with no field (never read then).
- The warned set holds `<input>/<name>` and is never cleared: a name already warned about is not
  warned about again after switching away and back.
- A mask target stays once made (until the layer is resized), so `maskTexture` is still non-zero
  after its name is unset.
- `feedback-test.lua`: `k` / `e` lumakey on `pregain` / `fb`, `n` / `b` motion on `pregain` / `fb`,
  `i` / `u` the inverts, `z` / `v` motion `tol`; `y`, `t`, `g` stay on the lumakey target and `tol`.
- Tests are numbered on from the existing ones: spec 1-7 are `test_gl_feedback` 10-16, spec 12 is
  17, spec 8-11 are `test_gl_flow` 18-21. Spec 1's "stage-1 tests unchanged" is tests 1-9 run with
  both names `""` (the default), plus `fb` 0.5 to 0.125 over 3 frames with both inverts on. The
  hard-edge case uses greys 75 and 78 (luma 0.294, 0.306) around `tol` 0.1. Test 13 reads after 31
  frames.

Measured (tests 11-21): `mix` 0.5 gives 0.502 (8-bit). `pregain` mask: 0 and 0.7998; inverted
0.19995 and 0. `fb` under a hold: 0 after one frame, exactly 1 after 31, in both senses. `fb` with
`decay` 1: 0 after one frame, 0.000999998 at 1 s. Frame-rate independence: `m` reads 0.894118
(228/255), and the loop holds 0.186603 against `m^15` = 0.186604, at 60 and 120 Hz both. `motion`
at 0.667 frame heights per second: `tol` 0.3 gives 1, `tol` 1.0 gives 0; a still pair 0; coverage 0
in the bars; 0 after 1.2 s with no frame.

Not done: not run live. `feedback-test.lua` was only compiled (`luajit -bl`), so the spec's manual
checks are still to do. The pass cost is not measured.

Run live 2026-11-24: works; `motion` works very well. Only the `pregain` masks have much effect,
which led to the G2-combine spec.

## G2-combine spec

Status: **built 2026-11-24**; see G2-combine as built, below the spec. A third mask producer, `mask_combine`,
reads two masks and writes one, so either gain can take bright AND moving, bright AND still, and so
on. It is the first mask that reads masks, so the mask table becomes an ordered list, as W's stage
list will be.

Why on `pregain` first (inference from the live run, not measured): with `pregain` unmasked, the
camera frame enters opaque wherever it covers, so whatever `fb` keeps is covered in the same frame.
An `fb` mask then shows only where `pregain` lets little in.

### What it does

- `mask_combine` reads two masks by name, `a` and `b`, each with its own `invert`, and writes one
  mask: `op` of the two values where both have data.
- An input with no data at a pixel takes no part there: the result is the other input's value.
  Coverage is the greater of the two. Where neither has data, coverage is 0, and a consumer reads 1
  there, as for any mask.
  - Not the consumer's rule (no data reads as 1) applied before `op`: under `max`, an input with no
    data would then force 1, so bright OR moving would be 1 everywhere outside the camera image.
  - In the shader, each input is mixed toward `op`'s identity (1 for `multiply` and `min`, 0 for
    `max`) by its coverage. This is exact because every producer writes coverage 0 or 1.
- `op` is `multiply`, `min` or `max`. `multiply` and `min` are both AND and agree on hard edges;
  across a soft edge `multiply` is darker. `max` is OR. NOT is an input's `invert`, so a AND NOT b
  is `min` with `b/invert` on.
- An input that is `""`, or names nothing, has no data anywhere. `mask_combine` with one input is
  therefore that input, with its invert.

### Order: the mask table is a list

- The table is in execution order: `lumakey`, `motion`, `mask_combine`. A producer reads only masks
  before it. This is `sc_lib.chain`'s earlier-only rule, so a cycle cannot be written, and
  `mask_combine` can never read its own target (reading and writing one texture in a pass is
  undefined in GL).
- A producer runs when it is needed: named by `pregain` or `fb`, or read by a needed producer after
  it. One pass backwards over the table marks them, since every input is earlier. Then the marked
  producers run forwards, each once.
- A `mask_combine` input naming `mask_combine` (anything not earlier) is a dangling connection. It
  warns once, as an unknown name does, and has no data.
- W replaces the fixed table with a list built from Lua. The rule and the needed-set step carry
  over unchanged.
- `motion` needed through `mask_combine` must also start flow. `flowWanted` asks whether `motion` is
  needed, from all four names, not whether a gain names it.

### Parameters

| Address | Type, range | Default | Read by |
|---|---|---|---|
| `/mask_combine/a` | string | `""` | the needed set; mask_combine pass: the first mask, by name; `""` = none |
| `/mask_combine/b` | string | `""` | the needed set; mask_combine pass: the second mask, by name; `""` = none |
| `/mask_combine/a/invert` | bool | 0 | mask_combine pass: `a`'s value as 1 - value; coverage untouched |
| `/mask_combine/b/invert` | bool | 0 | mask_combine pass: `b`'s value as 1 - value; coverage untouched |
| `/mask_combine/op` | string: `multiply`, `min`, `max` | `multiply` | mask_combine pass: how the two values combine where both have data |

- `/mask_combine/a` and `/mask_combine/b` are the scene's own `param::Choice` parameters, beside
  `/feedback/pregain/mask` and under `m_mask_names_lock`. Their choices are `""` and the masks
  before `mask_combine`. As for the gains, the setter takes any string, and an unknown name warns at
  render. `mask_combine` joins the gains' choices.
- Named `mask_combine`, not `combine`: it is mask algebra only (coverage, AND/OR/NOT), and an
  operation on images would be its own (`blend`, say). Not `maskCombine`: mask names are
  `[a-z0-9_]`. Not `maskop`: every pass here is an operation, `lumakey` and `motion` included, and
  its op would read `/maskop/op`.
- `a`, not `a/mask`: an input of `mask_combine` has no value of its own (unlike
  `/feedback/pregain`), so its name can sit at `a`.
- `op` is a `param::Choice` on the spec's attributes, stored as an int. An unknown string warns in
  yellow and leaves `op` unchanged. It is a string, not an int like `/flow/method`, so that a cue
  reads `"max"` rather than `2`.
- `mask_combine` has no `mix`. Each input's own `mix` already fades its key in, and under every op
  two inputs at 1 give 1.
- Nothing in `src/`, `include/`, `servers/lua_core/` or `lua-lib/` registers `/mask_combine/`, and
  no `osc.destinations` entry in `proj/*/config.json` is called `mask_combine` (checked 2026-11-24).

### `mask_combine` pass

```
a = texture(a_tex, Texcoord).rg              // unit 0: a's target, or the absent mask
b = texture(b_tex, Texcoord).rg              // unit 1: b's target, or the absent mask
va = a_invert ? 1 - a.r : a.r
vb = b_invert ? 1 - b.r : b.r
id = op == max ? 0 : 1                       // op's identity
ra = mix(id, va, a.g)
rb = mix(id, vb, b.g)
v = op == multiply ? ra * rb : (op == min ? min(ra, rb) : max(ra, rb))
out = (v, max(a.g, b.g))
```
- The target, blending and quad are the other producers' (Targets, G2-mask spec).
- An input is a target made earlier in this frame, or the absent mask. It is never a target left
  from an earlier frame: a known input before `mask_combine` is needed whenever `mask_combine` is.
- `a` and `b` may name the same mask: it runs once and is bound to both units.
- Where neither input has data, `max` stores value 0 with coverage 0. A consumer must ignore the
  value there, as it already does.

### Render order (changes to G2-mask's)

- Step 1 copies the four names under the names lock and resolves each against the table. An
  unknown name warns once; so does a `mask_combine` input that is not earlier.
- Step 3's `flowWanted` takes the four names.
- Step 5 marks the needed producers (backwards), then runs them in table order.

### Code touched

- `src/shaders/mask_combine.fs`, new. Re-run `cmake -B build`.
- `src/gl/StandardShaderSpecs.hpp`: `MaskCombineShaderSpec`, registered in `defineShaderSpecs`.
  Attributes `a_invert` and `b_invert` (bool), `op` (int: 0 multiply, 1 min, 2 max). Parameters
  `a/invert`, `b/invert`, `op`. Uniforms `a_tex` (unit 0), `b_tex` (unit 1), `a_invert`,
  `b_invert`, `op`.
- `cvglScene`:
  - `mask_combine` appended to `m_masks`;
  - `m_mask_combine_a_name` and `m_mask_combine_b_name` under `m_mask_names_lock`, registered as
    `/mask_combine/a` and `/mask_combine/b`;
  - one struct of the four names, copied once per frame;
  - the needed set;
  - `runMaskPass` binds `mask_combine`'s two resolved inputs (chosen by name, as `motion`'s unmapped
    case is);
  - `warnUnknown` takes the address (`/feedback/pregain/mask`, `/mask_combine/a`, ...) and reports a
    name that is not earlier;
  - `flowWanted` from the four names.
- `proj/sc-dev/feedback-test.lua`: `j` pregain mask `mask_combine` on / off (`a` lumakey, `b`
  motion); `l` op multiply / min / max; `p` `b/invert` (bright AND still). It sends
  `/mask_combine/*` with the rest, and the header lists the keys.

### Tests (`cvgl_tests`, `test_gl_feedback`'s and `test_gl_flow`'s harnesses, numbered on from 21)

1. One input: with `a` lumakey and `b` `""`, `maskTexture("mask_combine")` equals
   `maskTexture("lumakey")` in value and coverage at a keyed, an unkeyed and an empty pixel. With
   `a/invert` on, the value is 1 - lumakey's where covered, and the coverage is unchanged.
2. Both inputs with data: lumakey `mix` 0.5 (0.502 where drawn), and motion over a moving pair (1)
   and a still pair (0). Expected values, moving / still: `multiply` 0.502 / 0, `min` 0.502 / 0,
   `max` 1 / 0.502. With `b/invert` on the still pair, `multiply` gives 0.502.
3. One input without data: at a pixel inside the camera image with nothing drawn in the loop
   (lumakey coverage 0, motion 1; for example the frame not routed into the loop), the result is
   motion's value under all three ops, with coverage 1.
4. Neither with data: `fb` named `mask_combine` with `op` `max` holds the trails (`fb` 1) where
   neither input has data, although the stored value there is 0. (Not with `fb/invert` on: a wrong
   coverage of 1 would then hold too, and the test could not fail.)
5. Needed only through `mask_combine`: `pregain` `mask_combine`, `a` lumakey, `b` motion, and no
   gain naming either. Both producers run (their targets exist), and with the names set before a
   moving pair, motion reads 1 at the centre: flow was started through `mask_combine`, as test 21
   checks for a direct name.
6. Dangling: `a` `mask_combine`, then `a` `nope`. Each has no data, so the result equals `b`'s, the
   loop renders, and `glGetError` is clean.
7. G2-mask's tests 10-21 pass unchanged.

### Not in G2-combine

- More than two inputs, or a second `mask_combine`: instances are W's.
- Other ops (screen, difference, xor): one line in the shader each, when wanted.
- CV masks as inputs (C1, G2).

### Docs on landing

- `CHANGELOG.md`: the addresses, the no-data rule, the ordered table.
- `ARCHITECTURE.md`: line 49 (mask producers: the ordered table, earlier-only, the needed set, four
  names) and line 51 (the render summary).
- This doc: G2-combine as built, Staging. Remove the `mask_combine` entry from To explore later.

### G2-combine as built

Built to the spec. Where the code says more than the spec did:
- The needed set is one helper, `cvglScene::neededMasks(names)`. The render and both `flowWanted`
  overloads read it, the one `newCameraFrame` calls included, so `motion` reached only through
  `mask_combine` starts flow at the camera frame as well as at render.
- The four names are one `MaskNames` struct under `m_mask_names_lock`, copied once per frame.
- The warning for a `mask_combine` input that names a known mask not before it says so (`'<name>'
  is not before mask_combine in the mask table`), apart from `no mask named '<name>'`. Both are keyed
  by address and name.
- Tests 22-27 sit in `test_gl_flow`, since they need both lumakey's `Frame` and flow's moving pair.
  Test 25 asserts the bars, where neither input has data, as item 4 says; the trail at the centre is
  not asserted.

## C1 (in discussion, 2026-11-24)

Status: **discussion record, items 1-8 agreed (2026-11-25).** The build is specified in the C1 spec
below; read that. This section keeps the reasoning and what was offered and withdrawn.

### What the code says (read 2026-11-24)

- **What the `Mask` overlay shows is a display image, and it is not one kind.** Basic, Difference,
  DenseFlow and SEEDS show their threshold. Canny shows raw edges (`m_edge_output`) but finds
  contours in another image. GraphSeg and TextureSynthesis show colour images; TextureEnergy shows
  the raw energy map.
- **The image contours are found in is binary in every processor.** It is `process()`'s `output`,
  and `cvglCV::preprocess` already holds it, so no processor has to change to publish it.
- **The display image is not handed over with the frame.** `preprocess` makes it on the camera
  thread, inside the submit lock, at the same moment as the display frame, but caches it apart
  (`cacheMaskFrameForDraw` into `m_mask_frame` under `m_lock`, BGR).
- **A threshold buffer is reused when analysis is skipped.** Basic moves `m_threshold_output` out
  only in `analysisInput`; when the frame's analysis is skipped, the next `threshold()` writes
  into the same allocation.
- **DIS has no timestamps.** DenseFlow's `m_flow` is pixels between its last two frames, at
  analysis resolution, and is moved into the stats job. `process()` is given no timestamp.
- **Switching processor resets nothing.** `selectProcessor` only swaps the pointer and bumps the
  generation, so after switching back to DenseFlow its first pair spans however long it was
  inactive. (`m_reset_preprocess` is declared and never read.)
- **Every frame that wins the submit lock runs `process()`, with contour analysis on or off**
  (`analyze` gates only `triggerAnalysis`). A frame that loses the lock is dropped whole, display
  frame included. `cvglCV::processFrame` discards `preprocess`'s return value today. (Read 2026-11-25.)
- **A pre-existing race in the frame swap.** `cvglCV::processFrame` sets `m_frame_ready_to_swap` after
  releasing `m_frame_lock`. If the GL thread swaps in that gap, while the flag is still set by an
  earlier frame it never swapped, it shows the new frame; the late flag then makes the next swap
  bring the previous front back. One frame steps backward, and its time with it (G1's
  `0 < cur - prev` rejects that pair). The fix is setting the flag inside the lock. Anything that
  rides the swap inherits the race. (Read 2026-11-25; not observed, reasoned from the code.)
- **The overlay is hidden while geometry is stale** (`m_mask_disabled_for_staleness` in
  `uploadFrameTextures`) only to stop a flash of the previous processor's image after a switch,
  because `m_mask_frame` outlives the switch. (Read 2026-11-25.)
- **GL's DIS is a different signal from CV's.** `/flow/method 2` runs on the display frame at
  `/flow/height`, unblurred, `PRESET_ULTRAFAST`. DenseFlow's runs at analysis resolution on its
  blurred and morphed grey image, with its own preset.

### Proposed (not yet agreed)

1. **Products travel with the display frame.** A product set is swapped in `swapFrameBuffers` beside
   the frame, under `m_frame_lock`, and replaced whole on every processed frame.
   - A mask then always matches the frame it lies over.
   - A processor switch needs no generation check: a name the new processor does not make is absent.
   - Dropped analyses do not drop products.
   - Alternative to reject: carrying products on the analysis result. It is late by the contour
     time and dropped when the pool queue is full.
   - **Revised in discussion (2026-11-25), not yet agreed:** the contour geometry is displayed too,
     so it has to be in sync as well. That is the Model's result bundle (CV threading): the frame,
     its products and its geometry are published together when the frame's analysis completes.
     Read for it: geometry is published from the pool after contours and stats, and taken only in
     `takeNewFrame`, so today it is always drawn over a later frame than its own. The frame-level
     pool has 4 threads and `SwapBuffer` keeps the last value published, so a result that finishes
     out of order replaces a newer one.
   - **Agreed (2026-11-25): the display frame does not wait for contour analysis.** Analysis tends
     to be slow, and latency comes first. So the result bundle does not carry the frame.
   - **Open, raised by that:** the frame already waits for `process()`. `cvCamLoop` reads a frame
     and calls `processFrame` synchronously; `cvglCV::processFrame` runs `preprocess` (the processor's
     `process()`: threshold, DIS, MobileNet) before writing the back buffer, on purpose ("to ensure
     the displayed frame matches analysis input"). The image's latency therefore includes
     `process()`, and the next `cap >>` waits for it too. With one camera the submit lock is never
     contended, so nothing is ever dropped there: the camera loop just runs slower.
   - **Agreed (2026-11-25), the split:**
     1. C1 keeps today's coupling: the frame waits for `process()`, and products swap with it. The
        displayed frame rate stays the measure the analysis is tuned by.
     2. GL does not depend on when a product arrives: each carries its frame time, and a consumer
        uses the latest. If decoupling comes later, only the CV side changes.
     3. Decoupling (the frame published before `process()`, one CV thread taking the latest frame
        from a one-slot mailbox) is a later step of its own, decided after a readout shows what
        `process()` costs per processor: analysis rate, `process()` time, the mask's age. Decoupling
        needs that readout anyway, to replace the frame rate as the measure.
     4. Backing up comes from queues, not from the coupling: the frame pool drops only once 4 jobs
        are queued, and the Lua `"frame"` tick runs on the same pool. Replacing that queue with a
        latest-wins slot is a separate question, not C1.
   - Still open: the swap race fix (above) inside C1 (see item 3's note).
2. **Publishing copies, as `setMask` does now.** The reused threshold buffer (above) would
   otherwise change under the upload. Today's path already copies twice (`setMask`, then the BGR
   convert).
   - **Agreed (2026-11-25): every product is copied into fresh memory, outside the lock, and only
     the pointer is set under the lock** (as `m_frame_back` is now), so GL's swap never waits on a
     copy. Fresh, not `copyTo` into a reused member: `setMask`'s `m_mask_image` is overwritten in
     place every frame, safe today only because its reader runs on the same thread.
   - Rejected: sharing the processor's buffer under a never-overwrite rule (Basic and DenseFlow
     already overwrite when analysis is skipped); copying only when no job took the buffer (UMat
     read on two threads, unmeasured with OpenCL, and per-processor ownership knowledge).
   - Memory: at most three copies of a product alive (front, back, the one being made), so 3x the
     products' total with several stages. Allocating per frame is what the webcam loop already
     does for the frame itself (a fresh `UMat` per read, about 6 MB at 1080p). If it ever shows in
     the readout, the fix is three fixed sets rotated by pointer swap: same rule, no allocation.
     The analysis queue holds more (up to 8 jobs, each owning its frame's buffers): the split's
     item 4.
3. **Gathered = used.** `mask` from every processor (the contour input) and `flow` from DenseFlow.
   Labels, energy and magnitude wait until something reads them.
   - **Item 7 (2026-11-25): no `flow` in C1.** Its only GL reader was `displace` via method 3,
     now deferred. The flow bullets below stand for when CV flow gets a reader.
   - **Agreed (2026-11-25):** the refinement below, with the plain struct withdrawn for named
     taps. (The contents and the one time per set were taken as agreed when the user moved on to
     item 4.)
     - Passthrough publishes no `mask` (its output is the colour frame).
     - One frame time per set, not per product: under A, the displayed frame's; everything from
       one `process()` call shares it, decoupled or not. This is what split item 2's "each carries
       its frame time" comes to. Its reader: GL's "is this a new set?" check, which uploads on the
       set's time, not on `analysisFrameTime()`. The two are equal under the coupling; reading the
       set's own time is what keeps decoupling a CV-side change. Its second reader is decision
       3's staleness. Flow carries no time of its own: item 4 keeps the interval inside DenseFlow.
     - The readers are `cv_mask` in the mask table (item 8) and `displace` (item 7). Without those
       consumers in C1, both products would be gathered and unused: the main argument for item 8.
     - DIS magnitude is not a CV product: GL's `motion` pass already computes speed from a field,
       so pointing it at `cv_flow` gives a DIS motion mask. A GL source choice.
     - Shape: a name-to-product map. (Offered first: a plain struct, on the ground that names had
       no second user. Withdrawn 2026-11-25: taps, below, are that user.) Matches Staging's
       "named products". C3's named stages make the names `<stage>_<product>`.
   - **Taps, agreed in C1 (2026-11-25).** Raised by the user: the display image is a debugging tool
     while a processor is being built, then a process-specific visualisation too costly to draw as
     overlay geometry, and of creative use from Lua later.
     - A processor declares its tap names and calls `publish(name, image)` in `process()`.
       `publish` returns without copying unless something wants the name, so an unseen
       visualisation costs nothing. (Today `preprocess` copies and converts the display image every
       frame, overlay on or off: `cacheMaskFrameForDraw`, `src/cv/cvglCV.cpp`.)
     - Wanted means named by the overlay (a string parameter whose choices are the active
       processor's taps, drawn as a dropdown) or by a GL consumer (`cv_<tap>`). A set of names the
       GL thread writes and the camera thread reads, under a lock.
     - `mask` and `flow` are the names every consumer can rely on; taps are processor-specific.
     - Migration: each processor's `setMask(x)` becomes `publish("<name>", x)`, and that tap is the
       overlay's default, so the overlay looks the same until another is picked. More taps are
       added per processor as needed.
     - Lua chooses and routes taps by name. It does not read tap pixels: costly, and images belong
       to GL. Numbers derived from a tap are C2's stats.
   - Swap race fix inside C1: the user is not sure yet (2026-11-25). Offered, not pushed: a GL-side
     counter of swaps whose frame time goes backward would show whether it happens.
4. **A vector product carries its own interval:** the times of the two frames that stage saw.
   - **Item 7 (2026-11-25): deferred, except `reset()` on activation.** With no `flow` published,
     the time through `run()`, `m_prev_time`, the units and the pair limit have no reader in C1.
     They wait, as agreed below, for the first reader of CV flow (C2 stats, Lua, a C3 stage).
     `run()` and `reset()` on activation stay in C1: they fix the false-motion frame after a
     switch back, and need no time.
   - **Agreed (2026-11-25), superseding this item's title and its pixels and 1 s bullets below:**
     - The frame time reaches the processor through a non-virtual `ICVProcessor::run(in, out,
       time)` that calls `process()`; `preprocess` takes `cvglCV::processFrame`'s time.
     - DenseFlow sets `m_prev_time` with `m_prev_frame`, reset paths included, and publishes
       `flow` only on a frame where `calc` ran.
     - DenseFlow publishes camera texcoords per second: divided by the field's width and height
       and by the pair's interval, in the multiply that makes item 2's fresh copy. Model's vector
       kind changed to match.
     - The pair limit (0 < interval ≤ 1 s) is applied in DenseFlow: no `flow` outside it. The
       interval never leaves DenseFlow; GL uploads the field as-is. Staleness stays GL's.
     - `reset()` on activation: in `run()`, on the camera thread, when the processor differs from
       the one that ran last. `m_reset_preprocess` is deleted. Fixes DenseFlow's and Difference's
       stale first pair after a switch back.
   - A non-virtual wrapper on `ICVProcessor` sets the frame time before `process()`, so none of
     the eight processors' signatures change.
   - DenseFlow keeps `m_prev_time` beside `m_prev_frame`.
   - The product stays in pixels, as Model defines a vector product. It is converted to camera
     texcoords per second at upload, as `runFlowPass` does now.
   - G1's rule (no field when the interval is over 1 s) then also covers the stale pair after a
     switch.
   - **Refined 2026-11-25, offered, not yet answered** (code read: `ICVProcessor.hpp`,
     `ProcessorDenseFlow::process`, `cvglScene::runFlowPass`, `cvglCV::preprocess`/`cvglCV::processFrame`):
     - `preprocess` takes `cvglCV::processFrame`'s frame time. A non-virtual `ICVProcessor::run(in, out,
       time)` stores it and calls `process()`. Only DenseFlow reads it. `run` is also where the
       outgoing product set is started and collected (spec detail).
     - DenseFlow sets `m_prev_time` wherever it sets `m_prev_frame`, its two reset paths included
       (first frame or size change, and preset change). It publishes `flow` only on a frame where
       `calc` ran, with start `m_prev_time`; the end is the set's time (item 3). On a reset frame no
       `flow` is published: `m_flow` still holds the previous field then.
     - Units: pixels at analysis resolution, as `calc` gives them. GL converts at upload with
       `runFlowPass`'s formula, dividing by the field's own width and height and by the interval.
       `preprocess` scales the whole frame uniformly with no crop, so the field's texcoords are
       camera texcoords.
     - Why the interval travels with the product rather than GL taking it from consecutive sets:
       GL renders at its own rate, so two sets can arrive between renders and GL sees only the
       second. Its "previous set" is then two frames back while DIS's pair is one. The swap race
       (above) is a second way the two differ.
     - Noticed, not proposed: DenseFlow thresholds magnitude in pixels per frame pair, so its mask
       changes with the frame rate. With the interval available it could be pixels per second, but
       that changes DenseFlow's tuning.
   - **Agreed (2026-11-25):** the frame time through `run()`, and DenseFlow's `m_prev_time` with
     `flow` published only after `calc`. **Units and the switch-back: the user is not sure; options
     below.**
   - Units and limits: three independent questions. (First offered as one "rate" option, which
     conflated them; the user pointed this out, 2026-11-25.) Invisible in C1, where GL ends up
     with camera texcoords per second whatever is chosen; they matter for readers other than GL:
     C2's stats, Lua numbers, a stage reading flow (Model's DIS-magnitude example).
     1. **Space: what `/resize` does to the numbers.** DIS gives pixels of the analysis image, so a
        flow value changes when the analysis scale changes, though the motion did not. Dividing by
        the field's width and height gives fractions of the frame. No time involved.
     2. **Time: what the frame rate does to the numbers.** Displacement per frame pair changes
        with the rate; dividing by the pair's interval gives per second. Needs `m_prev_time`. No
        resolution involved.
     3. **Trust: two different 1 s timeouts**, equal only because decision 3 set both.
        - The pair limit (G1's `runFlowPass` check): a pair more than 1 s apart is not taken as
          motion. A property of the measurement; whoever holds the interval can apply it.
        - Staleness (decision 3): a field reads zero once no newer one has come for 1 s. A
          property of the consumer, against display time. GL, whatever else is chosen.
        - The stale pair after a switch-back is neither: it is what `reset()` is for (below). The
          pair limit only stood in for it.
     The interval has to travel to GL only if GL does 2 or the pair limit. Recommended: 1 and 2
     at publish in DenseFlow (one `cv::multiply` making item 2's fresh copy), the pair limit in
     DenseFlow, staleness in GL; the interval stays in DenseFlow. Changes Model's vector kind
     from pixels to "32FC2, camera texcoords per second" (fractions of the frame's width and
     height, per second: the unit GL's own field already uses, so the two are interchangeable).
     Each can be decided apart.
     DenseFlow's own threshold is internal and unaffected (pixels per pair: depends on both).
   - Switch-back (read 2026-11-25). `ICVProcessor::reset()` exists and nothing calls it.
     DenseFlow's and Difference's both release `m_prev_frame`; TextureSynthesis's is empty.
     Difference has the same stale pair: its first frame back differences against the last frame
     it saw, so today both give a frame of false-motion contours after a switch back.
     - The 1 s rule alone: covers DenseFlow's field, and only for gaps over 1 s.
     - `reset()` on activation (recommended): in `run()`, on the camera thread, when the processor
       differs from the one that ran last (a camera-thread member, no lock). Not in
       `selectProcessor`, which runs on the OSC thread while `process()` may read `m_prev_frame`.
       The unused `m_reset_preprocess` is deleted. The first frame back then gives no flow and an
       empty mask. The 1 s rule stays, for stalls.

### Open questions (recommendation first)

5. **One handoff, not two.** The display image rides in the same swapped set, and `m_mask_frame`,
   `getMaskFrame` and `cacheMaskFrameForDraw` are deleted. Since "mask" now names a product, the
   processor's `setMask` becomes `setDisplay`. Recommended: it removes a second CV-to-GL path
   instead of adding one beside it. The overlay's staleness hide (above) then has nothing left to
   hide and is deleted too: the image always matches its frame.
   - **Changed by taps (2026-11-25):** there is no separate display slot and no `setDisplay`. The
     overlay names a product; by default the tap that was the processor's `setMask` image.
   - **Refined 2026-11-25, offered, not yet answered** (read: `mask_overlay.fs`, `cvglTexture.hpp`,
     `ParameterHelpers.hpp` `Choice`, the cues using `/mask/*`):
     - The default tap is called `display` in every processor: its `setMask` image today. The
       overlay defaults to it, so it looks as now and keeps a picture across a processor switch.
       Passthrough publishes none.
     - The selection is a `Choice` parameter. Its list is fixed at registration, so it lists every
       image name any processor declares; one the active processor does not make shows nothing
       (item 6). Fields are not in it: a field is shown through a visualisation tap the processor
       publishes (`flow_hsv`).
     - Found: `mask_overlay.fs` reads only `.r` and paints it in `mask_color`, so a colour
       display image (GraphSeg's segments, TextureSynthesis) shows today as a tint of its red
       channel. Proposed: a 3-channel tap drawn in its own colours with `mask_color`'s alpha; a
       1-channel one as now. No CPU conversion: `cvglTexture` already uploads 1 and 3 channels.
     - Naming: the overlay is `/mask/*` while "mask" now also names a product and the GL mask
       table. Rename it (e.g. `/tap/name`, `/tap/enable`, `/tap/color`, `/tap/invert`)? Cost: the
       cues using `/mask/*` (`proj/basic-test` cue_1-3, `proj/apo-basic-send`), migrated in one
       pass.
   - **Raised by the user (2026-11-25):** the overlay should read other textures too (shapes,
     masks, several camera inputs), and "tap" should be another word, perhaps "tex". In
     discussion: "tex" as the noun for any named texture a GL consumer reads (CV-published,
     GL masks, camera frames, later G3 layers), the overlay one consumer naming a tex. A tex has a
     space: CV-published ones and camera frames are camera space, GL masks screen space (loop
     size), so a consumer places each by its space. Several cameras is Staging's "Later"; shapes
     as a tex is G3's layers. Open: what "textures for shapes" means.
   - **Agreed (2026-11-25):** "tex" is the noun (as in Max/Jitter), for any named texture; "tap"
     is retired, and a processor's published images are texes. Shapes: both, filled with a tex
     (a shader option on the shape drawables) and rendered into a tex (G3's layers).
   - **Cameras (read 2026-11-25).** The legacy Animism app kept every camera's latest frame
     (`frames[camera_id]`) and `/overlap/cameras` crossfaded cameras 1 and 2 on the CPU
     (`addWeighted`). `lua_core` lost it: every camera's loop runs, but `processFrame` drops every
     frame but `/use/camera`'s. So showing several cameras is not a CV change: `processFrame` keeps
     each other camera's latest frame while it is wanted, GL uploads it as a tex, and a crossfade
     is a GL `mix` of two. Analysis stays on `/use/camera`; analysing several is still "Later".
   - **Agreed (2026-11-25): C1's overlay reads CV texes only.** GL masks in the overlay and camera
     texes are G2-tex (Staging). Item 5's a-c (the `display` default, the dropdown list, colour)
     taken as agreed when the user moved on to item 6.
   - **What C1's overlay reads** (was open; the options as discussed): The scene transform is applied to the
     overlay as to the frame, right for camera-space texes. A GL mask is screen space: drawn
     through the transform it is misplaced, so showing one needs a second, untransformed
     placement.
     - CV texes only in C1 (recommended): one placement, C1's test stays "the overlay looks the
       same". The next GL step adds screen-space and camera texes to the lookup together, with
       the placement by space they both need, and shape fills beside it.
     - GL masks in C1 as well: a viewer for `lumakey`/`motion`/`mask_combine` while tuning, at the
       cost of the second placement and folding the mask table's names into the tex lookup now.
     - Camera texes out of C1 either way: they change the camera path and need two cameras to
       test.
6. **GL names of the active processor's products.**
   - Recommended: `cv_mask` / `cv_flow`, meaning whatever processor is active. In C3, stages are
     named instances and products are `<stage>_<product>`; `cv` is C1's one stage. A cue that
     switches processor takes the mask along.
   - Alternative: one name per processor (`difference_mask`), absent unless it is active.
   - Either way, a name C1 declares is **known but may be empty** (`cv_flow` while Basic runs,
     `cv_mask` in passthrough, whose output is the colour frame, not a mask). Empty reads as the
     absent mask or a still field, with no warning: G2's unknown-name warning is for a typo, and
     would otherwise fire on every processor switch.
   - **Changed by taps (2026-11-25):** any name some processor declares is known, and empty unless
     the active processor makes it.
   - **Agreed (2026-11-25):** the first four bullets below as written. The overlay: **a fixed 4,
     numbered addresses only**: `/overlay/1/…` to `/overlay/4/…` (`tex`, `enable`, `color`,
     `invert`); overlay 1 defaults to `cv_display` with today's `/mask/enable` default, 2-4 to no
     tex, disabled. No un-numbered `/overlay/tex` alias (two addresses per parameter, and a
     convention to remember). Drawn between the frame and the contours in number order; each tex
     uploaded once whichever overlays name it. Carry into decision 8: keeping instance names in
     the path would let these addresses survive W.
   - **Refined 2026-11-25 with texes** (read: G2's `warnUnknown`):
     - `cv_<tex>` is the active processor's tex of that name: `cv_mask`, `cv_flow`, `cv_display`,
       `cv_segments`. Per-processor names buy nothing while one processor runs, and would blank
       every view and cue on a switch.
     - Known: `cv_mask`, `cv_flow`, and `cv_` plus any name a processor declares. (Item 7: no
       `cv_flow` in C1.) A known name
       the active processor does not make is empty, silently. An unknown one warns once per
       address and name, listing the known ones, as G2's `warnUnknown` does.
     - Empty, per reader: the overlay draws nothing; a mask consumer reads `cv_mask` as G2's no
       data; `displace` reads a still field. (Corrected in item 7: `cv_flow`'s reader is the flow
       pass, and a missing field ages out to no field: `displace` still, `motion` no data.)
     - `cv_` is reserved: no GL producer name may start with it (none does; a rule for W).
     - The overlay: `/mask/enable|color|invert` become `/overlay/enable|color|invert`, plus
       `/overlay/tex <name>`, default `cv_display`. Full tex names, so G2-tex adds GL masks and
       cameras to the same parameter with no rename. For a colour tex only `color`'s alpha
       applies; its rgb and `invert` do not. Cost: 14 uses in 7 cue files (`proj/basic-test`,
       `proj/apo-basic-send`), migrated in one pass.
     - **Raised by the user (2026-11-25): several overlays.** Read: the scene's 13 drawables are
       registered once each by name at startup, and parameters are collected once into the
       registry, so today there is one of each; mask producers likewise (one per name). Instances
       made at runtime are open decision 8, deferred to W. Options:
       - One overlay in C1; several come with W's instances, and the cue uses migrate a second
         time if W's address shape differs.
       - A fixed number in C1 (say 4), numbered in the address (`/overlay/1/tex`), registered at
         startup like every other drawable, drawn between the frame and the contours in number
         order. Free when unused. Each tex is uploaded once whichever overlays name it, so the
         texture belongs to the tex, not the overlay (the G2-tex lookup's direction). W may later
         change the address shape (decision 8's proposal names the instance as an argument).
       - Asked: stacked (several texes over the frame, each its own colour) or side by side for
         debugging? Side by side might be better as an ImGui panel of tex thumbnails, which does
         not cover the scene.
7. **`/flow/method 2` after C1.** Staging says its source becomes the CV product. Until C3, that
   product exists only while DenseFlow is the active processor, so `displace` would stop whenever
   another processor runs (no DIS push while Difference finds bodies). Recommended: keep GL's
   method 2 until C3 and add `cv_flow` as another source. This changes the plan; it needs a
   decision.
   - **Refined 2026-11-25, offered, not yet answered** (read: `cvglScene` flow pass,
     `runFlowPass`, the displace and motion bindings, `m_field_valid`/`m_field_time`):
     - `/flow/method 3`: the field is CV's. The pass computes nothing; when a new CV set arrives
       (item 3's new-set check) it uploads `cv_flow` into the same field texture, resized to the
       field's size, and sets `m_field_valid`/`m_field_time` as methods 0-2 do. The resize needs no
       rescale, because `cv_flow` is in texcoords per second (item 4).
     - Everything downstream is unchanged: `displace`, `motion` (so `motion` on method 3 is the DIS
       motion mask of item 3), the 1 s freshness test, `motion`'s aspect.
     - A set with no `flow` (another processor, a reset frame, a pair over 1 s) uploads nothing;
       the last field ages out under decision 3, as when the camera stalls. Then `displace` does
       not move and `motion` reads no data. This corrects item 6's "a still field" for `motion`:
       a missing field is no data, not zero motion.
     - `cv_flow` is wanted while the method is 3 and the field is needed (G2-mask's "motion turns
       flow on" need), so DenseFlow copies it only then.
     - Method 2 stays, so `displace` still works while another processor runs. Staging's G2 line
       ("after C1 only its source changes") becomes: method 3 added, method 2 kept.
     - Alternative, for G2-tex: consumers name their field (`/displace/field cv_flow`), so
       `displace` and `motion` could read different fields. Needs fields in the tex lookup.
   - **Agreed (2026-11-25): method 3 deferred, not dropped.** The user, reading DenseFlow: its blur
     and grey erode/dilate before DIS suit segmentation (a moving body thresholds as one blob, not
     speckle) and lose the detail an effect wants. CV processors are motivated toward segmentation
     for mapping in Lua; GL's own analysis (flow, `motion`, `lumakey`) is the visual side. CV masks
     controlling the loop (`fb`) are not ruled out: item 8. Consequences:
     - Method 2 stays GL's own DIS, for good: not a stand-in until C1.
     - DenseFlow's field does not go to GL in C1; items 3, 4 and 6 are marked. Method 2 is the DIS
       the user liked live: OpenCV DIS run by GL itself, a separate computation from DenseFlow's,
       working whichever processor is active. C1 does not touch it.
     - Adding method 3 later is a new `/flow/method` value: nothing built in C1 is in its way.
8. **C1 and G2 as one build.** C1 alone changes nothing visible; the overlay looking the same is
   its only test. Recommended: build C1 with G2's mask half, `cv_mask` in the mask table, read
   through `screen_to_cam` with coverage 0 outside the frame. That settles the question G2-mask
   left open: does each consumer do the mapping, or a mapping pass? Recommended (2026-11-25): a
   mapping pass. It draws `cv_mask` into a loop-size `GL_RG8` target in screen space, so it is an
   ordinary mask-table entry, first in the table (an input, so every producer may read it), and no
   consumer shader learns about camera space. Per-consumer mapping would put `screen_to_cam` into
   `feedback` and `mask_combine` both. `cv_flow` into `displace` would be the second half; it needs
   no mapping pass, being a camera-space field like G1's.
   - **Agreed (2026-11-25): a CV mask into the loop is the step after C1 (G2), not part of C1.**
     Why: the reason for bundling is gone, since C1 now shows its own result (item 6's four
     overlays, any processor tex, colour in colour), and CV processors are motivated toward
     segmentation for Lua (item 7). Using them for `fb` control is wanted, not ruled out. Carried
     to G2:
     - The shape recommended above: a mapping pass drawing the CV tex into a loop-size screen-space
       `GL_RG8` mask, first in the mask table, so no consumer learns camera space.
     - Any `cv_<tex>` may be named, not only `cv_mask` (the user spoke of processors' display
       masks). Open: a colour tex read as a mask, red or luma. (Settled in the G2 spec: brightness.)
     - `cv_flow` into `displace` is not part of it (item 7, deferred).

## C1 spec

Written 2026-11-25 from C1 (in discussion), items 1-8, after reading the code it changes. Where
the two differ this is the spec, and each departure is named here. Reviewed by the user
2026-11-25: every departure accepted, and the layers renamed `cvimage` (were `overlay`).

### What it does

Each CV processor publishes named images, **texes**: `mask`, the image its contours are found in
(every processor), and `display`, the image its `setMask` showed until now. More per processor
later. A tex is copied only when something wants it. The texes from one `process()` call swap with
the display frame, so a tex always matches the frame under it. Four cvimage layers replace the one
mask overlay; each names a tex as `cv_<name>`, meaning the active processor's. The old CV-to-GL mask
path and the mask overlay's staleness hide are deleted. A processor is reset when it becomes active
again, so its first frame back is not compared against one from before the switch.

Nothing else crosses to GL: no flow (item 7), no CV tex in the loop's mask table (item 8, next).

### Texes (CV side)

New `src/cv/CvTexSet.hpp`:

```cpp
using CvTexMap = std::map<std::string, cv::UMat>; // tex name (no "cv_") -> image
struct CvTexSet
{
  std::chrono::system_clock::time_point time{}; // the frame's; read by GL's new-set check
  CvTexMap texes;
};
```

`ICVProcessor` (`src/cv/processors/ICVProcessor.hpp`, `src/cv/processors/ICVProcessor.cpp`):

- `virtual std::vector<std::string> texNames() const { return {"display"}; }`: the texes it may
  publish besides `mask`. All eight processors publish `display`, so none overrides it in C1.
- `CvTexMap run(const cv::UMat &in, cv::UMat &out, const std::set<std::string> &wanted)`,
  non-virtual: points `m_publish_wanted` / `m_publish_out` at `wanted` and a local map, calls
  `process(in, out)`, publishes `out` as `mask` (same rules, minus the declared-name check), sets
  both pointers back to null, returns the map.
- `protected: void publish(const std::string &name, const cv::UMat &img)`: does nothing outside
  `run`, when `name` is not wanted, or when `img` is empty. A name not in `texNames()` (`mask`
  included), or an image other than `CV_8UC1` / `CV_8UC3`, is refused with a yellow warning once per
  processor and name (a set on the processor, read only by `publish`). Otherwise `img.copyTo(fresh)` with `fresh` a default-constructed `cv::UMat`
  (fresh memory, item 2) into the map, replacing an earlier publish of that name in the same call.
- Deleted: `setMask`, `getMaskFrame`, `m_mask_image`.

Processors: each `setMask(x)` becomes `publish("display", x)`, one per file. DenseFlow's
first-frame / size-change path also sets `m_threshold_output = output`, as Difference's does: else
a threshold left from before a switch (its analysis skipped) is analysed on the first frame back,
the false-motion contours `reset()` exists to prevent.

### Handoff (`cvglCV`, `include/cvglCV.hpp`, `src/cv/cvglCV.cpp`)

- `CvTexMap preprocess(const cv::UMat &input, ICVProcessor *proc, const std::set<std::string>
  &wanted)`, in this order: when `proc` is non-null and `proc != m_last_proc`, `proc->reset()`;
  then `m_last_proc = proc`, **null included**, so Basic -> none -> Basic resets Basic; then, with
  `proc` null (passthrough), return an empty map: no resize, no copy (passthrough publishes
  nothing, items 3 and 5; `cvglCV::processFrame` already ignores `preprocess`'s output); otherwise the
  resize as now and `return proc->run(resized, output, wanted)`. `m_last_proc` is only touched
  under `m_process_lock`.
  - Departure from item 4's wording ("in `run()`"): the check sits beside the call to `run()`,
    because only `cvglCV` knows which processor ran last. Same thread, same moment.
- `cvglCV::processFrame`: copies `m_wanted` (under `m_wanted_lock`) into a local set before `preprocess`.
  Under `m_frame_lock`, beside `m_frame_back` / `m_frame_back_time`:
  `m_textures_back = CvTexSet{frame_timestamp, std::move(map)}`, a move: only pointers change under
  the lock (item 2). A set not swapped before the next frame is replaced whole, as the frame is.
- `swapFrameBuffers` swaps `m_textures_front` / `m_textures_back` with the frame.
- New: `const CvTexSet &displayTextures() const` (GL thread, the front set, like `analysisFrame`);
  `void setWantedTextures(std::set<std::string>)` (no `cv_`, under `m_wanted_lock`);
  `std::vector<std::string> texNames() const`: `mask` plus every processor's `texNames()`, sorted,
  unique, no `cv_`.
- Deleted: `cacheMaskFrameForDraw` (both overloads), `getMaskFrame`, `m_mask_frame`, `m_lock` (only
  they used it), `m_reset_preprocess`.

### Cvimage layers (GL side: `cvglScene`, `StandardShaderSpecs.hpp`, shaders)

Departure from item 6: the layers are `cvimage`, not `overlay` (user, 2026-11-25; see Decided
against (C1)).

- Four drawables replace `object::Mask`: names `cvimage_1`..`cvimage_4`, OSC prefixes `cvimage/1`..
  `cvimage/4` (as `auto_hull_filled` is `hull/filled`), draw orders 2-5 (above the loop's 1, below
  the contours' 6, in number order), shader `cvimage`, the static full-screen quad with the Y flip
  `Mask` had, colour (1, 0, 1, 0.8), disabled. Each has the drawable parameters (`enable`,
  `order`, `feedback`) and the spec's (`color`, `invert`).
- `/cvimage/N/tex`: a scene parameter, `param::Choice` with choices `""` then `cv_` + each known
  name, stored in `m_cvimage_tex[4]` under `m_cvimage_lock`. Default `cv_display` on cvimage 1,
  `""` on 2-4. Like G2's mask names, the Choice does not refuse other strings.
- `void setCvTexNames(std::vector<std::string>)`: the known names, no `cv_`. Read by
  `getParameters()` for the choices, so it must be called first: MainProcess calls
  `m_scene->setCvTexNames(m_cv.texNames())` in `initMainParamHandlers`, before
  `m_scene->getParameters()`.
- `void setCvTextures(const CvTexMap &)` (GL thread): uploads each tex into a scene-owned
  `cvglTexture` per name (made on first use; `setTextureBW` for 1 channel, `setTexture` for 3),
  records its channel count, and sets 0 for every known name the set lacks. One upload per tex per
  set, however many layers name it.
- In `render`, before drawing, beside the mask-name warnings: each layer's name resolves when it
  is `cv_` + a known name. The drawable's `external_texture` is that tex's id (else 0) and its
  `channels` attribute the tex's count (0 when unknown, `""`, or absent from the latest set). An
  unknown non-empty name warns once per address and name, listing the known `cv_` names, through
  `m_mask_warned`, in G2's format.
- `std::set<std::string> wantedCvTextures() const`: the known names (no `cv_`) that enabled layers
  name.
- `cvimage.fs` replaces `mask_overlay.fs`, `CvImageShaderSpec` replaces `MaskOverlayShaderSpec`;
  uniforms `cvimage_tex`, `cvimage_color`, `cvimage_invert`, `cvimage_channels`. Channels 0:
  `discard`. 1: `vec4(color.rgb, color.a * abs(invert - t.r))`, as now. 3: `vec4(t.rgb, color.a)`;
  rgb and `invert` do not apply to a colour tex. A new shader file: re-run `cmake -B build`.
- Deleted: `object::Mask`, `isMaskEnabled`, the Mask registration and quad.
- `Drawable::external_texture`'s comment: no longer only an FBO's.

### Frame sequence (`cvgl_lua_MainProcess`, GL thread)

In the `!m_draw_black` block, after `newCameraFrame`, not gated by `m_draw_frame`:

```cpp
const CvTexSet &textures = m_cv.displayTextures();
if (textures.time != m_last_tex_time)
{
  m_scene->setCvTextures(textures.textures);
  m_last_tex_time = textures.time;
}
m_cv.setWantedTextures(m_scene->wantedCvTextures());
```

- The check reads the set's own time, not `analysisFrameTime()`: equal while the frame waits for
  `process()`, and reading the set's keeps decoupling a CV-side change (item 3). A held video gets
  a fresh `system_clock::now()` per delivery (`processFrame`), so a re-processed held frame is a
  new set.
- `uploadFrameTextures` uploads only the frame. Deleted: its mask half and the staleness hide
  (`m_mask_disabled_for_staleness`). A set always matches its frame, so after a switch the old
  processor's tex shows only over the old processor's frame. That also fixes the bug
  `docs/mainprocess-composition-plan.md` records: the hide re-enabled a mask overlay a cue had disabled.
- Behaviour changes, intended:
  - A cvimage layer updates with `/video/enable` off; it froze before, being uploaded in
    `uploadFrameTextures`.
  - Passthrough shows no cvimage; before, the resized frame in the mask colour.
  - A layer just enabled shows its tex from the first set made after the camera thread reads the
    wanted name: a frame or two.

### Threading

- Camera thread, under `m_process_lock`: reads `m_wanted` (its lock), `reset()`, `run()`, the copies
  in `publish`, the move under `m_frame_lock`.
- GL thread: the swap (under `m_frame_lock`), reads the front set (no lock, as the front frame),
  uploads, writes `m_wanted` (its lock), reads `m_cvimage_tex` (its lock).
- OSC thread: writes `m_cvimage_tex` (its lock) and layers' `enabled` (unlocked, as every
  drawable's is today).
- The pre-existing swap race (What the code says) is unchanged: the set and the frame swap
  together, so they stay paired and step back together. The new-set check is "different", not
  "newer", so the older set is uploaded, matching the frame shown.

### Cue migration

`/mask/enable|color|invert` become `/cvimage/1/enable|color|invert`, every use, in one pass:
`proj/basic-test` (`cue_1`, `cue_2`, `cue_3` with its `outputBundle:add` at line 61,
`cue_seq_test`, `test_init_close_a`, `test_init_close_b`) and `proj/apo-basic-send/apo-cue.lua`
(14 uses in 7 files); `servers/tests/fixtures/cue_1.lua` (3); the address counted at
`servers/tests/lua/test_cues_basic.lua:91`. No cue gains `/cvimage/1/tex`: its default is the
image `/mask` showed.

### Tests (`cvgl_tests`)

`test_cv_textures`, new, no window: a `cvglCV`; processors chosen through `getStrategyParams()`'s
`/use/preprocess`; frames 64x48 `CV_8UC3` sent with `processFrame(f, t, false)` (no analysis, so
nothing runs on the pool); sets read with `displayTextures()` after `swapFrameBuffers()`.

1. **Nothing wanted**: the set's time is the frame's, and it holds no tex.
2. **Wanted**: Basic, `mask` and `display` wanted: both present, `CV_8UC1`, non-empty.
3. **Fresh copies**: Basic, `mask` wanted. Frame A (white), swap, clone the front `mask`; frame B
   (black), no swap: the front `mask` still equals the clone (`cv::norm` `NORM_INF` 0). Basic overwrites its
   threshold in place when analysis is skipped: item 2's case.
4. **Passthrough** (`none`), everything wanted: empty set, time set.
5. **Reset on activation**: Difference, `mask` wanted. Frames F1 (white), F2 (black); switch to
   Basic, one frame; switch back, frame F3 (white): its `mask` is all zero. Without the reset it is
   F3 against F2, white against black, and not zero.
6. **Names**: `texNames()` is `{display, mask}`.
7. **Publish rules**: a test `ICVProcessor` declaring `display`, `extra`; `run` called directly. Its
   `process` publishes `display` (8UC1), `extra` (`CV_32FC1`), `stray` (8UC1, undeclared) and sets
   `out` (8UC1). Everything wanted: `display` and `mask` present, `extra` and `stray` absent. Only
   `mask` wanted: `display` absent.

`test_gl_cvimage`, new, `test_gl_feedback`'s hidden-window harness: `setCvTexNames({"display",
"mask"})` before `getParameters()`; other drawables disabled, `Frame` black; `setCvTextures` with
`display` a 1-channel image, white on its left half, and `mask` 3-channel solid green.

8. **Mono**: cvimage 1 `cv_display`, colour (1, 0, 0, 1): left red, right black. `invert` 1: the
   reverse.
9. **Colour**: cvimage 2 `cv_mask`, colour (1, 0, 0, 0.5): green at half alpha over black, not red.
10. **Absent**: a set with `display` only: cvimage 2 draws nothing, cvimage 1 as in 8.
11. **Unknown and empty**: `cv_bogus`, `lumakey`, `""`: nothing drawn.
12. **Wanted**: cvimage 1 enabled `cv_display`, 2 enabled `cv_mask`, 3 disabled `cv_display`, 4
    enabled `cv_bogus`: `wantedCvTextures()` is `{display, mask}`; with 2 disabled, `{display}`.
13. **Order**: cvimages 1 and 2 enabled over the same pixel, both opaque: cvimage 2's colour shows.
14. **Unchanged**: `test_gl_feedback` and `test_gl_flow` pass with `obj::Mask` removed from their
    disable lists; `luajit servers/tests/lua/test_cues_basic.lua` passes after the migration.

### Code touched

- New: `src/cv/CvTexSet.hpp`, `src/shaders/cvimage.fs`. Deleted: `src/shaders/mask_overlay.fs`.
- `src/cv/processors/ICVProcessor.hpp`, `src/cv/processors/ICVProcessor.cpp`; the eight
  `src/cv/processors/Processor*.cpp` (DenseFlow's first-frame path too).
- `include/cvglCV.hpp`, `src/cv/cvglCV.cpp`.
- `include/cvglScene.hpp`, `src/gl/cvglScene.cpp`, `src/gl/StandardShaderSpecs.hpp`,
  `src/gl/Drawable.hpp` (comment).
- `servers/lua_core/cvgl_lua_MainProcess.cpp` / `.hpp`.
- `servers/tests/test_main.cpp`, `servers/tests/fixtures/cue_1.lua`,
  `servers/tests/lua/test_cues_basic.lua`; the seven cue files above.

### Not in C1

- CV flow to GL (item 7: method 3 deferred), and with it item 4's time, units and pair limit.
- CV texes in the loop's mask table (item 8: G2, the next step).
- GL masks or camera frames in a cvimage layer; shape fills (G2-tex).
- More texes per processor: added when a processor needs one.
- Refusing GL producer names that start with `cv_` (a rule for W).
- Decoupling the frame from `process()`, and the readout it needs (item 1).

### Open

- **The swap race**: fix it in C1 (set `m_frame_ready_to_swap` inside `m_frame_lock`), measure
  first (a GL-side count of swaps whose frame time goes backward), or leave it. The user was
  unsure (2026-11-25).

### Decided against (C1)

- Products on the analysis result: late by the contour time, dropped when the pool queue is full.
  The display frame waiting for contour analysis. (item 1)
- Decoupling the frame from `process()` inside C1: a later step, after a readout. (item 1)
- Sharing the processor's buffer under a never-overwrite rule; copying only when no job took the
  buffer; `copyTo` into a reused member, as `setMask` did. (item 2)
- A plain struct of products instead of named texes. Lua reading tex pixels. (item 3)
- `reset()` in `selectProcessor`: OSC thread, while `process()` may read `m_prev_frame`. The 1 s
  rule alone for a switch-back: covers only DenseFlow's field, and only gaps over 1 s. (item 4)
- A second CV-to-GL path beside the old mask frame; a separate display slot (`setDisplay`). (item 5)
- GL masks and camera texes in C1's cvimage layers: a second placement; G2-tex. (item 5)
- One name per processor (`difference_mask`): blanks every view and cue on a switch. An
  un-numbered `/cvimage/tex` alias: two addresses per parameter. One layer only. (item 6)
- Naming the four layers `overlay` (item 6's name): contours, hulls, min-rects and defects draw on
  top too, so it does not say which these are; they show a CV image, not shapes found in it.
  `/cv/N`: takes all of `/cv/` for four layers, leaving no room for CV-side settings. `/view/N`:
  says less about what it holds. `/cvtex/N`: stutters (`/cvtex/1/tex`). (2026-11-25)
- DenseFlow's field into GL (method 3) in C1: deferred, not rejected. (item 7)
- A CV mask in the loop's mask table in C1: the next step. (item 8)

### C1 as built

Built to the spec, 2026-11-25. Where the code says more than the spec did:
- The cvimage layers resolve their names at the top of `cvglScene::render`, not beside G2's
  mask-name warnings: those sit inside the loop-active branch, and the layers draw with the loop off.
- The unknown-name warning fires only for an enabled layer, as G2's fire only for a mask in use.
  Without that, a scene with no `setCvTexNames` call (the older GL tests) warned for layer 1's
  default `cv_display` while it was disabled.
- `setCvTextures` sets `GL_UNPACK_ALIGNMENT` to 1 around its uploads (restoring the old value), so a
  1-channel tex whose width is not a multiple of 4 uploads unskewed.
- Tests 3 and 5 were checked against mutations: with `publish` sharing the buffer instead of copying,
  test 3 fails (front mask changed by 255); with the reset removed, test 5 fails (3072 non-zero
  pixels in F3's mask).

## G2 spec

Status: **landed 2026-11-25**, `cvgl_tests` green including tests 15-22 below; checked by hand on
a live camera 2026-11-26 (works). Written from C1 item 8 and the two G2 questions the
user answered on 2026-11-25 (a gain names a CV image by its own name; a colour image reads as
brightness), after reading the code it changes (`cvglScene.{hpp,cpp}`, the draw block in
`cvgl_lua_MainProcess.cpp`, `cvglTexture.hpp`).

### What it does

- Every known CV tex is a mask, named as the cvimage layers name it: `cv_mask`, `cv_display`. They
  are the first entries of the mask table, so `/feedback/pregain/mask`, `/feedback/fb/mask`,
  `/mask_combine/a` and `/mask_combine/b` can all name one, several at once.
- A **mapping pass** draws the active processor's tex into a loop-size `GL_RG8` target in screen
  space, as every mask is. No consumer shader learns camera space (C1 item 8).
- The value is the tex's grey level; a colour tex reads as its brightness, with `lumakey`'s
  weights (0.299, 0.587, 0.114). Only GraphSeg's `display` is colour today (yellow boundaries,
  which come out bright).
- Coverage is 1 inside the camera picture, 0 outside it (as `motion`). The whole mask has no data
  when the latest CV set lacks the tex: the active processor does not publish it, passthrough, or
  the tex was only just named (the camera thread copies it from the next frame it processes, a
  frame or two later). No data reads as 1, so the gain then acts unmasked.
- A CV mask has **no settings**: no `tol`, `fade`, `mix` or `invert` of its own. A grey image is a
  soft gain; a black-and-white mask on `fb` keeps the trails where white and erases them at once
  where black. Each gain's own `invert` still applies (`/feedback/fb/invert` erases where white).
  A threshold or erase speed comes later, as a key op that can read any image (Not in G2).
- A CV tex is copied by the camera thread only while something needs it: an enabled cvimage layer
  names it (C1), or, with the loop enabled, it is a needed mask (named by a gain, or read by a
  needed `mask_combine`).
- No new addresses. The four mask-name parameters gain the `cv_` names among their choices.

### Order: CV masks first

- The table becomes `cv_<name>` for each known name, in `setCvTexNames`'s order (`cvglCV::texNames()`
  is sorted: `cv_display`, `cv_mask`), then `lumakey`, `motion`, `mask_combine`.
- A CV mask reads no mask, so it can go first, and being first every later producer may read it:
  `mask_combine` can take bright AND inside the CV mask.
- The needed set, the earlier-only rule and the warnings are G2-combine's, unchanged: a CV entry is
  found by `maskIndex` like any other. `flowWanted` is unaffected.

### Mapping pass (`cvmask.fs`)

```
if !mapped or channels == 0: out = (1, 0) everywhere   // C++ clears the target instead of drawing
u = (screen_to_cam * vec3(Texcoord, 1)).xy             // G1's mapping, as motion
if u outside [0,1]^2: out = (1, 0)                     // outside the camera picture: no data
else:
    t = textureLod(tex, u, 0.0)                        // unit 0: the CV tex
    v = channels == 3 ? dot(t.rgb, vec3(0.299, 0.587, 0.114)) : t.r
    out = (v, 1)
```
- `screen_to_cam` is the one `render` computes when `mapped`, copied from the feedback attributes
  as `motion`'s is. It applies unchanged because a CV tex covers exactly the camera picture: the
  cvimage layers draw it on the `Frame` quad (same Y flip) under the same `transform`, and
  `cvglCV::preprocess` resizes by one scale, aspect kept (read 2026-11-25).
- `textureLod` at level 0, as `motion`: a texture read with implicit derivatives inside the
  outside-the-picture branch is undefined in GLSL. The tex is sampled linearly (`cvglTexture`'s
  filters), so a black-and-white mask magnified to the loop's size has an edge about one analysis
  pixel soft. On `fb` that is a thin band that erases a little slower (G2-mask, Feedback pass).
- The upload formats (`setCvTextures`, C1): a 1-channel tex is `GL_RED` into `GL_RGB`, so `.r` is the
  grey; a 3-channel tex is `GL_BGR` into `GL_RGBA`, so `.rgb` is RGB and the weights apply as
  written.
- No staleness rule (motion has a 1 s one). A CV set always matches the frame under it (C1), so a
  held tex still describes what is on screen. The mask is remade each render frame from the latest
  uploaded set, so a changed transform shows without a new camera frame, as `motion`'s does.

### Code touched

- `src/shaders/cvmask.fs`, new. Re-run `cmake -B build`.
- `src/gl/StandardShaderSpecs.hpp`: `CvMaskShaderSpec`, tag `cvmask`, registered in
  `defineShaderSpecs`. Attributes `screen_to_cam` (mat3) and `channels` (int), both written by the
  scene; **no parameters** (`bindParameters` returns none). Uniforms `tex` (unit 0),
  `screen_to_cam`, `channels`. `cvmask` is a shader name only, never a mask name.
- `cvglScene`:
  - `MaskProducer` gains `std::string shader`: the spec and shader it runs. `init`'s three entries
    set it to their own name; each CV entry's is `cvmask`. `getParameters`' per-producer
    `bindParameters` and `runMaskPass`'s `getShader` / `setupUniforms` read `shader`, not `name`.
  - `setCvTexNames` also removes the table's `cv_` entries and inserts `cv_<name>` for each name at
    the front, each with `cvmask` attributes. It must now run **after `init`** (it reads the
    registered spec) and before `getParameters` (the choices): MainProcess already does;
    `test_gl_cvimage` moves its call below `init`.
  - `runMaskPass`, for an entry whose shader is `cvmask`: the slot is `m_cv_textures.at(name minus
    "cv_")`; when `!mapped` or the slot's `channels` is 0, clear the target (no data) and return;
    otherwise copy `screen_to_cam`, set `channels`, bind the slot's texture at unit 0, draw.
  - `wantedCvTextures()` also adds, when the loop drawable is enabled, each CV entry that
    `neededMasks(maskNames())` marks. The names are copied before `m_cvimage_lock` is taken: the two
    locks are never held together. Its comment changes from "what enabled layers name".
  - `getParameters`, `neededMasks`, `warnUnknown`, the absent mask: unchanged. The choices follow
    the table, so `cv_` names reach all four (`mask_combine`'s inputs too, being earlier), and an
    unknown name now lists them among the known masks.
- `cvgl_lua_MainProcess.cpp`: nothing. `setWantedTextures(wantedCvTextures())` already runs every frame
  before `render`, and the set upload does not change.
- `proj/sc-dev/feedback-test.lua`, trimmed (user, 2026-11-25: masks are tried from the ImGui panel,
  whose four mask-name dropdowns list the `cv_` names). Today every key re-sends the whole loop
  state (`sendLoop`), overwriting whatever ImGui set. After: `init` sends the starting state once;
  the mouse trail stays; **no keys** (user, 2026-11-25): the key branch, the state only keys change,
  the status prints and the header's key table go. The header says to set the rest from ImGui.
- `servers/tests/test_main.cpp`: the tests below.

### Tests (`test_gl_cvimage`, numbered on from 14)

Its harness, with the loop enabled for these (`/feedback/enable 1`); `setCvTexNames({"display",
"mask"})` now after `init`. Masks read with `maskTexture`; positions are the screen's (top-left is
the window's top-left), whatever row order the readback uses.

15. **Placed**: `display` 1-channel, white in its top-left quadrant only (first rows, first
    columns), `/feedback/pregain/mask cv_display`, identity transform: `cv_display`'s value is 1 at
    the screen's top-left quadrant centre, 0 at the other three, coverage 1 at all four. Catches a
    missing or doubled Y flip and a mirrored X.
16. **Colour as brightness**: `mask` 3-channel solid pure red (OpenCV `(0, 0, 255)`), named on
    `pregain`: value 0.299 within 2/255 (a swapped channel order reads 0.114), coverage 1.
17. **Absent**: a set with `display` only, `pregain` naming `cv_mask`: coverage 0 everywhere, and
    the loop after one frame equals the unmasked result. Then a set with `mask`: coverage 1.
18. **Outside the picture**: `test_gl_feedback`'s half-width transform: coverage 0 in the bars, 1
    inside. A zero-scale transform (not `mapped`): coverage 0 everywhere.
19. **Into the loop**: `Frame` white and routed into the loop, `pregain` 1, `/feedback/pregain/mask
    cv_display` with `display` white on its left half: after one frame the loop holds 1 on the
    left and 0 on the right; with `/feedback/pregain/invert 1`, the reverse.
20. **Wanted**: every cvimage layer disabled. Loop enabled, `/feedback/fb/mask cv_mask`:
    `wantedCvTextures()` is `{mask}`; loop disabled: `{}`. `/feedback/fb/mask mask_combine`,
    `/mask_combine/a cv_display`, loop enabled: `{display}`. `/mask_combine/a cv_display` with no
    gain naming `mask_combine`: `{}`.
21. **Read by `mask_combine`**: `pregain` `mask_combine`, `a` `cv_display` (left half white), `b`
    `""`: `mask_combine`'s value and coverage equal `cv_display`'s at the left and right centres
    (an earlier entry: real data, no "not before" warning).
22. **Table**: `/feedback/pregain/mask`'s choices are `""`, `cv_display`, `cv_mask`, `lumakey`,
    `motion`, `mask_combine`; `/mask_combine/a`'s the same without `mask_combine`. `cv_bogus` on
    `pregain` acts as no mask (warning printed, not asserted).
23. **Unchanged**: tests 8-14; `test_gl_feedback` and `test_gl_flow` (no `setCvTexNames`, so the
    table is the three GL producers as before).

Manual (`feedback-test.lua` running, masks named from the ImGui panel, with a processor whose mask
is clear, e.g. Basic or Difference): `cv_mask` on `pregain` (fresh image only inside the CV mask) and on `fb` (trails kept inside it,
erased outside at once; inverted, the other way round); a switch to passthrough leaves the gain
unmasked.

### Not in G2

- DenseFlow's field into `displace` (C1 item 7, deferred).
- Settings on a CV mask (threshold, `mix`, an erase speed): a key op that reads any image, e.g.
  `lumakey` given a source. With W, or sooner if live use asks for it.
- GL masks or camera frames in a cvimage layer (G2-tex).
- A tex from a processor other than the active one (C3).
- Refusing GL producer names that start with `cv_` (a rule for W): no GL producer does today.
- The pass cost: one loop-size pass per needed CV mask per frame, not measured.

### Docs on landing

- `CHANGELOG.md`: CV texes as masks (`cv_<name>`, first in the table), brightness for colour, no
  data outside the picture and when the set lacks the tex, copied when needed.
- `ARCHITECTURE.md`: line 49 (the table now starts with the CV entries; `MaskProducer::shader`),
  line 50 (`wantedCvTextures()` includes needed CV masks; `setCvTexNames` after `init`), line 52 (the
  render summary's list of producers).
- This doc: G2 as built, Staging.

### Decided against (G2)

- One `cvkey` op choosing its image with `/cvkey/tex`, with `tol`/`fade`/`mix`: one CV image at a
  time until W, and two names for one image (user, 2026-11-25).
- Reading a colour tex's red channel, or refusing a colour tex (no data, warn once): brightness
  keeps GraphSeg's yellow boundaries bright (user, 2026-11-25).
- Each consumer mapping camera space itself: `screen_to_cam` in `feedback` and `mask_combine` both
  (C1 item 8).
- A staleness rule like `motion`'s 1 s: the set matches the frame on screen.
- Making every known CV mask every frame, or copying every tex always: done only when needed, like
  every other producer and tex.
- A spelling in the mask table other than the cvimage layers' (`cvmask_display`, say): same names
  everywhere (the G2-tex direction).

### G2 as built

Built to the spec, 2026-11-25. Where the code says more than the spec did:
- "No data" is `cvglFramebuffer::clear()`, which writes (0, 0), not the pseudocode's (1, 0), as
  `motion`'s `!mapped` path already did. Every reader goes by coverage (the gains'
  `mix(1, v, coverage)`, `mask_combine`'s "an input without data takes no part"), so the value under
  coverage 0 is never read. Outside the picture the shader itself writes (1, 0), as specified.
- `runMaskPass` also clears when the slot has no texture yet, not only when its `channels` is 0.
  `setCvTextures` sets the two together, so this is a guard, not a second case.
- Test 15's readback: `glGetTexImage` row 0 is the screen's bottom (texcoord y 0), so the screen's
  top quadrant is read at y 0.75. It agrees with the mapping: the `Frame` quad's texcoords put image
  row 0 at the top, and `screen_to_cam` sends screen y 1 to camera y 0. Read back: top-left 1/1,
  the other three 0/1, so neither axis is flipped.
- `test_gl_cvimage`'s `draw` takes an optional transform (test 18's half-width and zero scale).
- The manual check (G2 spec, Tests, last paragraph) was done 2026-11-26 on a live camera: works.

## G2-tex (in discussion, 2026-11-26)

Staging's G2-tex: every tex in one lookup (GL masks and camera texes join CV texes), placed by its
space; camera texes for every wanted camera; shapes filled with a tex.

### What the code says (read 2026-11-26)

- Three kinds of named texture, in three places:
  - CV texes: `m_cv_textures` (names without `cv_`), a `cvglTexture` each, 1 or 3 channels, camera
    space, uploaded once per new set. What enabled cvimage layers name goes back to CV as the
    wanted set (`wantedCvTextures` -> `setWantedTextures`), plus needed CV masks.
  - GL masks: `m_masks`, in table order (`cv_<name>` first, then `lumakey`, `motion`,
    `mask_combine`), `GL_RG8` (value, coverage), the loop layer's size, screen space. Made only
    while the loop is active, after pass 1 (the layer) and before pass 2, and only when needed
    (`neededMasks`: named by `pregain`/`fb`, or by a needed `mask_combine`).
  - The camera frame: the `frame` drawable's own `texture`, from the `/use/camera` camera's display
    frame, uploaded on every render frame while `/video/enable` is on (`uploadFrameTextures`), not
    only on a new frame.
- Consumers by name: the four cvimage layers (`/cvimage/N/tex`, CV texes only, drawn through
  `transform`) and the mask readers (`/feedback/pregain/mask`, `/feedback/fb/mask`,
  `/mask_combine/a|b`, mask table only).
- A drawable routed into the loop (`/<prefix>/feedback` 1 or 2) draws in pass 1, before any mask
  is made this frame; `lumakey` reads that layer.
- The loop's targets are the window framebuffer's size (`cvglFeedbackTargets::prepare`), so a
  screen position is `gl_FragCoord.xy / size` in the layer pass and the screen pass alike.
- Shapes: polygon meshes (`contour`, `hull/filled`) carry texcoords `(x / w, y / h)` of the
  analysed frame, row 0 at the top: the `frame` quad's texcoords, so a camera-space tex sampled
  there lines up with the picture. Both use the `solid` shader. Lines (`hull`, `minrect`, Lua
  shapes and beziers, defects) have per-segment texcoords; there is no filled Lua shape.
- `textured_contour`: registered with the `screen` shader (the frame's) at order 7, but nothing
  fills its mesh or its texture outside the tests. A placeholder for a contour filled with the
  frame.
- Cameras: each configured camera runs its own thread and calls `processFrame(frame, id)`; every
  frame but the `/use/camera` camera's is dropped at the top. The display frame is the camera's
  frame as delivered (CV resizes its own copy; flips are in `transform`). `transform` is a scale
  only, its aspect taken from the first camera found. Cameras exist before the scene's parameters
  are collected, so their count is known when the `Choice` lists are built.

### Open questions (recommendation first)

1. **One stage.** Built in this order: the lookup and placement by space (2-6), shape fills (7-8),
   the `camera` tex (9), other cameras (10). Other cameras can be tested without hardware: two
   video files in a config are two cameras. Alternative: other cameras as a stage of their own,
   since they are the only part touching the camera threads.
2. **Names.** One name, one image; the consumer picks the representation.
   - `cv_<name>`: drawn, the CV tex in camera space; as a mask, G2's mapped `cv_<name>`.
   - `lumakey`, `motion`, `mask_combine`: the GL masks, screen space.
   - `camera`: the `/use/camera` camera, what `frame` shows; like `cv_`, "the active one".
     `camera_<n>`: camera n, numbered as `/use/camera` numbers them (config index, from 0).
   - `cv_` and `camera` reserved as prefixes for GL producers (a rule for W).
   - The mask readers still take mask-table names only: a camera or CV image read as a mask is the
     key op G2 deferred ("Not in G2").
3. **Placement by space, in the shader.** Camera space: the drawable's texcoords, through
   `transform` (today's path). Screen space: `gl_FragCoord.xy / size`. One shader per consumer
   with a `space` uniform; no second quad. So a cvimage layer shows a GL mask only inside the
   picture's rect, since its quad is the frame's. Alternative: an untransformed full-screen quad for
   screen texes, which also shows what lies under the letterbox bars (`lumakey` has values there;
   CV masks and `motion` are no data there).
4. **How a GL mask draws.** R as a mono tex (`color`, `invert`), alpha multiplied by G
   (coverage), so no data is transparent. Alternative: R alone, which shows no data as whatever
   the target stores there (0 where cleared, 1 outside the picture for a CV mask).
5. **Masks stay the loop's.** A cvimage layer or a fill naming a GL mask makes it needed, as
   `pregain`/`fb` do. With the loop off it draws nothing, silently (the name is known).
   Alternative: masks with targets of their own, independent of the loop (flow wanted whenever
   `motion` is needed; `lumakey` then needs a layer to read that is not the loop's): G3's layers.
6. **A GL mask is drawn in the screen pass only.** In the layer pass a consumer naming one draws
   nothing and warns once: the mask is made after that pass, and `lumakey` reads that pass's
   output, so drawing it there is a cycle, the earlier-only rule applied to drawables. A
   `feedback` 2 (both) drawable shows it on screen only. Alternative: the previous frame's mask in
   the layer pass (the target still holds it), a one-frame-late feedback through `lumakey`, written
   by accident rather than chosen. CV and camera texes are uploaded before rendering, so they
   draw in either pass.
   - **Agreed (2026-11-26), replacing the recommendation above**, which was
     broader than the cycle. Only `lumakey` reads the layer; `motion` reads the flow field (made
     before pass 1), `mask_combine` reads earlier masks, and a drawn `cv_<name>` is the CV tex
     (item 2), not a mask. Proposed: the needed masks run in two phases, each in table order:
     those that do not read the layer, even through a `mask_combine` input, before pass 1; those
     that do (`lumakey`, a `mask_combine` fed by it), after. Valid because a mask depends only on
     earlier ones, so none in the first phase depends on one in the second. Then only a
     layer-reading mask is refused in the layer pass, which lets `motion` be drawn into the loop
     with this frame's value (a motion history in the trails). Cost: each producer declares
     whether it reads the layer.
7. **Shape fills: `contour` and `hull/filled`.** `/contour/tex`, `/hull/filled/tex`: a `Choice`
   over the same names as the cvimage layers, default `""` = the solid colour as today. With a tex
   it samples as `cvimage.fs` does (mono in `color`; colour in its own colours with `color`'s
   alpha; coverage as 4 for a mask); a named tex with no data draws nothing. Lines are not filled
   (per-segment texcoords), and a filled Lua shape is a new drawable, not in G2-tex.
8. **Delete `textured_contour`**: `/contour/tex camera` is what it was for. Cost: three tests in
   `test_main.cpp` that use it as a spare drawable switch to another.
9. **`camera` owns its texture.** It moves from the `frame` drawable into the lookup; `frame` reads
   it as `external_texture`. Uploaded once per new frame (today every render frame), and whenever
   something names it, not only while `/video/enable` is on.
10. **Other cameras.**
    - `processFrame`: a camera other than `/use/camera` whose tex is wanted keeps its latest frame
      in a slot of its own (a lock and a frame count); the GL thread uploads a slot whose count
      changed. The wanted set is made on the GL thread, beside `wantedCvTextures`.
    - Placed in camera space through the one `transform`, so a camera whose aspect differs from
      the first one's is stretched to its rect. Recommended: accept that in G2-tex; a fit per
      source is "Several video sources" (To explore later). Alternative: each camera tex
      letterboxed inside the rect by its own aspect.
      (The fit per source is output-plan S2, built 2026-11-28: each camera is placed by its own
      aspect, in an area of its own.)
    - A crossfade needs no `mix`: `frame` shows `/use/camera`, and a cvimage layer above it showing
      `camera_1` at `color` alpha a is `addWeighted(cam0, 1 - a, cam1, a)`, which is the legacy
      `/overlap/cameras`. `mix(a, b, mask)` stays G3's. (Corrects Staging's "a crossfade is a `mix`
      of two".)
    - Assumed, to check in the spec: each provider (DeckLink, webcam, video player) hands
      `processFrame` a new buffer every frame. The active camera's frame is already kept without a
      copy (`m_frame_back`), so the code assumes this today.
    - Not: analysing another camera, or flow on one (Staging's "Later").
11. **The layers' name.** They now show GL masks and cameras, and `cvimage` says CV. Rejected for
    C1: `overlay`, `/cv/N`, `/view/N`, `/cvtex/N` (Decided against (C1)). Options: keep `cvimage`,
    or `/image/N/` ("they show an image, not shapes found in it", without the CV). Cost of a
    rename: 14 uses in 7 cue files (`proj/basic-test`, `proj/apo-basic-send`), `test_main.cpp`,
    `test_cues_basic.lua`, `fixtures/cue_1.lua`, migrated in one pass.
    - **Proposed by the user (2026-11-26): `tex_layer`** (`/tex_layer/N/`), not yet settled. Two
      costs raised: G3 uses "layer" for a render target that drawables are drawn into, so G3 would
      have a `tex_layer` drawable routed into a layer; and `/tex_layer/1/tex` repeats "tex", the
      reason `/cvtex/N` was turned down.
    - **The user's answer (2026-11-26):** after G3 a render target is a tex too (Staging's G3:
      "shapes rendered into a tex are these layers"). So a `tex_layer` can show a G3 layer, and the
      two uses of "layer" are related rather than in conflict: a G3 layer is a target, a
      `tex_layer` is a drawable placing a tex (a G3 layer among them) into one. Open: the stutter.

    - **Agreed (2026-11-26): `/layer/N/`** (`/layer/1/tex camera_1`), and "target" for G3's render
      targets (Model, Staging, Wiring reworded: `/target/<name>/...`), so "layer" names one thing.
      The loop's input target, `cvglFeedbackTargets::layer()`, is renamed `input()` in G2-tex.
      Noted, not decided: `/lumakey/target` (the luma keyed out) also uses the word.

**Agreed (2026-11-26):** 1-11 as recommended (6 as refined, 11 as above), with the alternatives as
offered in the conversation.

## G2-tex spec

From G2-tex (in discussion), items 1-11 as agreed 2026-11-26, and Decided A and B (raised while
writing it, agreed the same day).

### What it does

- The drawing consumers name any tex: the four layers (`/layer/N/tex`, were `/cvimage/N/tex`) and
  two shape fills (`/contour/tex`, `/hull/filled/tex`, new). A tex is a CV tex, a GL mask or a
  camera frame, and each is placed by its space in the shader.
- GL masks a drawing consumer names are made, in two phases around the loop's input pass, so only
  a mask that reads that pass is refused there.
- Camera texes: `camera`, the analysed frame (what `frame` shows), now owned by the lookup and
  uploaded once per new frame; `camera_<n>`, camera n's newest frame, for any camera.
- Renames and deletions: `cvimage` -> `layer`, `CvImageShaderSpec` -> `FillShaderSpec`,
  `cvglFeedbackTargets::layer()` -> `input()`; `textured_contour`, `cvglScene::setTexture` and
  `uploadFrameTextures` deleted.

### Names

Resolved on the GL thread, for a drawing consumer:

| name | tex | space | channels |
|---|---|---|---|
| `""` | none named | | layer: draws nothing; fill: its solid colour |
| `cv_<name>`, a known CV name | the CV tex (`m_cv_textures`) | camera | 1 or 3; 0 when absent from the set |
| `lumakey`, `motion`, `mask_combine` (each `m_masks` entry whose `shader` is not `cvmask`) | its target | screen | 2 when made this frame, else 0 |
| `camera` | the analysed frame | camera | 3 (1 for a grey frame); 0 before the first |
| `camera_<n>`, 0 <= n < the camera count | camera n's newest frame | camera | 3 (1); 0 while not wanted or before a frame |
| anything else | unknown | | draws nothing; warns once per address and name |

- Channels 0 draws nothing, silently: a known name may be empty (C1 item 6's rule).
- Names match the known list exactly; nothing is parsed (`camera_01`, `camera_-1` are unknown).
- The unknown-name warning lists the known names, through `m_mask_warned`, in G2's format.
- The mask readers (`/feedback/pregain/mask`, `/feedback/fb/mask`, `/mask_combine/a|b`) are
  unchanged: mask-table names only.
- `cv_` and `camera` are reserved prefixes for GL producer names (a rule for W; none clashes).
- The choices of `/layer/N/tex`, `/contour/tex` and `/hull/filled/tex`, in this order: `""`,
  `cv_` + each known CV name, the GL producers in table order, `camera`, `camera_0` ..
  `camera_<count - 1>`. Like every name parameter here, the `Choice` does not refuse other strings.
- The camera count is the number of configured cameras (`m_camera_providers.size()`, the range of
  `/use/camera`), including one that failed to open: its `camera_<n>` is known and never has data.

### The fill shader (`fill.fs`, `FillShaderSpec`, `"fill"`)

Replaces `cvimage.fs` and `CvImageShaderSpec` (a new shader file: re-run `cmake -B build`). Vertex
shader `basic_vertex.vs` as now. Used by `layer_1`..`layer_4`, `contour` and `hull/filled` (these
two move off `solid`; `solid` stays for the defects).

```glsl
uniform sampler2D fill_tex;   // unit 0
uniform vec4  fill_color;
uniform float fill_invert;    // mono and mask only
uniform int   fill_channels;  // -1 solid colour, 0 nothing, 1 mono, 2 mask (R value, G coverage), 3 colour
uniform int   fill_space;     // 0 camera (the mesh's texcoords), 1 screen
uniform vec2  fill_screen_size; // the bound framebuffer's size in pixels; read when fill_space is 1

if (fill_channels == -1) { FragColor = fill_color; return; }
if (fill_channels == 0) discard;
vec2 uv = fill_space == 1 ? gl_FragCoord.xy / fill_screen_size : Texcoord;
vec4 t = texture(fill_tex, uv);
if (fill_channels == 3) { FragColor = vec4(t.rgb, fill_color.a); return; }
float a = fill_color.a * abs(fill_invert - t.r);
if (fill_channels == 2) a *= t.g;          // no data is transparent
FragColor = vec4(fill_color.rgb, a);
```

- Attributes: `color`, `invert` (parameters, as `cvimage`'s: so `contour` and `hull/filled` gain
  `/contour/invert`, `/hull/filled/invert`); `channels`, `space`, `screen_size` (set by the scene).
- Camera space needs no mapping: the layers' quad has the `frame` quad's texcoords, and the
  polygon meshes carry `(x / w, y / h)` of the analysed frame, row 0 at the top, which is where a
  camera-space tex's row 0 is (read 2026-11-26, `cvglStandardObject::update`).
- Screen space: the loop's targets are `glfwGetFramebufferSize`'s size, and both passes set the
  viewport to the bound target's full size (`cvglFramebuffer::bind`, `bindScreen`), so
  `gl_FragCoord.xy / size` is the mask target's texcoord in either pass. `screen_size` is
  `targets->input()`'s size. Screen texes have data only while the loop is active, so the inactive
  path never samples one.
- A fill with nothing to sample (channels -1 or 0) binds `m_absent_mask`'s texture as its
  `external_texture`: the driver checks every sampler a program declares, and `hull/filled` draws
  every frame by default (the feedback pass's unit-2 note).

### Masks: needed, and two phases

- `MaskProducer` gains `bool reads_input` (true for `lumakey` only, set where the producers are
  pushed in `init`) and `bool made` (this frame).
- `readsInput(i, names)`: `m_masks[i].reads_input`, or `m_masks[i]` is `mask_combine` and an input
  names an earlier entry j with `readsInput(j, names)`.
- `neededMasks(names)` adds, to `pregain`'s and `fb`'s: each GL producer named by an enabled
  drawing consumer, unless that consumer draws only into the loop (`feedback` 1) and the producer
  reads the input (it would draw nothing). Then `mask_combine`'s inputs, as now.
  `flowWanted` and `wantedCvTextures` read it, so `motion` on a layer turns flow on, as on `fb`.
- `made` is cleared at the start of every `render`, whichever branch follows: otherwise a mask made
  while the loop was on would still read as made in the inactive draw. Render, loop active, after
  the flow pass: run the needed masks that do not read the input, in table order; pass 1; run the needed masks that do, in table order; pass 2;
  pass 3. Valid because a mask depends only on earlier ones, so none in the first phase depends on
  one in the second. `runMaskPass` sets `made` (also when it only clears to no data).
- Loop inactive: no mask is made, and a consumer naming one draws nothing, silently.

### The consumers, per pass

Before pass 1, before pass 3, and before the inactive draw, the scene resolves each drawing
consumer (layers 1-4, `contour`, `hull/filled`) into its attributes and `external_texture`, by the
table under Names. In pass 1 a GL producer that reads the input resolves to channels 0, with one
warning per address and name (`/layer/2/tex: 'lumakey' reads the loop's input, which this
drawable draws into; drawing nothing there`). A `feedback` 2 consumer shows it in pass 3 only.

`wantedCvTextures()` adds the known CV names that enabled fills name.

### Names under one lock

`MaskNames` becomes `Names`: `pregain`, `fb`, `combine_a`, `combine_b`, `layer[4]` (default
`cv_display`, `""`, `""`, `""`), `contour`, `hull_filled` (default `""`). Written by their
parameters on any thread, under `m_names_lock` (was `m_mask_names_lock`); copied once per use by
`names()`. `m_cvimage_tex`, `m_cvimage_lock` and `resolveCvTex` are deleted: one lock, so
`wantedCvTextures`'s note about never holding two goes.

### Cameras: scene side (`cvglScene`)

- `void setCameraCount(int n)`: after `init`, before `getParameters` (beside `setCvTexNames`).
  Makes the slots and adds the names to the choices.
- `void setAnalysisFrame(const cv::Mat &)`, `void setCameraFrame(int id, const cv::Mat &)` (GL
  thread): upload into the `camera` slot or camera `id`'s, as `setCvTextures` uploads (alignment 1;
  3 channels `setTexture`, 1 `setTextureBW`, any other count or an empty Mat no data).
- `std::set<int> wantedCameras() const`: the ids enabled drawing consumers name as `camera_<n>`.
- `frame`'s `external_texture` is the `camera` slot's texture once it has one. `cvglScene::setTexture`
  is deleted (its one caller was `uploadFrameTextures`); tests call `setAnalysisFrame`.

### Cameras: MainProcess side

- `struct CachedFrame { cv::UMat frame; uint64_t count = 0; }`: a vector sized to
  `m_camera_providers` before the first camera starts, and `std::vector<char> m_camera_wanted`,
  both under `m_camera_frames_lock`.
- `processFrame`, first, for every camera including the active one: under the lock, if wanted,
  keep `frame` (shares the buffer; every provider hands a fresh one each frame, read 2026-11-26:
  OpenCV camera and DeckLink use a local per frame, the video player releases and recreates its
  `_frame`) and increment `count`; else release any kept frame. Then the active-camera path as now.
- `draw()`, GL thread, where `uploadFrameTextures` was:
  - On a new display frame (`takeNewFrame`'s swap), `setAnalysisFrame`, only while `/video/enable`
    is on (Decided A): off freezes `camera` for every reader.
  - `wantedCameras()` is published under the lock. For each wanted id: copy the frame and count
    under the lock; if the count differs from the last uploaded (`std::vector<uint64_t>
    m_camera_uploaded`, GL thread only, 0 = none) and the frame is not empty,
    `setCameraFrame` outside the lock. An id that stopped being wanted: `setCameraFrame(id, {})`
    and its uploaded count reset to 0, so it shows nothing until its next frame.
- `uploadFrameTextures` is deleted.

### Renames and deletions

- `object::CvImage[4]` -> `object::Layer[4]`, names `layer_1`..`layer_4`, prefixes `layer/1`..
  `layer/4`; registration otherwise as now (orders 2-5, colour (1, 0, 1, 0.8), disabled).
- `cvglFeedbackTargets::layer()` -> `input()`, `m_layer` -> `m_input`, and their comments (five
  calls in `cvglScene.cpp`).
- `object::TexturedContour` and its registration deleted. Its test uses (`test_main.cpp` around
  1729, 1755, 1903-1980, 2241, 3214) move to a drawable that test does not otherwise use; the
  `solid` helper (1752) gives the frame its picture through `setAnalysisFrame`.
- `/cvimage/N/*` -> `/layer/N/*` in one pass: `proj/basic-test` (6 files), `proj/apo-basic-send`
  (1), `servers/tests/lua/test_cues_basic.lua`, `servers/tests/fixtures/cue_1.lua`,
  `test_gl_cvimage`'s helpers. `proj/*/logs/` are not migrated.

### Threading

- `m_names_lock`: name parameters (any thread) against the GL thread; held only to copy.
- `m_camera_frames_lock`: camera threads against the GL thread; held only to copy a `UMat` header
  and a count, never with `m_frame_lock` or `m_names_lock`.
- Uploads, mask passes and per-pass resolution are GL thread only.

### Code touched

- `include/cvglScene.hpp`, `src/gl/cvglScene.cpp`: names, lookup, phases, per-pass resolution,
  camera slots, the parameters, the renames.
- `src/gl/StandardShaderSpecs.hpp`: `FillShaderSpec` replaces `CvImageShaderSpec`.
- `src/shaders/fill.fs` (new), `src/shaders/cvimage.fs` (deleted).
- `include/cvglFramebuffer.hpp`: `input()`.
- `servers/lua_core/cvgl_lua_MainProcess.{hpp,cpp}`: kept frames, `draw()`, `setCameraCount`.
- `servers/tests/test_main.cpp`, the cue files and fixtures above.

### Tests (`test_gl_cvimage`, numbered on from 22)

23. **Renamed**: 8-22 pass on `/layer/N/` addresses.
24. **Choices**: with two CV names and `setCameraCount(2)`, `/layer/1/tex`, `/contour/tex` and
    `/hull/filled/tex` list `""`, `cv_a`, `cv_b`, `lumakey`, `motion`, `mask_combine`, `camera`,
    `camera_0`, `camera_1`, in that order.
25. **A mask, placed in screen space**: loop on, a transform of half width. A layer routed only into
    the loop puts white on part of the input; layer 1 (screen only) names `lumakey`. At a screen
    point where the camera and screen texcoords differ and the mask differs between them, the
    screen shows the mask at the screen position.
26. **No data is transparent**: layer 1 names `motion` with the loop on and no field: the screen
    under it is the background.
27. **Loop off**: layer 1 names `lumakey`: nothing drawn, no warning.
28. **Input pass**: a layer with `feedback` 1 naming `lumakey` draws nothing into the loop and warns
    once; with `feedback` 2 it is on screen. A layer with `feedback` 1 naming a `mask_combine` of
    CV masks draws this frame's value into the loop (change the CV tex between two frames, `fb` 0).
    A `mask_combine` fed by `lumakey` is refused in pass 1 like `lumakey`.
29. **Needed**: a layer naming `lumakey`, with `pregain`/`fb` naming nothing: the mask is made
    (`maskTexture` non-zero, its value read back). Disabled: not made.
30. **Fill**: a `contour` polygon over the left half, `/contour/tex cv_a` with a tex white on its
    top half: colour inside top-left, nothing bottom-left, nothing right. `""`: the solid colour.
    `cv_a` absent from the set: nothing. Unknown: nothing, one warning.
31. **Fill with a mask**: `/contour/tex lumakey`, loop on: the mask's value at the screen position,
    inside the polygon only.
32. **Cameras**: `setAnalysisFrame(green)`: `frame` shows green; layer 1 `camera`: green.
    `setCameraFrame(1, red)`, layer 1 `camera_1`: red. `wantedCameras()` is {1} while layer 1 is
    enabled, {} when disabled. `setCameraFrame(1, {})`: nothing.
33. **Wanted CV texes**: an enabled `contour` naming `cv_b` adds `b` to `wantedCvTextures()`.

Manual: two video files as cameras 0 and 1; layer 1 `camera_1` at `color` alpha 0.5 over `frame`
(a crossfade); `/use/camera 1` (no black or wrong frame on the switch); `/contour/tex camera`;
layer 1 `motion` with `feedback` 1 (a motion history in the trails).

### Not in G2-tex

- A fit per camera (stretched to the first camera's rect: item 10; "Several video sources").
- Analysing another camera, or flow on one.
- A camera or CV image read as a mask (the key op G2 deferred).
- A filled Lua shape; textured lines.
- Masks independent of the loop (G3's targets). `mix` (G3).
- `lumakey`'s own `target` parameter, which now shares the word with G3's targets (noted, item 11).

### Docs on landing

- `CHANGELOG.md`: `/cvimage/` -> `/layer/` (migration), the names and spaces, fills, masks drawn
  (coverage as alpha; loop only; refused in the input pass when they read it), `camera`/
  `camera_<n>`, `textured_contour` gone, `/video/enable` freezes `camera` (Decided A).
- `ARCHITECTURE.md`: line 50 (the CV image layers bullet), line 164 (`draw()`: the display frame
  upload and kept camera frames), and the render summary near line 52 (two mask phases).
- This doc: G2-tex as built, Staging.

### Decided (2026-11-26, both as recommended)

- **A. `/video/enable`.** It only gates the frame upload, so turning it off FREEZES the picture
  (it does not hide it; `/frame/enable` hides), and G1 kept that on purpose ("unfreeze a frozen
  frame"). Item 9 said `camera` uploads "not only while `/video/enable` is on", which would end the
  freeze. Agreed: `/video/enable` 0 freezes `camera` for every reader (`frame`, layers, fills),
  and `camera_<n>` is unaffected. Alternative, not taken: delete it.
- **B. `camera_<active>` is its own kept frame**, not an alias for `camera`, a refinement of item
  10 (which kept frames for cameras other than the active one). So `camera_<n>` always means camera
  n's newest frame, at the camera's rate, while `camera` is the analysed frame, at the CV rate,
  lined up with the contours. A switch of `/use/camera` shows no black or wrong frame. Cost: naming
  both `camera` and `camera_<active>` uploads one picture twice. Alternative, not taken:
  `camera_<active>` an alias for `camera` (the old camera's picture for a moment after a switch).

### Decided against (G2-tex)

- An untransformed full-screen quad for screen texes (item 3).
- A mask drawn as R alone (item 4).
- Masks with targets of their own, independent of the loop (item 5): G3's targets.
- No GL mask in the input pass at all; the previous frame's mask there (item 6).
- A `mix` op for a camera crossfade: a layer's alpha over `frame` is the crossfade (item 10).
- Other cameras as a stage of their own (item 1).
- Keeping `cvimage`; `/image/N/`; `/tex_layer/N/` (stutters); "layer" for G3's render targets
  (item 11).
- Letterboxing each camera by its own aspect: deferred to "Several video sources", not rejected.

### G2-tex as built

Built to the spec, 2026-11-26. Where the code says more than the spec did, or departs from it:
- **The display-frame upload waits for `/video/enable`.** The spec said "on a new display frame,
  only while `/video/enable` is on", which loses a swap that happens while it is off. With a paused
  source, turning it back on would then stay frozen on an older frame, where the code before
  uploaded on every draw. `m_analysis_frame_pending` (GL thread) is set at the swap and cleared at
  the upload. Off still freezes `camera` (Decided A).
- The input-pass refusal also warns for a `feedback` 2 consumer, once per address and name. The
  spec implied this; discussion item 6 says it ("in the layer pass a consumer naming one draws
  nothing and warns once").
- "An id that stopped being wanted" is `m_camera_uploaded[id] != 0` while not wanted, with no
  separate record of the previous set.
- The kept-frame vectors are sized right after `createProviders`, in `startCamerasAndWindow`,
  because the cameras start there, before the scene exists. The keep step runs before
  `processFrame`'s `!m_scene` return.
- `cameraIndex` reads digits but refuses a leading zero, a sign and more than six digits, and
  resolution checks the count. So the names it accepts are exactly `camera_0` ..
  `camera_<count - 1>`, the spec's exact-match rule.
- `uploadSlot` (shared by `camera` and `camera_<n>`) also refuses a Mat that is not 8-bit and
  clones one that is not continuous.
- `setAnalysisFrame` with an empty Mat leaves `camera` with no data, but `frame` keeps its last
  picture (its `external_texture` is not reset). `MainProcess` never passes an empty one.
- `m_screen_size` is updated only while the loop is active. The inactive draw resolves every mask to
  channels 0, so the stale value is never read.
- Test 26's premise was wrong. `motion` with no field reads as still (value 0, coverage 1,
  G2-mask's stale-field rule), not as no data, so the test asserts the background and value 0.
  Test 25 shows "no data is transparent" instead: at screen x 0.6 `lumakey` has value 1 and
  coverage 0, and nothing is drawn there.
- Test 28's `mask_combine` check sets `/feedback/decay 0`, so the loop holds this frame alone. In
  test 31, the pixel beyond the polygon is the loop's own green, asserted as not the fill. The tests
  use the CV names `display` and `mask`, not `a` and `b`. `test_gl_cvimage` is now `test_gl_layers`.
- No automated test covers the `MainProcess` side (kept frames, the pending display upload). The
  manual check (spec, Tests, last paragraph) is not done yet.

## G3 (in discussion, 2026-11-26)

Staging's G3: named targets plus `mix`; drawables routed by target name. **Agreed 2026-11-26:** the
open point under Proposed model (one list), items 1 (`/chain`, free target names with a cap), 2
(`/<prefix>/to`, a string of names), 3 (routing always honoured), 4 (listing is the loop's switch, a
layer shows it), 5 (masks off the loop, `/lumakey/in` any tex placed by space), 6 (what runs), 7
(`mix` as a stage, `/mix/amount` default 0), 8 (RGBA16F, cap 8), 9 (`/lumakey/luma`) and 10 (two
stages, G3 and G3-mix), and item 1's dropdowns (a function). **Every item is agreed. Specified
2026-11-26: see the G3 spec.**

### What the code says (read 2026-11-26)

- Routing is `Drawable::feedback` (0 screen, 1 the loop's input, 2 both), read in `render()`'s
  pass 1 (`!= 0`) and pass 3 (`!= 1`) and in `neededMasks`. With the loop off every drawable goes
  to the screen whatever its value, and no mask is made.
- One render target besides the loop's pair: `cvglFeedbackTargets::input()` (RGBA16F; the pair is
  RGBA32F), at the window framebuffer's size. Mask targets (RG8) are sized to `input()` and made
  only while the loop is on; `screen_to_cam` is computed only then too.
- The `feedback` drawable is two things: the loop's switch (`/feedback/enable`) and its placement
  on screen (`composite.fs`, which un-premultiplies).
- Uses of `/<prefix>/feedback`: `proj/sc-dev/feedback-test.lua` (2 lines), `test_main.cpp` (9).
- No string-list parameter kind exists (`ParameterHelpers.hpp`); a list is one `String`.
- An operation is a C++ `ShaderSpec` (11 in `StandardShaderSpecs.hpp`, about 80 lines each), and
  every shader is embedded in the binary (`EMBEDDED_SHADERS`), so a new effect is a rebuild.

### Goals it is checked against (2026-11-26)

Not a general-purpose TouchDesigner. Wanted eventually: transitions, multicam effects and mirror
effects built from Lua in the chain/`patch.lua` style; extendable with shaders; possibly used by
others. Read against the model:
- A transition is two targets and `mix`; a wipe is a Lua shape drawn into a third target and read
  as the mask (item 5's `/lumakey/in`). Gap: a dissolve needs `mix` to take an amount as well as a
  mask (item 7).
- Multicam: `camera_<n>` exists (G2-tex). Gap: the fit per camera ("Several video sources") stops
  being optional.
- A mirror or kaleidoscope is an operation reading a tex at remapped texcoords.
- Shaders without a C++ class per effect: user shader operations (To explore later, ISF).
- Where bloat would come from: one C++ class per effect, and a second ordering model beside W's list.

### Proposed model

Only drawables draw into targets. Operations (masks, the loop, `mix`) read texes and write their own
tex. A tex reaches a target only through a drawable (a layer, a fill, the loop's drawable). Targets
and operations run in one declared order, `/chain` (item 1); a read of something not yet made is
refused, as pass 1 refuses `lumakey`.

**One list (agreed 2026-11-26).** User shader operations and W's runtime instances have no place in
a fixed C++ table order: two instances of one shader, or one user shader reading another, can be
ordered without a list only by sorting on what reads what, the second ordering model G2-combine
rejected. So targets and operations are one list, W's stage list, with G3's `/chain` its
hand-written first form. Unlike a `sc_lib.chain` `{ bus = }` entry, whose position does not matter
(`docs/chain-to-plan.md`, because its writers are stages in the list), a target's writers are
drawables outside the list, so a target entry stands for their drawing step and its position does.

### Open questions (recommendation first)

1. **Which targets exist, and their order. Agreed (2026-11-26).** `/chain`, a string of names in
   run order: targets, and the operations that can read a target (`lumakey`, `mask_combine`,
   `feedback`, `mix`). `screen` is implicit and last. An entry reads only entries before it
   (`sc_lib.chain`'s earlier-only rule). A source that can never read a target (camera and CV texes
   with their mapping passes, `flow`, `motion`) is not listed, and is made at the start of the frame
   when needed, as now. Listing gives a position; whether an entry runs is item 6. This replaces the
   mask table's fixed order (G2-combine) and G2-tex's two mask phases, and it is the hand-written
   form of what a W patch builds (`patch.lua`'s `p:stages` is `sc_lib.chain`'s stage list).
   - Target names are free (`[a-z0-9_]`): made when listed, freed when removed, up to a cap (the
     pool's size; the number goes with item 8). A target listed past the cap warns and is treated as
     an unknown name. A reader naming an unlisted target warns once and has no data. Targets have no
     parameters in G3, so the registry need not know their names.
   - Default `"input lumakey mask_combine"`: today's order, with the loop off (item 4: listing
     `feedback` turns it on). One change: `mask_combine` over `motion` and a CV mask is no longer
     readable from a drawable in `input` (today it runs before pass 1 when it does not read
     `lumakey`). Nothing does that today.
   - Example: `/chain "shapes input lumakey feedback"`, `/contour/to shapes`, `/lumakey/in shapes`
     keys the shapes alone while the frame still enters the loop ("erase where no shape is drawn",
     the presence producer, with no new operation).
   - Costs: a cue lists operations, not only targets; a fixed operation has one position; a
     misordered list (`"lumakey input"`) warns and gives no data instead of being ordered for the cue.
   - Dropdowns, agreed (2026-11-26): `choices` may be a function the GUI calls every draw, so the
     targets `/chain` lists appear in every tex-name dropdown. Why: `Parameter::choices` is a fixed vector built with the registry
     (`ParameterHelpers.hpp:125`), and a parameter with choices is drawn as a combo box only, with no
     text entry (`cvglGUI.cpp:368-381`; it shows a current value outside its choices but cannot
     select one). So a free target name cannot be picked in the GUI for any tex-name parameter
     (`/layer/N/tex`, `/feedback/pregain/mask`, `/lumakey/in`, `/mix/a`); a cue or OSC can set it.
     W wants the same for instance names.
2. **Routing a drawable. Agreed (2026-11-26).** `/<prefix>/to`, a string of target names, default
   `"screen"`; `"input screen"` is today's `feedback` 2. A drawable writes into targets, so this is
   its `to` (`patch.lua`'s `sig:to(...)`, the stage list's `to`), and a list fans out. A name not in
   `/chain` is a dangling connection: warn once, not drawn there. A drawable in target T reads only
   texes made before T (today's pass-1 refusal of `lumakey` is one case). `/<prefix>/feedback`
   deleted, no shim (2 cue lines, 9 test lines). Cost: the GUI shows a text field.
3. **Loop off. Agreed (2026-11-26).** The loop off is `feedback` not listed, not a mode. Routing is
   always honoured: a drawable routed only into targets nothing reads is not seen, and those targets
   are skipped (item 6). It warns once (`frame: drawn only into input, which nothing reads`), as
   SC's `validateReaders` warns for a destination nothing reads. `input` is an ordinary target name:
   `/feedback/in`'s default and an entry of the default `/chain`.
4. **The loop's input, switch and display. Agreed (2026-11-26).**
   - `/feedback/in` names a target, default `input`; `feedback` is listed after it.
   - The switch is listing `feedback` in `/chain`, as spawning a node: removed, its trails are
     cleared and its buffer pair freed (today's clear on re-activation, `cvglScene.cpp:179`). A
     stage with state runs every frame while listed, read or not (item 6). `/feedback/enable` is
     deleted. Cost: switching the loop live means rewriting `/chain`.
   - The `feedback` drawable is deleted. The loop's output is a tex `feedback` (screen space,
     premultiplied), shown by a layer (`/layer/N/tex feedback`) like any stage's output, so every
     `/feedback/` parameter is the stage's. Costs: one of four layers; a cue showing the loop sets a
     layer; `/feedback/order` becomes that layer's order; `feedback-test.lua` and `test_gl_feedback`
     migrate.
   - Needed in G3 either way: a layer shows a colour tex as straight alpha (`fill.fs:27-28`), while
     targets, `feedback` and `mix` are premultiplied. Being premultiplied becomes a property of a
     tex, as its space is, and layers and fills un-premultiply such a tex (what `composite.fs` does
     today).
   - A layer showing `feedback` drawn into the loop's own `in` reads a tex made after that target:
     refused by item 2's rule, with no special case.
5. **Masks off the loop. Agreed (2026-11-26).** Masks are made whenever needed, loop listed or not;
   `screen_to_cam` and flow are computed whenever wanted (G2-tex item 5's deferred alternative).
   `lumakey` gains `/lumakey/in`, default `input`: any tex, placed by its space. Placed by space: a
   stage computing a screen pixel reads a screen-space tex (a target, `feedback`, `mix`, a GL mask)
   at that pixel, and a camera-space tex (`camera`, `camera_<n>`, a CV tex) at the camera-image point
   the `frame` drawable puts on that pixel (the Frame quad's mapping, `screen_to_cam`; see Spaces),
   with no data outside the camera image. Layers already do this (G2-tex), and `cvmask.fs` does it
   for CV masks. So `/lumakey/in camera` keys the frame where it is drawn, the letterbox bars being
   no data, with no target in between. Cost: `lumakey.fs` gains the camera-space mapping.
6. **What runs. Agreed (2026-11-26, with item 4).** Order and refusal are items 1 and 2 (the fixed
   table order first proposed here is Decided against). A stage with state (the loop; later a user
   shader with persistent buffers) runs every frame while listed. A target or a stage without state
   (`lumakey`, `mask_combine`, `mix`) nothing reads is skipped, since skipping it changes nothing
   (`neededMasks`' backward marking, one pass back over `/chain`); so are unlisted sources nothing
   reads.
7. **`mix`. Agreed (2026-11-26).** One fixed instance (several are W), a stage without state:
   listed in `/chain`, skipped when nothing reads it.
   - `/mix/a`, `/mix/b`: any tex name, placed by space (item 5); no data is transparent; a tex with
     straight alpha is premultiplied on read (item 4's property).
   - The weight: `/mix/amount`, 0..1, default 0 (shows `a`, so a crossfade ramps up from the
     default), times an optional mask, `/mix/amount/mask` and `/mix/amount/invert`: the shape of the
     loop's gains (`/feedback/pregain` with `/pregain/mask` and `/pregain/invert`, no mask read as
     1). A dissolve ramps `amount` with no mask; a wipe is a mask (a Lua shape drawn into a target,
     keyed by `lumakey`) at `amount` 1; a wipe that also fades in uses both.
   - Output: tex `mix`, screen space, premultiplied, shown by a layer. GLSL's `mix(a, b, t)` on all
     four channels (Decided, 2026-11-24), the right blend for premultiplied colour.
   - Changed 2026-11-27 (G3-mix spec, Decided): the mask reads any tex by the layer mask's rule (no
     data hides), and a mono or mask input reads as a layer at white shows it.
8. **Target format. Agreed (2026-11-26).** RGBA16F like `input`, cleared to transparent every frame,
   window size, reallocated on resize; made when listed, freed when removed. Cap 8 targets (item 1),
   a guard rather than memory set aside: about 16 MB each at 1080p, 66 MB at 4K on Retina
   (arithmetic, not measured). Only the loop's pair needs RGBA32F, because it accumulates.
9. **`/lumakey/target` renamed `/lumakey/luma`. Agreed (2026-11-26).** "Target" now means a render
   target, and `/lumakey/in` beside it names one. Uses: `feedback-test.lua:26`, tests.
10. **Staging. Agreed (2026-11-26): two stages.** The list rewrites `render()`'s fixed passes, which
    makes G3 larger than any stage so far.
    - **G3:** items 1-6, 8, 9 and the dropdowns: `/chain`, targets, `/<prefix>/to`, the loop as a
      stage shown by a layer, premultiplied texes un-premultiplied by layers and fills, masks off
      the loop, `/lumakey/in`. Usable alone: shapes keyed into the loop, the loop fed from any target.
    - **G3-mix:** item 7, on top (as G2-combine followed G2-mask).

Not in G3: several loops or `mix`es, runtime instances, per-target parameters, readback, user
shader operations; a fit per camera (camera texes stay stretched to the first camera's rect, G2-tex
item 10, so a dissolve between cameras of different aspect stretches one; "Several video sources").

### Decided against (G3)

- Targets in a list and operations in a fixed table, each operation placed right after the last
  target it reads (item 6 as first proposed): user shader operations and W instances have no table
  position, and placing them without a list means sorting by what reads what. (2026-11-26)
- Names for the list: `/passes`; `/stages` (names the entries, and "stage" is also a CV analysis
  stage, whose list may want its own address); `/gl/chain` (the only GL parameter with a prefix);
  `/targets` (it holds operations too); `/order` (`/<prefix>/order` is the drawing order inside a
  target). (2026-11-26)
- Fixed target slots `target_1`..`target_4`: they name the pool slot, which W hides (a chain never
  names a bus number), so every cue would change again at W. What they bought was dropdowns, which
  item 1's open point addresses. (2026-11-26)
- Routing as a new string-list parameter kind: new to MapOSC, the registry, the GUI and the Lua
  annotations, for only not splitting a string. One target per drawable: no fan-out, which `to` has,
  and "both" costs one of four layers. The `/chain` string naming each target's drawables
  (`"shapes(contour hull) input(frame)"`): a grammar inside the string, routing no longer shown on
  the drawable, and the reader-declares shape the SC chain refused (`inputs`/`from` throw).
  `/<prefix>/target` as the name: `to` is `patch.lua`'s and the stage list's word. (2026-11-26)
- The loop running only while something reads it: the trails' lifetime would follow the display
  (hiding its only reader clears them, as today, where one drawable is display and switch), and a
  loop feeding only `mix` would start and stop with `mix`'s readers. `/feedback/enable` kept as a
  run switch beside listing: two switches for one thing. Every listed entry running every frame:
  an unread target or stage without state would cost a pass and change nothing (the default `/chain`
  lists `lumakey` and `mask_combine`). (item 4, 2026-11-26)
- The `feedback` drawable kept to display the loop: `/feedback/` would hold a stage and a drawable,
  with `enable` no longer stopping the loop, and the loop would be the one stage with its own
  drawable. (item 4, 2026-11-26)
- With the loop off, a drawable whose targets nothing reads falling back to the screen (today's
  rule): no right fallback for a drawable in `shapes`, and it hides a routing mistake. (item 3,
  2026-11-26)
- Masks staying the loop's: there is no loop mode left to tie them to. `/lumakey/in` naming targets
  only: keying the camera would cost a target and a full-screen draw, and stage inputs would have
  two placement rules. (item 5, 2026-11-26)
- `mix` as a drawable blending into the target it is routed to: one pass fewer, but it equals GLSL's
  `mix` only when drawn first into a cleared target, and it would be the one producer that is not a
  stage making a tex. `/mix/amount` defaulting to 1 (a mask alone a wipe, as `pregain`). The name
  `/mix/mask`: the weight is a gain with an optional mask, as the loop's are. (item 7, 2026-11-26)
- Dropdowns as an editable combo (choices plus a text field), or left as they are (targets set
  only from cues and OSC until W): the function lists exactly what exists, and W needs it for
  instance names. (item 1, 2026-11-26)
- RGBA32F targets (as Model said): only the accumulating loop pair needs it; it doubles memory and
  bandwidth for a target redrawn every frame. A cap of 4. (item 8, 2026-11-26)
- Keeping `/lumakey/target`: it would read as a target name beside `/lumakey/in`. (item 9,
  2026-11-26)
- G3 as one stage: the `render()` rewrite and `mix` in one spec, where `mix` is additive and G3
  alone is usable. (item 10, 2026-11-26)
- A layer showing a screen-space tex kept to the picture's rect: the loop shown by a layer would
  stop at the bars of a source wider than the window. (G3 spec A, 2026-11-26)
- Reserving `mix` only in G3-mix. (G3 spec B, 2026-11-26)
- A layer crop that reads masks by the gains' rule (no data = 1), takes mask names only, is a
  switch for the picture's rect alone, or waits for G3-mix. (G3 spec C, 2026-11-26)
- `cvglFeedbackTargets` kept as `cvglScreenTarget` (a size and a bind): a class for nothing.
  `textureOf` as the test accessor's name (`getTexture`). (G3 spec, 2026-11-26)

## G3 spec

Status: **built 2026-11-27**; see G3 as built, at the end of this spec.

From G3 (in discussion): items 1-6, 8, 9 and the dropdowns, as agreed 2026-11-26. Item 7 is G3-mix.
Points raised while writing it are under "Raised while writing": A, B and C, all agreed 2026-11-26
(A on condition that a layer can still be cropped, which C provides). The design audit before
building added D-G ("Raised in the audit", agreed 2026-11-27).

### What it does

- `/chain` lists targets and operations in run order, and `screen` is implicit and last. A target is
  a free name, made when listed. The operations are `lumakey`, `mask_combine` and `feedback`.
- Every drawable is routed by `/<prefix>/to`, a list of targets (default `screen`), which replaces
  `/<prefix>/feedback`. Routing is always honoured.
- The loop is the `feedback` stage. Listing it is its switch, and its output is the tex `feedback`,
  which a layer shows. `/feedback/enable`, the `feedback` drawable and `composite` are deleted.
- An entry reads only what is made before it. A stateless entry that nothing reads is skipped;
  `feedback` runs every frame while it is listed.
- Masks are made whenever needed, loop or not. `lumakey` keys any tex (`/lumakey/in`), and
  `/lumakey/target` is renamed `/lumakey/luma`.
- Targets and `feedback` are premultiplied; layers and fills un-premultiply them.
- A tex-name dropdown lists the targets that `/chain` lists, through a choices function.
- A layer showing a screen-space tex covers the window (A), and a layer can be cropped by a mask
  naming any tex (`/layer/N/mask`, C).

### `/chain`

A string of words separated by whitespace. Each word, in order:

| word | entry |
|---|---|
| `lumakey`, `mask_combine`, `feedback` | that operation; a repeat is ignored and warns |
| `screen` | ignored, warns (implicit and last) |
| `mix`, `motion`, a word starting `cv_` or `camera` | ignored, warns (reserved: B) |
| any other `[a-z0-9_]+` | a target; a repeat, or a 9th target (the cap, item 8), is ignored and warns |
| anything else | ignored, warns (not a name) |

- Default `"input lumakey mask_combine"` (the loop off).
- An entry's position is its index among the accepted entries, and `screen` comes after all of them.
  The *sources* come before every entry: the `camera` and `camera_<n>` texes, the CV texes, the
  `cv_<name>` masks, `motion` and flow. They are not listed.
- **Earlier-only.** A reader at position p reads a name at position q only if q < p, and a source
  is readable everywhere. A reader naming a listed entry at or after p is *refused*: no data, and a
  warning once (`/layer/2/tex: 'lumakey' is not made before input, which this drawable draws into;
  drawing nothing there`; from a stage, `/lumakey/in: 'shapes' is not made before lumakey`). An
  operation missing from `/chain`: no data, warns once (`'lumakey' is not in /chain`). Any other
  unknown name: no data, warns once with the known names (G2-tex's format).
- Warnings print once per address and name through `m_mask_warned`, renamed `m_warned` (it
  holds every scene warning, not only masks'; agreed 2026-11-26).

### Targets

- RGBA16F at the screen's size. A target is made (cleared) when it is listed and the size is known,
  freed by the first render after it is unlisted, and remade on a size change. In each frame it
  runs, it is cleared to transparent at the start of its pass.
- Premultiplied: drawables draw into it through `cvglFramebuffer::bind()`'s separate blend
  (`SRC_ALPHA, ONE_MINUS_SRC_ALPHA` on colour, `ONE, ONE_MINUS_SRC_ALPHA` on alpha), which stores
  straight-alpha output premultiplied (read 2026-11-26).
- `input` is an ordinary name. It is the default of both `/feedback/in` and `/lumakey/in`.

### Routing: `/<prefix>/to`

- Every drawable has `/<prefix>/to`, a String (a text field), default `"screen"`. Its words are
  separated by whitespace; each is `screen` or a target `/chain` lists. A list fans out: the
  drawable is drawn into each, at its `/<prefix>/order` within each. The order of the words and
  repeats do not matter.
- Any other word is a dangling connection: the drawable is not drawn there, and while it is enabled
  it warns once (`/contour/to: 'shapes' is not a target in /chain; not drawn there`). A disabled
  drawable does not warn until it is enabled, when the word first has an effect (G).
- `""` means drawn nowhere, silently.
- Migration: `feedback` 0 -> `"screen"`, 1 -> `"input"`, 2 -> `"input screen"`. `/<prefix>/feedback`
  and `Drawable::feedback` are deleted, with no shim.

### Names (added to G2-tex's table)

| name | tex | space | channels | premultiplied |
|---|---|---|---|---|
| a target `/chain` lists | the target | screen | 3 when made this frame, else 0 | yes |
| `feedback`, while listed | the loop buffer written this frame | screen | 3 when written this frame, else 0 | yes |

The other rows are unchanged and not premultiplied. `lumakey` and `mask_combine` are read by
earlier-only, like targets; `motion` and the `cv_<name>` masks are sources.

### What runs: the plan

`Plan plan(const Names &) const` computes one frame's work from the names and the drawables' enable
flags, on the GL thread. Nothing caches it: `render`, `newCameraFrame`, `wantedCvTextures` and
`wantedCameras` each compute it. Its fields, and who reads each:

- `chain`: the accepted entries in order, each a name and a kind (target, `lumakey`, `mask_combine`,
  `feedback`). Read by `render` (the pass order), name resolution (positions) and the choices
  functions (the targets).
- `runs`, per entry: always for `feedback`; for any other entry, when something that runs reads it.
  Read by `render`.
- `sources`, per `m_masks` entry that is a source (`cv_<name>`, `motion`): needed. Read by `render`.
- `into`, per drawable: the positions that run among those it is drawn into (`screen` always
  runs). Read by `render`'s pass lists and by per-pass resolution.
- `flow`: `feedback` listed and `/feedback/displace/amt` not 0, or `motion` needed. Read by
  `newCameraFrame` (`flowWanted`) and `render`.
- `cameras`, `cv_textures`: the `camera_<n>` ids and CV tex names that a running reader names. Read
  by `wantedCameras()` and `wantedCvTextures()`.
- `warnings`: (key, message) pairs. Read by `render`, which prints each key once.

The marking is one pass from `screen` back to entry 0. Every read points earlier, so an entry's
readers are all marked before the pass reaches it.
- `screen`, and each entry that runs, marks what it reads, as earlier-only allows:
  - a target, or `screen`: the tex name of each enabled layer or fill drawn into it, and each such
    layer's `/layer/N/mask`;
  - `lumakey`: `/lumakey/in`;
  - `mask_combine`: `/mask_combine/a` and `/mask_combine/b`;
  - `feedback`: `/feedback/in` (only a listed target), `/feedback/pregain/mask` and
    `/feedback/fb/mask`.
- Marking a listed entry sets its `runs`; marking a source mask sets its `sources` (`motion` also
  sets `flow`, and `cv_<name>` adds `<name>` to `cv_textures`). A CV tex name adds to `cv_textures`,
  and `camera_<n>` adds n to `cameras`.
- An enabled drawable warns once (item 3) when its `to` names at least one listed target, none of
  those targets runs, and `to` does not name `screen`: `frame: drawn only into input, which nothing
  reads`.
- The pass never visits a reader that does not run, so its bad names do not warn (G2-tex warned only
  for enabled consumers).

### Render order (`cvglScene::render`)

1. Sort the drawables if needed, `m_scene_time += dt`, `nm = names()`, `P = plan(nm)`, print new
   warnings. Clear `made` on the masks, the targets and `feedback`. `screen_to_cam`,
   `vel_to_screen` and `mapped` are computed from `transform` as now, but every frame and before
   the size check (they depend only on `transform`, and a layer mask on the screen reads
   `screen_to_cam`), into scene members (`m_screen_to_cam`, `m_vel_to_screen`, `m_mapped`) that the
   loop, `motion`, `cvmask`, `lumakey` and the layer masks read.
2. Size: `render`'s `screen_size` (below). While it is zero (none seen yet, or the window
   minimised), steps 3-6 are skipped: flow is forgotten, the targets and the loop pair are kept as
   they are, and `m_screen_size` keeps the last non-zero size; the drawables routed to `screen` draw
   into the bound framebuffer (E). A size change is measured against the last non-zero size, so a
   window restored at another size remakes them: on a size change, the targets and the loop pair are
   remade, the pair cleared, and `m_field_valid = false`. `m_screen_size` is set every frame the
   size is non-zero (it was set only with the loop on).
3. Sync: make each listed target that does not exist yet; free each target that is no longer
   listed, and free the loop pair when `feedback` is no longer listed.
4. Flow: `P.flow ? runFlowPass() : forgetFlow()`, and `fresh` as now.
5. Sources: each needed source mask, in table order (`runMaskPass`).
6. Each entry that runs, in `/chain` order:
   - a target T: clear T; resolve the consumers drawn into T at T's position; draw the drawables
     whose `into` holds T, in draw order (`cvglRenderer::draw`, as pass 1 did);
   - `lumakey`, `mask_combine`: `runMaskPass` (below);
   - `feedback`: the loop pass (below).
7. `screen`: while the size is non-zero, bind framebuffer 0 with the app's blend
   (`SRC_ALPHA, ONE_MINUS_SRC_ALPHA`) and a viewport of `screen_size`, as `bindScreen()` did, every
   frame (D); with a zero size, leave the caller's binding. Then resolve the consumers drawn into
   the screen, at its position, and draw the drawables whose `into` holds it.

This replaces passes 1-3, the inactive draw, `neededMasks`, `readsInput`, `runMasks`' two phases,
`MaskProducer::reads_input` and `m_feedback_was_active`.

### The loop (`feedback`)

- Its buffer pair (`m_loop[2]`, RGBA32F at the screen's size) is the scene's. It is made, cleared,
  the first time `feedback` runs after being listed, which also sets `m_field_valid = false`, as
  re-activation does now. It is freed when `feedback` is unlisted, so listing it again starts with
  no trails.
- The pass is today's pass 2, except:
  - unit 0 is the target `/feedback/in` names, when it is a listed target before `feedback` and
    made this frame. Otherwise unit 0 is `m_no_color`, a new 1x1 RGBA8 texture holding (0, 0, 0,
    0), and the loop holds only its trails. A name that is not a listed target warns once
    (`/feedback/in: 'camera' is not a target in /chain; the loop takes in nothing`), and `""` is
    silent;
  - units 3 and 4 hold the masks resolved by earlier-only; a refused or unknown mask name reads as
    no mask and warns once;
  - unit 2 with no field is `m_absent_mask` (`input` may not exist).
- Its output, the buffer written this frame, is the tex `feedback` (screen space, premultiplied).
- `/feedback/in` is a Choice, default `input`, whose choices are `""` and the targets `/chain`
  lists (a function).

### Masks off the loop

- Mask targets take the screen's size (it was `input()`'s).
- `runMaskPass` resolves by position, not table index: `mask_combine`'s `a` and `b` follow
  earlier-only at its position (a source always; `lumakey` only when listed before it).
- `motion` and the `cv_<name>` masks read the scene's `screen_to_cam`, so they are made with the
  loop off.
- The mask readers (`/feedback/pregain/mask`, `/feedback/fb/mask`, `/mask_combine/a|b`) still take
  mask names only, with static choices.

### `lumakey`

- `/lumakey/in` is a Choice (a function), default `input`: any name in the tex table, resolved at
  `lumakey`'s position. `/lumakey/target` becomes `/lumakey/luma` (attribute and uniform `luma`).
- Placed by space: a screen-space tex is read at the pixel; a camera-space tex at `screen_to_cam`
  of the pixel, with no data outside [0, 1].
- The scene clears the target to no data without drawing when the input resolves to channels 0, or
  is camera space while not `mapped` (as for a `cv_<name>` mask).
- `LumakeyShaderSpec::Attributes` gains `in_channels`, `in_space`, `in_premultiplied` and
  `screen_to_cam`, which the scene sets before the pass; unit 0 is `in_tex` (was `layer_tex`).

```glsl
uniform sampler2D in_tex;       // unit 0
uniform int   in_channels;      // 1 mono, 2 mask (R value, G coverage), 3 colour
uniform int   in_space;         // 0 camera, 1 screen
uniform int   in_premultiplied; // colour only
uniform mat3  screen_to_cam;
uniform float luma, tol, fade, amount;

vec2 uv = Texcoord;
if (in_space == 0)
{
  uv = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
  { FragColor = vec4(1.0, 0.0, 0.0, 0.0); return; } // no data
}
vec4 c = textureLod(in_tex, uv, 0.0);
float cover = 1.0, l;
if (in_channels == 2) { cover = c.g; l = c.r; }
else if (in_channels == 1) l = c.r;
else
{
  if (in_premultiplied == 1)
  {
    if (c.a == 0.0) { FragColor = vec4(1.0, 0.0, 0.0, 0.0); return; }
    c.rgb /= c.a;
  }
  l = dot(c.rgb, vec3(0.299, 0.587, 0.114));
}
float d = abs(l - luma);
float key = fade > 0.0 ? smoothstep(tol, tol + fade, d) : step(tol, d);
FragColor = vec4(mix(1.0, key, amount), cover, 0.0, 0.0);
```

A straight colour tex (`camera`, a CV colour tex) is opaque, so its coverage is 1 inside the camera
image. A mask's coverage passes through.

### Layers and fills (`fill.fs`, `FillShaderSpec`)

- `TexRef` gains `bool premultiplied`. `FillShaderSpec::Attributes` gains `premultiplied` (uniform
  `fill_premultiplied`) and `full_window` (A), which the scene sets per pass.
- Colour:
  ```glsl
  if (fill_channels == 3)
  {
    vec4 c = t;
    if (fill_premultiplied == 1) c = t.a > 0.0 ? vec4(t.rgb / t.a, t.a) : vec4(0.0);
    FragColor = vec4(c.rgb, c.a * fill_color.a);
    return;
  }
  ```
  A straight colour tex reads alpha 1 (`GL_BGR` uploaded into `GL_RGBA`, read 2026-11-26), so it
  shows as now. A layer showing `feedback` at colour alpha 1 gives exactly what `composite.fs`
  gave.
- (A) A layer whose tex is screen space draws with an identity transform, so it covers the window,
  as the `feedback` drawable did. `setupUniforms` sets `TransformMatrix` after the renderer has, as
  `CompositeShaderSpec` did. A camera-space tex is placed as now, and fills keep their meshes and
  the transform.

### The layer mask: `/layer/N/mask` (C)

A crop is a mask on the layer's alpha: `/layer/N/mask` names any tex, and `/layer/N/mask/invert`
flips it, the shape of the loop's masked gains. Layers only (fills are shapes already).
- The mask is what the tex would show as alpha in a layer, placed by its own space: a mask's value
  times its coverage (G2-tex item 4: no data is transparent), a colour tex's alpha, a mono tex's
  value. Unlike the loop's gains, **no data hides**: a crop has to cut, and the gains read no data
  as 1 only so that a camera-space mask leaves the loop alone outside the picture.
  - `/layer/4/mask camera` crops to the picture's rect (the camera tex is opaque inside the picture,
    nothing outside).
  - A shape crop names a target with the shape drawn in it (its alpha), or `lumakey` keying that
    target (outside the shape: no data, hidden).
- `""` (the default) is no mask: alpha untouched and `invert` ignored, as the loop's gains with no
  mask. A named tex with no data (unknown, refused, not made this frame) masks everything: the
  layer draws nothing (`invert`: everything), and an unknown or refused name warns once, as for
  `/layer/N/tex`. A camera-space mask while not `mapped` is no data too (`mask_channels` 0), as
  for `lumakey` (F).
- `invert` is 1 - m, of the result, so an inverted circle shows everything but the circle (unlike
  `/mask_combine/a/invert`, which flips the value and leaves the coverage).
- Resolved at the layer's position by earlier-only, like its tex. The plan marks it, so a named
  entry runs and `camera_<n>` / `cv_<name>` are wanted.

```glsl
uniform sampler2D mask_tex;  // unit 1
uniform int   mask_channels; // -1 no mask, 0 no data, 1 mono, 2 mask, 3 colour
uniform int   mask_space;    // 0 camera, 1 screen
uniform float mask_invert;
uniform mat3  screen_to_cam;

float maskAlpha()
{
  if (mask_channels == -1) return 1.0;
  float m = 0.0;
  if (mask_channels > 0)
  {
    vec2 uv = gl_FragCoord.xy / fill_screen_size;
    bool inside = true;
    if (mask_space == 0)
    {
      uv = (screen_to_cam * vec3(uv, 1.0)).xy;
      inside = all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
    }
    if (inside)
    {
      vec4 t = textureLod(mask_tex, uv, 0.0);
      m = mask_channels == 1 ? t.r : (mask_channels == 2 ? t.r * t.g : t.a);
    }
  }
  return mask_invert > 0.0 ? 1.0 - m : m;
}
```

Every output's alpha in `fill.fs` is multiplied by `maskAlpha()`. A colour tex's alpha is its
coverage whether it is premultiplied or not, so the mask needs no premultiplied flag.
- `FillShaderSpec::Attributes` gains `mask_channels`, `mask_space`, `screen_to_cam` and
  `GLuint mask_texture` (set by the scene per pass; a fill always gets `mask_channels` -1) and
  `mask_invert` (the parameter). `setupUniforms` binds `mask_texture` to unit 1 (`m_absent_mask`'s
  when there is nothing to read: every sampler needs a complete texture), then makes unit 0 active
  again for the renderer's bind.
- `Names` gains `layer_mask[4]` (default `""`). `/layer/N/mask` is a Choice with the tex choices
  function; `/layer/N/mask/invert` a Bool on the layer's `mask_invert`, registered by the scene for
  the layers only.

### Choices as a function

- `Parameter::choices` becomes `std::function<std::vector<std::string>()>`, where empty means a text
  field. `param::Choice` takes a vector (wrapped; an empty vector leaves `choices` empty) or a
  function.
- The GUI calls it on each draw while the dropdown is open (`cvglGUI.cpp:368-381`). The GUI draws on
  the GL thread (`draw()` calls `m_gui.render()` after `m_scene->render`; read 2026-11-26). The
  scene's functions read only the names, under `m_names_lock`, and parse `/chain`.
- The tex choices (`/layer/N/tex`, `/contour/tex`, `/hull/filled/tex`, `/lumakey/in`), in order:
  `""`, `cv_` + each CV name, the GL masks in table order, `feedback`, the targets in `/chain`
  order, `camera`, then `camera_0` .. `camera_<count - 1>`. `/feedback/in`: `""` and the targets.
  The mask readers keep their static lists.
- `cvglCV.cpp`'s processor Choice is unchanged (a vector). Tests read `p.choices()`.

### The screen (`cvglFeedbackTargets` deleted, agreed 2026-11-26)

- The targets and the loop pair move into the scene (`m_targets`, a map from name to
  `cvglFramebuffer`; `m_loop[2]`), because `/chain` makes and frees them and the pair belongs to the
  loop stage (Model). The scene already owns GL objects (mask and flow targets), so no new
  destruction order is needed.
- What is left of `cvglFeedbackTargets` is the window's size and binding it, so the class goes.
  `render(transform, aspectRatio, windowHeight, glm::ivec2 screen_size, dt)`: `screen_size` is the
  window's framebuffer in pixels, (0, 0) when there is none. `cvglContext` gains
  `glm::ivec2 framebufferSize()` (`glfwGetFramebufferSize`; (0, 0) with no window, and while
  minimized), and `feedbackTargets()` and `m_feedback` go.
- `feedbackTexture()` and `maskTexture(name)` become `getTexture(name)`: the GL texture holding that
  tex this frame (a target, `feedback`, a mask), 0 when it has none. Only the tests use it.

### Parameters

| address | kind | default | |
|---|---|---|---|
| `/chain` | String | `"input lumakey mask_combine"` | new |
| `/<prefix>/to` (every drawable) | String | `"screen"` | new; replaces `/<prefix>/feedback` |
| `/feedback/in` | Choice (function) | `input` | new |
| `/lumakey/in` | Choice (function) | `input` | new |
| `/lumakey/luma` | Float | 0 | was `/lumakey/target` |
| `/layer/N/tex`, `/contour/tex`, `/hull/filled/tex` | Choice (function) | as now | gain `feedback` and the targets |
| `/feedback/enable`, `/feedback/order` | | | deleted with the drawable |

`Names` gains `chain`, `to` (drawable name -> string, set to `"screen"` by `registerDrawable`),
`feedback_in`, `lumakey_in` and `layer_mask[4]`.

### Threading

- Every new string is set on any thread under `m_names_lock` and copied by `names()`. The plan, the
  targets, the passes and the choices functions are GL thread only. `Drawable::feedback`, an int
  read without a lock, goes. No new lock.

### Migration

- `proj/sc-dev/feedback-test.lua`:
  - `/feedback/enable 1` -> `/chain "input lumakey mask_combine feedback"`;
  - `/frame/feedback 2` -> `/frame/to "input screen"`;
  - `/lua_shape/feedback 1` -> `/lua_shape/to input`;
  - `/feedback/order 1` -> layer 4 showing the loop (`/layer/4/tex feedback`, `/layer/4/enable 1`,
    `/layer/4/color 1 1 1 1`, `/layer/4/order 1`). A layer's default alpha is 0.8;
  - `/lumakey/target` -> `/lumakey/luma`, and the header comment's `/feedback/order` line.
- `servers/tests/test_main.cpp`:
  - `setEnabled(obj::Feedback, on)` -> `/chain` with or without `feedback`. Where a test reads the
    screen with the loop on, add a layer showing `feedback` at alpha 1, order 1;
  - `/<prefix>/feedback` -> `/<prefix>/to`;
  - `feedbackTexture()` and `maskTexture()` -> `getTexture()`;
  - `/lumakey/target` -> `/lumakey/luma`;
  - `ctx.feedbackTargets()` -> `ctx.framebufferSize()`.

  Where G3 changes behaviour, the assertion changes with it, and each such change is named in G3 as
  built. The changes: routing honoured with the loop off (item 3); masks made with the loop off
  (item 5); `mask_combine` over CV masks refused in `input` under the default order (item 1); and
  G2-tex tests 24, 27 and 28 (the choices, the loop-off rule, the input pass).

### Tests (`test_gl_chain`, new, on `test_gl_layers`' harness)

1. **Default**: default `/chain`, everything `to screen`. The screen is as it was before G3 with the
   loop off, and `getTexture("input") == 0` (nothing reads it).
2. **Routing**: `/chain "shapes"`, `contour` to `shapes`, and layer 1 showing `shapes` at colour
   alpha 0.5. Inside the polygon, the screen is the contour at half its alpha over the background.
   With `to "shapes screen"`, the contour is also drawn at its own alpha.
3. **Premultiplied**: `contour` at colour (1, 0, 0, 0.5) into `shapes`, shown by layer 1 at alpha 1,
   equals the same contour drawn straight to the screen, within 2/255.
4. **Parsing**: `/chain "input input screen mix cv_a Bad x1 x2 x3 x4 x5 x6 x7 x8"` accepts `input`
   and `x1`..`x7` (8 targets). Each refused word warns once, over two frames.
5. **Dangling**: `/contour/to bogus`: not drawn, one warning.
6. **Unread** (item 3): `/chain "input"`, `/frame/to input`. The screen is the background,
   `getTexture("input") == 0`, and the warning prints once.
7. **Earlier-only** (a refusal warns only from a reader that runs, so `feedback` is listed to make
   `input` run):
   - `/chain "input lumakey feedback"`: a layer `to input` naming `lumakey` draws nothing into
     `input`, with one refusal warning; `to "input screen"` shows `lumakey` on the screen.
   - `/chain "lumakey input"`, a layer on the screen naming `lumakey`: `/lumakey/in input` is
     refused (one warning), and `lumakey` has no data.
   - A layer `to input` naming a `mask_combine` of a CV mask is refused under
     `/chain "input lumakey mask_combine feedback"`, and drawn under
     `/chain "mask_combine input feedback"`.
8. **The loop**:
   - `/chain "input feedback"`, frame `to input`, layer 1 showing `feedback` at alpha 1,
     `/feedback/decay 0`: the screen equals the frame drawn directly.
   - Unlisted for one render: `getTexture("feedback") == 0`.
   - Listed again, with `/feedback/fb 1` after content was held: the first frame holds only its own
     input.
9. **Runs unread**: `feedback` listed, nothing showing it, `fb 1`. After two frames with different
   input, the buffer holds both.
10. **`/feedback/in`**:
    - `shapes` under `/chain "shapes feedback"`: the loop takes in `shapes`.
    - `camera`: one warning, and the buffer holds only its trails.
    - A target listed after `feedback`: refused.
11. **Showing the loop inside its own input**: a layer `to input` showing `feedback`, under
    `/chain "input feedback"`: refused, with one warning.
12. **Masks off the loop**:
    - Default `/chain`, `/lumakey/in camera`, a half-width transform, layer 1 showing `lumakey`.
      Inside the picture, the key of the camera's luma; in the bars, nothing (no data).
    - `/lumakey/in` set to a mono CV tex, and to a target: keyed by the value, and by the
      un-premultiplied luma.
    - A layer naming `motion`, with no loop: `getTexture("motion") != 0`. Under the default
      `/chain` no entry runs, so only the source pass has bound a framebuffer: the frame still
      reaches the screen (D).
13. **Full window** (A): a half-width transform, and a line into `shapes` that runs past the
    picture's rect (a `lua_shape` from x -0.5 to 1.5). Layer 1 showing `shapes` draws the line
    outside the rect too; showing `camera`, only inside it.
14. **Choices**: under `/chain "a b feedback"`, `/layer/1/tex`'s `choices()` lists `a` and `b` in
    that order, after `feedback`. After `/chain "c"`, it lists `c` only. `/feedback/in` lists `""`
    and the targets.
15. **Wanted**:
    - Layer 1 naming `camera_1`, `to shapes`, with nothing reading `shapes`: `wantedCameras()` is
      empty. Drawn to the screen instead: {1}.
    - `/lumakey/in camera_1` with `lumakey` needed: {1}.
    - `/lumakey/in cv_b`: `b` is in `wantedCvTextures()`.
16. **Layer mask** (C), a half-width transform, layer 1 showing `shapes` with test 13's line:
    - `/layer/1/mask camera`: the line only inside the picture's rect; `invert` 1: only outside it.
    - `/layer/1/mask circle`, a target holding a filled polygon (a `contour` into `circle`): the
      line only inside the polygon. `/layer/1/mask lumakey` keying `circle`: inside the polygon, the
      key's value; outside, nothing.
    - `""`: the whole line. An unknown name: nothing drawn, one warning. A mask refused by
      earlier-only (layer 1 `to input`, `/layer/1/mask lumakey`, `/chain "input lumakey
      feedback"`): nothing drawn into `input`, one warning.
    - `/layer/1/mask camera_1`: 1 is in `wantedCameras()`.
17. **Zero size** (E): test 8's loop with `/feedback/fb 1` after content was held. A render with
    `screen_size` (0, 0) draws the frame into the bound framebuffer, and `getTexture("feedback")`
    is 0 (not made this frame). The next render at the window's size shows the held trails (the
    pair was kept, not remade).

Manual: `feedback-test.lua` as migrated (the trails as before G3, the loop shown through layer 4);
switching the loop live by rewriting `/chain`; item 1's example (`/chain "shapes input lumakey
feedback"`, `/contour/to shapes`, `/lumakey/in shapes`); resizing the window with the loop on.

### Code touched

- `include/cvglScene.hpp`, `src/gl/cvglScene.cpp`: `/chain`, the plan, targets, the loop stage,
  routing, `render`, the parameters, `getTexture`.
- `src/gl/Drawable.hpp`: `feedback` deleted.
- `include/cvglFramebuffer.hpp`: `cvglFeedbackTargets` deleted. `include/cvglContext.hpp`:
  `framebufferSize()`; `feedbackTargets()` deleted.
- `src/gl/StandardShaderSpecs.hpp`: `CompositeShaderSpec` deleted; `FillShaderSpec` and
  `LumakeyShaderSpec` as above.
- `src/shaders/composite.fs` deleted (re-run `cmake -B build`); `fill.fs`, `lumakey.fs`.
- `src/params/IControllable.hpp`, `src/params/ParameterHelpers.hpp`, `src/ui/cvglGUI.cpp`: choices as a
  function.
- `servers/lua_core/cvgl_lua_MainProcess.cpp`: `render(..., context.framebufferSize(), dt)`.
- `servers/tests/test_main.cpp`, `proj/sc-dev/feedback-test.lua`.

### Not in G3

- From the discussion: several loops or `mix`es, runtime instances, per-target parameters,
  readback, user shader operations, and a fit per camera.
- `mix` itself (G3-mix).
- `/feedback/in` naming a tex that is not a target; a mask reader naming a tex that is not a mask.
- Texture coordinate options for fills (To explore later).
- A string-list parameter kind.

### Docs on landing

- `CHANGELOG.md`: `/chain`; `/<prefix>/to` (migration from 0/1/2); the loop as a stage (listing it,
  shown by a layer at alpha 1, `/feedback/enable` and `/feedback/order` gone); `/feedback/in`,
  `/lumakey/in`, `/lumakey/luma`; masks with the loop off; routing honoured with the loop off;
  premultiplied texes; A (screen-space texes cover the window); `/layer/N/mask` (C).
- `ARCHITECTURE.md`: lines 35 (`cvglContext`'s targets), 49 (the mask table), 50 (layers and
  fills), 52 (`render`), 53 (flow off the loop), 54 (`/<prefix>/to`), 67 (`external_texture`'s
  example), and 251 and 255 (the frame diagram).
- `CLAUDE.md`: only if its summary goes wrong (line 137 names `test_gl_feedback`'s hidden window).
- This doc: G3 as built, Staging. `docs/gl-feedback-plan.md` stays as the record of stage 1.

### Raised while writing (all agreed 2026-11-26)

- **A. A layer showing a screen-space tex covers the window. Agreed (2026-11-26), on condition that
  a layer can still be cropped to the picture's rect or to a shape (C).**
  - The problem (as raised; corrected below): the `feedback` drawable covers the whole window
    (`CompositeShaderSpec` sets an identity transform), but a layer's quad is the frame's. So a
    layer showing `feedback` would show the loop only inside the picture's rect: trails displaced
    into the letterbox bars, and anything outside a zoomed-out frame, would be cut off.
  - Recommended: a layer whose tex is screen space draws with an identity transform, a camera-space
    tex is placed as now, and fills are unchanged. This revisits G2-tex's Decided against ("an
    untransformed full-screen quad for screen texes"), whose cost was a second quad. It needs none:
    the same quad, with the transform the composite pass already used.
  - Alternative: keep the frame's rect, and the loop is clipped to it.
  - Corrected while agreeing it: `transform` only fits the camera's aspect (a Y scale) and flips;
    there is no zoom. A 1080p camera on a 1080p window fills it, and a narrower camera overflows
    top and bottom, so A shows a difference only for a source wider than the window (bars above and
    below).
- **B. Reserved target names. Agreed (2026-11-26): `mix` is reserved now.** A target may not be
  `screen`, an operation, `motion`, `mix`, or a name starting `cv_` or `camera` (G2-tex's reserved
  prefixes), so that each name resolves to one tex, and G3-mix changes no cue's target. Not taken:
  reserving `mix` in G3-mix.
- **C. A layer can be cropped, by a mask. Agreed (2026-11-26).** A's condition: a layer must still
  be croppable to the picture's rect or to a shape. A crop is a mask on the layer's alpha
  (`/layer/N/mask`, any tex, no data hides; see The layer mask). Not taken: mask names only with the
  gains' rule that no data reads 1 (neither the picture nor a shape keyed from an empty target
  would crop, and the picture crop would spend the one `lumakey`); `/layer/N/crop` as a switch for
  the picture's rect alone, with shape crops left to G3-mix; no crop until G3-mix.
- **The screen class. Agreed (2026-11-26): `cvglFeedbackTargets` is deleted** (The screen). Not
  taken: keeping it slimmed to a size and a bind, as `cvglScreenTarget`.

### Raised in the audit (all agreed 2026-11-27, as recommended)

From the design audit before building, against `cvglScene.cpp` as of 2f2f212.
- **D. The screen is rebound every frame once a size is known.** As specced, step 7 rebound only
  when an entry ran, but the flow pass and the source masks run with no entry running (default
  `/chain`, a layer on the screen showing `motion`), and each binds its own framebuffer and turns
  blending off (`runFlowPass`, `runMaskPass`): the screen's drawables would have drawn into the
  motion mask. Every caller (MainProcess, the test harness) binds framebuffer 0 with a
  full-framebuffer viewport before `render`, so rebinding always changes nothing where nothing else
  was bound. Not taken: rebinding only when some pass bound another framebuffer (a flag, kept only
  for a caller drawing into its own framebuffer, which none does).
- **E. A zero size skips the passes and keeps the targets.** As specced, a zero size after a real
  one (minimised) would have run the passes with `m_screen_size` (0, 0) against targets still at the
  old size, dividing every screen-space read by zero. Now a zero size is today's minimised frame
  (`ready()` false: a plain frame, flow forgotten), with the targets, the pair and `m_screen_size`
  kept, and a restore at another size remakes them. The matrices move before the size check. Not
  taken: running the passes at the old size while minimised (the loop keeps advancing unseen).
  Reversed by `docs/output-plan.md` S1 (item 8): the screen has a fixed size of its own, so the
  passes run, and the loop advances, while the window is minimised.
- **F. A camera-space layer mask while not `mapped` is no data**, so the layer hides, as `lumakey`
  and the CV masks treat camera space then. Not taken: no mask (alpha untouched), which C's "no
  data hides" contradicts.
- **G. A dangling `/to` word warns only while the drawable is enabled**, as G2-tex and the plan
  warn only for readers that run; a disabled drawable's word has no effect until it is enabled, and
  warns then. Not taken: warning for any drawable.
- Read, not decided: the tex choices list the operations (`lumakey`, `mask_combine`, `feedback`)
  whether `/chain` lists them or not, and only the targets follow `/chain`. Test 14's "lists `c`
  only" is of the targets.

### G3 as built

Built to the spec, 2026-11-27, and audited against it field by field. Where the code says more than
the spec did, or departs from it:
- **Warnings the spec gave no words for:** `/chain: 'x' is already listed; ignored`, and likewise
  `is implicit and last`, `is reserved`, `is not a name ([a-z0-9_]+)`, `is past the limit of 8
  targets`; `/feedback/in: 'x' is not made before feedback; the loop takes in nothing` for a target
  listed after the loop. The unread warning names a drawable by its OSC prefix (`layer/1: drawn only
  into input, which nothing reads`).
- An earlier-only refusal warns once per address, name **and the entry it is read at**, not once per
  address and name: a drawable drawn into two targets that both refuse a name warns for each, naming
  each.
- `/lumakey/in ""` is no data, silently, as `""` is for every reader.
- `m_screen_size` is (0, 0) until a size is seen; `fill_screen_size` is it clamped to at least 1,
  which only guards the division (nothing screen-space has data then).
- The GUI asks a String parameter's choices on every draw, not only while its dropdown is open: the
  list is what decides between a dropdown and a text field.
- **Assertions that changed with the behaviour** (Migration names them):
  - `test_gl_feedback` 7 (loop off): was "the flagged frame on the screen directly, fb untouched";
    now the frame routed to `input`, which nothing reads, is not on the screen (alpha 0), and
    `getTexture("feedback") == 0`, the pair being freed when unlisted (item 3). Test 9 now sets
    `/frame/to screen` in its setup.
  - `test_gl_layers` 24: the choices gain `feedback` and `input` after `mask_combine`.
  - `test_gl_layers` 27: was "loop off: lumakey draws nothing, silently"; now `lumakey` is made with
    the loop off: layer 2 puts white into `input`, and layer 1 shows red left, black right, with no
    warning (item 5).
  - `test_gl_layers` 28, four checks: the refusal reads "is not made before input"; a `mask_combine`
    of CV masks into `input` is refused under the default order and drawn under `/chain
    "mask_combine input lumakey feedback"` (item 1); "a `mask_combine` fed by `lumakey` is refused in
    pass 1" is now `/chain "lumakey mask_combine input feedback"`, where `lumakey` cannot read
    `input` (no data, one warning) and nothing is drawn.
  - `test_gl_layers` 29: was "disabled, the lumakey target keeps its old contents"; now
    `getTexture("lumakey") == 0`, a stateless entry nothing reads being skipped.
  - Mechanically, a screen read with the loop on shows the loop through a layer at alpha 1, order 1
    (layer 1 in `test_gl_feedback` and `test_gl_flow`, layer 4 in `test_gl_layers`).
- Tests 12 and 16 also check a partial key value (0.5, halfway up the fade), added in the audit; with
  only the values 0 and 1, a crop that thresholded the mask would have passed.
- The manual check (Tests, last paragraph) was done 2026-11-27 with `feedback-test.lua`, which gained
  keys for it (`l` the loop, `s` item 1's example, `k` the key on layer 3): the trails as before
  through layer 4, the loop switched live by `/chain`, item 1's example, and a resize with the loop
  on, all as expected. One finding, about item 1's wording and not the build: its example keys the
  shapes alone, but it is not "erase where no shape is drawn". Off the shapes `lumakey` has no data
  and the loop's gains read no data as 1, so only the inverse (keep the frame out *under* the
  shapes, `pregain` inverted) can be set up. The presence producer stays under "To explore later".

## G3-mix spec

Status: **built 2026-11-27**; see G3-mix as built, at the end of this section. Specified 2026-11-27.

From G3 (in discussion), item 7 (agreed 2026-11-26), with two changes decided on 2026-11-27 while
specifying (Decided, below): the weight's mask reads any tex as `/layer/N/mask` does (no data
hides), and a mono or mask tex is read as a layer at white shows it.

### What it does

- `mix` is an operation in `/chain`: one fixed instance, a stage without state, skipped when nothing
  reads it. It reads two texes, `/mix/a` and `/mix/b`, each placed by its space, and writes the tex
  `mix`: GLSL's `mix(a, b, w)` on all four channels, premultiplied, screen space, shown by a layer.
- The weight `w` is `/mix/amount` (default 0, which shows `a`) times an optional mask,
  `/mix/amount/mask`, which names any tex and reads it as `/layer/N/mask` does, with
  `/mix/amount/invert`.
- A dissolve ramps `amount` with no mask. A wipe is a Lua shape drawn into a target that the mask
  names, at `amount` 1: `b` shows through the shape and `a` around it, and `invert` swaps them. A
  wipe that also fades uses both. A ramp of `amount` from 0 to 1 and a growing shape both go a to b.

### Reading a tex: as a layer at white shows it

Each input is read as premultiplied colour: what a layer at colour (1, 1, 1, 1) would show,
placed by the tex's space (G3 item 5).
- Colour: a premultiplied tex (a target, `feedback`, `mix`) as it is; a straight one (`camera`,
  `camera_<n>`, a CV colour tex) times its alpha (1 inside the picture).
- Mono, value v: white at alpha v, `(v, v, v, v)`. Mask, value v and coverage c: white at alpha v·c.
- No data: `(0, 0, 0, 0)`. That is a name that resolves to nothing (`""`, unknown, refused, not made
  this frame), a point outside the camera image for a camera-space tex, and any camera-space tex
  while not `mapped` (as for `lumakey` and the layer mask, F).

The weight's mask is the alpha of that colour: a colour tex's alpha, a mono value, a mask's value times
its coverage, 0 with no data. That is `maskAlpha()`'s `m` in `fill.fs`. `""` is no mask (1, and
`invert` is ignored). A named mask with no data is 0, so the weight is 0 and `a` shows (`invert`:
the weight is `amount`). `invert` is `1 - m`, applied to the result.

### The pass (`mix.fs`, `MixShaderSpec`)

```glsl
#version 330 core

in vec2 Texcoord;
out vec4 FragColor;

uniform sampler2D a_tex;    // unit 0
uniform sampler2D b_tex;    // unit 1
uniform sampler2D mask_tex; // unit 2
uniform int a_channels, b_channels;           // 0 no data, 1 mono, 2 mask, 3 colour
uniform int mask_channels;                    // -1 no mask, else as above
uniform int a_space, b_space, mask_space;     // 0 camera, 1 screen
uniform int a_premultiplied, b_premultiplied; // colour only
uniform mat3 screen_to_cam;
uniform float amount;
uniform float mask_invert;

// The tex as a layer at white shows it, premultiplied; transparent where it has no data.
vec4 sampleTex(sampler2D t, int channels, int space, int premultiplied)
{
  if (channels <= 0)
    return vec4(0.0);
  vec2 uv = Texcoord;
  if (space == 0)
  {
    uv = (screen_to_cam * vec3(Texcoord, 1.0)).xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
      return vec4(0.0);
  }
  vec4 c = textureLod(t, uv, 0.0);
  if (channels == 3)
    return premultiplied == 1 ? c : vec4(c.rgb * c.a, c.a);
  return vec4(channels == 2 ? c.r * c.g : c.r);
}

void main()
{
  float m = 1.0;
  if (mask_channels != -1)
  {
    m = sampleTex(mask_tex, mask_channels, mask_space, 1).a;
    if (mask_invert > 0.0)
      m = 1.0 - m;
  }
  float w = clamp(amount * m, 0.0, 1.0);
  FragColor = mix(sampleTex(a_tex, a_channels, a_space, a_premultiplied),
                  sampleTex(b_tex, b_channels, b_space, b_premultiplied), w);
}
```

- The weight is clamped in the shader. `param::Float`'s range is the GUI's, and an OSC set is not
  clamped. Out of range, `mix` would extrapolate into negative premultiplied colour.
- Screen space is read at `Texcoord`, as `lumakey.fs` does: the pass draws `m_quad` into a target at
  the screen's size.
- `MixShaderSpec` (tag `"mix"`), beside `LumakeyShaderSpec`, is registered in `defineShaderSpecs`.
  - `Attributes` holds the parameters `amount` (0) and `mask_invert` (0.0f, a Bool parameter, as
    `FillShaderSpec`'s). It also holds fields the scene writes each pass: `a_channels`,
    `b_channels`, `mask_channels`, the three spaces, `a_premultiplied`, `b_premultiplied` and
    `screen_to_cam`.
  - `setupUniforms` sets `TransformMatrix` to identity (as `lumakey`'s does), the samplers to units
    0, 1 and 2, and the rest. The scene binds the textures, as it does for the loop.
  - `bindParameters`: `amount` (Float 0..1, "The weight toward b: 0 = a, 1 = b, times the mask")
    and `amount/invert` (Bool, "The mask as 1 - m"). The scene prefixes them with `/mix/`.

### The `mix` target and `runMixPass`

- `m_mix` (`std::unique_ptr<cvglFramebuffer>`, RGBA16F) and `m_mix_made` (written this frame,
  cleared at the start of `render` with the others). `m_mix_attrs` is made in `init`, like
  `m_feedback_attrs`.
- `runMixPass(nm, P, position)` does the following, in order.
  - (Re)make `m_mix` when it is missing or not the screen's size, as `runMaskPass` does its target.
  - Resolve each of `a` and `b` with `resolveTex(name, "/mix/a", plan, position, "mix", false)`. A
    camera-space result while not `m_mapped` becomes channels 0.
  - Resolve the mask the same way (address `/mix/amount/mask`). `""` sets `mask_channels` -1.
    Otherwise it is the resolved channels, or 0 for no data or a camera-space mask while not
    `m_mapped`, as `resolveConsumers` does for the layer mask.
  - Bind `m_mix` and turn blending off. Use the shader, call `setupUniforms`, and bind units 0-2.
    An input with no data gets `m_no_color`, and a missing mask `m_absent_mask`: every sampler
    needs a complete texture.
  - Draw `m_quad`, make unit 0 active again, and set `m_mix_made = true`.
- The pass draws every pixel with blending off, so `m_mix` needs no clear. It runs, and writes
  transparent, even when nothing resolves.
- `syncTargets` frees `m_mix` when `mix` is not listed, as it frees the loop's pair. The size-change
  block in `render` does not touch it, since the pass remakes it.
- `render`, step 6: `case EntryKind::Mix: runMixPass(nm, P, position);`.

### Chain, plan and names

- `parseChain`: `mix` moves from the reserved words to the operations (`EntryKind::Mix`; a repeat is
  ignored and warns). `motion`, `cv_*` and `camera*` stay reserved. The `/chain` parameter's
  description lists `mix` among the operations.
- `texLookup`: `mix` not listed is `NotListed`, as `lumakey`, `mask_combine` and `feedback` are.
- `plan`: a running `mix` entry marks `/mix/a`, `/mix/b` and `/mix/amount/mask` with `markTex` at its
  position. `mix` naming itself is refused by earlier-only, with no special case. Its `runs` comes
  from its readers (a layer's tex or mask, `/lumakey/in`), as for every stateless entry.
- `resolveTex`, `Lookup::Entry`: an entry of kind `Mix` is `screenRef` of `m_mix` when
  `m_mix_made`.
- `getTexture("mix")`: `m_mix` when made this frame, else 0.
- `texChoices`: `mix` right after `feedback`. It is listed whether `/chain` lists it or not, as the
  other operations are.
- `Names` gains `mix_a`, `mix_b` and `mix_mask`, all default `""`. They are registered with
  `nameParam` and the tex choices function as `/mix/a`, `/mix/b` and `/mix/amount/mask`.
- The mask readers (`/feedback/pregain/mask`, `/feedback/fb/mask`, `/mask_combine/a|b`) still take
  mask names only. `mix` is not a mask.

Names (added to G3's table):

| name | tex | space | channels | premultiplied |
|---|---|---|---|---|
| `mix`, while listed | `m_mix`, written this frame | screen | 3 when made this frame, else 0 | yes |

### Parameters

| address | kind | default | |
|---|---|---|---|
| `/mix/a`, `/mix/b` | Choice (tex choices function) | `""` | new |
| `/mix/amount` | Float, 0..1 | 0 | new; the weight is clamped in the shader |
| `/mix/amount/mask` | Choice (tex choices function) | `""` | new |
| `/mix/amount/invert` | Bool | 0 | new |
| `/chain` | String | as now | `mix` accepted as an operation |
| the tex choices | | | gain `mix` after `feedback` |

### Threading

The three names are set under `m_names_lock` and copied by `names()`, like the others. The pass,
`m_mix` and the choices are GL thread only. No new lock.

### Code touched

- `src/gl/StandardShaderSpecs.hpp`: `MixShaderSpec`.
- `src/shaders/mix.fs`, new (re-run `cmake -B build`). The regenerated `include/EmbeddedShaders.h`
  is committed with it.
- `include/cvglScene.hpp` and `src/gl/cvglScene.cpp`:
  - new: `EntryKind::Mix`, `Names` (`mix_a`, `mix_b`, `mix_mask`), `m_mix`, `m_mix_made`,
    `m_mix_attrs`, `runMixPass`;
  - changed: `parseChain`, `texLookup`, `plan`, `resolveTex`, `getTexture`, `syncTargets`, `render`,
    `texChoices`, `defineShaderSpecs`, `init`, `getParameters`.
- `servers/tests/test_main.cpp`: `test_gl_chain` 18-23, `test_gl_chain` 4 and `test_gl_layers` 24.
- `proj/sc-dev/feedback-test.lua`: the manual check's key.

### Tests (`test_gl_chain`, numbered on from 18)

Harness as in tests 1-17: `begin()` puts the white frame on the left half and the red contour on
the right half, both disabled. A layer showing `mix` is at colour (1, 1, 1, 1), `to screen`.
`readTex("mix", ...)` reads the premultiplied texel. Tolerance 0.03 unless stated.

18. **Dissolve.** `/chain "ta tb mix"`, the frame `to ta`, the contour `to tb`, `/mix/a ta`,
    `/mix/b tb`, layer 1 showing `mix`.
    - `amount` 0: the screen is white on the left and black on the right.
    - `amount` 1: black on the left and red on the right.
    - `amount` 0.5: the `mix` texel is (0.5, 0.5, 0.5, 0.5) on the left and (0.5, 0, 0, 0.5) on
      the right; the screen is grey 0.5 on the left and (0.5, 0, 0) on the right.
    - `amount` 2 gives the screen of `amount` 1 (the clamp).
    - With layer 1 disabled, `getTexture("mix") == 0` (nothing reads it).
19. **Placed by space, and wanted.** `draw(half)`, so the picture's rect is screen x 0.25-0.75.
    `/chain "mix"`, layer 1 showing `mix`, camera 1's frame green (`setCameraFrame`).
    - `/mix/a camera`: the `mix` texel is (1, 1, 1, 1) at `MID` and (0, 0, 0, 0) at x 0.1.
    - `/mix/b camera_1`, `amount` 1: green at `MID`, (0, 0, 0, 0) at x 0.1.
      `wantedCameras() == {1}`, and empty with layer 1 disabled.
    - `/mix/b cv_b`: `wantedCvTextures() == {"b"}`.
    - A transform with no inverse (x scale 0), `/mix/a camera`, `amount` 0: the `mix` texel at
      `MID` is (0, 0, 0, 0).
20. **Mono and mask inputs.**
    - `draw(half)`, `/chain "mix"`, `cv_mask` uploaded as a mono tex of value 128, `/mix/a cv_mask`,
      `amount` 0. The `mix` texel at `MID` is (0.502, 0.502, 0.502, 0.502) within 0.01, and 0 at
      x 0.1.
    - The screen with layer 1 showing `mix` equals the screen with layer 1 showing `cv_mask`
      directly, at white, within 2/255: inserting `mix` at `amount` 0 changes nothing.
    - A GL mask, identity transform: `/chain "input lumakey mix"`, the frame `to input`,
      `/lumakey/in input`, `/lumakey/luma 1`, `/lumakey/mix 0.5` (value 0.5, coverage 1 on the
      left), `/mix/a lumakey`. The `mix` texel is (0.5, 0.5, 0.5, 0.5) on the left and
      (0, 0, 0, 0) on the right (coverage 0).
21. **The weight's mask: a wipe.** Identity transform, camera 0's frame red and camera 1's green,
    `/mix/a camera_0`, `/mix/b camera_1`, `/chain "shape mix"`, the contour white `to shape`,
    `/mix/amount/mask shape`, `amount` 1. The screen:
    - red on the left, green on the right;
    - `invert` 1: green on the left, red on the right;
    - `invert` 0, `amount` 0.5: red on the left, (0.5, 0.5, 0) on the right;
    - `amount` 1, contour colour alpha 0.5: (0.5, 0.5, 0) on the right (the mask is read, not
      thresholded);
    - `/mix/amount/mask ""`: green on both sides;
    - `/mix/amount/mask bogus`: red on both sides, warning once over two frames
      (`/mix/amount/mask: no tex named 'bogus'`), and with `invert` 1, green on both.
22. **Earlier-only and listing.**
    - `/chain "mix ta"`, the frame `to ta`, `/mix/a ta`, layer 1 showing `mix`: one warning over two
      frames (`/mix/a: 'ta' is not made before mix; no data`), and the `mix` texel is transparent.
    - `/mix/a mix`: refused the same way.
    - `/chain "ta"`, layer 1 showing `mix`: one warning (`/layer/1/tex: 'mix' is not in /chain`),
      and `getTexture("mix") == 0`.
    - `/chain "mix mix"`: one warning (`/chain: 'mix' is already listed`).
    - The loop through `mix`: `/chain "input feedback mix"`, the frame `to input`, `/mix/a feedback`,
      `amount` 0, layer 1 showing `mix`. The `mix` texel equals the `feedback` texel in the same
      frame, within 1e-3 (RGBA16F against RGBA32F).
23. **Choices.** `/mix/a`, `/mix/b` and `/mix/amount/mask` offer the same list as `/layer/1/tex`,
    with `mix` right after `feedback`.

Assertions that change:
- `test_gl_chain` 4: `mix` in its `/chain` string is now accepted as an operation. The refused words
  are `input` (the repeat), `screen`, `cv_a`, `Bad` and `x8`: 5 warnings. The targets filter skips
  `mix`.
- `test_gl_layers` 24: the choices gain `mix` after `feedback`.

Manual check (after the build, in the app): `feedback-test.lua` gains a key, `m`, cycling off ->
dissolve -> wipe -> off. It composes with `l` and `s`.
- Dissolve: `/chain` gains `mix` at the end. Layer 2 shows `mix` (`to screen`, colour 1 1 1 1,
  order 2, above layer 4). `/mix/a camera` and `/mix/b feedback`, with `amount` following `mouseX()`
  on frame ticks.
- Wipe: `/chain` gains `wipe mix` at the end. The mouse trail goes `to wipe`, width 30.
  `/mix/amount/mask wipe` at `amount` 1 shows the loop only along the trail and the camera
  elsewhere.
- Off: layer 2 disabled, `mix` and `wipe` unlisted, and the trail routed back.

### Not in G3-mix

- Several `mix`es, and runtime instances (W).
- `/feedback/in` naming `mix`: a layer shows `mix` in a target the loop takes in.
- `mix` as a mask for the mask readers: they take mask names only, as in G3.
- A tint for a mono or mask input: `mix` reads them at white. A tint is a layer drawn into a target.
- The loop's gains reading their masks by the layer mask's rule: they keep no data = 1.
- A fit per camera (G3's Not in G3).

### Docs on landing

- `CHANGELOG.md`: the `mix` operation and its five addresses, inputs read as a layer at white shows
  them, and a dissolve and a wipe as examples.
- `ARCHITECTURE.md`: wherever the operations are listed (the scene and render paragraphs); grep for
  `mask_combine`.
- This doc: G3-mix as built, and Staging.

### Decided (2026-11-27, in chat, as recommended)

1. **The weight's mask reads any tex by the layer mask's rule (C):** the alpha of the tex as a layer shows it, with no
   data hiding. Not taken: item 7 as agreed, mask names only by the loop's gains' rule (no data =
   1). Under that rule `lumakey` has no data off a shape, and the gains read that as 1, so the
   weight off the shape is always `amount`: the manual check's finding in G3 as built. A shape
   wipe could only pull toward `a` and so ran b to a, the opposite of a dissolve. It also spent the
   one `lumakey`, tuned to the shape's colour.
2. **A mono or mask input reads as a layer at white shows it.** Not taken: grey and opaque (the
   value as grey and the coverage as alpha, as `lumakey` reads a mono tex's luma). A dissolve into
   a mono analysis image would then cover what is below it, but inserting `mix` at `amount` 0 would
   change what a layer shows.
- Stated with them and taken: the output is RGBA16F at the screen's size, made when it first runs
  and freed when unlisted, like a target. `getTexture("mix")`. `mix` in the tex choices after
  `feedback`. `/feedback/in` stays targets only.

### Decided against (G3-mix)

- The `mix` target kept after it is unlisted, as a mask target is: about 16 MB at 1080p held for
  nothing. (2026-11-27)
- The decisions' "Not taken" above. (2026-11-27)

### G3-mix as built

Built to the spec, 2026-11-27, and audited against it field by field; `mix.fs` is the spec's source
as written. Where the code says more than the spec did:
- **Descriptions the spec gave no words for:** `/mix/a` and `/mix/b`, "The tex mix reads as a (b):
  any tex name ("" = no data)."; `/mix/amount/mask`, "The tex that scales mix's amount: its value
  times its coverage, a colour tex's alpha; no data is 0 ("" = no mask)."
- A named weight mask with no data binds `m_absent_mask` to unit 2, as no mask does. The shader does
  not sample it in either case (`mask_channels` 0 or -1).
- `feedback-test.lua`'s `m`: the wipe takes the mouse trail from the loop (`to wipe`, width 30) and
  from item 1's `shapes` when `s` is on, and gives it back on off. Each switch sends
  `/mix/amount/invert 0`, and off sends `/mix/amount/mask ""`.
- Tests 18-23 and the two changed assertions pass as specified. The manual check was done
  2026-11-27 with `feedback-test.lua`'s `m` (dissolve and wipe): works. Seen during it and not
  attributed to `mix`: the Lua-drawn trail blinked in bright camera areas. Not `mix`: camera frames
  cleared the Lua geometry; fixed the same day (CHANGELOG, 2026-11-27 (c)).

## G4 (in discussion, 2026-11-27)

Name provisional. User operations: fragment shaders loaded from folders at boot, each an operation
in `/chain` whose parameters come from its ISF header. From To explore later (user shader
operations), whose agreed points (2026-11-26) this starts from: folders named in config, resolved
like lua-lib's paths; each file declares its parameters in ISF's JSON header; shaders are written in
GLSL `330 core`; ISF's dialect translation only when external ISF files are wanted; code reloads on
save, and a changed header needs a restart.

### What the code says (read 2026-11-27)

- Every shader is embedded. `scripts/generate_embedded_shaders.sh` writes `include/EmbeddedShaders.h`
  (`EMBEDDED_SHADERS`, file name to source) from `src/shaders/*.{vs,fs,gs}`, and every
  `ShaderSpec::createShader` ignores its `base_path`. `paths.shader_directory` is still read
  (`ConfigLoader`, through `rebasePath`) and passed to `cvglScene::init`, then `loadShaders`, then
  `createShader`, which does not use it. Six configs set `"./shaders/"`, two `"../../src/shaders/"`.
- The programs are fixed: `defineShaderSpecs` registers 11 `ShaderSpec`s, and `loadShaders`
  compiles each once in `init`. A failure is fatal (`init` returns false).
- `cvglShader` compiles from strings (`isSource`). After a link, `cacheUniforms` maps each active
  uniform's name to its location (it reads the type and drops it). A setter naming an unknown
  uniform does nothing, and a uniform the compiler removed as unused is unknown.
- An operation is written by hand in about ten places. `mix` (G3-mix) added an `EntryKind`, a word
  in `parseChain`, `Names` fields for its tex inputs, marking in `plan`, `texLookup`'s `NotListed`,
  `resolveTex`'s `Lookup::Entry`, `getTexture`, `texChoices`, freeing in `syncTargets`,
  `runMixPass`, and its parameters in `getParameters` (`/mix/` plus the spec's leaves, `nameParam`
  for the tex names).
- `mix.fs`'s `sampleTex` is "a tex as a layer at white shows it" (G3-mix): placed by its space
  through `screen_to_cam`, mono and mask as white at alpha v, straight colour premultiplied,
  transparent with no data. An image input has to mean the same here, whatever reads it.
- The registry is built once. `cvgl_lua_MainProcess` calls `m_scene->init` before
  `m_scene->getParameters()`, and nothing is added afterwards. So an operation known at `init` can
  have parameters, and none can appear later.
- Floats on an attributes block are written from any thread with no lock; tex names go through
  `m_names_lock` (`nameParam`).
- The only file watcher is `CueRunner`'s (`efsw`, the cue directory, recursive, `Modified` only). Its
  callbacks run on efsw's thread; a shader compiles on the GL thread.

### ISF (read 2026-11-27, `github.com/mrRay/ISF_Spec`, the README's "vsn 2.0")

- The header is the first thing in the file: a `/* */` comment holding a JSON dict. `ISFVSN` is
  mandatory (missing means 1.0).
- `INPUTS`: each has a `NAME` (it becomes the shader variable) and a `TYPE`: `event`, `bool`, `long`,
  `float`, `point2D`, `color`, `image`, `audio` or `audioFFT`. Optional `LABEL`; `DEFAULT`, `MIN`,
  `MAX`, `IDENTITY` where they apply (none for `image`); `long` adds `VALUES` and `LABELS` (a menu).
  `event` is a momentary button.
- Supplied to the shader: `TIME`, `TIMEDELTA` (0 on the first frame), `FRAMEINDEX`, `RENDERSIZE`
  (the pass's size in pixels), `DATE`, `PASSINDEX`, `isf_FragNormCoord` ((0,0) bottom-left, (1,1)
  top-right); functions `IMG_PIXEL` (pixel coordinates), `IMG_NORM_PIXEL` (normalised), `IMG_SIZE`.
- `PASSES`: each pass has `TARGET`, `PERSISTENT` (kept across frames, resized with the resolution),
  `FLOAT`, and `WIDTH`/`HEIGHT` expressions. `IMPORTED`: image files by path.
- Conventions: a filter has an image input `inputImage`; a transition has `startImage`, `endImage`
  and a float `progress`.
- Not stated: the GLSL version (the example writes `gl_FragColor`, which `330 core` lacks), and
  anything about premultiplied or straight alpha.

### Open questions (recommendation first)

1. **What one is.** Recommended: a file `<name>.fs` is an operation `<name>`, used as `mix` is.
   It is listed in `/chain`, has one fixed instance and no state, is skipped when nothing reads it,
   and writes the tex `<name>` (RGBA16F, the screen's size, screen space, premultiplied). A layer
   shows it, and any later reader can read it. Each `image` input is a tex name read at the
   operation's position (earlier-only); every other input is a parameter. All of them sit under
   `/<name>/`. Several instances of one file are W (Open decisions 8). Alternative: instances now,
   which settles W's addressing before any user operation exists to instance.
2. **Names.** Recommended: the file's stem is the name. It must be `[a-z0-9_]+`, must not be a word
   `/chain` already gives a meaning to (the operations, `screen`, `motion`, `cv_*`, `camera*`), and
   must not be a top-level address already in use (`/layer`, a drawable's prefix, an
   `osc.destinations` name, `sc`). A refused file warns at boot and is not loaded. A loaded name is
   an operation word: `/chain` reads it as the operation, never as a target. Alternative: a prefix
   (`fx_<name>`) keeps user names apart from targets. That puts a prefix on every address and buys
   nothing the boot check does not.
3. **Folders.** Recommended: `paths.shaders`, a list of folders like `lua.package_paths`, each
   resolved by `rebasePath`. Only `*.fs` directly in a folder is read (not recursive). When two
   folders hold the same name, the first wins and the shadowed file warns.
   `paths.shader_directory` is deleted with no shim, and the eight configs are edited. Add a shared
   folder in the repo, beside `lua-lib/`, that any project can list (name to choose:
   `shader-lib/`?). With no `paths.shaders` key, a project has no user operations. Alternative: keep
   one `shader_directory`. Then a project cannot add its own shaders to a shared set.
4. **The built-in shaders.** Recommended: they stay embedded in G4. Loading them from `src/shaders/`
   would make the tests and every run depend on finding a path, with no fallback (a fallback is the
   dual support this project does not add). That is engine work, not show building, and it can come
   on its own. Alternative: load the built-ins from disk now, so they reload on save too.
5. **The file, and what is supplied.** Recommended: the file is the ISF header followed by GLSL
   `330 core`, with no `#version` line. The loader prepends `#version 330 core` and a fixed prelude:
   - ISF's names: `isf_FragNormCoord`, `RENDERSIZE`, `TIME` (the scene's time, which the loop's
     `decay` runs on), `TIMEDELTA` (that frame's dt), `FRAMEINDEX`, `IMG_NORM_PIXEL`, `IMG_PIXEL`,
     `IMG_SIZE`;
   - a uniform per input.

   The shader declares its own `out vec4`. A file then reads like ISF, and porting an external one
   means changing `gl_FragColor` and `texture2D`, which is what the later dialect translation would
   do. `DATE` and `PASSINDEX` stay out until wanted. A `#version` line in the file is an error that
   names the file. Alternative: the file writes `#version 330 core` and the loader splices the
   prelude in after it. The result is the same, with one more way to get a file wrong.
6. **What an image input reads, and alpha.** Recommended: `IMG_NORM_PIXEL(name, uv)` returns the
   input as a layer at white shows it (`mix.fs`'s `sampleTex`): placed by its space, premultiplied,
   transparent with no data, at the screen's size. So `IMG_SIZE` is `RENDERSIZE` for every input,
   and a shader never sees a space, a channel count or a missing tex. The output is taken as
   premultiplied, like every target. ISF says nothing about alpha. Effects that move or average
   pixels (blur, warp, mix) are right on premultiplied colour. Colour curves on half-transparent
   pixels are not: such a shader un-premultiplies for itself. Alternative: hand the shader straight
   colour and premultiply its output. That is right for colour curves, but wrong for every filter
   that averages pixels (dark fringes where colour meets transparency), and it costs a divide per
   sample.
7. **Input types, and what is refused.** Recommended:

   | ISF type | parameter |
   |---|---|
   | `float` | Float (`MIN`, `MAX`, `DEFAULT`; `LABEL` as the description) |
   | `bool` | Bool |
   | `long` | Int; with `VALUES` and `LABELS`, a Choice of the labels that sets the value |
   | `color` | Color |
   | `point2D` | two floats |
   | `event` | Trigger, true for one frame |
   | `image` | a tex name (the tex choices function) |

   A file using `audio`, `audioFFT`, `PASSES` or `IMPORTED` is refused at load, with a warning naming
   the key. Alternative: ignore what is not supported and run the rest. A shader written for
   `PASSES` would then run its first pass only, wrong with no warning.
8. **Persistent buffers** (ISF `PASSES`, `PERSISTENT`). Recommended: not in G4. A user operation with
   state is a second `feedback`, with the lifecycle questions the loop had (cleared when unlisted,
   remade on a resize, run every frame while listed). That is its own discussion, after G4.
   Alternative: include them in G4. Feedback-style effects are among the most interesting ISF ones,
   but the stage would be about twice the size.
9. **Reload, and a file that does not compile.** Recommended: efsw watches the folders, and a saved
   file is recompiled on the GL thread at the next render.
   - Same inputs (names and types): the new program replaces the old, and the values are kept.
   - A compile error: the old program keeps running, and the GLSL log prints with the file's name.
   - Changed inputs: the old program keeps running, with the warning "inputs changed: restart to
     apply". A changed range, default or label is reported as taking effect at restart.
   - A new file after boot: the warning "restart to load".

   At boot, a file that does not compile still claims its name: it is an operation, with its
   parameters when the header parsed. `/chain` listing it warns that it is not loaded, and the name
   does not become a target. Alternative: a broken file is simply not loaded. Its name then becomes
   a target in `/chain`, empty with no warning.

Agreed in chat 2026-11-27:
- Items 1, 2, 7 and 9, as recommended.
- Item 3, with `shader-lib/` as the repo's shared folder. Item 4 is reversed: **nothing is
  embedded**; every shader, built-ins included, is read from the folders the config lists. The
  embedding script, its CMake step and `include/EmbeddedShaders.h` go. That raises items 10-12.
- Item 5, changed in discussion: **the file writes `#version 330 core`** (it names the language the
  file is written in, so it stays with the code, and editor tooling reads it). The loader refuses
  any other version, and inserts the prelude after that line, then a `#line` so compile errors
  name the file's own lines.
- Item 6, as recommended, with an `unpremultiply()` helper in the prelude for colour-curve shaders.
- Item 8: deferred; not thought about yet. G4 refuses such files (item 7), and adding them later is
  additive.
- **Trimmed after the spec was written** (2026-11-27): ISF compatibility is not a requirement, so
  item 7 loses `event` and `long` menus, and a required `ISFVSN`. See the G4 spec, Decided against.

Raised by item 4's reversal (2026-11-27; recommendation first):

10. **The layout of `shader-lib/`.** Recommended: the engine's sources move from `src/shaders/` to
    `shader-lib/engine/` (`git mv`, all 18 files), and a built-in names its files with that prefix
    (`engine/mix.fs`), resolved through the folder list like any file. Shared operations sit
    directly in `shader-lib/`; a project's own sit in its `shaders/`. The operation scan reads only
    the top of each folder, so the engine's files are never candidates, and a project replaces an
    engine source only by deliberately making `engine/<file>`. Alternative: a flat `shader-lib/`,
    with operations told apart by their header. A project's `fill.fs` would then replace the engine's
    by accident.
11. **The list's default, a missing file, the tests.** Recommended: `paths.shaders` defaults to
    `["shader-lib/"]` when absent (`rebasePath` finds the repo's through `../..` or
    `$ANIMISM_ROOT`), so a project lists folders only to add its own: `["shaders/", "shader-lib/"]`.
    A built-in's file found in no folder is fatal at boot, naming the file and every folder searched
    (a built-in failing is fatal today). `cvgl_tests` gets `shader-lib/` copied beside it by a
    POST_BUILD step, as `lua-lib/` is, and its `scene.init` calls name it. Alternative: no default.
    Every config must then list `shader-lib/`, and one that does not fails at boot.
12. **Built-ins reload on save too.** Recommended: yes. The watcher G4 adds for operations sees the
    engine's files too. A saved file recompiles every program naming it (`basic_vertex.vs` is named
    by ten), and a compile error keeps the old program, as in item 9. A built-in's uniforms are its
    C++ spec's, so there is no "restart to apply" case. Alternative: operations only; an engine
    shader edit takes a restart (no rebuild).

Agreed in chat 2026-11-27: items 10-12 as recommended. The six files no current program names
(`luma_alpha_color.fs`, `screen_vignette.fs`, `thick_line.{vs,gs,fs}`, `vertex.vs`) move too, into
`shader-lib/backup/`. Specified: see the G4 spec.

Not in G4, whatever the answers: the ISF dialect translation for external files (agreed later, 2026-11-26),
several instances (W), persistent buffers (item 8), an operation's own vertex shader (ISF's `.vs`),
`DATE`.

## G4 spec

Status: **built 2026-11-27**, manual check done 2026-11-28; see G4 as built, at the end of this
spec. Specified 2026-11-27. From G4 (in discussion): items 1-7, 9-12 as agreed,
item 8 deferred, then trimmed the same day: the files are ISF-shaped, not ISF files (Decided against,
ISF compatibility). Points raised while writing are under "Raised while writing", all agreed.

### What it does

- Nothing is embedded. Every shader is a file in a folder that `paths.shaders` lists, searched in
  order. The engine's own sources are `shader-lib/engine/`, read through that list like any file.
- A `.fs` file directly in a listed folder, starting with a header (ISF's shape), is a **user operation**: a
  word in `/chain` that works as `mix` does (G3-mix). It has one instance and no state, is skipped
  when nothing reads it, and writes the tex `<name>` (screen space, premultiplied), which a layer
  shows and any later reader reads.
- Its `image` inputs are tex names read at its position (earlier-only). Its other inputs are
  parameters. All of them sit under `/gl/<name>/` (J).
- Saving a file recompiles it at the next render: an operation, a built-in's source, or the
  prelude. A failed compile keeps the old program. A changed header asks for a restart.

### Folders: `shader-lib/` and `paths.shaders`

- `shader-lib/` is at the repo root, beside `lua-lib/`:
  - `shader-lib/engine/`: the 12 files the built-in specs name, moved by `git mv` from
    `src/shaders/`: `basic_vertex.vs`, `crop_fragment.fs`, `cvmask.fs`, `feedback.fs`, `fill.fs`,
    `flow.fs`, `line_extrude.vs`, `lumakey.fs`, `mask_combine.fs`, `mix.fs`, `motion.fs`,
    `solid_color.fs`. Also the new `isf_prelude.glsl` (below).
  - `shader-lib/backup/`: the six files no current program names, moved the same way:
    `luma_alpha_color.fs`, `screen_vignette.fs`, `thick_line.fs`, `thick_line.gs`, `thick_line.vs`,
    `vertex.vs`. Nothing reads this folder; the legacy apps' copy step does (Migration).
  - `shader-lib/*.fs`: shared operations. G4 adds two examples, `invert.fs` and `rgb_split.fs`
    (below).
  - `src/shaders/` is then empty and is removed.
- `paths.shaders`: an array of strings, each resolved by `ConfigLoader::rebasePath` (project
  folder, its `../..`, `$ANIMISM_ROOT`, cwd), kept in order in `AppConfig::shader_paths`
  (`std::vector<std::string>`, replacing `shader_dir_path`). When absent it is `["shader-lib/"]`,
  resolved the same way. A project with its own adds them before it, for example
  `["shaders/", "shader-lib/"]`. A value that is not an array of strings is a config error, reported
  as `ConfigLoader` reports the others.
- `paths.shader_directory` is deleted. A config that still has it warns once at load, naming
  `paths.shaders`, and the value is not used (Raised while writing, C).
- **Resolving a file** `rel` (such as `engine/mix.fs`): the first folder in the list where
  `<folder>/<rel>` is a regular file. If a later folder also holds it, one line at boot names both
  paths and which is used. A built-in whose file no folder holds is fatal: `init` returns false
  after printing the file and every folder searched, in order.

### Built-ins (`ShaderSpec`, `cvglScene::init`)

- `ShaderSpec::createShader(const std::string &base_path)` is replaced by two pure virtuals,
  `vertexFile()` and `fragmentFile()`, each returning a path relative to a shader folder
  (`"engine/basic_vertex.vs"`). All 11 specs in `StandardShaderSpecs.hpp` name the same files as
  today, with the `engine/` prefix. `#include "EmbeddedShaders.h"` goes.
- `cvglScene::init(const std::vector<std::string> &shader_paths)`: it stores the list, then for
  each spec reads both files (resolved as above), compiles with
  `cvglShader(vSrc, fSrc, true)`, and hands the program to the renderer as now. A missing file or a
  failed compile prints the spec's name and both resolved paths, and `init` returns false, as a
  failure does today.
- The scene records, per built-in, its two resolved absolute paths (`m_builtin_files`: spec name to
  pair). Reload reads them.
- The renderer is unchanged: `addShader(name, program)` already replaces, and every pass calls
  `getShader` each frame. Nothing holds a program pointer across frames (read 2026-11-27).

### An operation's file

```
/*{
  "DESCRIPTION": "Inverts colour.",
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "amount", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  vec4 c = unpremultiply(IMG_THIS_NORM_PIXEL(inputImage));
  c.rgb = mix(c.rgb, 1.0 - c.rgb, amount);
  FragColor = vec4(c.rgb * c.a, c.a);
}
```

- **The header** is the first thing in the file (whitespace may come before it): a `/*` comment whose
  body, trimmed, is a JSON object, ending at the first `*/`. A file that does not start with `/*`
  followed by optional whitespace and `{` is not an operation (below).
- **`#version`**: the first line after the header that is not blank and not a `//` comment must be
  `#version 330 core` (tokens separated by any whitespace). Any other version, or none, refuses the
  file.
- **Keys**: `DESCRIPTION` (the operation's description in the `/chain` parameter's text and the
  printout) and `INPUTS`, both optional. `ISFVSN` is allowed and ignored. Any other key refuses the
  file, naming the key: one rule, with no list of ISF keys (`PASSES`, `IMPORTED` and `CREDIT` are
  refused by it like any other).
- **Inputs**: `INPUTS` is an array (absent means none). Each entry needs `NAME` and `TYPE`.
  - `NAME` is a GLSL identifier, `[A-Za-z][A-Za-z0-9_]*`. It must not start with `gl_`, contain
    `__`, or be a name the prelude defines: `TIME`, `TIMEDELTA`, `FRAMEINDEX`, `RENDERSIZE`,
    `Texcoord`, `unpremultiply`, any `IMG_*`, any `isf_*`. Names are unique within the file, and
    match case-sensitively. A leading `_` is refused (the prelude's names start `_isf_`).
  - `TYPE` is one of `float`, `bool`, `long`, `color`, `point2D`, `image`. Anything else (ISF's
    `event`, `audio`, `audioFFT` included) refuses the file, naming the input.
  - At most 8 `image` inputs (units 0-7); a 9th refuses the file.
  - Keys of an input: `NAME`, `TYPE`, `LABEL` (any type), `DEFAULT` (`float`, `bool`, `long`,
    `color`, `point2D`), and `MIN`, `MAX` (`float`, `long`, `point2D`) (H, I). Any other key, one of
    these on a type without it, or a value of the wrong JSON type (a string `DEFAULT` on a `float`)
    refuses the file, naming input and key.
  - Value shapes: `float` a number; `bool` a JSON boolean; `long` a number with no fractional part
    (`2` and `2.0`, not `1.5`); `color` an array of exactly 4 numbers; `point2D` an array of exactly
    2 numbers; `LABEL` a string.
- What the parse produces, `IsfDesc`: the description, and the inputs in file order, each with name,
  type, label, default, min and max as the type has them. Read by the parameter
  registration, the source assembly, `runUserPass` (types, units) and reload (comparison).

### The prelude (`shader-lib/engine/isf_prelude.glsl`) and the assembled source

The source compiled for an operation, in order:
1. The file's text up to and including its `#version` line (the header comment stays; GLSL allows
   comments before `#version`).
2. The prelude file, resolved through the folder list like any engine file.
3. Generated lines: for each `image` input, in file order, `#define <NAME> <k>` (k = 0, 1, ...); for
   each other input, a uniform: `float` -> `uniform float`, `bool` -> `uniform bool`,
   `long` -> `uniform int`, `color` -> `uniform vec4`, `point2D` -> `uniform vec2`, named `<NAME>`.
4. A `#line` directive, so that the file's next line reports as its own line number in compile
   logs. Which value to write (N or N-1, GLSL versions have differed) is **measured**, by a test
   compiling a file with an error on a known line (test 13), not assumed.
5. The rest of the file.

The vertex shader is `engine/basic_vertex.vs` (its `Texcoord` is (0,0) bottom-left over `m_quad`,
read 2026-11-27, which is ISF's `isf_FragNormCoord`). `transform_matrix` is set to identity, as the
mix pass does.

The prelude:

```glsl
// Supplied to every user operation (G4). An image input's NAME is #defined to its unit, so it
// is read only through the IMG_ functions, which place it as a layer at white shows it.
in vec2 Texcoord;
#define isf_FragNormCoord Texcoord

uniform vec2 RENDERSIZE; // the screen's size in pixels
uniform float TIME;      // scene time, seconds
uniform float TIMEDELTA; // this frame's dt
uniform int FRAMEINDEX;  // renders since the scene started, from 0
uniform mat3 _isf_screen_to_cam;

uniform sampler2D _isf_tex0, _isf_tex1, _isf_tex2, _isf_tex3, _isf_tex4, _isf_tex5, _isf_tex6,
    _isf_tex7;
uniform int _isf_ch0, _isf_ch1, _isf_ch2, _isf_ch3, _isf_ch4, _isf_ch5, _isf_ch6, _isf_ch7;
uniform int _isf_sp0, _isf_sp1, _isf_sp2, _isf_sp3, _isf_sp4, _isf_sp5, _isf_sp6, _isf_sp7;
uniform int _isf_pm0, _isf_pm1, _isf_pm2, _isf_pm3, _isf_pm4, _isf_pm5, _isf_pm6, _isf_pm7;

// mix.fs's sampleTex, with the coordinate as an argument.
vec4 _isf_place(sampler2D t, int channels, int space, int premultiplied, vec2 uv)
{
  if (channels <= 0)
    return vec4(0.0);
  if (space == 0)
  {
    uv = (_isf_screen_to_cam * vec3(uv, 1.0)).xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
      return vec4(0.0);
  }
  vec4 c = textureLod(t, uv, 0.0);
  if (channels == 3)
    return premultiplied == 1 ? c : vec4(c.rgb * c.a, c.a);
  return vec4(channels == 2 ? c.r * c.g : c.r);
}

vec4 _isf_pixel(int i, vec2 uv)
{
  if (i == 0) return _isf_place(_isf_tex0, _isf_ch0, _isf_sp0, _isf_pm0, uv);
  if (i == 1) return _isf_place(_isf_tex1, _isf_ch1, _isf_sp1, _isf_pm1, uv);
  // ... the same for 2..7
  return vec4(0.0);
}

#define IMG_NORM_PIXEL(i, uv) _isf_pixel(i, uv)
#define IMG_PIXEL(i, p) _isf_pixel(i, (p) / RENDERSIZE)
#define IMG_THIS_NORM_PIXEL(i) _isf_pixel(i, isf_FragNormCoord)
#define IMG_THIS_PIXEL(i) _isf_pixel(i, isf_FragNormCoord)
#define IMG_SIZE(i) RENDERSIZE

// Straight colour from premultiplied: for colour curves (G4 item 6). Transparent stays 0.
vec4 unpremultiply(vec4 c)
{
  return c.a > 0.0 ? vec4(c.rgb / c.a, c.a) : vec4(0.0);
}
```

Written out in full in the file (the `// ...` above is the spec's shorthand for units 2-7). Every
input is placed in screen space, so `IMG_SIZE` is `RENDERSIZE` for all of them. The `#define` of
an image input's name means `texture(inputImage, uv)` does not compile (Raised while writing, B).
The prelude uses only function-like macros, no token pasting.

### Parameters from inputs

Under `/gl/<name>/<NAME>` (J), in file order, after the built-in parameters, with `LABEL` (else `NAME`) as
the description, ended by the type in brackets (`"Amount [float]"`):

| `TYPE` | parameter | default when the header gives none |
|---|---|---|
| `float` | `param::Float`, range `MIN`..`MAX` (0..1 when absent) | `MIN`, else 0 |
| `bool` | `param::Bool` | false |
| `long` | `param::Int`, range `MIN`..`MAX` (0..10 when absent) | `MIN`, else 0 |
| `color` | `param::Color` | (0, 0, 0, 1) |
| `point2D` | `param::FloatArray` of 2, one range for both: the least of `MIN`, the greatest of `MAX` (0..1 when absent) | (0, 0) |
| `image` | a tex name: `nameParam` with the tex choices function | `""` |

- Values live in the operation (`UserOperation::values`, one slot per non-image input), written by
  the setters from any thread with no lock, as the built-in floats are.
- Image input names are in `Names`, as `mix_a` is: `std::map<std::string, std::string> op_images`,
  keyed `"<name>/<NAME>"`, under `m_names_lock`, default `""`.
- An operation whose header did not load (below) has no parameters.

### Loading operations (`cvglScene::loadOperations`)

`void loadOperations()`, on the GL thread, after `init` and before `getParameters` (J: it took the
address prefixes other subsystems own, which `/gl/` made irrelevant). It:

1. Lists, in each folder in order, the regular files directly in it (not recursive) ending `.fs`,
   sorted by name. Their stem is the candidate name.
2. Refuses, with a warning naming the file and the reason, and **does not claim the name**:
   - a stem that is not `[a-z0-9_]+`;
   - a stem that is a `/chain` word or reserved (`lumakey`, `mask_combine`, `feedback`, `mix`,
     `screen`, `motion`, `cv_*`, `camera*`), or `input` (A);
   - a stem equal to the segment after `/gl/` of a built-in scene parameter (from
     `builtInParameters()`, below) (J);
   - a stem already claimed by an earlier folder (the shadow line, as for any file);
   - a file that does not start with an ISF header ("not an operation: no ISF header").
3. Every other file **claims its name**. It becomes a `UserOperation` in `m_ops` (the vector order is
   the load order: folders in order, names sorted within each), even when the next steps fail:
   - The header is parsed (`parseIsf`). A failure (JSON, a refused key, type or name,
     the `#version` line) prints the file and the reason. The operation then has no `IsfDesc`, so no
     inputs and no program.
   - With a header, the source is assembled and compiled. A failure prints the file and the GLSL log.
     The operation keeps its `IsfDesc` (so its parameters exist) and has no program.

`UserOperation` holds (and who reads each):
- `name`: `parseChain`, the plan, names, addresses, warnings.
- `path` (absolute): reload's file matching, messages.
- `desc` (`std::optional<IsfDesc>`): parameters, assembly, `runUserPass`, reload's comparison.
- `program` (`std::unique_ptr<cvglShader>`, owned here, not the renderer's; null when not compiled):
  `runUserPass`.
- `values`: the setters; `runUserPass`.
- `target` (`std::unique_ptr<cvglFramebuffer>`, RGBA16F) and `made` (written this frame, cleared at
  the start of `render` with the others): `resolveTex`, `getTexture`.

`m_ops` never changes size after `loadOperations`, so a parameter's captured pointer stays valid.

### Chain, plan and names (each as G3-mix did for `mix`)

- `parseChain` (now a member, since it reads `m_ops`, or given the op names): a word naming an
  operation in `m_ops` is `EntryKind::User`; a repeat is ignored and warns. It is checked before
  the target rule, so an operation's name is never a target.
- `ChainEntry` gains `int op = -1` (the index in `m_ops` for `User`).
- `plan`: a running `User` entry marks each `image` input's tex name with `markTex` at its position.
  Its `runs` comes from its readers, as for every stateless entry. An entry whose operation has no
  program still marks nothing and warns once (`/chain: '<name>' is not compiled; it makes nothing`).
- `texLookup`: an operation not listed is `NotListed` (`'<name>' is not in /chain`), as `mix` is.
- `resolveTex`, `Lookup::Entry` of kind `User`: `screenRef` of the operation's `target` when `made`.
- `getTexture(name)`: an operation's `target` when made this frame, else 0.
- `texChoices`: the operations' names after `mix`, in `m_ops` order, listed or not.
- `syncTargets`: frees an operation's `target` when its entry is not in `/chain`.
- `maskLookup` is unchanged: an operation is not a mask (as `mix` is not).
- The `/chain` parameter's description lists the user operations, with each `DESCRIPTION`.

Names (added to G3's table):

| name | tex | space | channels | premultiplied |
|---|---|---|---|---|
| a user operation, while listed | its `target`, written this frame | screen | 3 when made this frame, else 0 | yes |

### The pass (`runUserPass`)

`runUserPass(UserOperation &op, const Names &nm, const Plan &plan, int position, float dt)`,
`render` step 6, `case EntryKind::User`:
- With no `program`: return (the plan warned).
- (Re)make `target` at the screen's size, as `runMixPass` does.
- For each `image` input k: `resolveTex(name, "/<op>/<NAME>", plan, position, op.name, false)`; a
  camera-space result while not `m_mapped` becomes channels 0. Set `_isf_ch<k>`, `_isf_sp<k>`,
  `_isf_pm<k>`; bind unit k to the tex, or `m_no_color` with no data.
- Bind `m_no_color` to every unit up to 7 that no input uses (every sampler needs a complete
  texture, used or not), and set each `_isf_tex<k>` sampler uniform to unit k (all eight: an unset
  sampler reads unit 0).
- Set `transform_matrix` (identity), `RENDERSIZE` (`m_screen_size`), `TIME` (`m_scene_time`, after
  this frame's `+= dt`), `TIMEDELTA` (`dt`), `FRAMEINDEX` (`m_frame_index`, a new counter: 0 on the
  first `render`, incremented once per `render` call), `_isf_screen_to_cam` (`m_screen_to_cam`),
  and each non-image input's uniform from `values`.
- Bind `target`, blending off, draw `m_quad`, make unit 0 active again, `made = true`.

### Reload

- **The watcher.** `watchShaders()`, called by MainProcess after `getParameters`, starts one
  `efsw::FileWatcher` over every listed folder (recursive, so `engine/` is seen). The listener is
  declared before the watcher in `cvglScene`, so the watcher (whose destructor joins its thread) is
  destroyed first; the scene's destructor resets the watcher before anything else. Tests do not
  start it.
- **Its callback** (efsw's thread) takes `Add`, `Modified` and `Moved` (the new name), builds the
  absolute path, and calls `shaderFileChanged(path)`. That function only inserts into
  `m_changed_files` (a `std::set<std::string>`) under `m_reload_lock`. Tests call it directly.
- **At the start of `render`** (GL thread), the set is swapped out under the lock, and each path is
  handled:
  - **A built-in's file** (in `m_builtin_files`): every spec naming it recompiles (`basic_vertex.vs`:
    ten). On success `addShader` replaces the program, and `<spec>: reloaded` prints. On failure the
    old program stays, and the spec's name, the path and the GLSL log print.
  - **The prelude**: every operation with a desc recompiles, as below.
  - **An operation's file** (`path` matches): re-read, re-parse, and compare with the loaded `desc`.
    The inputs are the same when they have the same set of (`NAME`, `TYPE`) pairs.
    - Header fails to parse: the old program stays; print the reason.
    - Inputs differ (or there was no desc at boot, and the new header has inputs): the old program
      stays; print `<name>: inputs changed: restart to apply`.
    - Same inputs: assemble and compile with the **new** desc (image units follow the new order), and
      keep `values`. On success, replace `program` and `desc`, and print `<name>: reloaded`. Also
      print `ranges, defaults or labels changed: they apply at restart` when any of those differ. A
      parameter's range lives in the registry, built once. On a compile failure the old program and
      desc stay; print the GLSL log.
  - **Any other `.fs` directly in a listed folder**: print `<file>: new shader: restart to load`,
    once per path.
  - **Anything else** (a file in `backup/`, a shadowed copy, a `Delete`): ignored.
- A print names the absolute path, so the folder it came from is plain.

### MainProcess and config

- `AppConfig::shader_paths` replaces `shader_dir_path`. `cvgl_lua_MainProcess` stores it (as
  `m_shader_paths`) and calls `m_scene->init(m_shader_paths)`.
- `initMainParamHandlers`, before `m_params.add("Scene / Shaders", m_scene->getParameters())`:
  `m_scene->loadOperations()` (J). After it: `m_scene->watchShaders()`.
- `cvglScene::getParameters()` becomes `builtInParameters()` (today's body) plus the operations'
  parameters. `loadOperations` reads `builtInParameters()` only for its address segments.

### Threading

Unchanged in kind. Setters run on any thread: floats with no lock, tex names under
`m_names_lock`. The watcher thread only inserts paths under `m_reload_lock`. Every
compile, every program swap, and `m_ops`' targets are on the GL thread.

### Migration

- `git mv` the 18 files as listed above; remove `src/shaders/`.
- Delete `scripts/generate_embedded_shaders.sh`, `include/EmbeddedShaders.h` (tracked, generated),
  and CMake's "Embed Shaders" block (the `SHADER_FILES` glob, the custom command, the
  `CORE_SOURCES` append).
- `cvgl_tests`: a POST_BUILD step copies `shader-lib/` beside it, as `lua-lib/` is copied. The four
  `scene.init("")` calls become `scene.init({"shader-lib"})` (cwd `build/`).
- The legacy apps (`cvgl`, `zhdk`, `basic_app`, off by default): their POST_BUILD copies of
  `${SOURCE_DIR}/shaders/` copy `shader-lib/engine/` and `shader-lib/backup/` into the same
  `shaders/` instead. They were already missing `fragment.fs` and `flow_repos.fs` (read 2026-11-27);
  that stays as it is.
- The eight configs: delete `paths.shader_directory`, and the `paths` block when it is then empty.
  `proj/sc-dev/config.json` has the user's own uncommitted changes: the line is edited in the
  working tree and that file is **not committed** (G).

### Code touched

- `src/gl/ShaderSpec.hpp`, `src/gl/StandardShaderSpecs.hpp`: `vertexFile`/`fragmentFile`.
- `src/gl/IsfOperation.hpp`, `src/gl/IsfOperation.cpp` (new, no GL): `parseIsf(text) ->
  IsfDesc or a refusal message`, and `assembleSource(desc, fileText, prelude, lineDirective) ->
  string`. Testable without a window.
- `include/cvglScene.hpp`, `src/gl/cvglScene.cpp`: `init(paths)`, file resolution,
  `loadOperations`, `UserOperation`, `EntryKind::User`, `runUserPass`, `m_frame_index`, the plan,
  names and choices changes, `builtInParameters`, reload (`shaderFileChanged`, `watchShaders`, the
  per-render handling).
- `servers/lua_core/ConfigLoader.cpp`, `src/utils/AppConfig.hpp`,
  `servers/lua_core/cvgl_lua_MainProcess.{hpp,cpp}`.
- `CMakeLists.txt`; `servers/tests/test_main.cpp`; `servers/tests/fixtures/shaders/` (new).
- `shader-lib/` (moved and new files); the eight configs.

### Example operations (`shader-lib/`)

- `invert.fs`: the file shown above. A colour curve, using `unpremultiply`.
- `rgb_split.fs`: `inputImage`, `amount` (`float`, 0..0.05, default 0.01) and `angle` (`float`,
  0..360, default 0). Output: red from `IMG_NORM_PIXEL` at `+offset`, green at the pixel, blue at
  `-offset`, alpha the greatest of the three samples' alphas (the mean could fall below a colour
  channel, which is not premultiplied colour), where offset is `amount` along `angle`. An effect
  that moves pixels, right on premultiplied colour.

Manual check, `proj/sc-dev/feedback-test.lua`: a key `i` that cycles
`/gl/chain "input lumakey mask_combine rgb_split"` (layer 2 showing `rgb_split`,
`/gl/rgb_split/inputImage "camera"`) (J), then `invert` reading `rgb_split`, then off. Then edit `rgb_split.fs` while it runs: a
change to the code shows at once, a syntax error keeps it running and prints the log, and a new
input prints the restart line.

### Tests

`test_isf` (no GL), new:
1. `parseIsf` on `invert.fs`'s text: two inputs, types, the float's default, min and max.
2. Refusals, each naming its reason: a top-level key `PASSES`; an `event` input; an input key
   `VALUES`; `MIN` on a `bool`; `MIN` on a `color` (I); a `long` `DEFAULT` of 1.5; inputs named `_x`, `TIME`, `gl_x`, `a__b`, a duplicate; a 9th
   image input; `#version 410`; no `#version`; JSON that does not parse; a string `DEFAULT` on a
   `float`. Accepted: `"ISFVSN": "2"` (ignored), a header with no `INPUTS`, and a `bool` with
   `"DEFAULT": true` (H).
3. `assembleSource`: the `#version` line first, then the prelude, then `#define inputImage 0`,
   `uniform float amount;`, the `#line`, then the body unchanged.

`test_gl_ops` (on `test_gl_layers`' harness, `init({"fixtures/shaders", "shader-lib"})`, numbered
from 1):
1. `init({"nowhere"})` fails, and the printed message names a built-in file and the folder.
2. Every built-in compiles from `shader-lib/` (the rest of `cvgl_tests` passing is the wider check).
3. Fixture `copy.fs` (`inputImage` -> `IMG_THIS_NORM_PIXEL`) after a target holding a solid quad:
   a layer showing `copy` equals a layer showing the target.
4. Placement equals `mix`'s: for `inputImage` in {a target, `camera` (straight, camera space), a
   mono CV tex, `lumakey` (a mask), `""`}, `copy` equals the built-in `mix` with `a` that tex and
   `amount` 0, at sampled pixels inside and outside the camera image. Also with `m_mapped` false:
   `camera` gives transparent.
5. Fixture `mix_isf.fs` (`startImage`, `endImage`, `progress`) at 0.25 equals the built-in `mix`
   at 0.25, within RGBA16F precision.
6. Parameters exist with their ranges and defaults: `float`, `bool`, `long`, `color`, `point2D`,
   `image`. Setting each changes the fixture's output as written (a fixture that writes each input
   into a pixel channel).
7. Earlier-only: an operation reading a target listed after it warns as refused; an operation not
   in `/chain` read by a layer warns `not in /chain`; an operation nothing reads is not run (`made`
   false).
8. Names at boot: `Bad-Name.fs`, a top-level `mix.fs`, `input.fs`, a stem in `taken` and a file
   with no header are not loaded and warn. The no-header file's stem is then a target in `/chain`.
9. A fixture whose header loads and whose code does not compile: its name is an entry, not a
    target; it warns `not compiled`; a layer showing it shows nothing; its parameters exist.
10. Shadowing: the same operation name in two folders loads the first and prints the shadow line.
11. `TIME`, `TIMEDELTA`, `FRAMEINDEX`, `RENDERSIZE`: a fixture writing them into its colour
    matches the scene's values over two renders.
12. Reload, through `shaderFileChanged` on copies in a temp folder (never the build's fixtures):
    same inputs, new code -> new output, values kept; a syntax error -> the old output, the log
    printed; a new input -> the old output, the restart line; a built-in (a temp copy of
    `shader-lib` with `engine/solid_color.fs` changed) -> the new colour; the prelude -> every
    operation recompiled.
13. `#line`: a fixture with an error on its line 12 prints a log naming line 12. This is where the
    directive's value is measured.

### Not in G4

Importing external ISF files: the dialect translation (`gl_FragColor`, `texture2D`, no
`#version`) and what G4 trimmed (`ISFVSN`'s meaning, `event`, `long` menus). Persistent buffers and
`PASSES` (item 8), several instances of one file (W), an operation's own vertex shader, `DATE`,
`PASSINDEX`, `IMPORTED` images, reading an operation as a mask.

### Docs on landing

- `CHANGELOG.md`: user operations, `shader-lib/`, `paths.shaders` replacing `shader_directory`,
  built-ins reload on save, the deleted embedding.
- `ARCHITECTURE.md`: shader loading in the `cvglScene`/`ShaderSpec` parts of §2 and wherever
  embedding is described; the reload path.
- `CLAUDE.md`: the Build section (no embedding, nothing to re-run for a new shader), and "Adding a
  new shader" (a built-in names `engine/` files; an operation is only a file).
- This plan: G4's status, and "G4 as built".
- Grep for `EmbeddedShaders`, `src/shaders` and `shader_directory` in `docs/` and the READMEs.

### Raised while writing (agreed 2026-11-27, as recommended)

- **A. `input` is refused as an operation name.** It is the default target of `/chain`,
  `/feedback/in` and `/lumakey/in`; an `input.fs` would change what the defaults mean. Not taken:
  allowing it, so the defaults would name the operation.
- **B. An image input is read only through `IMG_*`.** Its name is `#define`d to its unit, which is
  how one function places any input without token pasting. A raw `texture(inputImage, uv)` does not
  compile, which is the point: it would skip placement. Not taken: rewriting `IMG_*` calls in the
  text, as ISF hosts do, so the name stays a real sampler; that is a small parser over GLSL.
- **C. A leftover `paths.shader_directory` warns once at load,** naming `paths.shaders`, and is not
  used. Not taken: ignoring it silently, as unknown keys are.
- **G. `proj/sc-dev/config.json`**: its `shader_directory` line is edited in the working tree and the
  file is left uncommitted, because it holds the user's own changes.
- **H. `bool` takes a `DEFAULT`** (a JSON boolean), so a bool input can start true. Not taken: no
  `DEFAULT` on `bool`, which made a bool that starts on writable only inverted. `MIN`/`MAX` on a
  `bool` stay refused.
- **I. `color` takes no `MIN`/`MAX`**: `param::Color` has no range, so they would be read by nothing,
  and any key not read refuses the file. Not taken: a range on `param::Color`, which nothing asks for.

- **J. Operations sit under `/gl/<name>/`**, because every engine parameter moved under a root per
  subsystem (`docs/osc-namespace-plan.md`). An operation's name then only has to avoid the scene's own
  segments under `/gl/`: `loadOperations` takes no argument, and MainProcess no longer collects other
  subsystems' prefixes, destination names and `sc` for it. Raised when `invert.fs` was refused for
  clashing with the CV `/invert`. Not taken: renaming the operation, or loosening the check to exact
  addresses (see the namespace plan's Decided against).

H and I were raised during the build (piece 2), agreed 2026-11-27. J was agreed 2026-11-27/28.

D (a required `ISFVSN`), E (when an `event` input is true) and F (an unknown `long` label) were
raised too, and went with the trim: see Decided against, ISF compatibility.

### Decided against (G4)

- Keeping the built-ins embedded (item 4, reversed 2026-11-27): every shader is read from the
  listed folders.
- The loader writing `#version` (item 5): the file writes it.
- Straight colour into an operation (item 6): inputs and output are premultiplied, with
  `unpremultiply()` in the prelude.
- A flat `shader-lib/` (item 10): the engine's files are under `engine/`, so a project cannot
  replace one by accident.
- No default folder list (item 11).
- Reloading operations only (item 12).
- A name prefix for operations, such as `fx_` (item 2).
- Instances now (item 1): W.
- Running what is supported and ignoring the rest of a header (item 7): the file is refused.
- Programs for operations in the renderer's map: a user's `fill.fs` would share a key with the
  built-in `fill` spec. An operation owns its program.
- **ISF compatibility as a requirement** (2026-11-27, after the spec was first written). The files
  are ISF-shaped (the JSON header, `INPUTS`, the `IMG_*` and `TIME`-style names) but are not ISF
  files, and would not run in another ISF host anyway: they write `#version 330 core` and their own
  output, read premultiplied inputs, and rely on placement. So compatibility only ever meant
  importing others' shaders, which needs the dialect translation regardless. Trimmed with it: a
  required `ISFVSN` (now allowed and ignored), the `event` type, `long` with `VALUES`/`LABELS` as a
  menu, `point2D`'s per-component ranges, and lists of ISF keys to ignore or refuse (one rule
  instead: any key not read refuses the file). These come back with ISF import, if it is wanted.

### G4 as built

Built to the spec, 2026-11-27, in four pieces (folders and no embedding; the parse, assembly and
prelude; operations in `/chain`; reload), then audited against it. Spec change J (operations under
`/gl/<name>/`) came with the OSC namespace split, 2026-11-28. Where the code says more than the spec
did, or departs from it:
- **Two `cvglShader` faults found on the way, both fixed:** a program that failed to LINK read as
  success (only a compile failure was caught), so a bad built-in would have been used; it now reads
  as a failure (program 0). Uniform names were cached through a 28-byte buffer, so a name longer than
  27 characters was cut short and setting it did nothing; an operation's input names are the user's,
  so this was reachable. Test 14 (an input name longer than 27 characters is set) was added for it;
  it is not in the spec's list.
- **Names are checked as ASCII**, whatever the locale (`[A-Za-z0-9_]` by comparison, not `isalpha`).
- **`long` values must fit an `int32`**: a `DEFAULT`, `MIN` or `MAX` of `1e20` refuses the file
  (it is a whole number in JSON, so the spec's rule alone accepted it, and the uniform is an `int`).
- **`#line`**: the directive is `#line <the file's next line number>`, the adjustment measured as 0
  by test 13 (`kIsfLineAdjust`).
- **`values` are keyed by input name**, not by slot: a reload with the same inputs in a new order
  keeps each value with its input.
- **The prelude is resolved in `init`**, like a built-in's files, so a missing prelude is fatal at
  boot rather than every operation failing to compile.
- **`not compiled` warns only when the entry runs**, i.e. when something reads it: the warning is
  raised where `plan` marks a running entry's inputs. A listed operation nothing reads is skipped
  silently, as every unread stateless entry is.
- **A `point2D` setter needs two arguments**: a message with fewer is ignored (guard added in the
  audit), rather than reading a second value that is not there.
- **Reload timing:** a save is applied at the next `render`, and `lua_core` renders on camera frames,
  so with no camera (`sc-dev` without one) nothing reloads. An operation and the prelude changed in
  one batch compile that operation once. A save in an editor arrives from efsw as `Modified`, a
  `git checkout` of a file as `Add` then `Modified`; both are taken, and the set holds the path once
  when the two arrive between the same two renders.
- **The manual check key** in `feedback-test.lua` is `i` as specified, but the operation shows on
  **layer 1**, not layer 2: `m` (G3-mix) already shows `mix` on layer 2, and two keys writing one
  layer would undo each other. Layer 1 at order 3 sits above `mix`, so `i` composes with `l`, `s`
  and `m` as they compose with each other. The operations are appended to whatever `/chain` the other
  keys have built.
- Tests: `test_isf` 1-3 and `test_gl_ops` 1-13 as specified, plus 14 (above) and 13b (below).
- **The manual check** was done 2026-11-28 with `feedback-test.lua`'s `i`: live edits of
  `rgb_split.fs` work. Found during it: a failed compile printed the whole assembled source (the
  prelude included) after the GL log, and every compile, at boot and on each reload, printed a line
  per cached uniform (a leftover debug print in `cvglShader::cacheUniforms`). Fixed the same day:
  `cvglShader` no longer prints a failure, it keeps the GL log (`log()`, each line headed by its
  stage), and whoever knows the files prints it indented under the line naming them (the scene's
  four compile sites; `loadShaderFiles` for the legacy apps); the uniform print is deleted. Test 13b
  checks the log follows the file's line with neither the source nor the uniform lines.

## G5 (in discussion, 2026-12-10)

Name provisional. Persistent buffers for user operations: G4 item 8, deferred there as "its own
discussion, after G4". The case that raised it: motion trails drawn apart from the loop's datamosh,
a second accumulating stage with its own decay, without moving the shape into the one `feedback`.

Considered and set aside for this: several built-in `feedback` loops fixed at boot (one struct per
loop and `/gl/<name>/...` parameters; needs a way to name the loops, which the plan gives only to W),
and W itself (instances made at runtime, so a parameter registry that grows; still wanted, later).
Persistent buffers fit what exists: operations are loaded at boot, take their parameters from the
header, and the registry stays fixed.

Every image an operation can name is an input, so one trails file serves any graphical object: a
drawable reaches it by drawing into a target listed in `/chain` (`/<prefix>/to` takes a list, so it
can also draw where it did), and `camera`, a CV tex, another operation or `feedback` can be read
directly. Everything drawn into one target shares one loop and one decay. Separate trails per object
are one loop each, and one file is one operation (several instances of a file are W), so until W a
copy of the file under another name is a second loop.

Order: the `Scene` split (`docs/scene-split-plan.md`) lands first, so this lands in the
user-operation code's own file.

### Open questions (recommendation first)

Agreed in chat 2026-12-10: items 1-5 as recommended.

1. **How a file asks for state.** One header key, `"PERSISTENT": true`, and one pass: the
   operation's output becomes a pair swapped each frame, and the prelude gives the shader a name for
   last frame's output, read like any image (`IMG_THIS_PIXEL(<name>)`). The name is chosen in the
   spec. Since G4's ISF-shaped files are not ISF files (Decided against (G4), ISF compatibility),
   ISF's `PASSES`/`TARGET` spelling is not needed.
2. **Precision.** The pair is RGBA32F, after G3 item 8 ("only the accumulating loop pair needs
   32F"); other operations' outputs stay RGBA16F. About 66 MB for the pair at 1920x1080.
3. **Lifecycle**, the loop's: the pair is made empty when the operation is listed in `/chain` and
   freed when it is not, so listing it again clears it; it runs every frame while listed, read or
   not (G3 item 6's rule for a stage with state). The screen's size is set once, at init, so there is
   no resize case.
4. **Saving the file while it runs.** A save that leaves `PERSISTENT` as it was keeps the pair, so
   the shader can be edited while the trails go on. Adding or removing `PERSISTENT` is a header
   change: "restart to apply", as for changed inputs (G4 item 9).
5. **Clearing on demand.** The engine gives each operation with state a `/gl/<op>/clear` that zeroes
   its pair (the shader never sees it), and the built-in loop gets `/gl/feedback/clear`. A file with
   an input named `clear` is refused.

### Decided against (G5)

- ISF `PASSES` with `TARGET`/`PERSISTENT` per pass: pays off only with ISF import, which is not a
  requirement, and can be added then. (item 1)
- An image input naming the operation itself to mean last frame: refused today as not made yet, and
  easy to wire wrong; a fixed prelude name cannot be. (item 1)
- RGBA16F for the pair: the accumulating case G3 item 8 gave 32F. (item 2)
- Clearing the pair on every save. (item 4)
- An `event` input type (trimmed in G4) so the shader decides what clearing means; and clearing only
  by rewriting `/chain`, which works but is clumsy from a cue. (item 5)

## G5 spec

Status: **built 2026-12-10**; see G5 as built, at the end of this spec. Checked by hand
2026-12-11: `feedback-test.lua`'s `trails` state, its `c` key, and saving `trails.fs` while it runs.

Written 2026-12-10 from items 1-5 above. Points A-C ("Raised while writing") were agreed in chat the
same day. Code names are the current ones
(`src/gl/scene/`).

### What it does

A `.fs` file whose header says `"PERSISTENT": true` can read its own output from the frame before:

```glsl
/*{
  "DESCRIPTION": "Trails: what was drawn fades over decay seconds.",
  "PERSISTENT": true,
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "decay", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 60.0,
      "LABEL": "Seconds for the trails to fall to -60 dB (0 = no trails)" }
  ]
}*/
#version 330 core
out vec4 FragColor;
void main()
{
  vec4 c = IMG_THIS_PIXEL(inputImage);
  float k = decay > 0.0 ? pow(0.001, TIMEDELTA / decay) : 0.0;
  FragColor = c + IMG_THIS_PIXEL(LASTFRAME) * k * (1.0 - c.a);
}
```

That file is `shader-lib/trails.fs` (C): the built-in loop's fade, without its masks, gains and
displacement.

### The file's format (added to the G4 spec's)

- `PERSISTENT`: a JSON boolean, optional; absent is `false`. Any other JSON type refuses the file.
- `LASTFRAME` (A) is an image name that exists only in a `PERSISTENT` file, read through the same
  `IMG_*` functions as an image input. It is premultiplied, like everything an operation reads. In
  any other file it is an undeclared name, so using it there does not compile.
- Reading `LASTFRAME` past the screen's edges gives transparent (B). An image input from a target
  gives its edge colour there (G2-tex as built).
- It is empty (transparent) on the first frame after the operation is listed, and after a clear.
- An input may not be named `LASTFRAME` (a name the prelude defines) or `clear` (the operation's own
  address), in any file.
- Every pixel is still written every frame: a `discard` leaves what was there two frames ago.
- A value written is read back every frame after, so an infinity or NaN stays until a clear.

### What runs, and for how long

- A `PERSISTENT` operation that has compiled runs every frame while listed in `/chain`, read or not,
  as `feedback` does. So what it reads is made too: its image inputs' targets, cameras and CV texes
  count as in use.
- Its pair of `GL_RGBA32F` targets, at the screen's size, is made on its first run and freed at the
  first render that does not list it. So unlisting and relisting it between two renders (both in one
  cue bundle, say) clears nothing; `/clear` is for that. The loop already works this way.
- Saving the file: `PERSISTENT` unchanged keeps the pair, whatever else changed in the code. Adding
  or removing it keeps the old program and prints `<name>: PERSISTENT changed: restart to apply`.
  The prelude recompiling keeps the pair.
- `/gl/<op>/clear` and `/gl/feedback/clear` are triggers (no argument, or a number above 0; a 0 does
  nothing), write-only like `/cv/track/reset`, so not in the panel. The operation's next run reads
  an empty last frame and draws as usual, so that frame shows the new content alone. One sent while
  it is not listed has no effect, since listing it starts empty.

### Code

`IsfOperation.hpp`, `IsfDesc`: `bool persistent = false;`. Read by `load`, `reload`, `parameters`,
`plan`, `run` (the last four through `Operation::persistent()`) and `assembleSource`.

`IsfOperation.cpp`:
- `validName`: `LASTFRAME` joins the reserved set; `clear` is refused with
  `"is the operation's own address"`.
- `parseIsf`: the `PERSISTENT` key; `"PERSISTENT must be a boolean"`.
- `assembleSource`: `#define LASTFRAME 8` ahead of the inputs' lines, when `desc.persistent`.

`isf_prelude.glsl`: the ninth sampler, always declared, so that one prelude serves every file.

```glsl
uniform sampler2D _isf_last; // a PERSISTENT operation's own output, the frame before
// in _isf_pixel:
  if (i == 8) // LASTFRAME
    return _isf_place(_isf_last, 3, mat3(1.0), vec4(0.0, 0.0, 1.0, 1.0), 1, uv);
```

`UserOperations::Operation`:

```cpp
    // What it drew, at the screen's size: RGBA16F, or RGBA32F when persistent.
    std::unique_ptr<Framebuffer> target;
    // Persistent only: what it drew the frame before. run swaps the two.
    std::unique_ptr<Framebuffer> last;
    bool made = false; // target was written this frame
    // Persistent only, made by load: /clear was sent (any thread); the next run empties the pair.
    std::unique_ptr<std::atomic<bool>> clear_pending;

    bool persistent() const { return desc && desc->persistent; }
```

A pointer, because an `Operation` is moved into the list and an atomic cannot be.

`UserOperations.cpp`:
- `load`: after the values, `if (desc.persistent) op.clear_pending = ...(false)`.
- `reload`: after the inputs' comparison, before anything compiles:
  `if (desc.persistent != op.persistent())` prints the restart line and returns. An operation whose
  header failed at boot counts as not persistent, so one that turns up `PERSISTENT` needs a restart
  (its `/clear` is not registered). So a running operation that is persistent always has its flag.
- `parameters`: for a persistent operation, before its inputs, `param::Trigger` at
  `/gl/<op>/clear`, storing true in the flag.
- `freeUnlisted`: frees `last` with `target`.
- `run`:

```cpp
  const bool persistent = op.persistent();
  if (!op.target)
  {
    op.target = std::make_unique<Framebuffer>(w, h, persistent ? GL_RGBA32F : GL_RGBA16F);
    if (persistent)
    {
      op.last = std::make_unique<Framebuffer>(w, h, GL_RGBA32F);
      *op.clear_pending = true; // a new pair holds whatever the memory held
    }
  }
  if (persistent)
  {
    if (op.clear_pending->exchange(false))
    {
      op.target->clear();
      op.last->clear();
    }
    std::swap(op.target, op.last);
  }
  // ... as now, and after the image units:
  shader.setInt("_isf_last", kImages);
  glActiveTexture(GL_TEXTURE0 + kImages);
  glBindTexture(GL_TEXTURE_2D, persistent ? op.last->getTexID() : info.no_color);
```

`Scene::plan`: the pass that finds `feedback` also sets `runs` for a `User` entry whose operation is
`persistent() && compiled()`. One that has not compiled keeps G4's rule (warned about only when
something reads it).

`Scene`: `std::atomic<bool> m_loop_clear{false}`, set by `/gl/feedback/clear` (registered after the
loop's other parameters). `runLoopPass`, after making the pair if it has to: if
`m_loop_clear.exchange(false)`, clears both buffers.

Nothing else changes: `outputTexture` returns `target`, which is this frame's output in both cases,
so `resolveTex`, `getTexture`, `texChoices` and `texLookup` are untouched. An operation naming itself
as an image input stays refused.

### Tests

`test_isf`:
- 2a gains: `"PERSISTENT": 1`, an input named `clear`, an input named `LASTFRAME`.
- 2d. `"PERSISTENT": true` parses as persistent; `false` and absent do not.
- 3c. The assembled source has `#define LASTFRAME 8` when persistent, and not otherwise.

`test_gl_ops`, with a fixture `fixtures/shaders/accumulate.fs` (`PERSISTENT`; adds its float
`amount`, default 0.25, to every channel of `LASTFRAME` read at `+ shift`):
- 15. Listed and read by nothing: three renders give 0.75. Unlisted for a render, then listed: 0.25.
- 15b. `trails` listed, reading a target, read by nothing: the target is made and `trails` shows it.
- 16. `accumulate`'s texture is `GL_RGBA32F`, `copy`'s `GL_RGBA16F`.
- 17. `/gl/accumulate/clear`: 0 does nothing; 1, and no argument, start again at 0.25; one sent while
  unlisted leaves the next two renders at 0.25 and 0.5.
- 18. `shift` 0.5, two renders: 0.5 on the left, 0.25 on the right (read past the edge).
- 19. `trails` equals the loop: one target into both, one frame drawn, then five with nothing, at
  decay 0.5 s: equal, at 0.316.
- 20. Then `/gl/feedback/clear`: the loop is empty, `trails` is not.
- 12g-i. Reload: new code keeps the pair; `PERSISTENT` removed, and added, print the restart line and
  keep the old program.

Manual check, `feedback-test.lua` (C): `i` gains a fourth state, `trails`: the mouse trail also goes
into a target `strokes`, `/gl/chain` gains `strokes trails`, and layer 1 shows `trails` at 4 s, over
the held loop. A new key `c` sends `/gl/trails/clear` and `/gl/feedback/clear`.

### Not in G5

Several instances of one file (W); ISF's `PASSES`; a size other than the screen's; reading another
operation's last frame, or one listed later (still refused: earlier-only).

### Docs on landing

`CHANGELOG.md`; `ARCHITECTURE.md` §2 (user operations, reload on save, `render`, `getParameters`);
this plan's status and "G5 as built".

### Raised while writing (agreed 2026-12-10, as recommended)

- **A. The name is `LASTFRAME`**, upper case like `TIME` and `FRAMEINDEX`, the other names the
  engine supplies. Alternatives: `LASTOUTPUT`, which says whose frame it is; `lastFrame`, cased as
  `inputImage` is.
- **B. Past the edges, `LASTFRAME` is transparent**, as the loop's displaced read is. Alternative:
  the edge colour, as image inputs give, which needs no rule of its own; but an operation that
  moves its trails would draw streaks in from any edge they touch.
- **C. `shader-lib/trails.fs` ships with it**, and `feedback-test.lua` gets the `i` state and the
  `c` key. Alternative: the test fixture only, and you write the first real one.

### Audit (2026-12-10, before building)

Against the checklist (readers of every field, meaning to a fresh reader, triggers against what
changes the data, lifecycle, user-chosen names):
- A fresh pair was cleared at creation and the flag tested separately; a clear sent while unlisted
  would have survived to the second frame. Now one path: making the pair sets the flag, and the same
  run uses it.
- A `PERSISTENT` operation that failed to compile would have run every frame only to warn. It runs
  only when compiled.
- "Listing it again clears it" (item 3) holds only across a render; stated above.

### G5 as built

Built to the spec, 2026-12-10, with no departures. What the spec left open:
- **Test 20's number**: after the sixth frame without input, `trails` reads 0.251 (0.001^(6/30)).
- **The `c` key** sends each clear with the argument 1.
- **`feedback-test.lua`'s `trails` state** departs from the manual check, at the first look at it: the
  mouse trail goes into `strokes` only (plus `m`'s target when `m` needs it), and the loop is
  cleared on entry. Going into the loop too, it was held there and never faded, under the trails
  that do.
- **`feedback-test.lua`'s `m`**: the mode and target called `wipe` above are now `reveal`.

## C2 spec

Status: **built 2026-12-11**; see C2 as built, below the spec.

The scope, and the changes to SEEDS's and Canny's stats, were agreed in chat 2026-12-11. How the
code is split was decided in writing this. Code names are the current ones (`src/cv/`).

### What it does

Today each of the eight processors (`ICVProcessor`) makes an image, finds contours in it, measures
them and keeps the tracking history. After C2 a processor only makes images: the one contours are
found in, and the named images (layers) their pixel stats are measured over. A `ContourSet`, owned
by `CVPipeline`, finds, measures and tracks the contours.

Nothing changes in Lua, OSC, the panel or the picture, except:
- **SEEDS's stats** are measured over each contour's pixels, like every other processor's. They were
  the merged superpixel's own, accumulated while segmenting. The layers keep their names and order;
  the numbers shift a little (the one-pixel boundary no longer counts, and `edge_strength` and
  `intensity` come from gray, not from Lab's L).
- **Canny's stats**: the layers are `b g r edge_strength intensity edge`. They were `r g b edge`,
  with red and blue swapped (frames are BGR), and `focus` always 0 for want of the two focus layers.

### Code

`AnalysisData.hpp`, beside `CvTexMap`:

```cpp
// One image per-contour pixel stats are measured over, under the name Lua and OSC read it by. A CV
// processor makes it and ContourSet::measureStats reads it.
struct StatLayer
{
  std::string name;
  cv::UMat image; // one channel, 8U, 8S or 32F, the size of the image the contours are found in
  cv::UMat mask;  // 8U, the same size: only pixels where it is not 0 count; empty = all count
};
```

`AnalysisData::halfW` and `halfH` start at 0 (they are unset today until contours are found).

**`ICVProcessor`** keeps `process`, `run`, `publish`, `texNames`, `reset`, `getName`, and:

```cpp
  // The three channels of `bgr` in color_mode's space (0 = BGR, 1 = HLS, 2 = Lab), then the focus
  // layers of its gray. Empty when `bgr` is. Converts, so it belongs in AnalysisInput::layers.
  static std::vector<StatLayer> colorLayers(const cv::UMat &bgr, int color_mode); // public

protected:
  struct AnalysisInput
  {
    cv::UMat threshold; // contours are found in this; empty = nothing to do
    // Makes the layers the contours' pixel stats are measured over, on the analysis thread; empty =
    // no stats.
    std::function<std::vector<StatLayer>()> layers;
  };
  virtual AnalysisInput analysisInput() = 0;
  // Appends the two layers focus(i) is computed from ...
  static void appendFocusLayers(const cv::UMat &gray, std::vector<StatLayer> &layers);
```

It loses `analyzeContours`, `measureStats`, `measureShapes`, `track`, `resetTracking`,
`setTrackRadius`, `setThreadPools`, `computeFeatureLayers` and `colorStats` (both now
`colorLayers`), and every tracking member.

`colorLayers` replaces a function that returned a function, so a processor's side is:

```cpp
    return {std::move(m_threshold_output),
            [src = std::move(m_src_color_sized), mode = m_color_mode.load()]
            { return colorLayers(src, mode); }};
```

- Basic, Difference, GraphSeg, TextureEnergy and now SEEDS: the above.
- Canny: `colorLayers(src, 0)`, then `{"edge", edge, {}}` when both are there.
- DenseFlow: `computeFlowLayers(flow)`, which returns `std::vector<StatLayer>` instead of filling two
  vectors, each with `mask = moving`; then `appendFocusLayers(gray, layers)`, unmasked.
- TextureSynthesis: `{"synthesis_thresh", threshold, {}}`.
- SEEDS loses `SpStats`, `kStatChannels`, the `m_cached_*` stats, labels, parents and names, and the
  passes in `process` that fill them. The segmentation itself is untouched.

**`src/cv/ContourSet.{hpp,cpp}`**, new:

```cpp
// The contours of one image: finds them, measures them, and tracks them from frame to frame.
// CVPipeline has one, for the active processor.
//
// Threads: analyzeContours and measureStats run on several analysis threads at once, a frame each.
// measureShapes and track run one frame at a time, in frame order (CVPipeline's NewestGate).
class ContourSet : public IControllable
{
public:
  explicit ContourSet(ThreadPool &contour_pool);

  AnalysisData analyzeContours(const cv::UMat &threshold) const;
  static void measureStats(AnalysisData &data, const std::vector<StatLayer> &layers);
  void measureShapes(AnalysisData &data);
  void track(AnalysisData &data);

  // /cv/track_radius, /cv/min_size, /cv/max_size, /cv/parents_only
  std::vector<Parameter> getParameters() override;
```

- The four bodies move as they are, apart from what follows.
- `analyzeContours` reads its own `m_min_size`, `m_max_size` and `m_parents_only` (atomics, moved
  from `CVPipeline`). They were read on the camera thread when the frame was accepted; now on the
  analysis thread a moment later.
- `measureStats`: each layer has its own mask. An empty list does nothing. A layer, or its mask,
  that breaks `StatLayer`'s rules prints an error naming the layer, and the frame has no pixel stats
  (a smaller layer is read out of bounds today). The size to match is the contours' image's, from
  `halfW`/`halfH`. As today, `layer_names` is set before anything else, and a frame with no contours
  stops there.
- `measureShapes` always has its pool: the `if (m_contour_pool)` goes.
- `track` reads and writes the history directly: only one thread at a time touches it, so
  `m_track_lock` and the working copies go. It also starts afresh by itself: the history
  (`m_prev_data`) carries its own frame's `n_tracking_restarts`, so a frame with another value
  empties it first. Nothing calls `resetTracking` any more, and `m_n_tracking_restarts_applied` goes.
- One history for eight processors loses nothing: a processor change already empties it.

**`CVPipeline`**:
- `ThreadPool m_contour_thread_pool{8};` then `ContourSet m_contours{m_contour_thread_pool};`, and
  `m_thread_pool` becomes the last member, so that everything its threads use outlives them.
- `analyzeFrame`'s task: `data = m_contours.analyzeContours(input.threshold)`, then
  `if (input.layers) ContourSet::measureStats(data, input.layers())`, `stampResult`, `processResult`.
  Passthrough's input is empty, so its result is, with no case of its own.
- The gate holds `AnalysisData` (`TrackingItem` goes, and `proc` from `processResult`). `runTracking`
  is `measureShapes`, `track`, then the mapping callback. A passthrough frame goes through it too:
  no contours, and its restart count differs from the last processor's, so it leaves an empty
  history, which the next processor's first frame would have emptied anyway.
- `getParameters`: `m_contours.getParameters()`, then `/cv/track/reset`: same order as today.
- `shutdownWorkers` is `m_thread_pool.reset()`: the analysis threads finish and join, and the contour
  pool, idle by then, goes with the `CVPipeline`. Today it first nulls the pool pointer those threads
  may be reading, which can crash as the app quits (read in the code, not seen).
- The unused `m_color_mode` goes.

### Tests (`cvgl_tests`)

The check that nothing else changed is the CV tests as they are: `test_cv_tracking_restarts`,
`test_cv_frame_stamps` and `test_cv_textures` untouched, and `test_cv_focus`,
`test_cv_masked_stats`, `test_cv_tracker_recycled_id` and `test_cv_flow_layers` with the same
assertions on the new calls (`FocusTestProcessor` goes). New:

- `test_cv_masked_stats` 6: two layers with different masks, each averaged over its own. 7: a layer
  at half size, then a mask at half size: no stats and no crash.
- `test_cv_tracker_recycled_id` 8: one blob in three frames stamped 1, 1, 2: note-on, sustain,
  note-on again with no note-off and no sustain.
- `test_cv_stats_layers`, through `CVPipeline::processFrame`:
  1. Canny, a red rectangle on black: the six names in order; mean `r` high and `b` near 0;
     `focus` above 0.
  2. SEEDS, a half dark and a half light frame: the five names; a contour whose mean `intensity` is
     the dark half's, and one whose is the light half's.
- `test_cv_shutdown`: frames of about 100 contours each, `shutdownWorkers()` while some are still in
  analysis; every result that reaches the mapping callback has all its contours measured. Today the
  ones still waiting come back unmeasured, or it crashes.

### Not in C2

Several processors per frame, several contour sets, mask algebra, addresses per processor (all C3).
Layers of different sizes: C3 makes them possible (TextureSynthesis's images are the model's size),
so C3 decides whether to resample.

### Docs on landing

`CHANGELOG.md` (Canny's and SEEDS's stats; the split); `ARCHITECTURE.md` §3a (the diagram,
`analysisInput`, the tracking restart count) and §3c; `CLAUDE.md` (the CV processors paragraph);
`cvgl_annotations.lua` (`layer_stat_mean`: Canny's layers); this plan's status and "C2 as built".

### Decided against (C2)

In chat, 2026-12-11:
- The split and C3's first pairing as one step, and designing all of C3 first: a step that changes
  nothing is checked by the tests there are.
- A processor handing over ready-made stats (what SEEDS does): a second path, which C3 could not
  measure over another processor's contours.

In writing (not discussed):
- `CVPipeline` telling the contour set to reset, with a count of its own to compare: the history
  already carries the count it belongs to, and in C3 each set would need its own.

### Audit (2026-12-11, before building)

Against the checklist:
- Readers: `StatLayer::name` (`layer_name`, `/pix/<name>/...`), `image` and `mask` (`measureStats`;
  only DenseFlow sets a mask, and C3 needs it per layer). `AnalysisInput`'s two, `analyzeFrame`.
- A new `ContourSet`'s history has restart count 0 and counts start at 1, so its first frame empties
  an empty history.
- Frames skipped by the gate do not matter to the reset: it compares with the last frame tracked,
  not with a change seen.
- After `shutdownWorkers` nothing calls the set: `analyzeFrame` returns without a pool. A parameter
  set after it writes to a live atomic.
- The size check must come after "no contours": DenseFlow's first frame after a size change can
  carry the flow of an earlier, unanalysed frame, at the old size. It has no contours.

### C2 as built

As the spec. `cvgl_tests` passes; a quick test in the app looked right (2026-12-11).

- **The new tests on the code before C2** (its tree plus the two tests): `test_cv_stats_layers`
  fails on Canny (the layers are `r g b edge`, `focus` 0) and on SEEDS (its `intensity` was Lab L:
  41 and 206). `test_cv_shutdown` fails, with 100 to 400 contours unmeasured per trial; no crash
  was seen.
- **`test_cv_stats_layers` 2's fixture** is a dark 120x120 corner, not a half dark and half light
  frame.
- **Found and fixed: a contour inside another had no pixel stats** (all 0, so `focus` too).
  `findContours` lists the inner one first, and `measureStats` filled each contour into one label map
  in list order, so the outer one's fill covered it. Old for seven processors (since `8100380`,
  2026-02-22), new for SEEDS, whose spec above says only that its numbers shift a little. Each
  contour now has a mask of its own (chat, 2026-12-11), as before that commit, so a contour's
  numbers do not depend on what else is found. Decided against: one label map filled largest first,
  where a ring's numbers jump as a shape inside it comes and goes.

## C3 spec, addresses

Status: agreed in chat and **built 2026-12-11**. The first part of C3.

**`/cv/<processor>/<setting>`**, `<processor>` being the name `/cv/use/preprocess` takes. A message
sets that processor whether or not it is running. With several running, one `/cv/thresh` would set
them all, though Basic's is a brightness (0 to 255) and DenseFlow's a speed (0 to 50); the panel
would draw two sliders under one address, and the settings dump would keep one of the two values.

- The word that stood for the processor goes: `/cv/flow/preset` is `/cv/denseflow/preset`,
  `/cv/texture/sigma` `/cv/textureenergy/sigma`, `/cv/seg/*` `/cv/graphseg/*`, `/cv/model/*`
  `/cv/texturesynthesis/*`. Canny's four `/cv/canny/*` and SEEDS's six `/cv/seeds/*` stay.
- **`/cv/color_mode` stays one address**, the pipeline's, so it is one value. Five processors
  declared it, but it only picks the color space of the contours' pixel stats.
- Stay: `/cv/use/preprocess`, `/cv/resize`, and the contours' `/cv/min_size`, `/cv/max_size`,
  `/cv/parents_only`, `/cv/track_radius`, `/cv/track/reset`, which several contour sets may move.

Lost: setting the active processor's threshold without naming it, and a value carried over when the
processor changes. A cue that switches processors builds the address from the name in Lua.

Decided against (chat, 2026-12-11):
- **Numbered slots** (`/cv/1/thresh`, as `/gl/layer/1`): two Basics at once, but addresses are fixed
  at boot, so each slot needs every processor's settings, and what `/cv/1/thresh` means depends on
  what is in slot 1. A second Basic can come later as `/cv/basic2/...`.
- **The shared address kept beside the separate ones**: two ways to set one value.

## C3 spec, several processors

Status: agreed in chat and **built 2026-12-11**; see "as built" at the end. The second part of C3:
Basic's contours with DenseFlow's flow stats, and any other pairing.

### What it does

**`/cv/process` lists the CV processors to run**, separated by spaces. It replaces
`/cv/use/preprocess` (no shim), and its old values mean what they did:

```lua
["/cv/process"] = "basic denseflow"
```

- **The first one finds the contours**; only its image is searched. Every one's layers are measured
  over those contours, so each blob has Basic's color and focus and DenseFlow's flow.
- **The two connect by pixel position.** All see the same resized camera frame, so a filled contour
  from one covers the same pixels in the other's layers. Contour `i` in Lua has both; nothing is
  matched.
- **Layers** come in list order. Of two with one name (`edge_strength`, `intensity`), the first is
  kept. They are the same picture, except GraphSeg's, whose colors and focus are of its own
  smoothed image.
- **Flow is averaged over the contour's moving pixels** (those above `/cv/denseflow/thresh`), as for
  DenseFlow's own contours. A blob with none reads 0.
- **`moving`**, a new DenseFlow layer: its mean is the share of the contour's pixels that move (0 to
  1). A few stray pixels in a still blob read as motion, because only they are averaged; `moving`
  tells them from a real one, and a waving arm from a whole body.
- **Lua reads a layer by name**: `analysis:layer_stat_mean("flow_x", i)`, 0 when no such layer was
  measured. An index still works.
- **`"none"`** or an empty list runs nothing (passthrough). A name listed twice runs once.
- **A list that cannot run is refused whole**, with a red line in the console, and the running
  processors stay: an unknown name, `none` with others, or `texturesynthesis` with others (its image
  is the model's size, so its layers fit no other's contours).
- **The panel's dropdown stays**: it shows the list, and choosing from it sets one processor. The
  panel and the settings dump show the settings of every running processor.
- **Textures** (`cv_mask`, `cv_display`) are the first processor's.
- **Canny's color layers follow `/cv/color_mode`**, like the other processors'. They were always
  BGR, and the blue `b` and Lab's `b` share a name.

Changing the first processor counts as a processor change and restarts tracking, as now. Changing
only the others does neither: the contours are the same ones. Frames already in analysis arrive
without the new layers, so for a frame or two a cue reads 0 by name.

### Code: `CVPipeline`

`m_active_processor`, `m_use_preprocess`, `m_last_proc`, `getActiveProcessor` and `selectProcessor`
go. In their place:

```cpp
// public
// True while /cv/process lists this processor.
bool isRunning(const ICVProcessor *proc) const;
// The running processors' names, as /cv/process takes them ("basic denseflow", "none").
std::string processNames() const;

// protected
// The processors that run on each frame, in order; the first finds the contours. Empty =
// passthrough. Guarded by m_select_lock (now mutable).
std::vector<ICVProcessor *> m_running;
void setProcess(const std::string &names);                 // /cv/process: parses, then:
void selectProcessors(std::vector<ICVProcessor *> running);
// Every processor's layers, in list order; of two with one name, the first.
static std::vector<StatLayer> statLayers(const std::vector<ICVProcessor::AnalysisInput> &inputs,
                                         int color_mode);

// private
std::vector<ICVProcessor *> m_last_running;                // only under m_process_lock
```

The constructor sets `m_running` to Basic. `preprocess` and `analyzeFrame` take
`const std::vector<ICVProcessor *> &running` where they took `proc`; `processFrame` copies
`m_running` under `m_select_lock`, with the two counts, as it reads `proc` now.

```cpp
// A cue's init output is applied twice, and a cue may send the same list again: neither is a
// change.
void CVPipeline::selectProcessors(std::vector<ICVProcessor *> running)
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  ICVProcessor *before = m_running.empty() ? nullptr : m_running.front();
  ICVProcessor *after = running.empty() ? nullptr : running.front();
  m_running = std::move(running);
  if (after != before)
  {
    m_n_processor_changes.fetch_add(1);
    ++m_n_tracking_restarts;
  }
}
```

`preprocess`: every processor in `running` that is not in `m_last_running` is `reset()`, then
`m_last_running = running`. Each runs on the same resized frame, in list order, one after another.
The first gets `in_use` and its textures are returned; the others get an empty set, so they publish
nothing.

`analyzeFrame`, after the queue check:

```cpp
std::vector<ICVProcessor::AnalysisInput> inputs;
for (ICVProcessor *proc : running)
{
  inputs.push_back(proc->analysisInput());
  // The first finds the contours: with no image from it there is no result for this frame, and the
  // others keep their buffers.
  if (inputs.front().threshold.empty())
    return;
}
```

and in the task, `m_contours.analyzeContours(...)` of the first input's threshold (an empty `UMat`
in passthrough), then `ContourSet::measureStats(data, statLayers(inputs, m_color_mode))`.
`m_color_mode` is read once per frame, so every processor's colors are in one space.

`ICVProcessor` gains `virtual bool runsAlone() const { return false; }` (true: `/cv/process` refuses
it beside others), which `ProcessorTextureSynthesis` overrides.

`/cv/process` stays a `param::Choice` in `getStrategyParams` (choices `none` and the keys), its
getter `processNames()`, its setter `setProcess`.

### Code: `ProcessorDenseFlow`

- **No frame to compare with** (the first, or after a size or preset change): also
  `m_flow = cv::UMat::zeros(flow_input.size(), CV_32FC2)` and `m_gray = gray`. Today `m_flow` is left
  empty or, when the last frame was not analyzed, at the old size. Over its own contours neither
  shows, because that frame has none. Over Basic's, an empty flow would leave the layers out, and an
  old size would cost the frame all its stats (`measureStats` refuses the size).
- **`moving`**, after `curl` and before the two focus layers, with no mask: the motion mask as 0 and
  1 (`cv::threshold(moving, share, 0, 1, cv::THRESH_BINARY)`). Added in `analysisInput`, not in
  `computeFlowLayers`, which knows only the flow.
- The `flow.empty()` and `gray.empty()` tests in `analysisInput` go: both are always there now.

### Code: the rest

- `ProcessorCanny::analysisInput`: `colorLayers(color, color_mode)`.
- `CVAnalysis_FFI.cpp`: the three `layer_stat_*` become one function taking `double PixStats::*`,
  and the layer argument is a name or an index. Test `lua_type(L, 2) == LUA_TSTRING`, not
  `lua_isstring`, which is true of numbers.
- `GUI.cpp` (`drawParameterSections`): the "Active Processor" line becomes `Processors: <names>`.
- `LuaCoreProcess::initMainParamHandlers`: `visible` asks `m_cv.isRunning(p)`.
- Comments that say "the active processor" or `/cv/use/preprocess`: `CVPipeline.hpp`,
  `ContourSet.hpp`, `AnalysisData.hpp`, `IControllable.hpp`, `GUI.hpp`, `LuaCoreProcess.cpp`.
- Cues: five in `proj/basic-test/`, and `servers/tests/fixtures/cue_1.lua`. In tzara
  (`bird-in-cage.lua:48`, `keyboard-dev.lua:49`) the user changes it; the sandbox cannot write there.

### Tests (`cvgl_tests`)

The four `"/cv/use/preprocess"` lookups and the namespace test's message become `/cv/process`.
`test_cv_stats_layers` 1 (Canny) sets `/cv/color_mode` 0 for its red and blue, then also checks that
mode 2 names them `l a b`.

New `test_cv_process_list`, next to it. Frames 320x240: a dim textured background (10 to 60) and an
80x80 bright textured square (150 to 240), from a seeded `cv::RNG`, blurred. `/cv/denseflow/thresh`
1, the rest at defaults.

1. **The list.** Set, then get, and the change count: `"basic denseflow"` (count the same, both
   `isRunning`); `" denseflow  basic denseflow "` reads back `"denseflow basic"` (count + 1);
   `"basic nosuch"`, `"none basic"` and `"basic texturesynthesis"` change nothing;
   `"texturesynthesis"` alone is taken; `""` reads back `"none"`.
2. **The first frame** of `"basic denseflow"`: the layers are `l a b edge_strength intensity flow_x
   flow_y magnitude divergence curl moving`, and the square's `flow_x` and `moving` are 0.
3. **The square moved 6 px right**: `flow_x` is 6/320 within 15%, `moving` over 0.9, and the area is
   what `"basic"` alone gives (a second pipeline, same frames).
4. **The same frame again**: `flow_x` and `moving` are 0.
5. **`"denseflow basic"`**: the names start `flow_x`, end `l a b`, and none is there twice.
6. **Textures**: with `mask` in use, `"basic denseflow"` publishes what `"basic"` does.
7. **A size change after an unanalyzed frame** (`processFrame(..., false)`, then `resizeFactor()`
   0.5): the next frame has contours with stats. Fails without the DenseFlow change.
8. **`"none"`**: a result with no layers.

New `test_lua_layer_stats`, with a fixture folder like `frame_stamps`: a hand-built `AnalysisData` (one
contour, layers `a` and `flow_x`) read by name, by index, and by a name that is not there (0), for
mean, var and max.

### To measure, not to test

What a 1080p frame costs `processFrame(..., false)` with `basic`, `denseflow` and both, in scratch
code. They run one after another, so both should cost the sum. The result goes in "as built", and
decides whether running them in parallel is worth a step.

### Not in this step

- Several contour sets: both processors' contours, side by side. A later setting could name which
  of the running processors find contours, the first being the default.
- Mask algebra (contours of motion AND brightness).
- The second processor's textures in GL.
- Processors in parallel.

### Docs on landing

`CHANGELOG.md` (breaking: the address; the list, by name, `moving`, Canny's colors);
`ARCHITECTURE.md` §3a (the diagram, `analysisInput`) and §3d; `CLAUDE.md`'s CV processors paragraph
(one clause); `cvgl_annotations.lua` (`layer_stat_*`: `string|integer`, the layers by processor);
this plan's status and "as built".

### Decided against

In chat, 2026-12-11:
- **A second list, `/cv/use/stats = "denseflow"`**, beside the processor choice. One list says it
  all: what runs is what is measured.
- **`/cv/basic/stats = "denseflow"`**, per processor: set again for each processor a cue switches to.
- **A switch, `/cv/denseflow/stats = true`**: a cue has to turn off what an earlier one left on.
- **The whole blob's average flow**: a waving arm's speed diluted by the still body.
- **Layers by index only**: each cue searches for the number and handles the first frames.
- **Measuring the flow from this frame back to the last**, so it lies where the blob is now. Not
  needed (DIS on moving 80 px squares, 640x480): 5 to 20 px a frame reads within 6% as it is, 60
  within 10%. Past its own width a square reads wrong either way.

In writing (not discussed):
- **Dropping only the unknown name of a list**: `"basc denseflow"` would find contours in the flow.
- **Counting any change of the list as a processor change**: the drawn contours would blink, and
  tracking would restart, over contours that have not changed.

### Audit (2026-12-11, before building)

Against the checklist:
- Readers: `m_running`, `processFrame`, `isRunning` (panel, settings dump) and `processNames` (the
  getter, the panel); `m_last_running`, `preprocess`; `runsAlone`, `setProcess`; `moving`, cues and
  `/pix/moving/*` in the inspector.
- **Found:** DenseFlow's stale flow after a size change (above). C2's audit had passed it because
  that frame has no contours, which holds only for DenseFlow's own.
- **Found:** `m_color_mode` read once per processor could split one frame's colors over two spaces.
- Gathered but not used: a second processor's threshold image (DenseFlow's is its flow's mask), and
  DenseFlow's focus layers when the first has made them (two Sobels, on the analysis thread).
- An index into the layers stays right when a processor is added after the first: the first's layers
  come first.
- Lifecycle: the constructor sets `m_running` before any thread; a `/cv/process` after
  `shutdownWorkers` changes a list nothing reads.
- Lock order: `m_process_lock` then `m_select_lock`, as now. The panel and the getter take only the
  second.

### C3, several processors, as built

As the spec. `cvgl_tests` passes; not yet run in the app.

- **The square moved 6 px** reads a `flow_x` of 0.0168, 10% under the true 0.01875 (allowed 15%),
  and `moving` 1.0.
- **Check 7 without the DenseFlow change** fails as it should: `measureStats` refuses the old size
  and the frame has no stats.
- **What a 1080p frame costs `processFrame`** (M5 Max, median, synthetic frames; one set of runs):

  | | `basic` | `denseflow` | both |
  |---|---|---|---|
  | full size | 1.5 ms | 14.5 ms | 15.7 to 17.5 ms |
  | `/cv/resize` 0.5 | 1.0 ms | 13.0 ms | 13.8 to 15.7 ms |

  Both cost the sum. Running them in parallel would save Basic's share at most, so it is not worth a
  step.
- **Found: DenseFlow's time is its optical flow on the GPU.** `DISOpticalFlow::calc` takes 14 ms on
  `UMat`s through OpenCL, at either size, and 4.6 ms on `Mat`s (2.3 at half size), copies to and
  from the GPU included. At 60 fps a frame has 16.7 ms, so `basic denseflow` at full size drops
  some. Running only that call on the CPU would save about 9 ms. Not done: it is not in this spec.
  **Done after it, 2026-12-11**: on the CPU by default, `/cv/denseflow/gpu` for the GPU (the user's
  choice: other hardware may differ). It saves 8 ms; timings in `CHANGELOG.md`.

## W: the GL patch (agreed 2026-12-11)

Discussed in chat. The GL half of a cue is `/gl/chain` plus a pasted settings snapshot (124 `/gl/`
lines in each of the Tzara project's two GL cues), which is cumbersome. The patch comes first and
alone, before GL work on that piece starts; several of one operation wait (Parked, below). The spec
is the next section.

### Agreed

- A Lua library in `patch.lua`'s form that writes today's `/gl/chain` and settings. It has one of
  each operation, as the engine does.
- **What a patch does not mention is off or at its default**, never what the previous cue left: a
  cue's picture must not depend on the cue before it.
- **The engine does the resetting, not the patch**: when a cue loads, every `/gl/` and `/cv/`
  setting its `init` does not send goes back to its value at startup. So a cue with no patch
  inherits nothing either (nine of the Tzara project's twelve cues set no GL). `/video/` and
  `/anim/` keep theirs: they mostly describe the room. Saving a cue therefore loses what was tuned
  in the panel and not copied into it.
- **A cue with no GL shows the camera image**: every other drawable starts off. (Agreed first as
  black; changed in chat later the same day, see "GL patch as built".)
- **Trails are emptied when a cue is entered**, and kept when it is saved: the loop's, and those of
  operations like `trails`.
- Setting names without slashes, so that no key needs `["a/b"] =`: an address's `/` becomes `_`
  (`pregain/mask` is `pregain_mask`, `hull/filled` is `p.hull_filled`), worked out from the address
  list, so there is no alias table to keep. `p.hull{ filled_color = ... }` is an error naming
  `p.hull_filled`; `/gl/defect/min_depth` is `p.defect{ min_depth = ... }`.

The sketch (the GL part of `bird-in-cage.lua`):

```lua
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

In `update` a cue still sends plain addresses (`/gl/lumakey/tol`).

### Parked: several of one operation

Recommended in chat, not decided:

- `echo=feedback` in `/gl/chain` makes a second loop with its own `/gl/echo/...`; a bare `feedback`
  stays as it is. It appears in the panel and the saved settings, which is how cues are made. The
  address list is fixed at startup and read by several threads without a lock, so it would need one,
  and `/gl/chain` would have to apply before the rest of its bundle (`MapOSC` is unordered).
  Alternatives: numbered slots (`/gl/feedback/2/decay`), fixed in number and all in the panel; one
  message naming the instance (Open decisions 8's proposal), which reaches neither the panel nor the
  saved settings, and of which a bundle holds only one.
- Any input reads any tex. Today the loop's `in` takes only a target, and its masks and
  `mask_combine`'s only a built-in mask, so a user operation or `mix` cannot feed a loop.
- An instance taken off the chain keeps its settings until the app quits. Alternative: it starts
  from the defaults each time.
- No pool of targets is needed (Open decisions 8): a target is made when `/gl/chain` lists it and
  freed when it does not, and the screen's size is fixed.

### Decided against

- Leaving what a patch does not mention as the previous cue set it: one cue's `fb = 1` would defeat
  the next one's `decay = 4`. (2026-12-11)
- In chat, 2026-12-11: the patch doing the resetting (every cue without GL would have to send an
  empty patch, and it needed a generated file of defaults); black for a cue with no GL (agreed
  first, then changed); resetting `/gl/` alone; trails kept from cue to cue.

## GL patch spec

Status: **built 2026-12-11**, `cvgl_tests` and `test_gl_patch.lua` pass. By hand: `feedback-test`'s
keys work in the app; trails on a cue change and on a save are not checked.
"Init applied once" agreed in chat and built, 2026-12-11. See "GL patch as built" at the end of this
section.

### What it does

**A cue starts** when its file has loaded and its `init`, if it has one, has run without an error.
At the start:
- Every `/gl/` and `/cv/` setting that the cue does not send in that tick (`init`, then the first
  `update`) goes back to its value at app start.
- If the cue was *entered* (the cue number was chosen), all trails are emptied. If it was loaded
  again (saved, the reload key, SC booted), they are kept.

A cue whose file or `init` fails does not start, and the picture stays as it was: a typo saved
during a rehearsal does not turn the screen black.

Three addresses do it, so that a patch sent in `update`, or anything outside, can use them too:

| Address | What it does |
|---|---|
| `/gl/reset` | every `/gl/` setting the same bundle does not name goes back to its value at app start |
| `/cv/reset` | the same for `/cv/` |
| `/gl/clear` | empties all trails: the loop's and every persistent operation's |

They are actions, listed in `osc_types.lua` but with nothing to show in the panel.

**Order within a bundle** (a `MapOSC` is unordered): resets, then settings, then actions. So a
`clear` empties the trails after the settings it came with are in.

**All drawables but the camera image start off.** Today eight start on (frame, hull, filled hull, minrect, Lua shape and
bezier, defect lines and dots).

### `lua-lib/lib/gl.lua`

`local gl = require("lib.gl")`; `gl.patch()` returns a new, empty patch `p`.

- `p.target(name)`: a target, listed in `/gl/chain` where it was made. `_` then `[a-z0-9_]+`, at
  most 8, as the engine requires.
- `p.<operation>(image, ..., [settings])`: lists it in `/gl/chain` and returns its image. The
  images fill its inputs in order: `lumakey` and `feedback` `in`; `mask_combine` and `mix` `a`, `b`;
  a user operation its image inputs in file order. The first one is required, if it has any.
- `p.motion([settings])`: returns its mask; not in `/gl/chain`.
- `p.<drawable>([settings])`: switches it on (`enable = false` in its settings still wins). Returns
  nothing. `p.layer(n, image, [settings])` is a layer. `p.contour` and `p.hull_filled` take an
  optional image, their `tex`.
- `p.flow{...}`, `p.defect{...}`: settings only. Return nothing.
- An **image** is what a call returned, or a source's name: `"camera"`, `"camera_<n>"`, `"cv_<name>"`.
  It is also what these settings take: `pregain_mask`, `fb_mask`, `amount_mask`, a layer's `mask`.
- `to` on a drawable: a target, `"screen"`, or a list of them.
- `p:settings()`: the table for `output:set`: `/gl/reset`, `/gl/chain`, and what was written.
- `p:print()` (and `tostring(p)`): those lines, sorted, `/gl/chain` first. Returns `p`.

Errors, raised at the line that made them (`patch.lua`'s rule):
- an operation, drawable or setting that does not exist (naming the close one: the hull case, or the
  list of known ones); the same one twice; an image from another patch; a `nil` image;
- an image a setting cannot take: the loop's `in` takes only a target; `pregain_mask` and `fb_mask`
  only `lumakey`, `motion`, `mask_combine` or a `cv_`; `mask_combine`'s only `lumakey`, `motion` or a
  `cv_`; any other setting none. (The engine's rules today; they go when any input reads any image.)
- a drawable drawn into a target that shows an image made after that target (the chain reads
  earlier entries only);
- `p:frame{...}`: a colon for a dot.

**Names** come from the global `gl_settings` (below). For each address after `/gl/`: its owner is the
longest of the operations' names and the drawables' prefixes (the addresses ending in `/enable`,
unless an operation's) that it starts with, else its first segment. The rest is the setting. In both,
`/` becomes `_`. Two that come out the same are an error naming both addresses.

With no `gl_settings` (`lua_cli`, plain `luajit`) every call is accepted, every call returns an
image, and `p:settings()` is empty: `lua_cli` drops `/gl/` output anyway.

### Code: the registry

`ParameterRegistry` moves from `IControllable.hpp` to `src/params/ParameterRegistry.{hpp,cpp}`.

- `addReset(section, prefix)`: adds the action `<prefix>reset` (its setter does nothing: `apply` does
  it, because it needs the rest of the bundle).
- `rememberStartValues()`: the value now of every parameter that has a getter, hidden sections'
  included; and for a list with no getter (`FLOAT_ARRAY`), the empty list. Called once.
- `apply(const MapOSC &)`: what `LuaCoreProcess::setMainParams` does now, in the order above. A reset
  calls the setter of each parameter under its prefix whose address the bundle does not hold and
  whose value differs from its start value (a list with no getter: always). `<prefix>reset` with a
  first value of 0 or less does nothing, like any action.

`param::Raw` gains a type argument. `/gl/lua_shape/points` and `/gl/lua_bezier/points` become
`FLOAT_ARRAY`: an empty list already clears the shape, so a reset does. `/gl/lua_bezier/resolution`
becomes a `param::Int` (1..256), which has a getter.

### Code: the scene

- `Scene::init`: no drawable starts on.
- `/gl/clear`: sets `m_loop_clear`, and `UserOperations::clearTrails()` (new) every persistent
  operation's `clear_pending`.
- `Scene::operationImages()`: each operation with a valid header -> its image inputs, in file order.
- `UserOperations.cpp` `reservedName`: also `reset`, and the patch's own words `target`, `settings`,
  `print`. (`clear`, `layer` and `chain` are refused already, as built-in addresses.)

### Code: the cue runner

- `setGlSettings(addresses, operations)`: makes the Lua global
  `gl_settings = { addresses = { "/gl/lumakey/tol", ... }, operations = { rgb_split = { "inputImage" }, ... } }`,
  under the Lua lock. Read by `lib/gl.lua` only.
- `setCueStartFn(std::function<void(MapOSC &output, bool entered)>)`: called under the Lua lock when a
  cue starts, after its `init`, with the tick's output.
  - `loadCue` keeps whether the file loaded; `callCueInit` returns whether `init` ran without error.
  - `enterCue` sets `m_cueEntered`; a start clears it. A cue entered with an error in it and then
    fixed still counts as entered.
- `reloadIfChanged` and `reenterIfSCBooted` do nothing while the cue number is 0: the default cue now
  starts later (below), and a file written during startup must not load cue 0.

### Code: `lua_core`

- `startDefaultCue` moves to after `initMainParamHandlers`, before `m_udp.start()`. Before this, the
  first cue's `init` could run with no scene and no parameters yet.
- `initMainParamHandlers`: `addReset` for `/gl/` and `/cv/`; at its end `rememberStartValues()`, then
  `setGlSettings` (every `/gl/` address but the actions and `/gl/chain`).
- The cue start function adds `/gl/reset` and `/cv/reset` to the output, and `/gl/clear` if entered.

### Init applied once (question)

Today `init`'s output is applied twice: by the tick that ran it, and again by the camera thread
before the next frame (`m_pendingCVSettings`). The second time would reset again, undoing anything
set in between. It also already lets `init`'s value overwrite one that the first `update` set.
**Proposed:** remove the second one. It only buffered settings sent before the parameters existed,
which the later `startDefaultCue` rules out; with no camera it never ran at all.

- Out: `m_pendingCVSettings`, its lock, `hasPendingCVSettings`, `getPendingCVSettings`,
  `m_initGeneration`, `cueInitGeneration`; `applyCVSettings`, `m_appliedInitGeneration`,
  `m_baselineGeneration`.
- The `-- was` baseline is taken once `sendOSCBundle` has applied a cue's output holding `/cv/reset`,
  which is how a cue's start is recognised there.
- If it stays instead: `applyCVSettings` takes the two resets out of what it applies.

### Cues and tests that count on today's start

- `proj/basic-test/*.lua`, `proj/apo-basic-send/apo-cue.lua`: add what they leave to the default,
  other than `/gl/frame/enable`.
- `proj/sc-dev/feedback-test.lua`: rewritten as a patch, same keys and modes. Each key changes a flag
  and sends a whole new patch; the mouse trail's points stay a plain address; `c` sends `/gl/clear`.

### Tests

`servers/tests/lua/test_gl_patch.lua` (plain `luajit`, its own `gl_settings`):
1. The sketch gives exactly the expected table.
2. Names: `p.layer(2, ..., { mask_invert = ... })`, `p.frame{ drawRange_x = ... }`,
   `p.defect{ min_depth = ... }`; `p.hull{ filled_color = ... }` is refused and names `p.hull_filled`;
   an operation with an input named `enable` is not taken for a drawable; a clash is an error.
3. User operations: images in file order, then settings.
4. Every error above.
5. With no `gl_settings`: the sketch runs, `p:settings()` is empty.

`cvgl_tests`:
6. Registry: a reset restores only unnamed settings under its prefix, hidden sections' too; does not
   set one already at its start value; empties a list with no getter; `0` does nothing. A bundle's
   actions run after its settings.
7. Cue start (fixtures): entered on `/cue`, not entered on a reload; not called for a missing cue or a
   failing `init`; then fixed and reloaded, entered. `gl_settings` is readable from a cue.
8. GL: only the frame starts on; with it off, black. `/gl/clear` empties the loop and `trails`.
9. GL: a fixture cue sends the sketch; every address in its output is registered, and after `apply`
   the scene's values are the patch's.

Manual: `feedback-test`, all its keys; a cue change between two cues using the loop.

### Not in this step

- Editor completion for a patch's settings. `osc_types.lua` could hold it, as the SC boot's
  `synth_types.lua` does for `sc_lib.patch`.
- What "Parked" lists.
- The "Print settings" report still prints addresses.

### Docs on landing

`CHANGELOG.md` (breaking: the start, black, the reset); `ARCHITECTURE.md` (startup order, cue
lifecycle, the parameter registry); `CLAUDE.md` (a summary of `lib.gl` and the reset);
`lua-lib/cvgl_annotations.lua` and `.luarc.json` (`gl_settings`); this section's "As built".

### Decided against (spec, proposed)

- A `/gl/reset` found by its trigger's setter alone: the bundle is unordered, so it would undo
  settings sent with it.
- The address list as a generated file: it needs a place on every project's `package_paths`, and is
  missing on a project's first run.
- Emptying the trails by calling the scene when the cue starts: a frame drawn before the new settings
  are in would leave the old cue's picture in a held loop.
- A cue that fails to start resetting anyway.

### Audit (2026-12-11, before building)

1. **Fields have readers.** `gl_settings.addresses` and `.operations`: `lib/gl.lua`. `entered`: the
   cue start function. A type per address was dropped: nothing would read it.
2. **Fresh readers.** Start values are fixed before any message is applied. `m_cueEntered` is the
   only history flag; it lasts until a start uses it.
3. **Triggers match the change.** Found: a file that fails to load still reaches `callCueInit` with no
   `init`, so "no init" alone would have reset the screen on a syntax error; hence the kept result of
   the load. Found: `init`'s second application (above).
4. **Gathered = used.** Actions are left out of `addresses`, so `p.feedback{ clear = 1 }` is an error.
5. **Lifecycle.** Found: the first cue could start before the parameters exist; hence the move. Found:
   a file written at startup would then load cue 0; hence the guard.
6. **One call site.** `rememberStartValues` is called once by design. "Differs from its start value"
   is not change detection for its own sake: setting `/cv/texturesynthesis/path` or a kernel size
   does work.
7. **Input as identifiers.** Target names as the engine's. Operation names are file names: the patch's
   own words are now reserved.
8. **Comments that claim a property.** "Resets first" holds within one bundle only; two threads'
   bundles may interleave, as today.

Two limits: a getter may be read from a tick's thread while another sets it, as the panel does now;
and a one-frame mix of two cues' settings is possible at a change, as now.

### GL patch as built (2026-12-11)

Built to the spec. What is not obvious from it:
- **`init` is applied once**, as proposed. `sendOSCBundle` runs on several threads and the baseline is
  the main thread's, so an atomic (`m_cueStartApplied`) passes it on. A cue whose `init` fails adds no
  `/cv/reset`, so the last baseline stays. A cue that sends `/cv/reset` itself takes a new one.
- **A failing `init` can still change the picture.** Nothing is reset or cleared, but what it had
  written before the error is sent, as it always was, and `update` runs. If that includes a whole
  patch, the patch's own `/gl/reset` goes with it.
- **The reset makes the two-thread limit count for more.** A tick's output is sent after the Lua lock
  is released (`CHANGELOG.md`, Future improvements 24), so a tick on another thread can be applied
  ahead of the one that started the cue, and the reset then undoes what it set.

- **The camera image starts on.** Built off, as first agreed; in the app nine `sc-dev` cues that send
  no GL then looked broken. The cues are built around the camera, so it is the starting picture. A
  patch that never calls `p.frame` has it behind its layers: `p.frame{ enable = false }` leaves it
  out. Not done: the patch sending that by itself, which would be a second rule.

Tests: `test_parameter_registry`, `test_gl_scene_defaults` (which also moves every setting, resets
and checks: 127 under `/gl/` and all of `/cv/`, except the texture model's path and layer index),
`test_cue_start`, `test_gl_patch_cue`, and `test_gl_patch.lua`. `feedback-test.lua` was run in a stub
through 19530 key sequences with no error.

## C4 (in discussion, 2026-12-11)

Discussed in chat when C3's remaining part came up (several contour sets, mask algebra). Nothing
built, no spec yet. W comes first.

### Why

Not for the current piece: none of its cues needs a second set of contours. A larger research
project is expected to have objects moving in front of screens, and depth cameras used together with
2D cameras. So the aim is parallel analyses, each readable from a cue, and not only a second set of
contours in one image.

### Agreed: several named analyses

An **analysis** is a camera with its own `/cv/process` list, settings, contours and tracking. The
main one keeps today's addresses, and plain `analysis` in a cue still means it, so no existing cue
changes. The spelling below is provisional: W settles how an instance is named and addressed, and
analyses use the same scheme.

```lua
["/cv/process"]       = "basic denseflow"   -- the main analysis, as now
["/cv/depth/process"] = "basic"             -- a second one, named "depth"

local depth = analysis:from("depth")        -- the same methods as analysis
```

- `from`, not `set`: `seq:set{...}` is a setter in this library.
- An analysis that is known but not running has no contours; an unknown name is an error.
- Two analyses may share a camera (bodies, and gestures from motion). A processor in both lists
  runs twice.
- The drawn contours and the `cv_` textures stay the main analysis's.

### Agreed: mask algebra waits

Combining 2D masks does not reliably separate a person from a screen behind them, because the
screen's content can be bright and moving too. A depth mask can. So mask algebra is taken up with a
depth camera, if one is used. Without one, most of it is there already: `"basic denseflow"` gives
bright blobs with their `moving` share, `"denseflow basic"` gives moving blobs with their
brightness. What that misses is two things that touch, which become one blob.

### Open

1. **Ticks.** Proposed, not answered: one `"frame"` tick, from the main analysis. A cue reads the
   newest result of the others, and the engine sees that no note-on or note-off is missed or
   repeated, whatever the rates (for example by comparing ids with the open ones `CueRunner`
   already keeps, `m_openContourIds`). It suits combining cameras; if the main camera stalls, the
   ticks stop. Alternative: a tick per analysis, the cue checking which one it got.
2. **Which depth camera.** Asked, not answered. One with its own color camera can usually deliver
   the two images lined up, pixel for pixel; a separate 2D camera needs a calibration step.
3. **Where an analysis is declared.** The parameter registry is built once at startup, so
   `/cv/<name>/...` needs the names by then (`config.json`), unless W addresses instances
   differently.

### What the code has today (read 2026-12-11)

- Every camera captures on its own thread. `LuaCoreProcess::processFrame` passes on only
  `m_use_camera_id`'s frames, to the one `CVPipeline` (`m_cv`).
- `CVPipeline` holds nearly all that one analysis needs: processors, contours, tracking history, locks and
  frame buffers. One per analysis is the likely shape. In the way:
  - About 60 addresses are written out as `"/cv/..."`, in the processors, `ContourSet` and
    `CVPipeline`.
  - Each `CVPipeline` makes 12 pool threads (4 for frames, 8 for contours).
  - `LuaCoreProcess` has one of each: the results for GL, the inspector bundle, the drawn contours.
    `CueRunner` has one cached analysis, one set of open ids, one tracking restart count.
- Processors run on the camera's capture thread, so two cameras run in parallel as they are, but
  two analyses of one camera run one after another. `basic denseflow` alone takes 10.4 ms of the
  16.7 at 60 fps (1080p, M5 Max).
- Depth does not fit anywhere yet. There is no depth camera class (`CVCamera`, `DeckLinkCamera`,
  `VideoPlayer`), most processors convert from 8-bit BGR, and a published texture must be 8-bit
  with one or three channels.

### Decided against

In chat, 2026-12-11:
- **A comma in `/cv/process`** (`"basic denseflow, denseflow"`), each group a set of contours named
  after its first processor; and **size and tracking settings per processor**
  (`/cv/basic/min_size`). Both name a set after its processor, which fails once two cameras run the
  same one with different settings.
- **Every listed processor finding contours**: tracking is paid for even where only its layers are
  wanted.
- **A second address listing the processors that find contours**: the kind of second list C3
  decided against for stats.
- **Every analysis named in Lua, the main one included**: every cue that reads contours changes,
  for the common case of one.

## To explore later

- **GPU-to-CPU readback: recording, and GL before CV** (raised 2026-11-25, C1 item 7). Nothing reads
  a rendered image back today (only the tests read single pixels). Two uses of one readback:
  - Recording the rendered output to disk (wanted by the user).
  - Feeding GL's processing into CV for segmentation: (a) segmenting GL's own flow field, which is
    already in camera space; or (b) analysing the rendered image, which is screen space and closes
    a loop (CV analysing effects CV drives). The user is not sure which.

  Costs: an asynchronous readback (a pixel-pack buffer) delivers a frame late, a synchronous one
  stalls rendering; encoding off the GL thread (`cv::VideoWriter` or a pipe to `ffmpeg`); a size
  (window framebuffer, 2x on Retina, or fixed). Feeding CV also breaks decision 1's coupling (the
  frame is shown before CV sees it, so contours lag) and adds a second submitter beside the camera
  thread; a CV stage reading a GL tex fits C3's named inputs. Syphon (macOS) shares the texture
  with another app instead, with no readback or encoder here, for recording only.
- **Key erase** (experiment, committed off by default, 2026-11-24: `/feedback/key/erase`). Keyed pixels of the
  feed-in also clear the previous buffer (`prev *= keep * key`). The trigger is the live frame's
  luma, not motion. Seen live: interesting, but not the key ingredient. Because the key is applied
  every frame, its fade band compounds into a fast per-pixel decay, so it reads like a lower
  `scalar` gated by luma. Variants not tried:
  - a hard threshold, so it is a clean hole rather than a decay;
  - the erase as a time in seconds, like `decay` (frame-rate independent; 0 = the hole);
  - motion instead of luma as the trigger, from the flow field `feedback.fs` already samples:
    clear where still, clear where moving, or let fresh image in only where moving (datamosh).
    The general form is a motion mask (`motion`, G2-mask).

  The G2-mask spec takes the hard threshold (`fade` 0; on `fb` any mask 0 clears at once) and the
  motion trigger (`motion`). The time in seconds is the slow erase below.
- **Slow erase** (design B, deferred 2026-11-24). A second fade time for the `fb` mask's 0 areas,
  `/feedback/fb/mask/decay`-like, the per-pixel rate interpolated between the loop's and that one.
  It gives a keyed area that dissolves over seconds instead of vanishing, and masked areas that
  outlast the rest. Not "long trails behind moving things": a mask describes this frame, and the
  place a thing just left is still now. Adding it changes how values between 0 and 1 behave on
  `fb`, so it is a revision of the `fb` mask, not a parameter on top.
- **A presence producer**: a mask from the layer's alpha (where something is drawn), for "erase
  where nothing is drawn", which the no-data rule deliberately keeps out of `lumakey`. G3 item 1's
  example does not provide it (G3 as built, the manual check).
- **Several video sources** (discussed 2026-11-23; the fit per source is output-plan S2, built
  2026-11-28). Every configured camera and video file
  already captures; `processFrame` drops all but `/use/camera`. Needed:
  - a display-only path per source to GL, bypassing CV;
  - one drawable per configured source, registered at init;
  - `/use/camera` meaning only "what CV and flow see";
  - an upload only on a new frame (today every render frame);
  - a fit per source (the letterbox comes from the first camera's aspect).

  With several opaque sources in one loop, each needs its own key or opacity, so a per-source key
  lives on the drawable, as 2021's `luma_alpha_color.fs` did. A mask on the loop's `pregain` (G2-mask)
  is a different job: where the loop accepts anything at all. G3 needs a drawable that can name more
  than one layer, since `/<prefix>/feedback` 2 (both) is already in use.
- **A key on the loop's output**: dark parts of the loop become see-through on screen, so nothing
  in the loop is lost. An alternative to erase; not tried.
- **Texture coordinate options for textured shapes** (raised 2026-11-26 while specifying G3; wanted
  by the user, not staged). Today a fill is placed by its tex's space only (G2-tex): a camera-space
  tex through the mesh's texcoords, which are `(x / w, y / h)` of the analysed frame, so a contour
  shows the picture under it; a screen-space tex by screen position. Wanted: other mappings onto
  the shape itself, for a polygon or a circle (for example, the tex fitted to the shape's bounds,
  or wrapped around a circle). The other use case is projection mapping: a tex placed onto a
  surface in the room, as a polygon in the projector's image whose mapping is set by hand per
  surface (a corner pin, or a perspective-correct warp), not derived from the camera. Not yet
  discussed:
  - which mappings, and whether one is per drawable or per shape. A drawable holds many polygons
    (every contour), each with its own bounds, so a fitted mapping is per-vertex texcoords built
    with the mesh (`cvglStandardObject::update`), not a uniform;
  - a circle object does not exist yet: a filled Lua shape, and textured lines, are still in
    G2-tex's "Not in".
- **User shader operations, ISF** (raised 2026-11-26 from the G3 goals; wanted by the user, not
  staged). A folder of fragment shaders loaded at boot, as `~preloadAllSynthDefs` loads `synths/`:
  one generic operation whose parameters come from each file's header (the file is the def, the
  header its manifest), instead of a `ShaderSpec` class and a rebuild per effect. The header would
  be ISF's (Interactive Shader Format: a JSON comment declaring inputs, passes and persistent
  buffers), for its ecosystem, so effects and tools made elsewhere work here. Read 2026-11-26:
  - the spec is `github.com/mrRay/ISF_Spec`; an ISF with `startImage`, `endImage` and `progress` is
    a transition, by the spec;
  - VDMX (where ISF began) ships over 200 ISF shaders; VIDVOX's ISF Editor is the dev tool;
  - hosts include MadMapper, Millumin, CoGe, Smode, Synesthesia, Videosync, and Apple Motion/Final
    Cut through a plug-in; the gl-transitions library exists converted to ISF;
  - health: VDMX6 (September 2024) still runs ISF v2, which is GLSL, transpiled to Metal at load
    (ISFMSLKit, open source); a next-generation spec allowing Metal shaders is a draft, unfinished.
    Nothing found from 2025. The online gallery (`editor.isf.video`) was not checked: it is a
    single-page app whose unknown paths fall to a bad-URL route, so `editor.isf.video/vidvox.net`
    is a malformed link, not a sign the site is down. What would be used here is the format (GLSL
    plus a JSON header, plain files), not the website.

  Costs and limits:
  - ISF's GLSL dialect (`IMG_NORM_PIXEL`, `isf_FragNormCoord`, `RENDERSIZE`, `TIME`) has to be
    supplied, and translated for this engine's `#version 330 core` (which GLSL version ISF files
    are written in: to check).
  - The registry is built at boot: shaders found then fit; editing one's code can hot-reload; a new
    input needs a restart; several instances of one shader are W.
  - Mapping: ISF image inputs are tex names; float/bool/color/point2D inputs are parameters; ISF
    `PASSES` with persistent buffers are state the operation owns, like the loop's pair.

  A folder of shaders and ISF are separate questions. The folder settles where the code lives
  (GL compiles strings at runtime either way; embedding is packaging). What a `ShaderSpec` adds
  per shader is its manifest: which uniforms are parameters (address, range, default,
  description), which samplers are input texes, how the pass runs. A bare `.fs` has none of it, so
  the file has to declare it. Three ways:
  1. Uniform introspection only (`cvglShader::cacheUniforms` already lists them): names and types,
     no ranges, defaults or meanings (which float is a transition's `progress`).
  2. A header of our own: says exactly what this engine needs (camera or screen space, mask
     coverage, premultiplied output); the smallest loader; no outside shaders.
  3. ISF: someone else's header plus its GLSL dialect. Its inputs do not know spaces or coverage, so
     those are conventions on top.

  **Agreed (2026-11-26):** shaders are read from folders named in config and resolved like
  lua-lib's paths, and each file declares its parameters in a header. Embedding was done because
  the binary kept needing its shader path set right; `ConfigLoader::rebasePath` (project folder,
  repo root, `$ANIMISM_ROOT`, cwd) now solves that for lua-lib. Precedent: Max/Jitter's `.jxs`
  (XML `<param>` tags around the shader). **Also agreed (2026-11-26):** ISF's JSON header is that
  header, shaders are written in `#version 330 core`, and the ISF dialect translation is added only
  when external ISF files are wanted; so no format is invented and the ecosystem stays an option.
  - Read 2026-11-26: config already has `paths.shader_directory` (default `"./shaders/"`), resolved
    by `rebasePath` and passed to `cvglScene::init`, but `createShader` ignores it (embedded). Dead
    config today. Likely shape: a list of folders like `lua.package_paths` (the engine's
    `src/shaders/` through `$ANIMISM_ROOT`, plus a project's own).
  - Built-in operations (`feedback`, `flow`, the masks) keep their C++ specs (`computeK`,
    `screen_to_cam`, the mask phases), but their sources can load from the folder too.
  - Shader code reloads on save through the `efsw` watcher, as cues do; a changed header (a new
    input) needs a restart while the registry is built once.

  Bears on G3 item 6 and the open point under its Proposed model: user operations need an order the
  user gives. G3's `/chain` gives it. Taken up as G4, 2026-11-27: see G4 (in discussion). G4's files are
  ISF-shaped but not ISF files; importing external ISF files stays here (the dialect translation,
  and what G4 trimmed).

## Open decisions

1. **Where the wiring lives.** Proposal above: Lua tables from cue `init`, with a `config.json`
   default.
2. **The Lua analysis API with several contour sets.** Proposed 2026-12-11: see "C4 (in
   discussion)", which replaces the example here. For example, `analysis` becomes the
   bundle, with `analysis:set("motion")` for a named set. Pre-release, so one shape and no shim.
3. ~~Field staleness~~ — decided, see Decided.
4. ~~Stage-2 parameters~~ — decided, see Decided.
5. ~~Composite processor as an intermediate step~~ — straight to C2 (2026-12-11).
6. ~~`matte` renamed~~ — decided `mix(a, b, mask)`, see Decided (2026-11-24).
7. ~~A `motion` producer in G2-mask~~ — decided, in the G2-mask spec.
8. **W: how runtime instances are addressed, and the target pool** (from the SynthDef reading,
   2026-11-24; deferred to W). Proposal: the instance named as an argument through W's GL-thread
   consumer, as `/n_set <id>` names a node, the registry being the defs' manifest; targets pooled
   per field kind, allocated up front and reallocated with the window. Open: the message shape,
   how instances are named (Lua-given names or IDs, as `sc:nextID()` gives nodes), and the pool's
   size.

## Decided against

- Method 2's source becoming CV's DIS field (the old Staging G2 line "after C1 only its source
  changes"): DenseFlow's field is blurred and morphed for segmentation, and exists only while
  DenseFlow is the active processor, so `displace` would stop under any other. CV's field as an
  added source (method 3) is deferred, not rejected. (C1 item 7, 2026-11-25)
- Flow fused into `feedback.fs` with one hardwired source: every other consumer of a flow field
  would need its own copy. (discussed 2026-11-23)
- Staleness at twice a field's own last interval: DIS intervals jitter when frames drop, so the
  field would blink off between late frames. Holding a field forever: a stalled source leaves the
  picture drifting one way. (decision 3, 2026-11-23)
- Keeping `hsflow_scale` on `flow` beside `displace`'s `amt`: the two are exactly redundant once
  fused, and a gain per consumer is already `amt`. Porting every 2021 control for parity:
  `repos_scale`/`repos_bias` are a colour operation, and `flow_mix`'s job is `pregain`'s now.
  (decision 4, 2026-11-23)
- Staleness timeout 0.25 s: under a processor slower than 4 fps the flow would cut out between
  every pair. (2026-11-23)
- One flow formula only: both are wanted; hsflow for the look, normal flow for a field on DIS's
  scale. (2026-11-23)
- Flow reading the `Frame` drawable's texture (GPU downsample through its mipmaps): it is
  uploaded only while `/video/enable` is on, so flow would either stop with it or unfreeze a
  frozen frame by uploading for itself. A second full-size upload for flow costs more than a CPU
  `INTER_AREA` resize to 270 rows and an 8-bit upload of that. (G1 spec, proposed)
- Measuring the camera interval on the GL thread: quantized to render frames. Per-channel flow as
  in 2021: ab.hsflow assumes greyscale, and luma first is one channel instead of four. Flow targets
  in `cvglContext`: they are sized by the camera frame, not the window. Edge-clamped displaced
  reads: they drag the border colour inward. (G1 spec, proposed)
- `radius` in texcoords (the 2021 unit): anisotropic, about 1.8x wider than tall at 16:9. In pixels
  at the flow's resolution: changing that resolution would change the look. (decision 4, 2026-11-23)
- The `fb` mask scaling the loop's decay time per pixel (`k^(1/m)`, proposed in discussion
  2026-11-24): under a hold (`fb` 1) the loop's fade is zero and any multiple of it is zero, so it
  can never erase, and the dev cue runs erase under a hold. The mask needs its own time base. The
  mask applied once per frame (the experiment): the fade depends on the frame rate. The key fused
  into `feedback.fs` (the experiment): every other reader of a mask would need its own copy, as with
  flow above. (2026-11-24)
- The source's frame rate as the mask's clock: the loop and the mask are both remade per render
  frame, and the camera can run slower. The render `dt` is the clock `decay` already uses.
  (2026-11-24)
- Names `in` and `keep` for the inputs, and `scalar` for the `fb` mask: `keep` is not the usual
  name here, and the mask scales the multiplier whether it comes from `fb` or `decay`. (2026-11-24)
- `/mask/lumakey/*`: `/mask/` is the overlay drawable's prefix. An empty layer pixel keyed as luma
  0: erase then cleared the loop wherever nothing was drawn. A one-channel mask with `invert` on the
  input: "no data" (1) would invert to 0 and erase there, so the mask carries its coverage.
  `invert` on the producer: one pass could then serve only one sense. (G2-mask spec, 2026-11-24)
- Two masks on each gain (`/feedback/pregain/mask2` and an op): it would be repeated on every
  consumer to come (`mix`, `displace`), and it stops at two. Running `mask_combine`'s inputs on
  demand, recursively, in any table order: a second ordering model beside W's list, and it needs
  cycle detection where earlier-only makes a cycle unwritable. No data read as 1 before `op` (the
  consumer's rule): under `max` it makes the result 1 everywhere outside the camera image. A `mix`
  on `mask_combine`: each input's own `mix` already fades its key in. Names `combine`, `maskop`,
  `maskCombine`: see the spec's Parameters. (G2-combine spec, 2026-11-24)
