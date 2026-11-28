# Output: the screen, fit per source, recording, views — plan

Status: **in discussion** (2026-11-28). S1 (the screen) built; S2 (fit per source) agreed and
specified, not built; S3-S4 not designed.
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
  Not designed.

- **S4. Views** (raised 2026-11-28; placed after S3 the same day, not designed). Several windows
  showing the screen, each a region of it (the whole by default), on any monitor, windowed or
  fullscreen: an operator window with the GUI beside a projector window without it, or one screen
  spread over several monitors as one view per monitor, each showing its slice. The user's first
  idea was one window stretched across monitors; one view per monitor is the sturdier form of it
  (on macOS a window spans displays only with "Displays have separate Spaces" off, and one window
  syncs to one display's refresh). S1's split of screen and window is what makes views possible;
  S1 itself keeps one window. Fullscreen is the window's own macOS fullscreen on the monitor it is on
  (Cmd+F, as the green button); placing windows on monitors by hand is the first step for views
  (2026-11-28).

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
- `m_picture_size` (`glm::ivec2`, main thread): set from `m_cv.getDisplayFrame()`'s cols and rows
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
- **`setAnalysedSource(int camera_id, glm::ivec2 size)`**: the camera that the display frame, the
  CV textures, the flow field and the geometry come from, and the display frame's size. A size with
  a zero component is "unknown" (unplaced). Replaces MainProcess's `m_picture_size`.
- **Placements are computed in `render(dt)`, every frame**, from the parameters, the screen's size
  and each image's size: the analysed one from `setAnalysedSource`, `camera_<n>` from its slot's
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

- **The analysed camera's id travels with the display frame.** `cvglCV::submitFrame` takes the
  camera id; it is kept beside `m_frame_back_time` and swapped with it; `displayFrameCamera()`
  returns the front's. `processFrame` passes its `camera_id`. So the placement changes when the
  displayed frame changes camera, not when `/video/source` is set.
- `takeNewFrame`'s new-frame branch calls `m_scene->setAnalysedSource(m_cv.displayFrameCamera(),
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
  placement set through the parameters and `setAnalysedSource`, whose size need not be the test
  frame's (only its aspect is read). Equivalents on a 128x128 screen: identity = the default with a
  square size; `half` = area `0.25 0 0.5 1`, size 64x128; `leftHalf` = area `0 0 0.5 1`, size
  64x128; `lb` (`scale(1, 0.5)`) = area `0 0.25 1 0.5`, size 128x64; `scale(0)` (unmapped) =
  `setAnalysedSource(id, {0, 0})`. A test reading `camera_<n>` that relied on the analysed
  transform sets camera n's area instead. An assertion that cannot keep its number is reported, not
  edited.

### Docs on landing

- `CHANGELOG.md`: `/video/<n>/fit` and `/video/<n>/area`; a camera of another aspect is now fitted
  (bars) instead of filling the width; `lua_shape`/`lua_bezier` points are screen 0-1 (breaking for
  a cue drawing at CV positions: `cameraToScreen`); `cameraToScreen`.
- `ARCHITECTURE.md`: `render(dt)` and `setAnalysedSource`; the layers-and-fills paragraph ("a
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
