# Compositing framework (fields, layers, operations; analysis stages) — plan

Status: **design draft, in discussion** (2026-11-23). G1 landed 2026-11-23; G2-mask specced
2026-11-24, not built; the rest is design. Replaces stage 2 (flow smear) of
`docs/gl-feedback-plan.md`, which becomes step G1 here.

## Goal

A framework for many pieces, not one effect:
- Optical flow pushing material around: Andrew Benson's `ab.hsflow`/`ab.repos`, datamosh.
- Analysis masks opening views into another layer, and the inverse.
- Several analyses of one frame, merged into one result or side by side.

## Decided (in discussion, 2026-11-23)

- Design the whole framework before building stage 2, so stage 2's interfaces are the framework's.
- All flow sources are wanted: GPU normal flow on camera-frame pairs, on loop layers, and the CPU
  DIS field from `ProcessorDenseFlow`.
- **Staleness (decision 3):** a vector field reads zero once it is older than one fixed timeout,
  **1 s**, whatever its source's rate. Not 0.25 s: the processor runs inside the camera submit lock,
  so the displayed frame updates only as fast as the active processor, and a heavy one can fall
  under 4 fps. A stopped source stops pushing; the image does not
  jump, only further motion stops. `/video/hold` never triggers it, because a held video re-delivers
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
- **The layer-blend operation is `mix(a, b, mask)`**: it is GLSL's `mix`, per pixel, on all four
  premultiplied channels; the operation is the routing (which layers, which mask, where to).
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
- `cvglCV::submitFrame` runs on the camera thread behind a try-lock, so one frame is in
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

### GL: fields, layers, operations

- **Field**: a texture that operations read and nothing draws. Three kinds:
  - *mask*: 1 channel, 0..1;
  - *vector*: 2 channels, a velocity (see Timing);
  - *image*: RGBA.

  A field comes from the camera frame, a CV product, or a GL operation that writes a field.
- **Layer**: a render target that drawables are drawn into, premultiplied RGBA32F like stage 1's.
  A drawable names its layer, which generalizes the `/<prefix>/feedback` on/off flag. `screen` is
  the implicit final destination.
- **Operation**: a fullscreen pass that reads fields and layers and writes a layer or a field.
  The first set:
  - `feedback(layer, pregain, fb, decay)`, each gain with an optional mask (absent = 1): stage 1.
    The loop's buffer pair belongs to the operation, so there can be several loops. The `pregain`
    mask gives a per-pixel feed-in, the `fb` mask a per-pixel `k` (G2-mask spec).
  - `lumakey(layer, target, tol, fade, mix)`: writes a mask, 0 where the layer's luma is near
    `target` (G2-mask spec).
  - `motion(field, tol, fade, mix)`: writes a mask, 0 where the field's speed is below `tol`
    (G2-mask spec).
  - `displace(target, field, amt)`: Benson's repos. The target is resampled at
    `x - amt * v * dt`. Applied to a feedback operation's previous buffer, this gives smear and
    datamosh; it can also be applied to any layer.
  - `flow(a, b, radius, lambda)`: GPU normal flow (`ab.hsflow`) between two images; writes a
    vector field. It runs when its input changes (a new camera frame), not every render frame.
  - `mix(a, b, mask)`: a mask opening a view into another layer. Swapping `a` and `b` gives the
    inverse. GLSL's `mix`, per pixel (named `matte` before the rename).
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
  - vector: 32FC2, pixels between this analyzed frame and the previous one;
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

- CV products are in camera-image space at analysis resolution; layers are in screen space.
- A camera-space field is sampled through the `Frame` quad's mapping (letterbox plus the Y flip),
  held in one uniform, so an analysis lines up with the frame wherever the frame is drawn. Vector
  components are rescaled and y-negated in the same step.
- GPU `flow` on camera frames runs in camera space too, at a reduced resolution. That makes it
  a `displace` input in the same space as DIS (with the `amt` scale caveat under Timing).
- Flow on layers (loop content) is in screen space and needs no mapping.

### Timing of vector fields

Every vector field is a **rate per second**, in its own space's texcoords (camera space for camera
flow and DIS, screen-layer space for flow on layers). `displace` maps it to screen-layer texcoords
(y up) and applies `amt * v * dt` every render frame, where `dt` is stage 1's render frame time.
DIS and normal flow are true velocities, so `amt` 1 means "content follows the measured motion".
The hsflow method is an edge signal per second, not a displacement, so its useful `amt` is on a
different scale (about 0.1 reproduces 2021).

