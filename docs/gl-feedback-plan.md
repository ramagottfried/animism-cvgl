# GL feedback (trails and flow smear) — plan

`/feedback/in` and `/feedback/scalar` are now `/feedback/pregain` and `/feedback/fb` (G2-mask, `docs/compositing-framework-plan.md`).

Status: **stage 1 landed** (2026-11-23): fade, `/feedback/*`, `/<prefix>/order|feedback`, GL
readback tests 1-9 green. The manual dev cue (`proj/sc-dev/feedback-test.lua`) is not yet run.
Stage 2 (flow_repos smear) **landed as step G1** of `docs/compositing-framework-plan.md`
(2026-11-23), redesigned there: flow is its own pass into a field that `feedback.fs` displaces by,
not fused into `feedback.fs`, so the stage-2 notes below are superseded; see that doc's G1 spec and
"G1 as built". See "Stage 1 as built" below.

## Goal

Drawables (Lua lines, hull, the camera frame, ...) can be routed through a feedback loop so they
leave trails that fade (stage 1) and smear along motion (stage 2, the 2021 `ab.hsflow`/`ab.repos`
look). Anything not routed draws exactly as it does today.

## What exists (2021 history)

- `git show be5998d:src/cvglMainProcess.cpp` (~lines 750-850): three passes per frame —
  `pass_buffer = flow_repos(frame, fb[n-1])`; `fb[n] = lumakey(frame, pass_buffer)` then
  `drawShapes()` into the same FBO (so shapes were dragged by the flow next frame); blit `fb[n]`.
- `src/shaders/flow_repos.fs` (was `screen_process.fs`): Horn-Schunck-style flow between `tex0`
  and `tex1`, then `tex1` resampled along it, `mix`ed with `tex0` by `flow_mix`. Flips `tex1`'s Y
  because the frame texture and FBO textures had opposite orientation.
- `src/shaders/luma_alpha_color.fs` (was `fragment.fs`): color correction + luma key against the
  previous buffer. `src/shaders/screen_vignette.fs`: final pass. None are registered today.
- `include/cvglFramebuffer.hpp`: FBO + texture, hardcoded 1920x1080 RGBA8. Its `bind()` sets
  `glBlendFuncSeparate(SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA)`, the right blend
  for drawing into a transparent buffer (premultiplied rgb, correct alpha).
- `include/cvglShaderFramebuffer.hpp`: unfinished ping-pong wrapper. **Deleted by this work.**

## Decided (in discussion, 2026-11-23)

- **Per-drawable opt-in**, not "everything above the frame". The frame can opt in too.
- **Ownership split:** `cvglContext` owns the buffers and their size (it owns the window, default
  framebuffer and viewport). `cvglScene` owns which drawables go into the loop and the loop's
  parameters (it holds the drawables and is the `IControllable`). `draw()` in
  `cvgl_lua_MainProcess` connects them. `cvglRenderer` stays stateless.
- **Delete `cvglShaderFramebuffer.hpp`.** Keep and rework `cvglFramebuffer.hpp`.
- **Both fade and flow_repos**, staged: fade first so the loop is verified before the flow.
- **Decay is a time** (seconds), independent of frame rate. **A raw per-frame scalar** exists as
  a fallback that overrides it.
- **`/feedback/in`** wanted.
- **Stacking order settable**, on every drawable (`/<prefix>/order`), not only the trails.
- **GL readback tests** in `cvgl_tests`, as part of stage 1.

## Design

### Per frame, while the loop is active

The loop is active while `/feedback/enable` is on, whether or not anything is flagged, so trails
already in the buffer keep fading after the last drawable is unflagged. The cost is two
fullscreen passes.

1. **Layer pass.** Bind target `L`, clear to (0,0,0,0), draw the enabled drawables with
   `feedback` set (draw order kept) using the separate blend above. `L` = this frame's new
   content, premultiplied.
2. **Feedback pass.** Bind `fb[n]`, blending off, fullscreen quad, `feedback.fs` reading `L` and
   `fb[n-1]`: `prev' = fb[n-1] * k` and `out = L * in + prev' * (1 - L.a * in)`
   ("new content over the faded trails"). Stage 2 adds a `displace()` on `fb[n-1]` before `k`.
3. **Screen pass.** Default framebuffer: every enabled drawable *without* `feedback`, plus the
   `Feedback` drawable, in draw order. `Feedback` is a fullscreen quad textured with `fb[n]`,
   drawn with `composite.fs`, which un-premultiplies so the global `glBlendFunc` stays as is.

While **inactive** (`/feedback/enable` off): flagged drawables draw straight to the screen, the
`Feedback` drawable is skipped, no target is touched. Switching the effect off never makes
anything disappear. **On the first active frame after an inactive one**, `fb[n-1]` is cleared, so
stale trails from an earlier activation do not reappear.

### The per-frame multiplier `k`

- `/feedback/scalar` > 0: `k = scalar`, per frame, ignoring frame time.
- `/feedback/scalar` = 0 (default): `k = 0.001^(dt / decay)` — `decay` seconds to fall to
  -60 dB, whatever the frame rate. `decay` = 0 gives `k` = 0 (no trails). `dt` <= 0 gives `k` = 1.
