# Output: the screen, fit per source, recording, views — plan

Status: S1 (the screen), S2 (fit per source), S3 (recording), S4 (views) and S5 (flips)
**built** (2026-11-29). Open items: "S3 as built" (the first-recording drop), and in "S4 as built"
and "S5 as built", what is not yet checked by hand.
Follows the GL compositing framework (`docs/compositing-framework-plan.md`, G1-G4 built),
whose "To explore later" raised both "Several video sources" and "GPU-to-CPU readback: recording".

## Goal

Recording the rendered output and showing several video sources, on an architecture where the
output has a size of its own. Today it has none: it is whatever the window is, laid out around the
first camera. Both features hit that first, so it is fixed first.

## Staging

- **S1. The screen.** A fixed-size offscreen image that everything routed `to screen` draws into;
  the window only shows it. Built 2026-11-28 (see "S1 as built"), checked by hand in the app.
- **S2. Fit per source.** Each source (camera, video file) placed in the screen by its own aspect,
  each with its own camera-space mapping in place of the single `transform`. Agreed 2026-11-28,
  specified (see "S2" and "S2 spec"), built 2026-11-28 (see "S2 as built").
- **S3. Recording.** The screen read back without stalling the render, encoded on its own thread.
  Agreed and specified 2026-11-28 (see "S3", "S3 spec"), built 2026-11-28 (see "S3 as built").
  Open: one dropped frame at the start of the first recording after launch (deferred, see "S3 as
  built", "Open: the first-recording drop").

- **S4. Views** (raised 2026-11-28; agreed and specified 2026-11-29, see "S4" and "S4 spec"; built
  2026-11-29, see "S4 as built"). Several windows
  showing the screen, each a region of it (the whole by default), on any monitor, windowed or
  fullscreen: an operator window with the GUI beside a projector window without it, or one screen
  spread over several monitors as one view per monitor, each showing its slice. The user's first
  idea was one window stretched across monitors; one view per monitor is the sturdier form of it
  (on macOS a window spans displays only with "Displays have separate Spaces" off, and one window
  syncs to one display's refresh). S1's split of screen and window is what makes views possible;
  S1 itself keeps one window. Fullscreen is the window's own macOS fullscreen on the monitor it is on
  (Cmd+F, as the green button); placing windows on monitors by hand is the first step for views
  (2026-11-28).
- **S5. Flips** (raised, agreed and specified 2026-11-29, see "S5" and "S5 spec"; built
  2026-11-29, see "S5 as built"). A flip per
  camera, at capture, for the audience, and a flip per view, for a performers' monitor or a ceiling
  projector, both written `none`/`x`/`y`/`xy`; `/anim/mirror_gui` removed.

## What exists (read 2026-11-28, at 4e33247)

- **The window takes the first camera's size**: `context.setupWindow(cam->getWidth(),
  cam->getHeight())` (`servers/lua_core/cvgl_lua_MainProcess.cpp:137`), 1280x720 with no camera
  (`:151`). No config key names a window, a size, a monitor or fullscreen (`ConfigLoader` reads
  `osc`, `lua`, `midi`, `paths`, `ui`, `cameras`).
- **`transform` is a fill-width scale, not a letterbox.** `cvglContext::resize_callback`
  (`src/gl/cvglContext.cpp:20`) scales Y only, by `window aspect / m_aspectRatio`, where
  `m_aspectRatio` is the first camera's aspect, set once in `setupWindow` (`:81`) and never updated.
  A wider window crops the picture top and bottom; a narrower one gives bars top and bottom; never
  side bars. It is applied in the passes into targets as well as on the screen (`drawInto`,
  `src/gl/cvglScene.cpp:249-261`, used at `:317` and `:344`).
- **Camera space derives from `transform` alone**: `m_screen_to_cam = U * A * S`
  (`cvglScene.cpp:233-246`), the inverse of its 2D affine part. No mask, loop, mix or ISF code reads
  the window's or the camera's size for the mapping.
- **Targets and the loop are the window's size in pixels**: made at `context.framebufferSize()`
  and remade (cleared) whenever it changes (`cvglScene.cpp:272-287`). `m_screen_size` feeds
  `RENDERSIZE` (`:954`), `fill_screen_size` (`:1981`) and every pass size.
- **The screen is framebuffer 0**: the drawables routed `to screen` draw straight into the window
  (`cvglScene.cpp:336-344`); there is no blit or present pass. ImGui draws after, into the same
  framebuffer (`cvgl_lua_MainProcess.cpp:736-738`).
- **Multisampling**: the window asks for 4 samples (`cvglContext.cpp:89`), so what draws on the
  screen is antialiased; `cvglFramebuffer` targets have none.
- **`RenderContext{aspectRatio, windowHeight}`** (`include/cvglContext.hpp:28`):
  - line width is `width / (windowHeight / 2)` with `windowHeight` the window's height in POINTS
    (`include/StandardShaderSpecs.hpp:264`);
  - line extrusion divides by `aspectRatio` (`:266`, `line_extrude.vs:35`), which is the first
    camera's aspect, not the viewport's: after a resize to another aspect a line is thicker one way
    than the other. A latent bug;
  - the `Frame`'s vignette takes `aspectRatio` as the picture's aspect (`:142-143`). That is
    right, because fill-width keeps the camera's aspect on screen.
- **Mouse**: `normalizedCursor` (`cvgl_lua_MainProcess.cpp:914-921`) is 0-1 over the window in
  points, Y down, ignoring the picture; `/mouse/px`, `/mouse/py` are raw window points
  (`src/lua/CueRunner.cpp:369-372`). The inspector's centroid markers map `/centroid` by ImGui's
  `DisplaySize`, also ignoring the picture (`src/ui/cvglGUI.cpp:587-599`).
- **Fullscreen**: Cmd+F cycles monitors at their native mode, Cmd+W leaves
  (`include/cvglContext.hpp:197-238`). **Bug:** the window-size callback fires on entering
  fullscreen and overwrites `m_wind_w`/`m_wind_h` with the monitor's size, so Cmd+W restores the
  window at the monitor's size, not the one it had.
- **Dead code**: `cvgl_lua_MainProcess::setVignette` and `m_vignette_xyr_aspect` (`.cpp:1009-1015`,
  `.hpp:116`, `.hpp:197`) have no caller. `cvglContext::updateViewport`, `flip`,
  `getRenderContext` have no caller in `lua_core` (`updateViewport` only in the tests).
- **Tests**: the six GL tests open a hidden 128x128 window and read framebuffer 0. test_gl_feedback
  8 asserts the targets follow `glfwGetFramebufferSize` after a resize; test_gl_ops 11 asserts
  `RENDERSIZE` equals `ctx.framebufferSize()`; test_gl_chain 17 renders with size (0, 0).

## S1: the screen (agreed 2026-11-28; built, see "S1 as built")

**Model.** The **screen** is the image the piece makes: an offscreen framebuffer at a fixed pixel
size from config, owned by the scene. Everything routed `to screen` draws into it, every target
and the loop are made at its size, and screen space is its texcoords. The **window** is a view: it
shows the screen fitted inside it, then ImGui on top. ImGui is never in the screen, so it is never
recorded. Resizing, fullscreening or minimizing the window changes nothing rendered.
`screen_to_cam` keeps deriving from `transform`, so the mask, loop, mix and ISF code is unchanged;
only the values it is given change.

**Agreed (2026-11-28), all nine as proposed** ("I will go with your suggestions"; each with the
alternative the chat offered, not taken):

1. **Name: keep `screen`.** `/to screen`, `/chain`'s destination, and the config key
   `"screen": { "size": [1920, 1080] }`. No cue changes. Alternative: `canvas` (or `output`)
   everywhere, a rename through code, tests and docs.
2. **Size: config only, read at boot.** Two positive integers, each within GL's maximum texture and
   renderbuffer size, else the boot fails naming the value. Default with no key: the first camera's
   size (1280x720 with no camera), printed at boot, so a project without the key keeps today's
   layout. On a Retina display that is half today's pixel count (the window is 2x in pixels today):
   softer until the key is set, and 4x cheaper for the RGBA32F loop. Alternatives: a required key
   (every project's config changes); the window's pixel size at boot as the default (sharp, but the
   output's size then depends on the machine, which is what a fixed size exists to stop); a runtime
   OSC parameter (remakes and clears the loop; can be added later).
3. **Antialiasing: the screen is 4x multisampled RGBA8**, resolved into a plain texture at the end
   of each render: what the window asks for today, so lines and shapes stay smooth. The window drops
   its own multisampling (only the present and ImGui draw into it). Targets unchanged. Alternative:
   no multisampling on the screen, and contour lines go jagged.
4. **Present: the whole screen fitted inside the window**, black bars, linear scaling, recomputed
   every frame from the window's framebuffer size (no resize callback). The window opens at the
   screen's size in points, as today. Fullscreen on a projector whose mode equals the screen's size
   is exactly 1:1.
5. **The camera picture's placement: today's rule, against the screen instead of the window.**
   Y scale = screen aspect / camera aspect, filling the width. Computed every frame from the
   `/video/source` camera's size (today: the first camera's, fixed at boot), so switching to a
   camera of another aspect no longer stretches it. S2 replaces this rule. Alternative: keep the
   first camera's aspect until S2.
6. **Lines follow the screen.** Width in screen pixels (`width / (screen height / 2)`; today window
   points), extrusion divides by the screen's aspect (fixes the latent bug). The vignette gets the
   camera picture's aspect as its own value (today the two share one number). A 16-wide line looks
   as now on the default setup, and the same in a recording as on the projector.
7. **Mouse: 0-1 over the screen, not the window**, mapped through the fitted rect. In the bars the
   values go below 0 or above 1 (not clamped), so a shape drawn at `mouseX(), mouseY()` sits under
   the cursor. `/mouse/px`, `/mouse/py` become screen pixels. The inspector's centroid markers map
   through the same rect. Alternative: keep window coordinates, and drawing at the cursor is off
   by the bars.
8. **The screen renders while the window is minimized.** This reverses G3's decision E (compositing
   plan, "Raised in the audit"), which kept the targets and skipped the passes while minimized,
   "Not taken: running the passes at the old size while minimised (the loop keeps advancing
   unseen)". There is now always a screen to render into, and a recording must not freeze while
   the window is hidden. The minimized path in `render` (the screen's drawables into whatever is
   bound) goes. Alternative: skip rendering while minimized (the loop freezes, and so would a
   recording).
9. **Ownership.** The scene owns the screen as it owns its targets: `render(transform, dt)` (the
   aspect, window height and framebuffer size leave the signature); `getTexture("screen")` returns
   the resolved texture. MainProcess presents it and maps the mouse. The fitted rect and the
   window-to-screen map are pure functions with unit tests. The GL tests set a 128x128 screen and
   read it back instead of the window; test_gl_feedback 8 becomes "a window resize changes nothing
   rendered".

**Also agreed (2026-11-28):**

- **The legacy apps may break** (`cvgl`, `zhdk`, `basic_app`, built only with
  `-DBUILD_LEGACY_APPS=ON`): "I can always go back in git to find a working setup if needed". So
  `cvglContext` loses what only they would still use once `lua_core` stops: the transform
  (`m_transform_matrix`, `getTransform`, `flip`, the scale members), `m_aspectRatio` and
  `getAspectRatio`, `getRenderContext`, `getWindowHeight`, `updateViewport`, and the resize
  callback that computed the transform.
- **Fix the Cmd+W restore bug and delete the dead code** as part of S1. The restore: entering
  fullscreen from a window caches that window's size beside its position, and Cmd+W restores both.
  The dead code: `setVignette` and `m_vignette_xyr_aspect` in MainProcess.


### Not in S1

- A fit per source (S2), recording (S3).
- A window size, monitor or fullscreen at boot in config.
- Multisampling on targets.
- Changing the screen's size at runtime.
- Present modes other than fitting the whole screen (fill/crop, stretch, 1:1).

## S1 spec (2026-11-28)

Built on the agreed items above; item numbers refer to them. Line numbers are as of 4e33247.

### Config (item 2)

- `ConfigLoader` gains `parseScreen`, in the style of `parseOsc` (FATAL line, `load` returns
  false). `"screen"` must be an object; `"screen.size"` an array of exactly two integers, each > 0
  (a float such as `1920.5`, a string, or any other key inside `screen` is FATAL, naming it).
  `AppConfig` gains `int screen_width = 0, screen_height = 0;` (0 = no key).
- The GL limit is checked where a context exists: `cvglScene::init` (below) refuses a size above
  `GL_MAX_TEXTURE_SIZE` or `GL_MAX_RENDERBUFFER_SIZE` with `FATAL: screen.size WxH exceeds this
  GPU's maximum N`, and the boot fails through the existing `init` false path.

### The screen class (items 3, 9)

`include/cvglScreen.hpp`, header-only like `cvglFramebuffer`:

- `cvglScreen(int width, int height)`: a framebuffer with one `GL_RGBA8` renderbuffer of
  `min(4, GL_MAX_SAMPLES)` samples (0 samples, an ordinary renderbuffer, if that is below 2), and a
  resolve framebuffer with a `GL_RGBA8` texture (`GL_LINEAR`, clamp to edge). Completeness checked
  as `cvglFramebuffer` does.
- `bind()`: the multisampled framebuffer, viewport its size. `clear()`: to (0, 0, 0, 0), restoring
  the clear colour, as `cvglFramebuffer::clear`. `resolve()`: blit multisampled -> resolve
  framebuffer, same size, `GL_NEAREST`. `blitTo(glm::ivec4 rect)`: blit the resolve framebuffer
  into framebuffer 0's `rect` (x, y, w, h, GL pixels), `GL_LINEAR`. `texture()`, `width()`,
  `height()`. Deleted copy, destructor frees all four GL names.

### The fit (items 4, 7)

`include/ScreenFit.hpp`, pure inline functions, no GL:

- `glm::vec4 fitRect(glm::vec2 screen, glm::vec2 area)`: the screen scaled uniformly to fit whole
  inside `area`, centred: (x, y, w, h) in `area`'s units. Centred, so the offset is the same from
  either edge and it serves GL's bottom-left origin and the cursor's top-left one alike. A zero
  component in either gives (0, 0, 0, 0).
- `glm::dvec2 cursorToScreen(glm::dvec2 cursor, glm::dvec2 window, glm::dvec2 screen)`: a cursor
  in window points (top-left origin, as GLFW gives it) -> screen 0-1, top-left origin, Y down,
  through `fitRect(screen, window)`. Not clamped: in a bar the value passes 0 or 1. A zero rect
  gives (0, 0).
- `glm::mat3 cameraToWindow(const glm::mat4 &transform, glm::vec2 screen, glm::vec2 window)`: camera
  texcoords (top-left origin, Y down) -> window points: `p = (2c.x - 1, 1 - 2c.y)`, `q = L p + t`
  (`transform`'s 2D affine part, as `screen_to_cam` reads it), `s = ((q.x + 1) / 2, (1 - q.y) / 2)`,
  then `rect.xy + s * rect.zw`.

### The scene (items 3, 5, 6, 8, 9)

- `bool init(const std::vector<std::string> &shader_folders, glm::ivec2 screen_size)`: checks the
  size against the GL limits (Config), makes `m_screen` (`std::unique_ptr<cvglScreen>`) and sets
  `m_screen_size`, both fixed from then on. `m_screen_size`'s comment: "the screen's size, fixed at
  init".
- `void render(const glm::mat4 &transform, float dt)`. Gone from it: `aspectRatio`, `windowHeight`,
  `screen_size`; the `!sized` branch and its `forgetFlow()`; the remake-on-size-change block
  (`cvglScene.cpp:270-286`): targets and the loop are made at `m_screen_size` by the code that
  makes them now (`syncTargets`, the loop's own allocation). The size checks that remake the mix,
  user-op and mask targets (`runMixPass` `:862-864`, `runUserPass` `:917-919`, `runMaskPass`
  `:1031-1033`) become `if (!x)`: the size cannot change any more, so a size comparison there
  would be a check that never fires. The header comment says the scene binds and clears its own
  screen and leaves framebuffer 0 bound.
- `RenderContext` (`include/cvglContext.hpp`) becomes
  `{ float screenAspect = 1; int screenHeight = 0; float pictureAspect = 1; }`, filled in `render`:
  the screen's width / height, its height, and the picture's aspect as placed:
  `screenAspect * length(L[0]) / length(L[1])` (`L` as in `screen_to_cam`; `screenAspect` when
  `length(L[1])` is below 1e-9).
- Where `render` now rebinds framebuffer 0 (`cvglScene.cpp:336-338`; decision D): bind `m_screen`
  instead, same blend, `clear()` it, `resolveConsumers` and `drawInto(P.screen())` as now, then
  `m_screen->resolve()` and bind framebuffer 0.
- `getTexture("screen")` returns `m_screen->texture()`. It is not added to the tex table: no layer or
  fill can read the screen.
- `void present(glm::ivec2 window_pixels)`: nothing when either component is 0; otherwise
  `m_screen->blitTo(round(fitRect(m_screen_size, window_pixels)))`, then viewport the whole window.
  The caller has bound and cleared framebuffer 0.
- `StandardShaderSpecs.hpp`: line width `attrs->width / (context.screenHeight / 2.0f)` (`:264`),
  `AspectRatio` from `context.screenAspect` (`:266`), the vignette from `context.pictureAspect`
  (`:142-143`).

### MainProcess (items 2, 4, 5, 7)

- `startCamerasAndWindow`: the screen size is decided first: the config's, else the first camera
  with `hasCamera()` (the one that sizes the window today), else 1280x720. Printed once:
  `[screen] 1920x1080 (config)` / `(camera 0)` / `(no camera)`. Kept in `m_screen_size`, set
  before `setupWindow(m_screen_size.x, m_screen_size.y)` and before `installInputCallbacks`, whose
  seed reads it. `m_scene->init(m_shader_paths, m_screen_size)`.
- `m_picture_size` (`glm::ivec2`, main thread): set from `m_cv.analysisFrame()`'s cols and rows
  whenever `takeNewFrame()` gave a new frame (`:684`). The analysed frame, which is the `/video/source`
  camera's, is what camera space means: the picture, the contours and the CV texes switch together
  on a source change, and nothing reads a provider's size from another thread.
- `glm::mat4 pictureTransform() const`: `glm::scale(1, screenAspect / pictureAspect, 1)`; identity
  until the first frame and with no camera.
- `draw()`: the scene (uploads, then `m_scene->render(pictureTransform(), dt)`) runs before
  framebuffer 0 is touched; then `bindDefaultFramebuffer`, `clear`, `m_scene->present(
  context.framebufferSize())` unless `m_draw_black`; then the GUI as now. The first-frame wait path
  is unchanged. `m_gui.setCameraToWindow(cameraToWindow(pictureTransform(), screen, window points))`
  before `drawInspector`.
- `normalizedCursor` returns `cursorToScreen(cursor, window points, m_screen_size)`.
  `onMouseButton` passes `nx * width`, `ny * height` as `px`, `py` (screen pixels). The comment at
  `CueRunner.cpp:366-367` says so.
- Deleted: `setVignette`, `m_vignette_xyr_aspect` (agreed: dead).

### cvglGUI (item 7)

`setCameraToWindow(const glm::mat3 &)` stores it (main thread only). The centroid marker
(`cvglGUI.cpp:587-599`) maps `(x, 1 - y)`, as computed now, through it instead of `* DisplaySize`.

### cvglContext (agreed: legacy apps may break; the Cmd+W fix)

- `setupWindow`: `GLFW_SAMPLES 0` (item 3); caps its size to the monitor (Raised while writing,
  below); it no longer caches a size or aspect, registers no size
  callback and calls no `resize_callback`.
- Deleted: `resize_callback`, `flip`, `getTransform`, `getScaleX`/`getScaleY`, `m_x_scale`,
  `m_y_scale`, `m_transformAttrib`, `m_transform_matrix`, `m_update_transform_matrix` (and its use
  in `clear()`, and the commented-out `resetTransform`), `m_aspectRatio`, `getAspectRatio`,
  `getRenderContext`, `getWindowHeight`, `m_wind_w`, `m_wind_h`, `updateViewport`,
  `m_update_viewport`. `src/gl/cvglCallbacks.cpp` and `include/cvglCallbacks.hpp` are deleted:
  the size callback was their only use (`logWindow` fed it; `servers/basic` also includes it and
  breaks, as agreed).
- `enterFullScreen` from a window caches `glfwGetWindowPos` and `glfwGetWindowSize` in `win_xpos`,
  `win_ypos`, `win_w`, `win_h`; `exitFullScreen` restores all four.

### Tests

- `test_screen_fit` (no GL): `fitRect` for the same aspect (whole area), a wider area (side bars,
  x offset), a taller one (top and bottom bars), a zero; `cursorToScreen` at the centre (0.5, 0.5),
  at a window corner with the same aspect (0, 0) and (1, 1), in a side bar (x < 0); `cameraToWindow`
  for the identity transform at the same aspect (camera corner -> window corner) and the half-width
  transform used by the GL tests (camera x 0 -> window x a quarter of the width).
- Config: `screen.size` accepted; absent gives 0, 0; `[1920]`, `[1920, 0]`, `[1920.5, 1080]`,
  `"1920x1080"` and an unknown key inside `screen` each fail. Through the existing
  `ConfigLoader::load` helper (`test_main.cpp:1359`).
- The GL harness (the five helpers that render, `test_main.cpp:1786`, `:2317`, `:3658`, `:4251`,
  `:5084`, and every `init`): `init(paths, {W, H})`; `render(transform, dt)`; no
  `bindDefaultFramebuffer`/`clearColor`/`updateViewport`/`clear` before it. Every read of "the
  screen" reads `getTexture("screen")` at the same fractions of `W, H` (not of
  `glfwGetFramebufferSize`).
- test_gl_feedback 8 becomes "a window resize changes nothing rendered": with the loop holding a
  colour, `glfwSetWindowSize(W + 64, H + 32)`, render: the `feedback` and `screen` textures are
  still W x H and the held colour is still read. The window is resized back after.
- test_gl_ops 11: `RENDERSIZE` against the init size, not `ctx.framebufferSize()`.
- test_gl_chain 17 (the zero-size path, now gone) becomes the present test: something opaque white
  on the whole screen, window resized to 2W x H, framebuffer 0 bound and cleared,
  `present(ctx.framebufferSize())`, `glReadPixels` on framebuffer 0: x 0.1 and 0.9 of the window
  are clear (the bars), x 0.5 is white. The window is resized back after.
- The rest pass unchanged in what they assert.

### Docs on landing

- `CHANGELOG.md`: the `screen` config key and its default (softer on Retina until set); the window
  shows the screen fitted; `mouseX()`/`mouseY()` are over the screen, past 0-1 in the bars, and
  `/mouse/px`, `/mouse/py` are screen pixels (breaking for a cue using them); line widths are screen
  pixels; the screen renders while the window is minimized; Cmd+W restores the window's size; the
  legacy apps no longer build.
- `ARCHITECTURE.md`: the mouse paragraph (`:520-529`, "normalized over the **window**"); the render
  path and anything saying framebuffer 0, the window's framebuffer or `framebufferSize` (grep);
  the §2 component summaries.
- `CLAUDE.md`: the mouse sentence (`:537-538`); the legacy apps line under Build ("no longer
  build").
- `lua-lib/cvgl_annotations.lua`: `mouseX`/`mouseY`.
- `docs/compositing-framework-plan.md`: at G3's decision E, a line that item 8 here reverses it.
- This doc: S1 as built, Staging.

### Raised while writing (agreed 2026-11-28)

- **The window's opening size is capped to the monitor.** Item 4 opened it at the screen's size in
  points, so a 3840x2160 screen on a 1512x982-point laptop display gave a window well past its
  edges. Agreed ("cap the window"): `setupWindow`, after `glfwInit` and before `glfwCreateWindow`,
  shrinks a size larger than the primary monitor's work area (`glfwGetMonitorWorkarea`) to
  `fitRect(size, workarea)`'s width and height, floored, so the aspect is the screen's; a size that
  fits is unchanged, and nothing grows. It prints `[screen] window capped to WxH (monitor work
  area WxH)` when it caps. Not taken: opening at the screen's size regardless, and resizing by hand
  or Cmd+F.

## S1 as built (2026-11-28)

Built to the spec above with no departures. `lua_core`, `lua_cli` and `cvgl_tests` build;
`cvgl_tests` passes (188 PASS, no FAIL or SKIP), including the new `test_screen_fit` and
`test_screen_config` and the rewritten feedback 8 (window resize) and chain 17 (present, measured
`x 0.1 0,0,0,0; x 0.5 1,1,1,1; x 0.9 0,0,0,0` in a 2:1 window).

- `parseScreen` also refuses a size past `INT_MAX`, so the conversion to `int` cannot overflow before
  `init`'s GPU-limit check gives the real message.
- `setupWindow` skips the cap when there is no primary monitor (`glfwGetMonitorWorkarea` on a null
  monitor is undefined).
- Checked by hand (2026-11-28, built-in Retina display): the window capped to 1512x850 (work area
  1512x949); Cmd+W restores the window's size; the loop keeps running while minimized.
- Found in the check, older than S1: Cmd+F's `glfwSetWindowMonitor` switched the built-in display to
  1920x1200 at 1x, shrinking ImGui. GLFW lists no 2x modes for it (smallest 1920x1200; the current
  1512x982 is not listed, measured), so it cannot ask for the current mode. The green button kept the
  size. Cmd+F / Cmd+W now toggle the window's own macOS fullscreen (`toggleFullScreen:` through the
  Objective-C runtime from C++); other platforms keep GLFW's monitor fullscreen.
- Not yet checked by hand: mouse values in the bars, the inspector's object labels, and a camera of
  another aspect through `/video/source`.

## S2: fit per source (agreed 2026-11-28)

**Model.** A **source** is a camera id (the config index `/video/source` takes; a movie is a
camera). Each source has a **placement**: an **area** of the screen and a **fit** inside it. Every
camera-space image is read through the placement of the source it came from, at its own aspect:
`camera_<n>` through camera n's; `camera`, every `cv_*` and the flow field through the analysed
camera's (the one `/video/source` picks), as are the contours, the hull, the `frame` and the
inspector's markers. Each image carries its own screen-to-image map in place of the single
`m_screen_to_cam`, so `render(transform, dt)` becomes `render(dt)` and the scene computes the
placements.

**Agreed (2026-11-28), all six as recommended** ("agreed, go with your recommendations for 1-6"):

1. **Placement is per source, not per reader.** A fill showing a camera image reads it by screen
   position through that image's map, not by the mesh's texcoords: the same for the analysed
   camera, and for another it shows the picture where it sits instead of stretched onto the
   analysed frame. Alternative: each reader decides how its image sits (a contour could leave its
   own picture).
2. **The rule is `fit` (whole picture, bars) or `fill` (covers the area, crops); default `fit`.**
   Today's fill-width goes: it crops a taller camera and bars a wider one, an artifact of the old
   resize callback scaling Y alone. With no `screen.size` the first camera looks as now under any
   rule. Alternatives: also `stretch`; keep fill-width as the default.
3. **An area per source**, `[x, y, w, h]` in screen 0-1 (top-left origin, Y down, as the mouse),
   default the whole screen, the fit applied inside it: split screen or picture-in-picture is two
   OSC sets, and the contours follow the analysed camera into its area. Alternative: fit only, and
   split screen through a user op, where the contours do not follow.
4. **Set over OSC per camera, `/video/<n>/fit` and `/video/<n>/area`**, registered at startup from
   the camera count, owned by the scene. No config key. Alternatives: `cameras[].fit` read at boot;
   `/gl/camera/<n>/...`.
5. **Lua shapes are in screen space**: `lua_shape` and `lua_bezier` points are screen 0-1, so a
   shape at `mouseX(), mouseY()` sits under the cursor whatever the placement, a cue's drawing does
   not move when `/video/source` switches, and a project with no camera draws as now. A new global
   `cameraToScreen(x, y)` takes a point in the analysed frame's 0-1 (as contour points are) to
   screen 0-1, for drawing at a CV position. Alternatives: keep camera space and add
   `screenToCamera` for the mouse; a per-drawable `/gl/lua_shape/space camera|screen`.
   **Amended 2026-11-28, while building** (agreed: "(b) is the way to go for sure"): Lua sees no
   contour points; its only camera positions are the analysis getters (`centroid_y`, `center_y`,
   `start_centroid_y`), which are Y UP (`1 - y / height`). So `cameraToScreen` takes a position as
   the analysis reports it, Y up, and returns screen 0-1, Y down: `cameraToScreen(
   analysis:centroid_x(i), analysis:centroid_y(i))` lands on the centroid. Unplaced, that is
   `(x, 1 - y)`, the identity placement. Not taken: Y down as first written (every caller passes
   `1 - y`, and forgetting draws upside down with no error); flipping the getters to Y down
   (breaks every cue and SC mapping reading them, Y-up mappings such as height to pitch among
   them).
6. **A source with no frame yet has no placement** (its size is unknown), and its camera-space
   images show no data: today's `m_mapped == false`, now per source.

**Maps, not a placed copy (asked and answered 2026-11-28).** Texcoords are what a shader reads
with; a map is how texcoords are made for an image placed apart from the shape being drawn. A
full-screen pass (mix, user ops, lumakey, cvmask, motion, feedback) has only the quad's texcoords,
which are screen coordinates, so it needs the map whatever else is chosen. Mesh texcoords stay in
the meshes for the later shape mappings ("Texture coordinate options for textured shapes",
compositing plan), which are per vertex and are not one map of screen position.

### Not in S2

- `stretch`, today's fill-width, a flip (a negative area), rotation, a perspective or corner-pin
  placement (projection mapping).
- A placement in config.
- Lua shapes in camera space, or a space switch per Lua drawable (`cameraToScreen` instead).
- Recording (S3), views (S4).

### Decided against (S2)

- **Placing each source into a screen-sized texture once per frame**, so that every image is
  screen space and `space` and the maps go away: a pass and a screen-sized texture per source in
  use, every frame, `cv_*` and flow included; and a zoom, crop or mirror reads the scaled-down copy
  instead of the camera's pixels (a 4K camera in a quarter of the screen loses most of its detail
  before the effect sees it). Offered in chat 2026-11-28, not taken.
- Per-reader placement; keeping fill-width; a config key; Lua shapes in camera space (items 1-5).

## S2 spec (2026-11-28)

### The placement (pure, `include/ScreenFit.hpp`, unit-tested)

`Placement place(glm::vec2 image, glm::vec2 screen, glm::vec4 area, Fit fit)`, `enum class Fit
{ Fit, Fill }`. Image and screen in pixels, area in screen 0-1, top-left origin, Y down.

- **Unplaced** (`placed = false`, every other field identity / zero) when a component of `image`
  or `screen` is not positive. That is the only way to be unplaced: the area is validated at the
  parameter (below).
- `A = (area.x S.x, area.y S.y, area.z S.x, area.w S.y)`, pixels, top-left.
  `s = min(A.z / i.x, A.w / i.y)` for `Fit`, `max` for `Fill`.
  `R = (A.x + (A.z - i.x s) / 2, A.y + (A.w - i.y s) / 2, i.x s, i.y s)`: the image's rect.
- `transform` (camera NDC -> screen NDC, the convention `transform` has today): scale
  `(R.z / S.x, R.w / S.y)`, translate `((2 R.x + R.z) / S.x - 1, 1 - (2 R.y + R.w) / S.y)`.
- `screen_to_image` (mat3, screen texcoords -> image texcoords): derived from `transform` by the
  code `render` uses today (`U * A * S`), moved here, not rewritten.
- `bounds` (vec4, min.xy max.xy in image texcoords): the area in image texcoords clamped to 0..1,
  `((A.x - R.x) / R.z, (A.y - R.y) / R.w, (A.x + A.z - R.x) / R.z, (A.y + A.w - R.y) / R.w)`.
  Under `Fit` it is 0..1; under `Fill` it is where the area crops. Every inside test reads it.
- `scissor` (ivec4, GL bottom-left origin, pixels): `A` flipped to `(A.x, S.y - A.y - A.w, A.z,
  A.w)`, each edge rounded to the nearest pixel, intersected with the screen.
- `to_screen` (vec4, scale.xy offset.xy): camera 0-1 -> screen 0-1, both top-left, Y down:
  `(R.z / S.x, R.w / S.y, R.x / S.x, R.y / S.y)`. What `cameraToScreen` applies.
- Checks the tests pin: the whole-screen area with the screen's aspect gives the identity transform
  and bounds 0..1 under either fit; area `[0.25, 0, 0.5, 1]` with a 64x128 image on a 128x128
  screen gives today's `half` (`scale(0.5, 1, 1)`).

`cameraToWindow` is unchanged (it takes a transform).

### The scene

- **Parameters**, registered by `setCameraCount(n)`'s count, for each id 0..n-1:
  `/video/<id>/fit`, a `param::Choice` of `fit`, `fill` (default `fit`); `/video/<id>/area`, a
  `param::FloatArray` of four (default `0 0 1 1`, slider range 0-1). A set of `area` with other than
  four values, or with `w` or `h` not above 0, is refused with a warning naming the address and the
  values; `x` and `y` take any value (an area may sit partly off the screen).
- **`setAnalysisCamera(int camera_id, glm::ivec2 size)`**: the camera that the display frame, the
  CV textures, the flow field and the geometry come from, and the display frame's size. A size with
  a zero component is "unknown" (unplaced). Replaces MainProcess's `m_picture_size`.
- **Placements are computed in `render(dt)`, every frame**, from the parameters, the screen's size
  and each image's size: the analysed one from `setAnalysisCamera`, `camera_<n>` from its slot's
  texture. No change detection.
- **`TexRef` gains `glm::mat3 map` and `glm::vec4 bounds`**, filled by `resolveTex` for a
  camera-space image from its source's placement. A camera-space image whose source is unplaced
  resolves as no data (`channels = 0`), which replaces each reader's `space == 0 && !m_mapped`
  check. `m_screen_to_cam` and `m_mapped` go; the motion mask and the loop's step test the analysed
  placement's `placed`, and `m_vel_to_screen` comes from the analysed placement's transform.
- **Every shader input that has a space gets a map and bounds beside it**, replacing the shared
  `screen_to_cam` and each `0..1` inside test: fill (`fill_map`/`fill_bounds`, `mask_map`/
  `mask_bounds`), mix (`a_`, `b_`, `mask_`), lumakey (`in_`), cvmask and motion (the analysed
  placement), feedback (the field, the analysed placement), the ISF prelude (`_isf_map0..7`,
  `_isf_bnd0..7`, replacing `_isf_screen_to_cam`; no user file reads it, checked). Fill's
  camera-space image is read at `fill_map * (gl_FragCoord.xy / fill_screen_size)`, not `Texcoord`
  (item 1).
- **Drawables are screen space or camera space**, a fixed flag set at registration: screen space
  are the four layers, `lua_shape` and `lua_bezier`; camera space is everything built from the
  analysis or showing `camera` (`frame`, contour, hulls, min rect, defects, ...). The renderer
  draws a screen-space drawable with the identity transform and no scissor, and a camera-space one
  with the analysed placement's transform, scissored to its `scissor`; it skips camera-space
  drawables while the analysed source is unplaced (today they draw with the identity).
- **Layers always cover the screen** and read a camera-space image through its map and bounds, so
  `FillShaderSpec`'s `full_window` goes (see Raised while writing, 1).
- **Lua shapes**: `applyLuaGeometry` builds the points as screen 0-1 against a unit frame
  (`half_w = half_h = 0.5`), so NDC is `(2x - 1, 1 - 2y)`; `m_cached_half_w`/`_h` go, and
  `m_cached_resize_factor` if this was its only reader.
- **`RenderContext.pictureAspect`** (the `frame`'s vignette) is the analysed image's aspect,
  computed directly (fit and fill keep it).
- **`analysedPlacement()`** returns the analysed source's `Placement` as of the last `render`.

### CV and MainProcess

- **The analysed camera's id travels with the display frame.** `cvglCV::processFrame` takes the
  camera id; it is kept beside `m_frame_back_time` and swapped with it; `analysisFrameCamera()`
  returns the front's. `processFrame` passes its `camera_id`. So the placement changes when the
  displayed frame changes camera, not when `/video/source` is set.
- `takeNewFrame`'s new-frame branch calls `m_scene->setAnalysisCamera(m_cv.analysisFrameCamera(),
  {cols, rows})` where it set `m_picture_size`. `pictureTransform()` and `m_picture_size` go;
  `render(dt)`.
- The inspector gets `cameraToWindow(analysedPlacement().transform, ...)`.
- After `render`, `Utility_FFI::setCameraToScreen(to_screen)` publishes the analysed placement's
  `to_screen` under a mutex (four floats; a cue tick may run on another thread, as for the mouse).
  `cameraToScreen(x, y)` returns two numbers. Before anything is published, and in `lua_cli`, it
  is the identity (see Raised while writing, 4).

### Tests

- Unit (`test_screen_fit`, extended): the checks under "The placement", plus `Fill` of a 2:1 image
  in a square screen (bounds x 0.25..0.75), `Fill` in area `[0, 0, 0.5, 1]` (bounds clipped by the
  area), a zero image (unplaced), the scissor of an area at the top (GL bottom-left origin), and
  `to_screen` agreeing with `transform` at three points.
- GL, on a 128x128 screen:
  1. `camera_1` from a 2:1 frame on a layer, default `fit`: y 0.1 and 0.9 clear, 0.5 coloured;
     `/video/1/fit fill`: y 0.1 coloured.
  2. `/video/1/area 0 0 0.5 1` with `fill`: x 0.25 coloured, x 0.75 clear (the area clips).
  3. Analysed area `0 0 0.5 1`: a `lua_shape` at screen x 0.75 is still drawn at 0.75.
  4. Analysed `fill` in area `0 0 0.5 1`: a contour spanning the image draws nothing right of
     x 0.5 (the scissor).
- **Existing tests keep every number.** `render(transform, dt)` becomes `render(dt)` with the
  placement set through the parameters and `setAnalysisCamera`, whose size need not be the test
  frame's (only its aspect is read). Equivalents on a 128x128 screen: identity = the default with a
  square size; `half` = area `0.25 0 0.5 1`, size 64x128; `leftHalf` = area `0 0 0.5 1`, size
  64x128; `lb` (`scale(1, 0.5)`) = area `0 0.25 1 0.5`, size 128x64; `scale(0)` (unmapped) =
  `setAnalysisCamera(id, {0, 0})`. A test reading `camera_<n>` that relied on the analysed
  transform sets camera n's area instead. An assertion that cannot keep its number is reported, not
  edited.

### Docs on landing

- `CHANGELOG.md`: `/video/<n>/fit` and `/video/<n>/area`; a camera of another aspect is now fitted
  (bars) instead of filling the width; `lua_shape`/`lua_bezier` points are screen 0-1 (breaking for
  a cue drawing at CV positions: `cameraToScreen`); `cameraToScreen`.
- `ARCHITECTURE.md`: `render(dt)` and `setAnalysisCamera`; the layers-and-fills paragraph ("a
  camera-space tex is placed by `transform`"); "through `screen_to_cam`" (grep); the §2 summaries.
- `CLAUDE.md`: grep for `transform` and `screen_to_cam` in the summary.
- `lua-lib/cvgl_annotations.lua` and `.luarc.json`: `cameraToScreen`; the `mouseX` note.
- `docs/compositing-framework-plan.md`: at G2-tex item 10 and "Several video sources", that the fit
  per source is output-plan S2.
- This doc: S2 as built, Staging.

### Raised while writing (agreed 2026-11-28)

2-5 agreed as written ("agreed, take 2-5 as written").


1. **Layers cover the screen and read through the map** (agreed 2026-11-28: "that makes sense then
   for the split"). The split: layers and the analysis drawing are the screen-based side, an image
   revealed where its source sits; Lua objects are where images will be attached by their own
   texcoords (transitions, effects, projection mapping; "Texture coordinate options", compositing
   plan, not designed), so texcoords belong to them rather than to layers. One read path for every
   camera-space image, and the renderer needs no per-layer transform. Not taken: quads placed by
   their source's transform with 0-1 texcoords (which chat had said "can stay"), with a per-layer
   transform chosen each frame by the image the layer shows.
2. **The area clips.** An image under `fill` in a partial area is cut at the area's edge (bounds),
   and camera-space drawables are scissored to the analysed area, or split screen spills one camera
   over the other. Under `fit` neither cuts anything.
3. **`area` validation**: `w` and `h` above 0, `x` and `y` unrestricted. A negative size (a flip)
   is refused rather than mirroring, which would also mirror the contours (Not in S2).
4. **Unplaced gives the identity** for `cameraToScreen` and the inspector (nothing to place, no CV
   data yet), and camera-space drawables are skipped rather than drawn with the identity.
5. **Known edges, accepted:** at a camera switch, the old camera's last contours (analysed
   asynchronously) can be drawn through the new placement for one frame; and `camera` frozen by
   `/video/enable 0` across a switch is placed by the new camera.

## S2 as built (2026-11-28)

Built to the S2 spec. `lua_core`, `lua_cli` and `cvgl_tests` build; `cvgl_tests` passes with no
FAIL or SKIP, including the placement checks added to `test_screen_fit` and S2.1 to S2.6 in
`test_gl_chain`. Where the build went beyond or apart from the spec:

- **Every `space` field is gone**, not only the ones the spec names: `TexRef.space`, the fill's
  `space` and `mask_space`, mix's `a_`/`b_`/`mask_space`, lumakey's `in_space` and the prelude's
  `_isf_sp0..7`. With a screen-space image reading the identity map, nothing was left to read one.
  A screen-space `TexRef` has no bounds (unbounded), so a user operation reading past its edge
  gets the texture's wrap mode as before.
- **`param::Choice` does not refuse an unknown value** (its choices only feed the UI), so
  `/video/<n>/fit` refuses it in its own setter, and `area` its bad values, each with a warning on
  stderr that leaves the old value. The setters run on the OSC thread, so they print directly
  instead of through `warnOnce`, whose set is the GL thread's.
- **The camera-space drawables** are `frame` and everything `cvglContourGeometryExtractor` builds
  from the analysis: `auto_contour`, `auto_hull_filled`, `auto_hull`, `auto_min_rect`,
  `defect_lines`, `defect_dots`. Screen space is the four layers, `lua_shape` and `lua_bezier`.
  The flag is `DrawableConfig::camera_space`, set at registration.
- **Scissor** is enabled only around a camera-space drawable and disabled after the draw loop;
  every framebuffer they draw into (the screen, the chain targets) is screen-sized.
- A `camera_<n>` with no placement entry resolves as unplaced (no data).
- **`cameraToScreen` takes Y up** (item 5, amended): it flips Y before applying the analysed
  placement's `to_screen`, so an unplaced source gives `(x, 1 - y)`. `proj/basic-test/cue_1.lua`,
  the one cue that drew a shape at CV positions (through the centroids, upside down until now),
  goes through it.
- **Tests added** beyond the spec's four: S2.5 (an unknown analysed size draws no contour, a known
  one does) and S2.6 (a bad fit, a zero-width area and a three-value area are refused, the old
  value stays). The existing tests keep their numbers through `placeAnalysed`, which turns each
  old transform into an area and a size on the 128x128 screen; test 19 sets camera 1's area.
  The namespace assertion "every address cvglScene registers starts with /gl/" was amended to
  allow exactly `/video/<n>/fit` and `/video/<n>/area` (S2 item 4 puts them in the scene), and fails if one is missing.

## S3: recording (agreed 2026-11-28)

**Agreed (2026-11-28), all as recommended** ("your suggestions all seem right to me"):

1. **What is recorded: the screen**, as resolved after `render`, at its own size: what the window
   shows minus the GUI and the bars. Alpha dropped (as over black). While `/anim/black` is on,
   black frames are written (what the audience sees; the screen texture itself keeps its last frame).
2. **Readback without waiting:** a ring of 3 pixel-pack buffers; each frame read into one with a
   fence, collected when the fence has signalled (normally 1-2 frames later). The render never waits
   on the GPU. GL 3.2 core (macOS) has the fences. Alternatives: synchronous `glReadPixels` (stalls
   every frame); Syphon (shares the texture with another app, no readback here; macOS-only and the
   recording lives elsewhere: an output of its own later, not the way to record).
3. **Encoder: raw frames piped to an `ffmpeg` child process.** Codec choice (ProRes through
   `prores_videotoolbox`, H.264/HEVC through VideoToolbox, FFV1), row flip and colour tagging in
   ffmpeg, encoding outside the process. The cost is a runtime dependency on the `ffmpeg` binary:
   Homebrew's OpenCV already depends on the `ffmpeg` formula (its `libavcodec`), which installs the
   binary, so nothing new is installed. Alternatives: `cv::VideoWriter` (already linked, with
   libavcodec and AVFoundation; codec only by fourcc, quality only through an environment variable,
   a BGR conversion per frame); AVAssetWriter in Objective-C++ (no binary, macOS-only, most code).
4. **A config key names a preset**: `prores` (the default, ProRes 422 HQ) or `h264`. Fragmented
   `.mov`, so a crash keeps the file readable up to its last fragment (ProRes is all keyframes); a
   normal quit closes ffmpeg's input and waits for it. The key's shape goes in the spec (a config API
   change, agreed in principle). Alternatives: one fixed codec, no config; raw ffmpeg arguments in
   config.
5. **A fixed output rate**: each output frame takes the latest frame rendered by its time on the
   render clock, a repeat when the render is slow, a skip when fast. The duration is always right,
   so it lines up with audio started at the same moment, and only frames that will be kept are read
   back. Alternatives: one rendered frame per video frame (wrong duration whenever the loop is not
   the nominal rate: 120 Hz ProMotion, a slow frame); variable rate with timestamps (through a
   pipe they are taken on arrival, after the queue, so they jitter).
6. **A bounded queue; the render never blocks.** A dropped frame becomes a repeat of the one before,
   counted and reported at stop. ffmpeg dying or a full disk stops the recording with a red message;
   the show goes on.
7. **`/anim/record`**, a `param::Bool` beside `/anim/black`, so OSC, the panel and cues get it (the
   panel dropped while writing the spec: "Raised while writing" 1 under "S3 spec"). Each
   start opens a new `<project>/recordings/<date-time>.mov` beside `logs/` (no config key); the path
   is printed at start, frame and drop counts at stop.
8. **An indicator in the GUI** ("REC 0:12"). Not in the screen, so never in the recording.

**Also agreed (2026-11-28, both as recommended):**

9. **The output rate is a key** in item 4's config block, default 60 (30 halves the readback and the
   disk). Alternative: a fixed 60 with no key.
10. **Cmd+R toggles `/anim/record`**, an app shortcut like Cmd+F (eaten, never reaches a cue). Cmd+R
    was free (`kAppShortcuts`: C, A, F, W, P; Cmd+C saves the camera frame, not the screen).
    Alternative: no shortcut (OSC, the panel and cues only).

Even dimensions: ProRes needs an even width, H.264 (4:2:0) an even width and height; an odd screen
size is refused when recording starts. A spec detail.

### Not in S3

- Audio: SuperCollider's, recorded there. Later: `/anim/record` also starts SC's recording, so the
  two line up.
- The readback's other use, feeding GL into CV (compositing plan, To explore later).
- Syphon; a recording size other than the screen's (the screen size is the knob); views (S4).

### Decided against (S3)

- Synchronous readback; Syphon as the way to record; `cv::VideoWriter`; AVAssetWriter (item 2-3).
- One fixed codec with no config; raw ffmpeg arguments in config (item 4).
- One rendered frame per video frame; variable rate with arrival timestamps (item 5).

## S3 spec (2026-11-28)

Built on items 1-10 above; item numbers refer to them. Line numbers are as of e15cff1. Recording is
macOS-only: both presets are VideoToolbox encoders and the child process uses macOS spawn
extensions; elsewhere a start is refused (`[record] recording needs macOS (VideoToolbox)`).

### Measured while writing (ffmpeg 9.0.2, Homebrew, this machine)

- Raw BGRA 1920x1080 through a pipe into the ProRes preset: 600 frames in 1.2-1.3 s, about 460 fps;
  the H.264 preset the same; the test generator alone 0.38 s. So the encoder runs at about 7x the
  60 fps it has to sustain at 1080p. Not measured at 4K.
- Killed with SIGKILL at 3.5 s, a fragmented .mov with 1 s fragments reads in AVFoundation
  (`avmediainfo`) as 3.000 s, ProRes and H.264 alike: a crash loses at most the fragment in progress.
- Both presets round-trip black, white, grey 0x80, pure red and pure green to within 2/255 (ProRes
  decodes 2 low: 0xFD for 0xFF, 0x7E for 0x80). The colour tags read back bt709 primaries, transfer
  and matrix, limited range.
- Both ignore alpha: a red pixel with alpha 0 records red. So the recording is the RGB channels as
  they are, which is what the window shows (the blit to framebuffer 0 copies them, and the window is
  opaque).
- `prores_videotoolbox` refuses BGRA tagged with a range (`Could not get pixel format for color
  format 'bgra' range 'tv'`), so its `setparams` names none; VideoToolbox converts to limited range
  itself.
- ProRes HQ at 1080p60 on the test pattern: 182 Mbit/s, about 1.4 GB a minute.

### Config (items 4, 9)

- `ConfigLoader::parseRecord`, in the style of `parseScreen`: `"record"` must be an object with the
  keys `codec` and `rate`, both optional; any other key is FATAL, naming it. `codec` is `"prores"`
  or `"h264"` (anything else, a non-string included, is FATAL listing the two). `rate` is an integer
  from 1 to 240 (`59.94`, `"60"`, `0` or `241` is FATAL; above 240 is a typo, not a rate).
  Example: `"record": { "codec": "h264", "rate": 30 }`.
- `AppConfig` gains `std::string record_codec = "prores"; int record_rate = 60;`, read only by the
  recorder's constructor.

### The schedule and the presets (`include/Recording.hpp`, unit-tested)

- `long recordFramesDue(double now, double t0, int rate)`: `floor((now - t0) * rate + 0.5) + 1`,
  with `now >= t0`. This is the number of output frames due by an update at `now`, where `t0` is the
  recording's first update. Frame k's time is `t0 + k / rate`. An update takes every frame that has
  become due since the update before it. The `+ 0.5` is a half-frame guard (Raised while writing
  2). With it, a loop running at the output rate takes exactly one frame per update as long as its
  jitter stays under half a frame. Without it, an update that comes a hair early skips a frame and
  the next update repeats one.
- `std::vector<std::string> recordFfmpegArgs(const std::string &codec, int width, int height,
  int rate, const std::string &path)`: the arguments after the program name:
  `-hide_banner -loglevel error -nostats -n -f rawvideo -pix_fmt bgra -s <W>x<H> -r <rate> -i
  pipe:0`, then the preset, then `-movflags +empty_moov+default_base_moof -frag_duration 1000000
  <path>`.
  - `prores`: `-vf vflip,setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709 -c:v
    prores_videotoolbox -profile:v hq`.
  - `h264`: `-vf vflip,scale=out_color_matrix=bt709:out_range=tv,format=nv12,setparams=
    color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv -c:v h264_videotoolbox -q:v 65
    -g <rate>`. That is a keyframe every second, so each 1 s fragment can start on one. It measured
    about 17 Mbit/s on the test pattern at 1080p60.
  - `-n` means never overwrite. With neither `-n` nor `-y`, ffmpeg would ask on stdin whether to
    overwrite an existing file, and stdin is the frame pipe.
- `std::string recordSizeError(const std::string &codec, int width, int height)`: empty, or the
  reason: ProRes needs an even width; H.264 needs an even width and height.
- `std::filesystem::path recordingPath(const std::filesystem::path &folder, std::time_t when)`:
  `<folder>/<YYYYmmdd-HHMMSS>.mov` in local time, the same stamp the settings log uses. While that
  file exists, it adds `-2`, `-3`, ... before `.mov`. It reads the folder, so it is tested on a temp
  folder.

### The screen

- `cvglScreen::readInto(GLuint pack_buffer)`: binds the resolve framebuffer as
  `GL_READ_FRAMEBUFFER` and `pack_buffer` as `GL_PIXEL_PACK_BUFFER`, then calls `glReadPixels(0, 0,
  w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr)`. That gives bytes B, G, R, A with rows bottom
  up, which is ffmpeg's `bgra` plus `vflip`; a row is `4w` bytes, so the default pack alignment
  holds. Then it binds pack buffer 0 and framebuffer 0. It returns at once; the GPU does the copy.
- `cvglScene::screen()` returns `cvglScreen &` (`*m_screen`).

### The recorder (`include/cvglRecorder.hpp`, `src/gl/cvglRecorder.cpp`)

```cpp
class cvglRecorder
{
public:
  struct Settings { std::string codec; int rate; glm::ivec2 size; std::filesystem::path folder; };
  struct Stats { std::filesystem::path path; long frames = 0, repeats = 0, drops = 0; bool ok = false; };
  explicit cvglRecorder(Settings settings); // prints the boot line
  ~cvglRecorder();                          // finish()
  void request(bool on);                    // any thread
  bool requested() const;                   // any thread
  void update(cvglScreen *screen, double now); // main thread, once per loop
  void finish();                            // main thread, blocking
  std::optional<double> recordedSeconds() const; // main thread
  const std::optional<Stats> &lastStats() const; // main thread: the last finished recording
};
```

- **The request** is an `std::atomic<bool>`, set from any thread (OSC, a cue's tick, Cmd+R).
  `update` acts on it. The recorder sets it back to false itself when a start is refused or a
  recording fails, so the next Cmd+R starts a recording rather than stopping one that is not
  running. Its readers: `update`, Cmd+R's toggle and the tests. No parameter getter reads it.
- **States** (main thread): idle -> recording -> stopping (readbacks still pending) -> finishing (the
  writer is draining and ffmpeg is closing) -> idle. A start requested during stopping or finishing
  waits for idle, because the request stays set. So a stop followed quickly by a start gives two
  files, the second begun once the first is closed.
- **`update(screen, now)`**, in this order. `screen` is the screen rendered this loop, or null when
  the window showed black (`/anim/black`, the wait for the first camera frame).
  1. Collect: take the pending entries, oldest first, while the oldest is ready. A black entry is
     always ready; a readback is ready once its fence has signalled (`glClientWaitSync(fence, 0, 0)`).
     A ready readback is mapped (`glMapBufferRange`, `GL_MAP_READ_BIT`), copied into a free frame
     buffer, unmapped, its fence deleted, and queued for the writer.
  2. If the writer is done (it closed ffmpeg's input and reaped it, or it failed): join it, print
     the stop line, free the buffers and PBOs (and the fences of any readbacks still pending, which
     a failure leaves), and go idle. A failure also sets the request to false.
  3. Reconcile: requested and idle starts a recording. Not requested and recording stops it: nothing
     more is scheduled, later updates collect the pending readbacks, and the writer's queue is closed
     when none is left.
  4. While recording: `due = recordFramesDue(now, t0, rate)`, where `t0` is `now` at the update that
     started it, and `n = due - scheduled`. If `n <= 0`, nothing happens (no readback). Otherwise
     this loop's image is scheduled for `n` frames. A null `screen` gives a black entry, merged into
     a black entry just before it. Otherwise `readInto` a free PBO and fence it. `n - 1` is counted
     as repeats. With no free PBO (three in flight), the frames are dropped: `n` is added to the
     newest pending entry and counted as drops.
- **Start**: refused when not on macOS, when `ffmpeg` is not on `PATH` (searched at every start),
  when `recordSizeError` gives a reason, when the folder cannot be created (`create_directories`;
  the message names the folder and the error), or when `posix_spawn` fails. A refusal prints a red
  line naming the reason and sets the request to false. Otherwise:
  - The pipe gets `FD_CLOEXEC` on both ends. `posix_spawn` runs the resolved path with
    `recordFfmpegArgs`, with these file actions: the read end to 0, `/dev/null` to 1, and 2
    inherited (`posix_spawn_file_actions_addinherit_np`).
  - Spawn attributes: `POSIX_SPAWN_CLOEXEC_DEFAULT`, so nothing else of the app's leaks into ffmpeg
    (an inherited UDP socket in an ffmpeg still closing its file would keep the OSC port bound
    against the next launch). And `POSIX_SPAWN_SETPGROUP` with group 0, its own process group: a
    Ctrl-C in the terminal then reaches only the app, whose shutdown closes the file with every
    frame in it. In the shared group, ffmpeg would stop first and the app's last writes would fail.
  - The write end gets `F_SETNOSIGPIPE`, so a dead ffmpeg shows up as `EPIPE` from `write`, not
    as a SIGPIPE that ends the app.
  - It allocates 8 frame buffers and one black one (`4wh` bytes each: 8.3 MB at 1080p, 33 MB at 4K)
    and 3 PBOs (`GL_STREAM_READ`), then starts the writer thread and prints, in green,
    `[record] 1920x1080 prores at 60 fps -> <path>`.
- **The writer thread** takes the oldest queued entry and writes its buffer `count` times, each write
  whole (partial writes and `EINTR` are retried), then puts a frame buffer back on the free list.
  The queue holds at most 8 entries. An entry that does not fit (8 already queued, or a readback with
  no free buffer) is dropped: its count is added to the newest queued entry and counted as drops.
  The main thread and the writer share only one mutex, and the main thread never waits on anything
  else. When the queue is closed and empty, the writer closes the write end and waits for ffmpeg up
  to 5 s (polling `waitpid` with `WNOHANG`). If ffmpeg is still running then, it sends `SIGKILL`
  and waits again. Then it is done. On a write error it is failed (keeping the errno), discards the
  queue, closes and waits the same way, and is done.
- **The stop line** (main thread), in green when ffmpeg exited 0 and nothing failed:
  `[record] <path>: 1234 frames, 20.6 s at 60 fps; 12 repeated (render slower than 60), 3 dropped
  (recorder behind)`. Otherwise it is red with the cause added: `writing to ffmpeg failed: Broken
  pipe`, `ffmpeg exited with status 1`, or `ffmpeg did not finish in 5 s and was killed`, plus `the
  file is readable to its last whole second`. ffmpeg's own error lines appear on the terminal above
  it, since its stderr is the app's.
- **`finish()`** (at quit, and from the destructor) works like a stop that blocks. Each pending
  readback is waited for (`glClientWaitSync`, `GL_SYNC_FLUSH_COMMANDS_BIT`, 1 s; one still not
  signalled is dropped). Then the queue is closed, the writer joined (it waits for ffmpeg as above)
  and the stop line printed. From stopping or finishing it does the rest of the same; when idle it
  does nothing. GL objects are deleted, so it needs the context. The member is declared after
  `m_scene`, which comes after `context`, so it is destroyed before both.
- `recordedSeconds()`: `scheduled / rate` while recording, otherwise nullopt. `lastStats()`: set
  at each stop line. The tests read it.
- Main-thread cost per kept frame: one `glReadPixels` into a PBO, then later one map and a copy of
  `4wh` bytes. There is no GL wait. This is not measured yet; the landing measures it (Tests).

### MainProcess (items 7, 10)

- `init`: after `m_scene->init` and before `initMainParamHandlers`, `m_recorder =
  std::make_unique<cvglRecorder>(...)` with `appConfig.record_codec`, `appConfig.record_rate`,
  `m_screen_size` and `path(m_project_root) / "recordings"`. Its constructor prints `[record] prores
  at 60 fps into <folder> (ffmpeg: <path>)`, or in red `[record] ffmpeg not found on PATH:
  /anim/record will refuse to start`. Checking at boot means a missing ffmpeg shows before the
  show, not at the first Cmd+R.
- `mainParameters`, beside `/anim/black`: `param::Bool("/anim/record", "Record the screen to the
  project's recordings/ folder (1 starts, 0 stops).", nullptr, [this](bool v) {
  m_recorder->request(v); })`. It has no getter, so it is write-only (Raised while writing 1): not
  in the panel, and not in the settings dump. The OSC API listing printed at boot still lists it.
- `draw()`: `m_recorder->update(scene_drawn ? &m_scene->screen() : nullptr, glfwGetTime())` after
  the scene block, before `bindDefaultFramebuffer`. The first-frame wait path calls
  `m_recorder->update(nullptr, glfwGetTime())` before its `drawAndPoll`: the window shows black
  there, so the recording does too. `m_gui.setRecordedSeconds(m_recorder->recordedSeconds())`
  before `drawInspector`.
- `kAppShortcuts` gains `{GLFW_KEY_R, GLFW_MOD_SUPER, "cmd+r=record"}`. `handleAppShortcut` calls
  `m_recorder->request(!m_recorder->requested())` if `m_recorder` exists (the key callback is
  installed before it). It toggles the request, not the state, so two presses before the next
  update cancel out.
- `stop()`: `m_recorder->finish()` after `m_status->stop()`. SuperCollider's voices are freed
  first, so the sound stops at once, and the file is closed during the rest of the shutdown.

### cvglGUI (item 8)

`setRecordedSeconds(std::optional<double>)` stores the value (main thread). While it is set,
`drawInspector` shows red `REC m:ss` (`REC 0:12`; the minutes have no limit), first in its window,
before the Parameters separator. It sits in the inspector so Cmd+A hides it with the rest: drawn on
its own, it would be seen by the audience whenever the window is the projector output with the GUI
hidden.

### param::Bool (Raised while writing 1)

`param::Bool(address, description, get, set)` leaves `p.get` empty when `get` is empty, instead of
wrapping it. A wrapped empty getter would throw `bad_function_call` when the GUI calls it. That makes
`Parameter`'s own comment ("empty: write-only, not shown in the GUI") reachable through the helper;
the GUI and `captureSettings` already skip a parameter with no getter.

### Tests

- `test_recording` (no GL):
  - `recordFramesDue` gives 1 at `t0`, 1 at `t0 + 0.49/60` and 2 at `t0 + 0.51/60`.
  - A 60 Hz loop whose updates are jittered by up to ±0.4 frame (a fixed pattern) gains exactly one
    frame per update over 600 updates. A 30 Hz loop gains 2 per update. A 120 Hz loop offset by a
    quarter render (`(k + 0.25) / 120`) gains one every second update.
  - `recordSizeError`: prores refuses 1919x1080 and accepts 1920x1081; h264 refuses 1920x1081.
  - `recordFfmpegArgs`: each preset has its encoder and its profile or quality, h264 at 60 has
    `-g 60`, both have `-n`, `-s 1920x1080` and `-r 60`, and the last argument is the path.
  - `recordingPath` on a temp folder gives the timestamp name, then `-2` once that file exists.
- `test_record_config`, through the `ConfigLoader::load` helper: `{"codec": "h264", "rate": 30}` is
  accepted; no block gives prores and 60; `"hevc"`, `1` as codec, rate `0`, `241`, `59.94` and
  `"60"`, and an unknown key each fail.
- `test_gl_record` (hidden window; SKIP without a display or without ffmpeg on PATH):
  - Setup: a 64x48 `cvglScreen`, red on its top half and blue on the bottom (scissored clears into
    its framebuffer, then `resolve`), and a recorder at 60 into a temp folder.
  - `request(true)`, then 30 updates at `now = k/60`, then 10 with `nullptr` (black), then 10 at
    1/30 s spacing (20 frames). After each update, `glFinish` and a 5 ms sleep, so that no readback
    or queue entry is dropped. Then `finish()`.
  - `lastStats()`: ok, 60 frames, 10 repeats, 0 drops.
  - Decoded with `cv::VideoCapture` (OpenCV's ffmpeg backend reads ProRes): 60 frames; frame 0 is
    red on its top row and blue on its bottom row (the flip); frame 35 is black; frame 55 is red and
    blue again.
  - A 63x48 prores recorder: `request(true)` and one update leave `requested()` false and nothing
    in its folder.
  - Stop then start: `request(false)`, an update, then `request(true)`, and updates (5 ms apart)
    until a second file exists, up to 3 s. Both files decode.
- At landing, measured by hand rather than tested: `lua_core` on sc-dev records for a minute at the
  screen's size. The stop line should report 0 dropped. `update`'s main-thread time per kept frame,
  timed once and the timing then removed, should be under about 1 ms at 1080p. The file should open
  in QuickTime Player. The numbers go in "S3 as built".

### Docs on landing

- `CHANGELOG.md`: the `record` config block; `/anim/record` (write-only: not in the panel or the
  settings dump) and Cmd+R; `param::Bool` with an empty getter is write-only; the `recordings/` folder and
  its file names; the `ffmpeg` binary needed at runtime (Homebrew; already installed with OpenCV);
  the boot and stop lines; a crash leaves the file readable to its last whole second.
- `ARCHITECTURE.md`: the `/anim/` list (`:249`) gains `/anim/record`; the render path (the recorder
  after the scene, before present); threading (the writer thread, the ffmpeg child process); the §2
  component summaries.
- `CLAUDE.md`: under Build, the `ffmpeg` binary as a runtime dependency for recording; under
  Running, one line saying Cmd+R records the screen to `<project>/recordings/`.
- `.gitignore`: `proj/*/recordings/` (Raised while writing 3).
- This doc: "S3 as built", Staging, status.

### Not in S3 (added while writing)

- The status protocol (`docs/app-status-protocol.md`) reporting whether the app is recording.

### Raised while writing (agreed 2026-11-28)

1. **`/anim/record` has no getter: it is set, never read back.** The settings dump (Cmd+P, the
   panel's Print settings, and the autosaved `logs/cvgl-settings-*.txt`) lists every panel parameter
   that has a getter, as an `outputBundle:set` block to paste into a cue's init. Pasted there,
   `/anim/record = false` would stop a recording when that cue starts, and `true` would start one.
   Agreed: no getter, so recording is not state as far as settings go, and the panel does not offer
   it. Cmd+R, OSC and cues start and stop it; the inspector's `REC m:ss` shows it. Not taken: a
   `Parameter` field `in_settings` read by `captureSettings` (recommended at the time); skipping
   `/anim/record` by address in `captureSettings`, a special case inside a generic function.
2. **Item 5's rule, stated exactly.** "The latest frame rendered by its time" can only be decided one
   render later, so it needs every render read back, which goes against item 5's own "only frames
   that will be kept are read back". The spec takes the render nearest each frame's time instead (the
   half-frame guard). That is at most half a frame from the agreed rule, still one readback per kept
   frame, and on a steady loop at the output rate exactly one render per frame despite jitter.
   Agreed as recommended. Not taken: the literal rule, reading back every render.
3. **`proj/*/recordings/` in `.gitignore`.** A minute of ProRes HQ at 1080p60 is about 1.4 GB, and
   `git status` already lists the untracked `logs/` folders. Agreed: add the line. Not taken: leave
   recordings untracked but listed, as `logs/` is.

## S3 as built (2026-11-28)

Built to the S3 spec. `lua_core` and `cvgl_tests` build; `cvgl_tests` passes, with
`test_gl_record` running rather than skipped. Where the build went beyond or apart from the spec:

- **`Stats.frames` is the frames written to ffmpeg** (whole writes only), so the stop line's
  seconds are the file's length. The spec named the field without saying what it counts.
- **`finish()`**: a readback still not signalled after 1 s adds its count to the newest queued
  entry and is counted as dropped. A readback that does not fit the queue is dropped, as during a
  recording; `finish()` does not wait for room.
- **The writer holds one frame buffer while it writes**, so with 8 frame buffers at most 7
  readbacks queue behind it. The queue's limit of 8 is reached only by black entries.
- **ffmpeg ended by a signal** is reported as `ffmpeg ended on signal N`, beside the spec's exit
  status and 5 s kill.
- **`test_gl_record` waits 1 s after its second update.** ffmpeg's first read waits while its
  encoder opens: 110-150 ms at 1080p, measured by feeding the same arguments from a simulation
  of the queue at 60 fps. The test's updates run about 5 ms apart, so its 8 entries cover about
  40 ms, not 133 ms, and without the wait the queue filled (13-32 drops). Its last phase runs at
  `39/60 + (k + 1)/30`, which gives the 20 frames the spec states. The 120 Hz check asserts the
  alternation itself (a frame on every odd update, 121 over 240), not only the total.

Measured at landing, `lua_core` on sc-dev: the screen 1920x1080 from camera 0, ProRes at 60. The
display runs at 120 Hz, so the loop does too, and every second update keeps a frame.

- **A 62 s recording**: 3723 frames, 62.0 s, 2 repeated, 1 dropped. The file is ProRes 422 HQ,
  1920x1080, 60 fps, tagged bt709 with limited range, and 62.050 s long in both ffprobe and
  AVFoundation (`avmediainfo`). It is 3.0 GB, about 2.9 GB a minute on a camera image. The test
  pattern's 1.4 GB was low.
- **Main-thread time**, timed once and the timing then removed: `update` 0.05-0.1 ms on average;
  `readInto` plus its fence 0.04 ms mean and 0.6 ms max; the map and copy of a kept frame 0.14 ms
  mean and 0.72 ms max. The largest update, 4.6 ms, is the start (the buffer allocation and the
  spawn).
- **The one drop is ffmpeg's start.** The first recording after launch dropped one frame, at output
  frame 11 (about 0.18 s in), with 7 entries queued and no free buffer. Three later recordings in the
  same run dropped none. So the spec's "0 dropped" holds, except for one frame of the first
  recording after launch.
- **Ctrl-C during a recording**: the shutdown's `finish()` closed the file with a green stop line,
  and all 5.0 s read back. Stop then start made a new file each time, four in one run.
- QuickTime Player itself was not opened; AVFoundation, which it is built on, reads every file.

### Open: the first-recording drop (deferred 2026-11-28)

The recorder works as specified otherwise; this is parked for later, not abandoned. Judged
acceptable if it stays this rare, but worth fixing if the fix is cheap.

Measured after landing, ffmpeg alone at 1080p with the recorder's arguments, fed as fast as it
reads: it starts reading 20-40 ms after the spawn; frames 1 and 2 go at once; the write of frame 3
blocks 122-149 ms (the encoder opening), then 2-3 ms a frame. The first run after idle was the
slowest (149 ms against about 123 warm). `-thread_queue_size 64` on the input changed nothing.
So waiting for ffmpeg to be ready before recording does not help: the launch is quick, the stall
begins only once a frame arrives, and no warm-up frame can be sent without it landing in the file.

Assumed, not measured: the cold first start (about 25 ms slower) pushes the stall past the room the
queue gives (7 frames, about 117 ms at 60, less the readback lag). The 4K stall is unmeasured.

Next, when this is picked up:

1. Measure in the app: log the writer's first ~15 write durations per start, temporarily; two fresh
   launches with four starts each (sc-dev, `/anim/record 1|0` over UDP 8888). Remove the logging.
2. Then choose a fix with the numbers in hand. Candidates, none chosen: more frame buffers (12 give
   about 183 ms of room, +33 MB at 1080p, +130 MB at 4K); an ffmpeg option that opens the encoder
   before the first frame (none known yet); a throwaway encode at boot (removes only the cold
   ~25 ms).

## S4: views (agreed 2026-11-29; built, see "S4 as built")

All eight proposals agreed 2026-11-29, with the use cases and the screen model: 7 revised, the
others as refined in the chat (Agreed, below). Proposed
2026-11-28 in chat, numbered for the discussion: (1) views declared in config at boot, `"views":
[...]`, none = today's one window; (2) a region in screen 0-1, top-left origin, Y down, as
`mouseX()`/`mouseY()`; (3) the GUI always on the first view; (4) placement by hand (drag, Cmd+F);
(5) input from every view, mapped through its region; (6) cursor hidden except over the GUI's view
(as now: ImGui's backend shows it every frame, `imgui_impl_glfw.cpp:1040`); (7) the first view's
swap paces the loop, the others don't wait; (8) closing a view other than the first does nothing.
Proposed out: edge blending, warping, per-view colour, runtime views, placement in config or
remembered, a view of a target other than the screen.

Facts read before proposing: one window, one GL context (`cvglContext.cpp`); `present` blits the
screen's resolve FBO into framebuffer 0 (`cvglScreen.hpp` `blitTo`); ImGui bound to that window
(`cvglGUI.cpp:53`, multi-viewport commented out); input callbacks on that window only.

### Use cases (stated 2026-11-29)

1. **A stage monitor**: performers see the output on a monitor on stage. A view of the whole
   screen; it need not pace.
2. **Several projectors**, both definite: (i) one picture across them, side by side or
   overlapping; (ii) a different picture on each, e.g. one camera on one projector and another
   camera on the other. Not a use case: a projector running a piece of its own (own cues, own
   timeline) that only shares the camera.

### Agreed (2026-11-29)

- **One process** for every view ("i and ii are definites", then "yes wide screen"). The camera,
  its analysis, the cue and the GL objects are shared for free, and (i) needs both projectors in
  one picture anyway.
- **One wide screen, a view per projector showing its region** ("yes wide screen"). (ii) is a
  layout of the screen: each camera placed in its own area (S2's `/video/<n>/area`), each view
  showing the region its projector covers. Two 1920x1080 projectors side by side make a 3840x1080
  screen, and the recording is both side by side. Accepted with it: an effect that reads
  neighbouring pixels (displace, blur, a loop's zoom) can cross the seam between regions, and an
  effect on one projector alone is masked to its region but costs the whole width; projectors of
  different resolutions share one pixel grid, each region scaled to its view; overlapping
  projectors are twice as bright in the overlap while edge blending is out.
- **Analysis stays on one camera** ("analysis of one camera is fine for now"), the one
  `/video/source` picks. Other cameras' images are shown (`camera_<n>`, placed per source) but not
  analysed; analysing several is the compositing plan's "Later". Floated, not agreed: analyse
  several cameras as one wide image, as the screen does for projectors ("maybe we could do a
  similar wide image approach, idk tbd").
- **The loop is paced by a projector's display link and presents on the tick** (proposal 7
  revised, "ok let's go for a", 2026-11-29). The loop waits for that display's CVDisplayLink tick,
  blits the frame already rendered into every view and swaps (no swap waits), then renders the
  next frame. The hand-off to the display then sits ~1 ms after the tick whatever the render
  takes, where probe 4 found every frame shown once. (Refined in the S4 spec, Raised 7: the blits
  moved before the wait, so only the swaps follow the tick.) Accepted with it: one refresh more between
  camera and light (16.7 ms at 60 Hz), "noticeable from an HCI standpoint", hopefully not to the
  audience. Which projector paces is the config's choice (`paces`, below). Open: what the other
  shows (two outputs not on one clock drift apart; not measured). Floated, not agreed: start
  rendering as late before the next tick as the measured render time allows, cutting the added
  latency toward the render time.

Proposals 1-6 and 8, as recommended in the chat ("i agree with all of your suggestions here",
2026-11-29):

- **Views are declared in config at boot, under `screen`** (1). A view is a region of the screen:
  ```json
  "screen": { "size": [3840, 1080],
              "views": [ { "name": "operator" },
                         { "name": "left",  "region": [0,   0, 0.5, 1], "paces": true },
                         { "name": "right", "region": [0.5, 0, 0.5, 1] } ] }
  ```
  `name` is the window's title, which is how the windows are told apart while placing them.
  `region` defaults to the whole screen. `paces` marks the view whose display paces the loop: at
  most one view, the first when none does. No `views` is one view of the whole screen that paces:
  today's app, on the same path. `ConfigLoader` admits `views` beside `size` in `screen`.
- **A region is `[x, y, w, h]` in screen 0-1, top-left origin, Y down** (2): the units of S2's
  `area` and of `mouseX()`/`mouseY()`. A view shows its region scaled to fit its window,
  letterboxed as `present` does today.
- **The GUI is on the first view** (3). ImGui stays bound to that one window, multi-viewport off.
  The inspector's camera overlays (`cameraToWindow`) take that view's region into account.
- **Placement by hand** (4): each view dragged to its display; Cmd+F and Cmd+W act on the focused
  view. **The display link follows the pacing view's window**: made for the display that window is
  on, made again when it moves. So until placed, the loop paces by whatever display the pacing view
  sits on, and an unplugged projector takes the pacing with its window (macOS moves it) rather than
  stopping it. Accepted: every boot is a drag and a Cmd+F per view.
- **Input from every view** (5). Keys from every view: GLFW sends keys only to the focused window,
  and Cmd+F gives a projector's view the focus, so keys from the first view alone would go deaf
  once placed. Clicks and cursor position are mapped through the view's region: a click at the
  centre of `right` above is `mouseX() = 0.75`. ImGui's want-keyboard / want-mouse is consulted
  only for events from the GUI's view, so a focused inspector field does not eat a key typed into
  a projector's view. Accepted: over a view's letterbox bars, positions past its region spill into
  the neighbouring region's coordinates.
- **The cursor is hidden over every view but the GUI's** (6); over the GUI's view, as today
  (ImGui's backend shows it every frame, `imgui_impl_glfw.cpp:1040`, and touches only its own
  window).
- **Closing a view other than the first is refused** and the window stays (8); closing the first
  quits, as today. Cmd+Q should quit from any view, GLFW's Cocoa backend turning Quit into a close
  request on every window: from memory of its source, not checked; confirm when built.
- **Out, confirmed**: edge blending, warping, per-view colour, runtime views, placement in config or
  remembered, a view of a target other than the screen.

### Decided against (S4)

- **A process per projector**, the second getting the first's camera (asked 2026-11-29, answered
  one process). Frames would cross processes (IOSurface/Syphon, new), the analysis would run twice
  or its results be sent across (a new protocol), two cue runners kept in step (cue changes, key
  presses, the one OSC listen port), and the pictures would drift apart with no shared frame tick
  (feedback, randomness, motion across projectors). It would buy isolation from a crash or shader
  hang, and each process pacing its own display.
- **Several screens, each its own size**, for (ii): the cleanest separation, but every target, the
  loop, the placements and the chain are made against one screen.
- Not now, kept as the fallback if the seam matters: **a view of a target other than the screen**,
  for (ii). Each picture's effects stay inside it, but targets are the screen's size, not
  antialiased and not recorded.
- **Rendering on the tick** (choice (B), 2026-11-29): no added latency, but the hand-off moves with
  the render time, and 4-8 ms after the tick gave the hold-then-skip beat in 5 of 6 runs (probe 4).
- **Vsync on the first view** (proposal 7 as first proposed; (a) of the 2026-11-29 chat): on the
  projector two thirds of refreshes skip (probe 3).
- **`views` at the top level** of the config: a view is a region of the screen.
- **Regions in screen pixels** (`[1920, 0, 1920, 1080]`): exact side by side and easier for an
  overlap, but a second unit beside S2's `area` and the mouse.
- **The GUI's view named by a key** (`"gui": true`), **or ImGui multi-viewport** (the inspector
  as its own OS window).
- **Placement remembered at quit**: wrong as soon as the set of displays changes. Not now, and
  addable later without changing the rest: **placement in config** (`"display": "<name>"`,
  fullscreened at boot); two identical projectors share a name, and display indices change across
  reboots.
- **Mouse from the GUI's view only**: costs the same as every view, and the operator's view may be
  a small window.
- **Cursor visible over every view** (it would show in the projection), **or hidden over the GUI's
  view while the inspector is closed** (a change from today; a cue played with `mouseX()` on the
  operator's view wants the cursor seen).
- **Closing any view quits** (a stray click ends the show); **closing hides the view** (with no
  runtime views it cannot come back).

### Probe (measured 2026-11-28)

A standalone GLFW 3.5.1 program, not the app: window A renders a colour coded by frame number into
a texture and blits it to its window; window B, whose context shares A's objects, blits the same
texture through its own FBO. Displays: built-in Retina 120 Hz (1512x982 points, scale 2), BenQ
PD2700U 60 Hz (1920x1080 points, scale 2). 4-6 s a case, the first 1.5-3 s discarded.

- **The shared texture works.** B showed the current frame in every frame read (300 of 300) with
  only a `glFlush` in A after rendering; the same with a fence, and with B on the other display
  (298 of 298). The readback was checked in the same run: A's own back buffer read the current
  frame every time.
- **A view's present is cheap**: switching context, blitting and swapping without vsync took
  0.3-0.6 ms mean, p95 up to 3.4-3.9 ms with B on the 60 Hz display.
- **Vsync on two views compounds.** Both waiting, one display: 64 Hz, p50 16.6 ms (half the
  rate). Two displays: 85 Hz.
- **A swap that waits does not lock the loop to its display.** B on the 60 Hz display pacing,
  A not waiting: 95 Hz windowed, 90 Hz with B in native fullscreen. So choosing "the display that
  paces" by which window waits does not work.
- **One window does not pace evenly either.** With vsync, periods split between 8.3 and 16.7 ms,
  79-83 Hz mean over five repeats. A readback every frame made it a steady ~119 Hz. Not S4's own
  question, but the app's loop rate outside a recording is unmeasured.
- **The pacing window minimized, or in another Space** (a view fullscreened on the same display):
  exactly 60 Hz; macOS throttles the swap.
- **The pacing window covered by another window in the same Space: the loop spins**, ~1800 Hz,
  swap 0.24 ms. Measured with the probe's own window B on top; covering by another app's window
  not measured. This applies to today's single window as well.

Bearing on proposal 7: vsync on every view is out (it halves the rate); a key choosing the pacing
display is out (it does not lock). Vsync on the first view alone works but spins when that view is
covered, so it needs a guard (a minimum loop period, say) or another pacing source. To discuss.

Bearing of the use cases (2026-11-29): the display that should pace is a projector, while
proposals 3 and 7 put the GUI and the pacing on the same first view, the operator's. Locking the
loop to a projector is what a waiting swap cannot do (above), so the candidate is the display's
own refresh signal (CVDisplayLink), measured in probe 2 below. The other candidate of the
2026-11-29 chat, (a): vsync on the first view plus a minimum loop period against the
covered-window spin.

### Probe 2: pacing by a display's refresh signal (measured 2026-11-29)

Standalone again (GLFW 3.5.1, same two displays). Window A on the built-in display, B on the BenQ,
C a plain window placed over A to cover it. In the link cases no swap waits (interval 0 on every
window): the loop waits on a condition variable that a `CVDisplayLink` callback for the chosen
display notifies. 5 s a case, the first 2-3 s discarded. Known answers in the same run: the
single-window baseline twice (85.2, 83.9 Hz, as probe 1's 79-83), and C covering a vsync-paced A
spins (1570 Hz), so C does cover.

| Case | Loop | Period ms p05 / p50 / p95 / max |
|---|---|---|
| 1 window on the BenQ (60 Hz), vsync | 75.6 Hz | 1.91 / 16.45 / 17.65 / 21.36 |
| vsync B only, B fullscreen on the BenQ | 80.8 Hz | 2.75 / 14.51 / 16.92 / 19.24 |
| link BenQ, A + B, no swap waits | 60.0 Hz | 15.88 / 16.67 / 17.47 / 17.66 |
| link BenQ, B fullscreen | 60.0 Hz | 15.87 / 16.67 / 17.42 / 17.65 |
| link BenQ, A covered by C | 60.0 Hz | 15.87 / 16.66 / 17.62 / 17.66 |
| link BenQ, A minimized | 60.0 Hz | 15.81 / 16.67 / 17.62 / 17.65 |
| link built-in (120 Hz), A + B | 120.0 Hz | 8.22 / 8.33 / 8.44 / 9.34 |
| link built-in, 1 window | 120.0 Hz | 8.12 / 8.33 / 8.58 / 9.36 |

- **A waiting swap does not pace even alone on a 60 Hz display**: 75.6 Hz, a quarter of the
  periods under 6 ms. So today's single window on a projector is unevenly paced too (probe, not
  the app).
- **The link paces at exactly the chosen display's rate**, one loop per tick in every link case
  (ticks skipped 0, waits timed out 0), the loop awake 0.01 ms after the callback. The +-0.8 ms
  spread is the callback's own timing.
- **Covered or minimized, the link keeps the rate**: no spin, no throttling to another rate.
- **It also makes the 120 Hz display even** (8.33 ms, against probe 1's 8.3/16.7 split).
- Swaps that do not wait cost 0.1-1.3 ms each.
- `CVDisplayLink` is deprecated from macOS 15 (built with `-Wno-deprecated-declarations`).

**Watched** (B fullscreen on the BenQ, a white bar moving a fixed step per frame, 12 s a case):
CVDisplayLink "a bit of jitter"; vsync on A or on B (93, 86 Hz) "slightly more blurry" with
"some slight jumps". A doubled or skipped frame is what the jumps look like: the BenQ shows an
uneven subset of 86-93 frames a second.

**The macOS 14 display links** (`NSScreen`'s and `NSView`'s `displayLinkWithTarget:selector:`, a
`CADisplayLink`): made on the main thread, added to a run loop on a thread of their own, notifying
the same condition variable, so the loop is unchanged. CVDisplayLink rerun in the same batch as the
reference (15.74 / 16.67 / 17.58).

| Case | Loop | Period ms p05 / p50 / p95 / max |
|---|---|---|
| NSScreen link BenQ, A + B | 60.0 Hz | 16.65 / 16.67 / 16.69 / 16.72 |
| ... B fullscreen | 60.0 Hz | 16.63 / 16.67 / 16.70 / 16.76 |
| ... A covered by C | 60.0 Hz | 16.64 / 16.67 / 16.69 / 16.71 |
| ... A minimized | 59.6 Hz | 16.63 / 16.67 / 16.71 / 34.24 (one tick skipped) |
| NSView link on B (BenQ), A + B | 60.0 Hz | 16.63 / 16.67 / 16.71 / 16.72 |
| ... B fullscreen | 60.0 Hz | 16.63 / 16.66 / 16.70 / 16.71 |
| NSView link on A (built-in), A covered | 120.0 Hz | 8.29 / 8.33 / 8.37 / 8.45 |
| NSView link on A, A minimized | **no ticks** | the loop ran on its 100 ms wait timeout |

- **The new links' loop is 30 times steadier than CVDisplayLink's**: +-0.03 ms around the period
  against +-0.9 ms. It did not look smoother (watched, below): even loop timing is not even display.
- **An NSView link follows its window**: B moved from the BenQ to the built-in mid-case went from
  60.0 to 120.0 Hz with nothing retargeted. An NSScreen link stays on its screen (60.0 before and
  after the same move).
- **An NSView link stops while its window is minimized**, and keeps running while covered. An
  NSScreen link keeps running in both.
- The covering window's known answer (a vsync-paced A under C spins) is from the CVDisplayLink
  batch, same code; not rerun with these.
- Building it in: the library's glob takes `src/*.cpp` only, so an `.mm` needs a glob change
  (`camera_probe.mm` is a tool target of its own).
- Probe source: `.claude/probes/probe_pacing.mm` (untracked), modes `measure`, `measure2`, `watch`,
  `watch2`; probe 1 beside it, `probe_views.cpp`.
- Not measured: two external displays (the pictures of a wide screen across two projectors), where
  only one display can pace and the other takes frames at its own refresh.

**Watched, second batch** (same bar): CVDisplayLink, B fullscreen, "smooth that time"; NSScreen
link, B fullscreen, "many ghost lines"; through the `measure2` cases (mostly B windowed on the
BenQ, every link kind) "many little jumps in the movement, vs the laptop screen which was smooth".
So the BenQ showed uneven motion under every pacing tried, windowed, while the built-in looked
smooth throughout.

The ghost lines, described: "a semi opaque bar to the right of the main bar, or maybe two bars
moving with some overlap in the middle (vertically, not tearing)", the right edge "flashing
slightly", consistently; "the overall movement was smooth but it was flashing with the motion
blur, whereas that time the blue was very smooth and had no extra flashing". Checked against a
known source on the BenQ (testufo.com in Safari): its 60 Hz bar is smooth ("sometimes the 60hz
image jumps, but I think it is due to my eyes catching up"), and **its 30 Hz bar "has the ghost
motion blur I am describing"**. So the eye and the BenQ do tell 60 from 30, and under the NSScreen
link, B fullscreen, the BenQ looked like 30 distinct frames a second, consistently, while the loop
made 60 evenly: about every other frame not shown, each shown one held for two refreshes (read
from the look, not measured). Even loop timing at a bad phase is evenly bad.

### Probe 3: what the projector shows, filmed (measured 2026-11-29)

The eye and the loop timings disagreed, so the light itself was measured: a phone filming the
BenQ in slow motion (240 fps, 1080p, the original file with real-time timestamps). The probe's
`phone` mode draws two ArUco markers and a strip carrying the case id and the shown frame number
(Gray code, each bit over its complement); `phone_decode.py` finds the strip in every video frame,
reads the number, and classes each refresh by how far it moved: 1 a new frame, 0 the previous one
held, 2+ frames skipped. The decoder was checked first on a synthetic video (keystone, noise, an
LCD slower to darken than to brighten, known holds and skips: all read exactly), and it fails that
test when given the wrong refresh period or no Gray decoding. 12 cases of 10 s, ~6 s of each
analysed.

**Known answers, same take**: a new frame every 30th tick reads as 30-refresh holds exactly; a new
frame every 2nd tick as `1010` exactly; +2 per tick as `2222` with one hold+skip pair in 366
refreshes (a real one, see below). The instrument reads what it is shown.

**Camera misses**: the phone dropped two frames at a time 805 times in 156 s (12.5 ms gaps, about
5 a second; 229.7 fps on average). A frame shown inside such a gap is never seen and reads as a
skip. Their signature is exact: 29 ms between two readings with a drop inside, where a real skip
has the ordinary 12-17 ms change-over (take 1: 156 change-overs with a drop inside at 12-14 ms, 101
at 16-18, 8 at 20-22, 19 at 28-30). The decoder counts a change-over longer than 1.5 refreshes
with a drop inside as one unseen refresh (last column), tested on synthetic readings with known
answers (`phone_miss_test.py`).

| Case | Loop | Refreshes | New frame once | Held | Skipped | Camera misses |
|---|---|---|---|---|---|---|
| Today: 1 window fullscreen on the BenQ, vsync | 84.2 Hz | 370 | 0.8% | 30.3% | 68.9% | 2 |
| vsync A (built-in) only, B fullscreen | 105.9 Hz | 376 | 30.9% | 7.4% | 61.7% | 3 |
| vsync B only, B fullscreen | 83.3 Hz | 372 | 26.6% | 17.5% | 55.9% | 0 |
| NSScreen link, B fullscreen, run 1 | 60.0 Hz | 364 | 53.8% | 23.1% | 23.1% | 0 |
| ... run 2 | 60.0 Hz | 376 | 65.7% | 17.6% | 16.8% | 2 |
| NSScreen link, B windowed | 60.0 Hz | 328 | 72.0% | 14.0% | 14.0% | 1 |
| CVDisplayLink, B fullscreen, run 1 | 60.0 Hz | 373 | 96.8% | 1.6% | 1.6% | 1 |
| ... run 2 | 60.0 Hz | 375 | 100% | 0 | 0 | 3 |
| CVDisplayLink, B windowed | 60.0 Hz | 324 | 100% | 0 | 0 | 6 |

- **A waiting swap does not pace a 60 Hz display, measured at the glass**: the loop runs faster
  than the display and the BenQ shows an uneven pick of its frames, two thirds of refreshes
  skipping one and a third repeating one. The first row is today's single window on a projector
  (probe, not the app; the app's window swaps with interval 1 the same way). Candidate (a) of
  proposal 7, vsync on the first view, is out on this, not only on loop timing.
- **The NSScreen link holds then skips, regularly, in every run**: `1120 1120 11120 ...`, a pair
  every 4-5 refreshes, 14-23% of refreshes each, with the steadiest loop timing of any pacing
  (+-0.03 ms). This corrects the reading of the look above ("about every other frame"): one in
  four or five, and regular, which looks like a beat between two clocks rather than jitter. Cause
  not measured.
- **CVDisplayLink showed every frame exactly once in two runs of three** (fullscreen run 2, and
  windowed); run 1 had 6 hold+skip pairs in ~6 s, about one a second. That is the eye's "jittery,
  then smooth". What decides between the two runs is not known; the render delay after the tick
  (probe 2's `sweep`, to be redone by phone) is the next measurement.
- **Windowed is not the problem**: CVDisplayLink windowed was perfect. The eye's "many little
  jumps" windowed came from `measure2`, whose cases were mostly NSScreen and NSView links.
- Not measured by phone: the NSView link, two external displays.
- Files (untracked): `.claude/probes/phone_decode.py`, `phone_synth.py`, `phone_miss_test.py`; the take and its
  decodes in `.claude/probes/takes/`.

### Probe 4: render delay after the tick, filmed (measured 2026-11-29)

Same instrument as probe 3 (take 2, 16 cases of 10 s, ~7 s of each analysed). B fullscreen on the
BenQ; the loop waits for the link's tick, waits a further delay, then renders and swaps both
windows (~1-4 ms from the delay to the last swap, per the probe log). CVDisplayLink at 0/4/8/12 ms
in three interleaved rounds, so run-to-run spread is seen at each delay; the NSScreen link at
4/8/12 ms (0 ms is probe 3). Known answer first: `1010` exactly.

New frame exactly once, % of ~370 refreshes (camera misses in brackets):

| Pacing, delay | Round 1 | Round 2 | Round 3 |
|---|---|---|---|
| CVDisplayLink, 0 ms | 100 (1) | 100 (2) | 100 (2) |
| CVDisplayLink, 4 ms | 100 (0) | 83.6 (2) | 79.1 (1) |
| CVDisplayLink, 8 ms | 76.4 (2) | 95.7 (2) | 97.3 (11) |
| CVDisplayLink, 12 ms | 99.7 (2) | 100 (0) | 99.4 (11) |

NSScreen link, one run each: 4 ms 100 (1), 8 ms 100 (2), 12 ms 93.6 (23). Every shortfall is held
and skipped refreshes in equal number, except CVDisplayLink at 12 ms (one or two skips, no hold).

- **When the frame is committed within the refresh decides, more than which link paces.**
  CVDisplayLink is clean at 0 ms in 3 of 3 (5 of 6 fullscreen runs with probe 3) and shows the
  hold-then-skip beat at 4 and 8 ms in 5 of 6; the NSScreen link has that beat at 0 ms (3 of 3,
  probe 3) and none at 4 or 8 ms. The beat is the same `11120`, every 4-5 refreshes, for both: it
  belongs to a commit near the display's latch, not to the NSScreen link. Consistent with one
  latch point that the two links' ticks sit at different phases of; that point was not measured.
- **Loop timing does not predict it**: CVDisplayLink at 8 ms has the steadiest loop of the four
  delays (p05-p95 16.65-16.69 ms) and is the worst; at 0 ms the loop varies +-0.75 ms and is clean.
- **Camera misses** (probe 3) were steady at ~5 drops a second through the take; how many of them
  hide a refresh (0 to 23 per case) follows the phase between the camera's sampling and the
  refresh, with only ~2 clean readings per refresh. A hidden refresh is counted as two new frames,
  so a run's hold+skip count can be low by up to its miss count: 1-2 for the 0 ms runs.
- Unexplained: probe 3's CVDisplayLink 0 ms run with 6 hold+skip pairs.
- Bearing on proposal 7 (agreed 2026-11-29, see Agreed): the commit should sit at a fixed point just after
  the tick. In the app a frame's render time varies with load, so rendering on the tick would
  move the commit with the load. Presenting on the tick avoids that: blit and swap the frame
  already rendered, then render the next. It costs one refresh of latency.
- Files (untracked): take 2 and its decode in `.claude/probes/takes/` (`run2.txt`, `decode2.txt`).

## S4 spec (2026-11-29)

Built on S4's Agreed above. Line numbers are as of a18ef3b. One new class, `cvglViews`, owns the
views' windows and the pacing. The region maths is pure, in `ScreenFit.hpp`. The loop becomes:
poll, render, draw every view, wait for the tick, swap.

### Config (`ConfigLoader::parseScreen`)

- `screen` admits `size` and `views`. Any other key is FATAL, naming it (`only "size", "views"`).
- `views` is a non-empty array of objects. Each has `name` (required, a non-empty string),
  `region` (optional) and `paces` (optional, a boolean). Any other key is FATAL, naming it and the
  view's index. Names are unique (Raised 1). A name is only a window title and appears in the
  boot and pacing lines; it is never an address or a file name, so any non-empty string is allowed.
- `region` is four numbers `[x, y, w, h]` with `w > 0`, `h > 0`, `x >= 0`, `y >= 0`, `x + w <= 1`
  and `y + h <= 1`, each sum with 1e-6 of slack so that thirds written to four places pass
  (Raised 2). Anything else is FATAL, naming the view and the value.
- At most one view has `paces: true`. Two is FATAL, naming both. With none, the first view paces.
- `views: []` is FATAL (Raised 2).
- `AppConfig` gains:
  ```cpp
  struct ViewConfig { std::string name; std::array<float, 4> region{0, 0, 1, 1}; bool paces = false; };
  std::vector<ViewConfig> screen_views{{"cvgl", {0, 0, 1, 1}, true}}; // never empty; one paces
  ```
  The default is today's window: title `cvgl`, the whole screen. `parseScreen` replaces it when
  `views` is given, and sets `paces` on the first view when none has it. So the list always has
  exactly one pacing view, and no reader resolves a default itself. Its one reader is
  `cvglViews::open`.

### The region maths (`include/ScreenFit.hpp`, pure, unit-tested)

A region is a `glm::vec4` `(x, y, w, h)` in screen 0-1, top-left origin, Y down.

- `glm::ivec4 regionPixels(glm::vec4 region, glm::ivec2 screen)`: the region in screen pixels,
  GL's bottom-left origin. Each edge is rounded the way `place`'s scissor rounds: `x0 = lround(x
  W)`, `x1 = lround((x + w) W)`, `y0 = lround((1 - y - h) H)`, `y1 = lround((1 - y) H)`. The
  result is `(x0, y0, x1 - x0, y1 - y0)`. Two regions that meet at the same value meet at the same
  pixel.
- `glm::vec4 regionInWindow(glm::vec4 region, glm::ivec2 screen, glm::vec2 window)` is
  `fitRect(regionPixels(region, screen).zw, window)`. It gives where the view's picture sits in a
  window measured in `window`'s units (points or pixels): centred, with bars.
- `cursorToScreen(cursor, window, screen, region)` gains `region`. With `p =
  regionPixels(region, screen)` and `r = regionInWindow(region, screen, window)`: `local = (cursor -
  r.xy) / r.zw`, and the result is `((p.x + local.x p.z) / W, (H - p.y - p.w + local.y p.w) / H)`.
  It is not clamped, as now: past the region's edge the value is in the neighbouring region's
  coordinates (Agreed, 5). It gives `(0, 0)` when `r` has no area. With the whole-screen region it
  is exactly today's function.
- `cameraToWindow(transform, screen, window, region)` gains `region`. It is the same
  composition, with `R` replaced by screen 0-1 to window through the region: `window = r.xy + (s
  * screen - topLeft) * (r.zw / p.zw)`, where `topLeft = (p.x, H - p.y - p.w)`. With the
  whole-screen region this is today's `R`.
- `region` has no default argument. Every caller passes it, and the existing tests pass
  `{0, 0, 1, 1}`.
- The blit: the source is `regionPixels(region, screen)` and the destination is
  `round(regionInWindow(region, screen, framebuffer pixels))`.

### cvglViews (`include/cvglViews.hpp`, `src/gl/cvglViews.cpp`)

```cpp
class cvglViews
{
public:
  struct View
  {
    std::string name;   // the window's title; the boot and pacing lines
    glm::vec4 region;   // screen 0-1
    GLFWwindow *window = nullptr;
    GLuint read_fbo = 0; // made in this view's context: the source texture as colour attachment 0
  };
  ~cvglViews();
  bool open(cvglContext &context, glm::ivec2 screen, const std::vector<ViewConfig> &views,
            bool visible = true);
  void setSource(GLuint texture);
  const std::vector<View> &views() const;
  const View *viewOf(GLFWwindow *window) const; // nullptr for a window that is not a view's
  bool isGui(GLFWwindow *window) const;         // view 0's window
  void drawAll(bool picture, const std::function<void()> &drawGui);
  void waitForTick();
  void swapAll();
  void drawView(size_t i, bool picture, const std::function<void()> &drawGui);
  void enterFullScreen(GLFWwindow *window);
  void exitFullScreen(GLFWwindow *window);
};
```

All of it runs on the main thread. The display link's callback runs on a thread of its own and
touches only the tick state (Pacing).

- **`open`**: view 0's window is made by `context.setupWindow(size, name, visible)`. Its context is
  the app's one context, where the scene, ImGui and the recorder live. Each other view's window is
  made by `glfwCreateWindow(size, name, nullptr, <view 0's window>)`, so its context shares view
  0's objects: textures, but not FBOs or VAOs (probe 1). The window hints `setupWindow` set are
  still in force (GLFW keeps them until `glfwDefaultWindowHints`), so every view gets the same
  pixel format.
  - `size` is `regionPixels(region, screen).zw` in screen coordinates, capped to the primary
    monitor's work area keeping the aspect. That is `setupWindow`'s cap, moved into a function
    both use.
  - Each view after the first opens 40 points right of and below the one before (Raised 6).
  - Every view but the first gets a hidden cursor (`GLFW_CURSOR_HIDDEN`) and a close callback that
    sets the close flag back to false (Agreed, 8).
  - Swap interval 0 on every view, each context made current in turn. `setupWindow` no longer
    sets one.
  - It leaves view 0's context current and prints one green line, for example `[views] operator
    1512x425 (gui), left 1920x1080 [0, 0, 0.5, 1] (paces), right 1920x1080 [0.5, 0, 0.5, 1]`. The
    region is left out when it is the whole screen.
  - It returns false when a window cannot be made, and destroys the windows already made.
- **`setSource(texture)`**: for each view, in that view's context, `glGenFramebuffers` and the
  texture attached as `GL_COLOR_ATTACHMENT0` of `GL_READ_FRAMEBUFFER`. It is called once, after
  the scene and its screen exist. The screen's texture lives for the whole run: it is made once,
  in `cvglScene::init`. It leaves view 0's context current.
- **`drawView(i, picture, drawGui)`**: makes view i's context current, binds framebuffer 0, sets
  the viewport to the framebuffer and clears it to (0, 0, 0, 0), black as today. If `picture` and a
  source is set, it blits from the view's read FBO by the rects above, `GL_LINEAR`. If `i == 0`
  and `drawGui` is set, it calls `drawGui()`. It does not swap, and leaves view i's context
  current. `drawAll` and the tests call it.
- **`drawAll(picture, drawGui)`**: `drawView` for every view in config order, each followed by
  `glFlush()` in that view's context, so the blits and the GUI are sent to the GPU before the wait
  rather than at the swap (Raised 7). It ends with view 0's context current.
- **`waitForTick`**: see Pacing.
- **`swapAll()`**: `glfwSwapBuffers` for the pacing view first, then for the others in config
  order, each with its context made current (Raised 7). Nothing else runs between the tick and
  the swaps. It ends with view 0's context current.
- **Fullscreen** moves here from `cvglContext`, unchanged, but per view. On macOS it is the
  window's native fullscreen. Elsewhere it is GLFW monitor fullscreen, with the restore position
  and monitor list kept per view.
- **`~cvglViews`** stops the display link. Then, for each view in its own context, it deletes the
  view's FBO. It destroys every window but view 0's, which is the context's own and goes with
  `glfwTerminate`. It ends with view 0's context current. In MainProcess it is declared after
  `context`, so it is destroyed before `glfwTerminate` runs.

### Pacing (`cvglViews::waitForTick`)

- **On macOS** it is a `CVDisplayLink` on the display that the pacing view's window is on. Its
  callback takes a mutex, increments a tick count and notifies a condition variable (probe 2's
  code). `waitForTick` does three things:
  1. **Follow.** It finds the display under the pacing window's centre (`glfwGetWindowPos` and
     `glfwGetWindowSize`, then `CGGetDisplaysWithPoint`). If that differs from the link's display,
     it stops and releases the old link, and makes and starts a new one
     (`CVDisplayLinkCreateWithCGDisplay`). A centre on no display keeps the current link. The
     first call makes the first link, using `CGMainDisplayID()` if the centre is on no display.
     Each new link prints in green, for example `[views] left paced by BenQ PD2700U (display 2),
     60.00 Hz`. The name comes from the GLFW monitor whose `glfwGetCocoaMonitor` is that display,
     and the rate from `CVDisplayLinkGetNominalOutputVideoRefreshPeriod`.
  2. **Wait for a tick that comes after this call starts** (Raised 3). The count at entry is
     `seen`, and the wait ends when `ticks > seen`, or after 100 ms. So a render that overruns a
     tick shows the previous frame for one more refresh, and the swap keeps its phase.
  3. **On timeout it presents anyway.** It prints in yellow once, then stays quiet until a tick
     arrives again: `[views] no refresh from display 2 for 100 ms: presenting without waiting`
     (Raised 4).
- The tick count and the timing-out flag belong to the class (a pimpl), not to a link, so a
  remade link keeps the count. CVDisplayLink is deprecated from macOS 15, so the file silences
  `-Wdeprecated-declarations` around its calls with a pragma.
- **With no display link** (not macOS, or `CVDisplayLinkCreateWithCGDisplay` fails, printed in
  red), the pacing view's swap paces the loop for the rest of the run: interval 1 on its context,
  0 on the others, and `waitForTick` returns at once (Raised 5). That is today's pacing (probe 3:
  uneven on a projector). It is kept as the fallback because it needs nothing.
- **Lifecycle**: the link is stopped (`CVDisplayLinkStop`) and released in the destructor body,
  before the mutex and the condition variable are destroyed. This assumes `CVDisplayLinkStop` does
  not return while a callback is running. That is not documented; the probe stopped and released
  links between cases without fault.
- **CMake**: on `APPLE`, `libcvgl` links `-framework CoreVideo -framework CoreGraphics`. The file
  is a `.cpp` (C APIs only, plus `glfw3native.h` as `cvglContext.cpp` already uses it), so the
  `src/*.cpp` glob picks it up. Re-run `cmake -B build`.

### MainProcess

The loop (`run`, :466) becomes:
```cpp
while (!context.shouldClose() && !shutdownRequested())
{
  glfwPollEvents();
  draw();
  m_views->drawAll(m_present_picture, [this] { m_gui.drawFrame(); });
  m_views->waitForTick();
  m_views->swapAll();
}
```
The first pass draws before it waits, so no view ever swaps a back buffer nothing drew.
- **`draw()`** renders the next frame and no longer swaps or polls.
  - It sets `m_present_picture` (new, a `bool`, read only by `run`) to `scene_drawn`. It sets it to
    false on the first-frame wait, where today it clears, swaps and returns (:694-705).
  - The `!context.isActive()` branch (:733-738) goes: the context is current after `swapAll`.
  - At its end, after the recorder's update, it calls `glFlush()`. The other views' contexts read
    the screen's texture, and a change to a shared object reaches another context after a flush
    in the context that made it (probe 1 measured this with a flush alone).
  - The picture shown at a tick is the one `draw` rendered just after the tick before it. That is
    the one refresh of added latency (Agreed).
- **The GUI frame is built in `draw()` and drawn in `drawAll`.** `draw()` (:778-786) calls
  `setCameraToWindow(cameraToWindow(transform, screen, <the GUI window's size>, <view 0's
  region>))`, `beginFrame`, `setRecordedSeconds`, `drawInspector` and `buildFrame`. Nothing is
  presented from inside `draw`.
- **`startCamerasAndWindow`** (:160) replaces `setupWindow` with `m_views =
  std::make_unique<cvglViews>(); if (!m_views->open(context, m_screen_size,
  appConfig.screen_views)) return false;`. `init` calls `m_views->setSource(m_scene->screen()
  .texture())` after `m_scene->init` (:87). `m_views` is declared after `m_recorder`, so it is
  destroyed before the recorder, the scene and `context`.
- **`installInputCallbacks`** (:897) installs the three callbacks and the user pointer on every
  view's window. It still runs before `m_gui.init`, so ImGui chains to them on view 0. The poll
  store is seeded from view 0's window.
- **The callbacks pass the window on**: `onKey(window, ...)`, `onMouseButton(window, ...)`,
  `normalizedCursor(window, ...)`.
- **`normalizedCursor(window, px, py, nx, ny)`** (:961) takes the region from `viewOf(window)` (the
  whole screen when null) and the size from that window, then calls `cursorToScreen(...,
  region)`.
- **`onKey`** (:1045) gives the cue the key unless `m_views->isGui(window) &&
  m_gui.wantsKeyboard()`. **`onMouseButton`** (:1052) does the same with `wantsMouse`, and reads the
  cursor with `glfwGetCursorPos(window)`.
- **`handleAppShortcut(window, key, mods)`**: Cmd+F and Cmd+W call `m_views->enterFullScreen(window)`
  and `exitFullScreen(window)`. A key's window is the focused one, because GLFW sends keys to the
  focused window. Cmd+C, Cmd+A, Cmd+P and Cmd+R are unchanged.
- `shouldClose` still reads view 0's window, which is `context`'s.

### cvglContext

- `setupWindow` no longer sets a swap interval; cvglViews sets one per view. Its size cap moves
  into a free function, `glm::ivec2 capToWorkArea(glm::ivec2)` in `cvglContext.hpp`, which
  `open` also uses. `setupWindow` keeps its print.
- Removed: `drawAndPoll`, `enterFullScreen`/`exitFullScreen` and the non-Apple fullscreen members,
  which move to cvglViews. The legacy apps call `drawAndPoll`, and they already do not build.

### cvglScene, cvglScreen

- Removed: `cvglScene::present` and `cvglScreen::blitTo`. Every view, view 0 included, blits
  through its own read FBO: one path.

### cvglGUI

- `render()` splits in two. `buildFrame()` is `ImGui::Render()` and the mirror (:201-231).
  `drawFrame()` is `ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData())`, skipped while
  `GetDrawData()` is null, as it is before the first build. ImGui's draw data stays valid from
  `Render` to the next `NewFrame`.
- The multi-viewport block (:235 on) goes, since multi-viewport is off (Decided against).

### Tests

- **`test_screen_fit`** (no GL):
  - `regionPixels`: `[0.5, 0, 0.5, 1]` of 3840x1080 is (1920, 0, 1920, 1080), and `[0, 0.25, 1,
    0.5]` of 1920x1080 is (0, 270, 1920, 540). For thirds of 1000x10, `[0, 0, 1/3, 1]` and `[1/3, 0,
    1/3, 1]` meet at 333.
  - `cursorToScreen` through `right` (`[0.5, 0, 0.5, 1]`, screen 3840x1080, window 1920x1080): the
    centre is (0.75, 0.5) and the top-left corner (0.5, 0). In a 1920x1200 window (bars above and
    below), (960, 60) is (0.75, 0). The existing assertions pass with the whole region.
  - `cameraToWindow` through `right`, identity transform: camera texcoord (0.75, 0.5) is at window
    (960, 540), and (0.5, 0.5) at (0, 540).
- **`test_screen_config`**:
  - Accepted: one view; three views with the second pacing; no `paces`, giving the first; no
    `views`, giving `cvgl`, whole, pacing; thirds `[0.6667, 0, 0.3333, 1]`.
  - FATAL: `views: []`, a view without `name`, `""`, two views with the same name, an unknown view
    key, a `region` of 3 numbers, `w` 0, `x` -0.1, `x + w` 1.01, two `paces`, `paces: 1`, an
    unknown `screen` key.
- **`test_gl_views`** (hidden windows; SKIP without a display):
  - Setup: a context; a 64x32 `cvglScreen` with its left half red and its right half blue
    (scissored clears, then `resolve`, as in `test_gl_record`); views `a` `[0, 0, 0.5, 1]` and `b`
    `[0.5, 0, 0.5, 1]` opened hidden; `setSource`.
  - `drawView(0, true, gui)`, then a read at the centre of view 0's framebuffer: red, and `gui`
    called once. `drawView(1, true, gui)`: blue at the centre, and `gui` not called.
  - View b's window resized to twice its width: bars either side, blue in the middle. This is the
    old case 17's assertion, moved here.
  - The screen cleared green in view 0's context, `glFlush`, then `drawView(1, ...)`: green. So
    another context sees the change, as in probe 1.
  - `drawView(0, false, nullptr)`: black.
  - `viewOf(<b's window>)->name == "b"`, and `isGui` is true for a's window only.
- `test_gl_feedback`'s case 17 (present) is removed along with `cvglScene::present`.
- **At landing, by hand.** The user runs these in their own terminal, because the sandbox cannot
  run windows. The numbers go into "S4 as built".
  - The loop's period, p05/p50/p95, from a temporary print that is removed afterwards: one view on
    the BenQ (60.0 Hz expected) and on the built-in display (120.0 Hz expected).
  - Two views, the GUI on the built-in and the pacing view on the BenQ.
  - The pacing view dragged to the other display prints the pacing line, and the rate follows.
  - Cmd+Q from a projector view quits. The close button on a projector view does nothing. Cmd+F
    fullscreens the focused view.
  - If the phone instrument is at hand: one take of the app's own loop on the BenQ, expecting probe
    4's 0 ms result.

### To confirm when built (assumed)

- Cmd+Q sends a close request to every window (GLFW's Cocoa `applicationShouldTerminate:`), so it
  quits from any view. This is from memory of GLFW's source.
- Cursor movement over a view that is not focused. macOS sends mouse-moved events to the key
  window, so the position may arrive from the focused view's window and be mapped through its
  region (spill) until the hovered view is clicked. If so, raise it. The candidate fix is to map
  by the view under the cursor's global position.
- A view in another Space, or hidden, swapping with interval 0 does not block. Minimized was
  measured in probe 2; another Space was not measured with interval 0.
- GLFW window positions and CG global display coordinates share an origin and units, which the
  Follow step relies on.

### Docs on landing

- `CHANGELOG.md`:
  - `screen.views`, with an example.
  - The loop is paced by the pacing view's display and presents on its tick, for every config
    including no views. That costs one refresh more latency and runs the loop at the display's
    rate: 120 Hz on the built-in display, where today it runs at about 80.
  - Cmd+F and Cmd+W act on the focused view, and a view other than the first cannot be closed.
  - `mouseX()`/`mouseY()` and clicks go through the view's region, with spill over a view's bars.
  - The boot and pacing lines.
- `ARCHITECTURE.md`: the main loop (poll, render, draw the views, wait, swap); the §2 summaries for cvglContext
  and the new cvglViews; threading: the display link's callback thread.
- `CLAUDE.md`: the cue-system paragraph's `mouseX()`/`mouseY()` sentence ("over the screen ... past
  0-1 over the black bars") gains "through the view's region".
- This doc: "S4 as built", Staging, status.

### Not in S4 (added while writing)

- The status protocol reporting the views or the pacing display.

### Raised while writing (agreed 2026-11-29)

1. **View names are required, non-empty and unique.** The name is how the windows are told apart
   while placing them, and a default `view 2` tells nothing. Agreed as recommended. Not taken:
   optional, defaulting to `view <n>`.
2. **Region and list rules**: four numbers, a positive size, inside the screen with 1e-6 slack;
   `views: []` is FATAL. Agreed as recommended. Not taken: a region past the screen's edge (black
   there); `[]` as no views.
3. **A render that overruns a tick waits for the next tick.** The previous frame is held one more
   refresh, and the swap keeps its phase, because probe 4 shows that the commit's phase decides
   the hold-then-skip beat. Agreed as recommended. Not taken: take the tick that passed and swap
   at once, which avoids the hold but lands the commit at an arbitrary phase.
4. **No tick for 100 ms** (the display asleep, its link stalled): swap anyway, one yellow line per
   streak. Agreed as recommended. Not taken: another timeout; no line.
5. **No display link** (not macOS, or one cannot be made): the pacing view's swap paces the loop,
   interval 1, as today. Agreed as recommended. Not taken: refuse to start.
6. **Views open cascaded**, 40 points from the one before. Agreed as recommended. Not taken:
   stacked exactly on top of each other (GLFW centres every new window on the primary display).
7. **Only the swaps follow the tick.** Every view is drawn (its blit, and the GUI on view 0) and
   flushed before the wait; on the tick the loop only swaps, the pacing view first, then the others
   in config order. The GUI's draw time then never sits between the tick and the hand-off, where
   probe 4 leaves little room: clean with the swaps 1-4 ms after the tick, the beat in 5 of 6 runs
   with 4 or 8 ms more. The latency is unchanged, since the picture shown at a tick is still the one
   rendered after the tick before. This refines proposal 7, which blits and swaps on the tick.
   Agreed as the alternative raised in chat. Not taken (the draft's recommendation): draw and swap
   each view on the tick, the pacing view first; with the GUI on the pacing view (the default), the
   GUI's draw then delays that swap.

## S4 as built (2026-11-29)

Built to the S4 spec, then the diff read against it. `lua_core` and `cvgl_tests` build;
`cvgl_tests` passes, with `test_gl_views` running rather than skipped. Where the build went beyond
or apart from the spec:

- **`test_gl_views` opens the views before it makes the screen**: `open` makes view 0's window, and
  with it the context the screen needs. The spec's Setup lists the two the other way round.
- **A display link that cannot be remade** after the pacing window moves also falls back to the
  swap's pacing for the rest of the run, as a first link that cannot be made does.
- **`setupWindow`'s cap line** no longer names the monitor's work area: `capToWorkArea` returns only
  the size.
- `test_gl_feedback`'s cases keep their numbers, so 16 is followed by 18.
- **The CHANGELOG's rate line differs from "Docs on landing"**, which said the loop ran at about
  80 Hz on the built-in display. The 80.8 Hz in probe 2 is vsync on the BenQ, so the entry gives
  the rates measured below instead.

Measured at landing, `lua_core` in the user's terminal with two views, `operator` and `stage`
(pacing). The loop's period came from a temporary print (removed), each row 600 loops:

| Pacing display | p05 | p50 | p95 | Rate at p50 |
|---|---|---|---|---|
| BenQ PD2700U, 60.00 Hz | 15.99 ms | 16.67 ms | 17.32 ms | 59.99 Hz |
| Built-in Retina, 120.00 Hz (3 rows) | 6.0-6.4 ms | 9.7-10.2 ms | 14.5-15.8 ms | 98.5-103.0 Hz |

- **On the BenQ the loop holds the refresh**: p05-p95 within 0.7 ms of 16.67 ms.
- **On the built-in display it does not hold 120 Hz.** The median period, about 10 ms, lies between
  one refresh (8.3 ms) and two (16.7 ms), so some renders overrun a refresh and wait for the next,
  as Raised 3 decides. Periods under one refresh (p05 about 6 ms) mean that the time from a tick
  to the end of the swaps varies by a few ms there. Not looked into: probe 4 measured 60 Hz only,
  and this matters only if a 120 Hz display paces for an audience.
- The 600 loops spanning the drag between the two displays (p50 16.63 ms) are left out.
- **The display link follows the window**: dragging `stage` from the BenQ to the built-in display
  printed `[views] stage paced by Built-in Retina Display (display 1), 120.00 Hz`. So GLFW's window
  positions and CG's display coordinates agree (assumed in the spec).
- **Confirmed by hand** (assumed in the spec): Cmd+Q from `stage` quits; `stage`'s close button
  does nothing; Cmd+F fullscreens the focused view.
- **Not yet checked**: `mouseX()`/`mouseY()` over a view that is not focused (the spec's "To
  confirm when built"); a view swapping in another Space; what a view that does not pace shows
  (S4 Agreed, "Open"). The phone take was not made.

## S5. Flips (agreed 2026-11-29; built, see "S5 as built")

The setup they are for: the audience's image is on a gauze at the front of the stage, which the
performers also see from behind. Each camera's orientation is chosen for the audience first; the
performers' monitor may then need flipping again to make performing easier; and a projector hung
from the ceiling shows the screen reversed. The GUI goes on a view of its own (the operator's
laptop), so it never has to read through a flip.

### Agreed (chat, 2026-11-29)

1. **Two flips, in two places, applied one after the other.** A camera's flip turns its frames as
   they arrive, before analysis, so the picture, the contours, the centroids and every analysis
   value agree with it (`applyFlip`, which exists). A view's flip turns that view's copy of the
   screen and nothing else: the other views and the recording are untouched. A view flipped back
   against a mirrored camera shows the camera unmirrored, and any text a cue draws reversed.
2. **One notation for both: `none`, `x`, `y`, `xy`.** `x` reverses x (a left-right mirror), `y`
   reverses y (upside down), `xy` both (a half turn). It replaces the camera's 0-3 numbers.
3. **Camera flip**: `cameras[].flip` in config, a string; `/video/<n>/flip` over OSC (and so in
   the panel), per camera, in place of `/video/flip`, which reached only the camera shown.
4. **View flip**: config only, a `flip` key on a view. A flip is a fact about the room, set up once.
5. **`/anim/mirror_gui` is deleted.** The panel never flips.
6. **Video files flip too.** `cvglVideoPlayer` never called `applyFlip`, so a flip on a movie
   source did nothing (found while reading). Fixed here, so a rehearsal video behaves like the
   camera it stands in for.
7. **Configs are migrated**, `proj/sc-dev/config.json` included, though it holds other
   uncommitted changes: only its `flip` line is edited, and only that hunk is staged.

### Decided against (S5)

- **A per-camera flip in the placement** (`place()`, a negative scale; free on the GPU, the maps
  following through the inverse). Offered in chat, then withdrawn once the capture flip was read:
  it would be a second mechanism for the same thing, and it leaves the raw analysis
  (`analysis:centroid_x(i)`) unmirrored, so only cues going through `cameraToScreen` would agree
  with the picture.
- **Rotating a view by 90 or 270 degrees** (a projector on its side). A blit cannot rotate: it
  would need a textured draw per view, and the window's shape swaps. Left to macOS's own display
  rotation (System Settings, Displays, Rotation), whose effect on pacing is not measured.
- **A live view flip** (a panel toggle, a key chord on the focused view, OSC by view name or
  index): a flip is set once at setup, and view names are not addresses (S4).
- **Keeping `/anim/mirror_gui`** as a separate switch: with the GUI on its own view nothing needs
  it, and on a flipped view 0 it would flip the camera overlay (drawn on ImGui's background list)
  a second time.
- **`mirror: true` per camera** in place of the four values: one notation in both places.
- **Rendering the scene twice** (the camera mirrored for the performers and not for the audience,
  with text reading right on both): neither flip does that, and this setup does not need it.

## S5 spec (2026-11-29)

### Flip (`include/Flip.hpp`, new, pure)

```cpp
enum class Flip { None, X, Y, XY };
std::optional<Flip> flipFromName(std::string_view name); // "none" "x" "y" "xy", case-sensitive
const char *flipName(Flip f);                            // the inverse
inline bool flipsX(Flip f) { return f == Flip::X || f == Flip::XY; }
inline bool flipsY(Flip f) { return f == Flip::Y || f == Flip::XY; }
```

Anything but the four names is `nullopt`, `"X"`, `"h"` and `"1"` included.

### Camera flip

- **`cvglCameraBase`**: `std::atomic<Flip> m_flip{Flip::None}`, `setFlip(Flip)`, `Flip getFlip()
  const`. `applyFlip` maps X to `cv::flip` code 1, Y to 0, XY to -1, and does nothing for None or
  an empty frame. The `0=None, 1=H, 2=V, 3=Both` comment goes.
- **`cvglVideoPlayer::cvCamLoop`**: `applyFlip(_frame)` immediately before
  `m_processFrameCallback(_frame)`, inside that `if`, not after `cap.read`. A held frame is stored
  unflipped and delivered as a fresh clone each time, so flipping at delivery flips each copy once
  and a flip changed during a hold shows at once. DeckLink and `cvglCVCamera` are unchanged.
- **Config** (`ConfigLoader::load`, where `cameras` is copied): for each object in `cameras` with
  a `flip`, the value must be a string `flipFromName` accepts. Anything else, a number included, is
  `FATAL: cameras[<i>].flip must be "none", "x", "y" or "xy"; got <dump>`, and load returns false.
  Nothing else in a camera entry is checked here.
- **`CameraFactory::createProviders`**: `flipFromName(cam_config.value("flip", "none"))`, which
  load has already checked, then `setFlip`. The print becomes `Camera <i> (<type>) flip <name>`,
  when not none.
- **OSC**: `/video/flip` is removed. In `mainParameters()`, for each camera id `n` whose provider
  is not null, `param::Choice("/video/<n>/flip", ...)` with choices `none x y xy`, the description
  `How camera <n>'s frames are flipped as they arrive, before analysis: none, x (left-right
  mirror), y (upside down) or xy (both).`, a getter `flipName(cam->getFlip())`, and a setter that
  refuses an unknown value with a yellow stderr line naming the address and the value, leaving the
  old one (as `/video/<n>/fit` does). The lambdas capture the provider's `shared_ptr` by value. A
  null provider (a camera that failed to open) gets no address: there is nothing to flip. The
  providers exist by then (`init` runs `startCamerasAndWindow` before `initMainParamHandlers`).
  The setter runs on the OSC thread; `m_flip` is atomic and `applyFlip` reads it once a frame.

### View flip

- **`ViewConfig`** gains `Flip flip = Flip::None`. `parseScreen` accepts `flip` on a view: a
  string `flipFromName` accepts, or `FATAL: <at> ("<name>").flip must be "none", "x", "y" or
  "xy"; got <dump>`. The unknown-key FATAL and the header comment (`ConfigLoader.cpp:12`) list
  `flip`.
- **`cvglViews::View`** gains `Flip flip`, copied in `open`.
- **`drawView`**: the destination's x edges are swapped when `flipsX`, and its y edges when
  `flipsY` (`glBlitFramebuffer` mirrors when source and destination run opposite ways). The source
  and `dst` themselves are unchanged: bars are symmetric, so a flip moves nothing.
- **The boot line** adds `flip <name>` to a view's tags when not none: `stage 1920x1080 (paces,
  flip x)`.
- **`cursorToScreen(cursor, window, screen, region, Flip flip)`**: after `local = (cursor - r.xy) /
  r.zw`, `local.x = 1 - local.x` when `flipsX` and `local.y = 1 - local.y` when `flipsY`; the rest
  as now, still unclamped. So the value is the screen point under the cursor in the flipped
  picture.
- **`cameraToWindow(transform, screen, window, region, Flip flip)`**: today's result, then
  reflected about the centre of `r`: `x -> 2 r.x + r.z - x` when `flipsX`, `y -> 2 r.y + r.w - y`
  when `flipsY`. As a matrix, `mat3(sx, 0, 0, 0, sy, 0, tx, ty, 1) * <today's>`, with `sx = -1, tx
  = 2 r.x + r.z` when flipping x and `1, 0` otherwise (likewise y). Its one reader is view 0's
  camera overlay.
- No default arguments: every caller passes the flip, and the existing tests pass `Flip::None`.
  `MainProcess::draw` passes `views().front().flip`; `normalizedCursor` passes `view ? view->flip :
  Flip::None`.

### `/anim/mirror_gui` removed

- `cvglGUI`: `m_mirror_x` (and its comment, which named the wrong address), `setMirrorX`,
  `m_mirror_applied`, `m_last_mirrored_event`, `mirrorQueuedMouse` and its call in `beginFrame`,
  and the draw-data mirroring in `buildFrame`. `imgui_internal.h` goes if nothing else uses it.
- `MainProcess`: the `/anim/mirror_gui` parameter.

### Config migration

`"flip": 0` becomes `"none"` (kept, so the key stays visible in a config set up at a venue), `1`
becomes `"x"`, `2` `"y"`, `3` `"xy"`, in `proj/apo-basic-send/config.json`,
`proj/basic-test/config.json`, `servers/lua_core/config.json` and `proj/sc-dev/config.json` (only
its `flip` line; Agreed 7). No other config, fixture or cue uses `flip` or `/video/flip`
(checked). The settings logs (`proj/*/logs/cvgl-settings-*.txt`) keep old addresses; nothing reads
them back.

### Tests

- **`test_screen_fit`**:
  - `flipFromName`/`flipName` round-trip the four names; `"X"`, `"h"`, `"1"` and `""` are nullopt.
  - `cursorToScreen` through `right` (`[0.5, 0, 0.5, 1]`, screen 3840x1080, window 1920x1080):
    with X, (0, 0) is (1.0, 0), (480, 270) is (0.875, 0.25), and the centre stays (0.75, 0.5);
    with Y, (0, 0) is (0.5, 1.0); with XY, (1.0, 1.0). With None, the existing values.
  - `cameraToWindow` through `right`, identity transform: with X, camera (0.5, 0.5) is at window
    (1920, 540), where it is (0, 540) unflipped, and (0.75, 0.5) stays at (960, 540); with Y,
    (0.75, 0.25) is at (960, 810), where it is (960, 270) unflipped.
- **`test_screen_config`** (temp configs through `ConfigLoader::load`, as now):
  - Accepted: a view with `flip: "x"` (gives X), `"none"`, and none given (None); a camera with
    `flip: "xy"`, and one without.
  - FATAL: a view `flip` of `1`, `"X"` and `"h"`; a camera `flip` of `1` and `"H"`.
- **`applyFlip`**, if `cvglCameraBase` can be subclassed in the test without more than stubs: a 2x2
  frame of four colours, X swaps the columns, Y the rows, XY both, None nothing. This pins the
  mapping onto `cv::flip`'s codes, which is the confusing part.
- **`test_gl_views`**: two more views opened hidden, over the whole screen: `mx` with `flip: x`
  and `my` with `flip: y`. With the existing left-red, right-blue screen, `mx` reads blue a quarter
  of the way across its framebuffer and red three quarters across. With the screen re-cleared green
  above and black below (scissored, then `resolve`), `my` reads green a quarter of the way up its
  framebuffer (GL origin).
- **By hand, at landing** (the user's run, outside the sandbox): a camera with `flip: "x"` shows
  mirrored with its contours on it, and `/video/0/flip` from the panel changes it live; a flipped
  view beside an unflipped one, the cursor over the flipped one giving the point under it (a cue
  printing `mouseX()`); view 0 flipped, the panel readable and the overlay labels on their objects;
  a movie source flipping, also while held; the panel still taking clicks with the mirror code gone.

### Docs on landing

- `CHANGELOG.md`: `cameras[].flip` as a string (before/after), `/video/flip` to `/video/<n>/flip`,
  a view's `flip`, `/anim/mirror_gui` removed (put the GUI on a view of its own), movie sources now
  flip.
- `ARCHITECTURE.md`: the views section (the flip in the blit and the cursor map) and wherever
  camera capture is described. Grep the docs for `/video/flip`, `mirror_gui` and `flip` before
  finishing.
- This doc: "S5 as built", Staging, status.

## S5 as built (2026-11-29)

Built to the S5 spec, then the diff read against it. `lua_core`, `lua_cli` and `cvgl_tests` build;
`cvgl_tests` passes, with `test_gl_views` running rather than skipped. Where the build went beyond
or apart from the spec:

- **Agreed 7 did not apply**: `proj/sc-dev/config.json` had been committed by then, so it was
  migrated like the other configs, with no hunk to stage apart.
- **The `applyFlip` test was written** (the spec made it conditional): exposing it needed only a
  `using` in a subclass. It is `test_camera_flip`, a test of its own.
- **`test_gl_views` also reads the unflipped views at the same screen points** (views `a`/`b` for
  x, view 0 for y), which read the opposite colours, so the flipped reads cannot pass with the
  scissored clear the wrong way up.
- **`docs/app-status-protocol.md`** listed `/anim/mirror_gui` as an example `/anim/*` parameter;
  removed. Older CHANGELOG entries and earlier plan docs keep the old addresses as history.
- **A camera object now lives until the parameter registry goes** (the `/video/<n>/flip` lambdas
  hold its `shared_ptr`, as specified). The destructor stops every camera and clears its callback
  before it lets go of the providers, so only a stopped object is kept.

**Checked by hand** (2026-11-29), from the spec's "By hand, at landing" list: a mirrored camera
with its contours, `/video/0/flip` live from the panel, view 0 flipped with the panel and the
overlay labels, the panel taking clicks — all as specified.

**Not yet checked**: the cursor over a flipped view, and a movie source flipping while held.
