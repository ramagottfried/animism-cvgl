# Compositing framework (fields, layers, operations; analysis stages) — plan

Status: **design draft, in discussion** (2026-11-23). Nothing built. Replaces stage 2 (flow smear)
of `docs/gl-feedback-plan.md`, which becomes step G1 here.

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
  - *matte*: 1 channel, 0..1;
  - *vector*: 2 channels, a velocity (see Timing);
  - *image*: RGBA.

  A field comes from the camera frame, a CV product, or a GL operation that writes a field.
- **Layer**: a render target that drawables are drawn into, premultiplied RGBA32F like stage 1's.
  A drawable names its layer, which generalizes the `/<prefix>/feedback` on/off flag. `screen` is
  the implicit final destination.
- **Operation**: a fullscreen pass that reads fields and layers and writes a layer or a field.
  The first set:
  - `feedback(layer, in, decay | scalar)`: stage 1. The loop's buffer pair belongs to the
    operation, so there can be several loops. `in` can be a matte, which gives a per-pixel
    feed-in.
  - `displace(target, field, amt)`: Benson's repos. The target is resampled at
    `x - amt * v * dt`. Applied to a feedback operation's previous buffer, this gives smear and
    datamosh; it can also be applied to any layer.
  - `flow(a, b, radius, lambda)`: GPU normal flow (`ab.hsflow`) between two images; writes a
    vector field. It runs when its input changes (a new camera frame), not every render frame.
  - `matte(a, b, m)`: `mix(a, b, m)`, a mask opening a view into another layer. Swapping `a` and
    `b` gives the inverse.
- Every operation names its own inputs. There is no global flow source and no global matte.
- Datamosh, in these terms: a feedback loop that never fades (`scalar` 1), with `in` 0 except for
  a moment to bring in a fresh image, and a `displace` by the live flow every frame. With `in`
  driven by a motion matte, fresh image enters only where there is movement (or only where there
  is none).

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
   also a GL matte.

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

## Staging

Each step is usable on its own.

- **G1.** `displace` plus GPU `flow` on camera frames, inside the existing loop, with no CV change.
  This is the refactored stage 2. It needs: the GL side knowing when a new camera frame arrived and
  the interval since the last one; the previous camera frame kept on the GPU; the camera-space
  mapping.
- **C1.** Products come out of processors: named products, and the active processor's DIS field and
  mask reach GL. Still one active processor.
- **G2.** CV products as fields: DIS into `displace`, masks as a per-pixel `in`.
- **G3.** Named layers plus `matte`; drawables are routed by layer name, replacing the on/off flag.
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
- **Luma key fused into `feedback.fs`, `/feedback/key/*`** -- departure. The plan's shape is a matte
  field into the loop's `in` (G2), with per-source keys on the drawable once there are several
  sources. Built as a single key on the whole feed-in.
- **Route "both", `/<prefix>/feedback` 2** -- extension of G1's bool: the drawable goes into the loop
  and is also drawn on the screen under it.
- Not tested: route 2 and erase.

## To explore later

- **Key erase** (experiment, committed off by default, 2026-11-24: `/feedback/key/erase`). Keyed pixels of the
  feed-in also clear the previous buffer (`prev *= keep * key`). The trigger is the live frame's
  luma, not motion. Seen live: interesting, but not the key ingredient. Because the key is applied
  every frame, its fade band compounds into a fast per-pixel decay, so it reads like a lower
  `scalar` gated by luma. Variants not tried:
  - a hard threshold, so it is a clean hole rather than a decay;
  - the erase as a time in seconds, like `decay` (frame-rate independent; 0 = the hole);
  - motion instead of luma as the trigger, from the flow field `feedback.fs` already samples:
    clear where still, clear where moving, or let fresh image `in` only where moving (datamosh).
    The general form is G2's motion matte.
- **Several video sources** (discussed 2026-11-23). Every configured camera and video file
  already captures; `processFrame` drops all but `/use/camera`. Needed:
  - a display-only path per source to GL, bypassing CV;
  - one drawable per configured source, registered at init;
  - `/use/camera` meaning only "what CV and flow see";
  - an upload only on a new frame (today every render frame);
  - a fit per source (the letterbox comes from the first camera's aspect).

  With several opaque sources in one loop, each needs its own key or opacity, so a per-source key
  lives on the drawable, as 2021's `luma_alpha_color.fs` did. A matte on the loop's `in` (G2) is a
  different job: where the loop accepts anything at all. G3 needs a drawable that can name more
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

## Decided against

- Flow fused into `feedback.fs` with one hardwired source: every other consumer of a flow field
  would need its own copy. (discussed 2026-11-23)
- Staleness at twice a field's own last interval: DIS intervals jitter when frames drop, so the
  field would blink off between late frames. Holding a field forever: a stalled source leaves the
  picture drifting one way. (decision 3, 2026-11-23)
- Keeping `hsflow_scale` on `flow` beside `displace`'s `amt`: the two are exactly redundant once
  fused, and a gain per consumer is already `amt`. Porting every 2021 control for parity:
  `repos_scale`/`repos_bias` are a colour operation, and `flow_mix`'s job is `in`'s now.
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