- So a snapshot is unambiguous: scalar 0 means "decay governs", independent of which was sent last.
- `dt` is passed into `cvglScene::render` by the caller: measured with `glfwGetTime()` between
  `draw()` calls in `cvgl_lua_MainProcess`, fixed in tests. Not clamped: a 2 s stall fades the
  trails by 2 s worth, which is correct.
- `/feedback/in` = 1 gives crisp heads with fading tails (lines). An opaque frame in the loop at
  `in` = 1 covers the trails; `in` < 1 makes the frame motion-blur.

### Parameters

| Address | Type, range | Default | Read by |
|---|---|---|---|
| `/<prefix>/feedback` | bool, per drawable except `Feedback` | false | scene, pass 1/3 partition |
| `/<prefix>/order` | int, per drawable | its `draw_order` | sets `draw_order`, marks sort dirty |
| `/feedback/enable` | bool (the `Feedback` drawable's own) | false | loop active |
| `/feedback/decay` | float s, 0-60 | 1.0 | `k` |
| `/feedback/scalar` | float, 0-1 | 0 | `k` (overrides when > 0) |
| `/feedback/in` | float, 0-1 | 1.0 | feedback shader |

`decay`/`scalar`/`in` live in a `FeedbackShaderSpec::Attributes` block owned by the scene (not by
a drawable), bound with `bindParameters` under `feedback/` in `cvglScene::getParameters`, like
`/defect/*`. All appear in OSC, the panel and the settings dump with no extra plumbing. Written
from the OSC thread with the same unlocked discipline as the existing `enabled`.

`sortDrawables` becomes `std::stable_sort` with ties broken by name (today equal orders land in
either order).

### Buffers (`cvglContext` + `cvglFramebuffer`)

- `fb[0]`, `fb[1]`: **`GL_RGBA32F`**. Two floors to avoid: at 8 bits `v * 0.98` rounds back to `v`
  below ~25/255 (grey ghost). At half float (10-bit mantissa) `v * k` rounds back to `v` at *any*
  brightness once `1 - k` < ~0.001, i.e. decay > ~60 s at 120 Hz or a scalar > ~0.999 — trails
  stop fading. 32F moves that past any useful setting. ~133 MB each at 3840x2160.
- `L`: `GL_RGBA16F` (it never accumulates). ~66 MB at 3840x2160.
- Sized from `glfwGetFramebufferSize` (retina = 2x window), the size the default viewport uses, so
  `transform` and `LineExtrude`'s pixel widths render identically into a target.
- **No resize callback.** Each active frame, binding a target compares its size to
  `glfwGetFramebufferSize` and reallocates on mismatch (trails cleared). A callback would miss a
  window moving between a retina and a non-retina display (same window size, new framebuffer).
- Allocated lazily on the first active frame (no cost when unused).
- Texture: `MIN_FILTER` and `MAG_FILTER` `GL_LINEAR`, clamp to edge. `cvglTexture`'s default
  `LINEAR_MIPMAP_LINEAR` makes a mipmap-less FBO texture incomplete (samples black).
- Target `bind()` sets the separate blend and its viewport; `bindDefaultFramebuffer()` already
  restores `glBlendFunc` (`cvglContext.hpp:162`), and the caller restores the viewport.
- **Destroyed at the top of `~cvglContext`**: as members they would otherwise be destroyed after
  its body has already called `glfwTerminate()`.

### Code touched

- `include/cvglFramebuffer.hpp`: size + internal format args, reallocate, filter fix.
  Delete `include/cvglShaderFramebuffer.hpp`.
- `include/cvglContext.hpp`/`.cpp`: own `L`/`fb[2]` with an accessor that sizes them;
  `setupWindow(..., bool visible = true)` (`GLFW_VISIBLE`) returning `bool` (false when the window
  or GLAD fails — today it returns void and carries on); explicit teardown order.
- `include/Drawable.hpp`: `bool feedback = false`; `GLuint external_texture = 0`, bound by the
  renderer instead of `texture` when non-zero (the `Feedback` texture is an FBO's and ping-pongs).
- `src/gl/cvglRenderer.cpp`: bind `external_texture` when set. Nothing shader-specific.
- `src/gl/cvglScene.cpp`/`.hpp`: `Feedback` drawable (default draw_order 1: above the frame,
  below the rest), the per-drawable `feedback`/`order` params, the scene-owned feedback
  attributes, three-pass `render(transform, aspect, windowHeight, targets, dt)`, stable sort, a
  read-only accessor for the current `fb[n]` texture id (tests read it back).
- `include/StandardShaderSpecs.hpp`: `FeedbackShaderSpec`, `CompositeShaderSpec`. New
  `src/shaders/feedback.fs`, `composite.fs` (re-run `cmake -B build`).
- `servers/lua_core/cvgl_lua_MainProcess.cpp`: measure `dt`, pass targets and `dt` to render.
- Stage 2: `flow_repos.fs`'s flow + repos moved into `feedback.fs` as `displace()`; Y flip dropped
  (both inputs are FBO textures, same orientation); `flow_repos.fs` deleted.

### GL readback tests (stage 1, `cvgl_tests`)

A `test_gl_feedback()` in `servers/tests/`, added to `main()`'s list. It creates a `cvglContext`
with a hidden window and a `cvglScene`; if `setupWindow` fails (no display, e.g. over SSH) it
prints `SKIP` and returns true. Values read back as floats (`glGetTexImage` on `fb[n]`, `GL_FLOAT`;
`glReadPixels` on the default framebuffer before swap for screen checks). Tolerances, not exact
equality — GPUs differ. A fullscreen white source is the Frame drawable with a solid texture.

1. **Decay hits -60 dB at `decay` seconds**: white in the loop for one frame, then off; after
   `T/dt` frames the value is 0.001 (±10%), at dt = 1/60 and 1/120 alike (frame-rate independence).
2. **No floor**: after 3T, value < 1e-6.
3. **No stall on slow decays**: decay 120 s at dt = 1/120, value strictly decreasing over 100
   frames (the half-float stall above).
4. **Scalar overrides**: scalar 0.5 → 0.125 after 3 frames at any dt; scalar back to 0 → decay rules.
5. **`in`**: in 0.5, white into an empty loop → 0.5 (premultiplied rgb and alpha).
6. **Partition**: a flagged drawable reaches `fb` and not the screen directly; an unflagged one
   reaches the screen and not `fb`.
7. **Enable off/on**: off → the flagged drawable is on screen directly; on again → `fb` starts empty.
8. **Resize**: after `glfwSetWindowSize`, the next active frame's targets match
   `glfwGetFramebufferSize`.
9. **Order**: two overlapping opaque fullscreen drawables of different colors; swapping their
   `/order` swaps which color the screen shows.

What stays manual (a dev cue in `proj/sc-dev/`, mouse-driven `lua_shape`, keys for
decay/in/order/frame-in-loop): does it look right, retina sharpness, fullscreen toggle.

## Stages

1. **Fade.** Everything above except `displace()`. Tests 1-9 green, then the manual cue.
2. **Flow smear.** `displace()` from flow_repos, `/feedback/flow/*` params (`hsflow_scale/
   offset/lambda`, `repos_amt/scale/bias`, `flow_mix`; defaults from `be5998d`). Open then:
   what the flow is measured on (`L`, which reproduces 2021 when the frame is in the loop but may
   be sparse on thin lines alone, vs. the camera frame even when it is not in the loop), and
   making `repos_amt` frame-rate independent the way `decay` is.

`luma_alpha_color.fs` (luma key into the loop) and `screen_vignette.fs` stay out of scope.

## Stage 1 as built

Gaps the plan left open, settled at implementation:
- The feedback pass (pass 2) is drawn by `cvglScene` itself with its own fullscreen quad, not a
  `Drawable` (it reads two textures and must have no OSC params). `k` is a non-parameter field of
  the scene-owned `FeedbackShaderSpec::Attributes`, written each active frame;
  `FeedbackShaderSpec::computeK` is the formula above.
- The context transform is the aspect/letterbox scale, already applied to everything in `L`, so the
  `feedback` and `composite` specs set `transform_matrix` to identity: the loop buffer is not
  scaled a second time on screen.
- Targets are `cvglFeedbackTargets` (in `cvglFramebuffer.hpp`), reached through
  `cvglContext::feedbackTargets()`; `render` takes a pointer to it (null = inactive). A zero-sized
  (minimized) framebuffer before the first allocation renders as inactive.
- The FBOs carry no depth/stencil buffer. The window is 4x MSAA and the targets are not, so edges
  drawn through the loop may be harder than the same drawable drawn direct — a manual-check item.
- `src/gl/cvglShaderFramebuffer.cpp` (a one-line include) went with its header.

## Later (open, not blocking)

- `/feedback/in` is one value for the whole loop. Once drawables have blend modes, revisit whether
  `in` should be per drawable (e.g. the frame entering at 0.1 as motion blur while lines enter at 1).
  Doing it means scaling each drawable as it is drawn into `L`, not in `feedback.fs`.

## Decided against

- Feedback state in `cvglRenderer` — stateless by design (ARCHITECTURE.md). (discussed)
- Everything in `cvglContext` — it knows no drawables and exposes no parameters. (discussed)
- A per-frame scalar as the only decay control — fades twice as fast at 120 Hz. (discussed)
- "Last write wins" between `decay` and `scalar` — a restored settings dump would depend on the
  order the two were printed. Replaced by scalar-0-means-off. (proposed in this plan)
- Skipping the default framebuffer clear and drawing a translucent black quad — the back buffer
  is undefined after a swap, and the frame would overwrite it anyway. (proposed)
- 8-bit or half-float feedback buffers (the two floors above). (proposed)
- `/feedback/clear` — `decay` 0 empties the loop in one frame. (proposed)
- A resize callback for reallocation — misses display changes; size compare per frame instead.
  (proposed)

Docs on landing: `CHANGELOG.md`, `ARCHITECTURE.md` (scene, context, renderer summaries in §2),
`CLAUDE.md` Tests section (cvgl_tests now opens a hidden window; SKIP without a display).