| Source | Converted to velocity by dividing by |
|---|---|
| DIS | the time between the two analyzed frames (`frame_time` difference; it varies, because frames drop) |
| GPU flow on camera frames | the time between the two camera frames. The GL side has to learn when a new frame arrived; it is not told today. |
| GPU flow on layers | the render `dt` |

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
- Names are `[a-z0-9_]`, because they become OSC addresses (`/layer/<name>/...`).
- An operation naming a missing field or layer is a dangling connection: warn once, drop that
  connection, build the rest (`sc_lib.chain`'s rule).
- **W's target shape** (decided 2026-11-24): like `lua-lib/lib/sc/patch.lua`, expressions build a
  stage list, which becomes messages. Not built.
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
  named at runtime. So `/layer/<name>/...` needs fixed named slots, or the name as an argument;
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
- **C1.** Products come out of processors: named products, and the active processor's DIS field and
  mask reach GL. Still one active processor.
- **G2.** CV products as fields: DIS into `displace`, CV masks into the scene's mask table. DIS
  runs inside the G1 flow pass until then (`/flow/method 2`); after C1 only its source changes.
- **G3.** Named layers plus `mix`; drawables are routed by layer name, replacing the on/off flag.
- **C2.** Contour sets separated from stages: tracking moves out of `ICVProcessor`; stats can come
  from any product.
- **C3.** Several stages per frame, mask algebra, several contour sets; the Lua API for named sets.
- **W.** Wiring from Lua, alongside G3 and C3.

Later: a separate rate per stage; several cameras as stage sources (today cameras race for the
submit lock); relations between contour sets.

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

- `cvglCV`: `submitFrame` stores `frame_timestamp` with `m_frame_back` under `m_frame_lock`;
  `swapFrameBuffers` swaps it with the frames and **returns whether it swapped**;
  `displayFrameTime()` returns the front frame's capture time (GL thread only, like
  `getDisplayFrame`). The interval is measured between capture times, not on the GL thread: GL
  sees frames only at render-frame boundaries, so a 30 fps camera at 60 Hz would read as 17 and
  50 ms alternately.
- `takeNewFrame` returns what `swapFrameBuffers` returned.
- `void cvglScene::newCameraFrame(const cv::UMat &frame, double captureSeconds)`: decides once,
  here, whether flow wants the frame (loop enabled and `amt` != 0), then steps 1-2 or the forget
  above (`getMat` only after the resize). Accepts what `cvglTexture::setTexture` accepts (BGR or
  single-channel 8-bit). Its upload sets `GL_UNPACK_ALIGNMENT` 1 and restores it.
- `draw()`: inside the `!m_draw_black && m_scene` block, before `render`, when `takeNewFrame`
  reported a swap: `m_scene->newCameraFrame(m_cv.getDisplayFrame(), seconds)`, `seconds` being
  `displayFrameTime()` as `duration<double>` since its epoch. Frame and mask uploads unchanged.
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
  `bool swapFrameBuffers()`, `displayFrameTime()`.
- `servers/lua_core/cvgl_lua_MainProcess.{h,cpp}`: `takeNewFrame` returns swapped; `draw()` as
  above.
- `include/cvglFramebuffer.hpp`: `cvglFlowTargets` (two `GL_R8` textures, `GL_LINEAR`, clamp to
  edge, each with its capture time and valid flag; one `GL_RG16F` `cvglFramebuffer`);
  `cvglFramebuffer`'s format comment widened to the RG format.
- `include/StandardShaderSpecs.hpp`: `FlowShaderSpec` (registered in `defineShaderSpecs`);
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
- `include/StandardShaderSpecs.hpp`: `LumakeyShaderSpec` and `MotionShaderSpec` (registered in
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
destinations are not sent yet, but `StatusSender` exists (`CueAppSetup.cpp:60-80`). This doc:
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
- `include/StandardShaderSpecs.hpp`: `MaskCombineShaderSpec`, registered in `defineShaderSpecs`.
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

## To explore later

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
  where nothing is drawn", which the no-data rule deliberately keeps out of `lumakey`.
- **Several video sources** (discussed 2026-11-23). Every configured camera and video file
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

## Open decisions

1. **Where the wiring lives.** Proposal above: Lua tables from cue `init`, with a `config.json`
   default.
2. **The Lua analysis API with several contour sets.** For example, `analysis` becomes the
   bundle, with `analysis:set("motion")` for a named set. Pre-release, so one shape and no shim.
3. ~~Field staleness~~ — decided, see Decided.
4. ~~Stage-2 parameters~~ — decided, see Decided.
5. **Composite processor as an intermediate step** before C2/C3, or go straight to stages.
6. ~~`matte` renamed~~ — decided `mix(a, b, mask)`, see Decided (2026-11-24).
7. ~~A `motion` producer in G2-mask~~ — decided, in the G2-mask spec.
8. **W: how runtime instances are addressed, and the target pool** (from the SynthDef reading,
   2026-11-24; deferred to W). Proposal: the instance named as an argument through W's GL-thread
   consumer, as `/n_set <id>` names a node, the registry being the defs' manifest; targets pooled
   per field kind, allocated up front and reallocated with the window. Open: the message shape,
   how instances are named (Lua-given names or IDs, as `sc:nextID()` gives nodes), and the pool's
   size.

## Decided against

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
