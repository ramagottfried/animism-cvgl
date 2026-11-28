# Output: the screen, fit per source, recording, views — plan

Status: **in discussion** (2026-11-28). S1 (the screen) specified, not built; S2-S4 not designed.
Follows the GL compositing framework (`docs/compositing-framework-plan.md`, G1-G4 built),
whose "To explore later" raised both "Several video sources" and "GPU-to-CPU readback: recording".

## Goal

Recording the rendered output and showing several video sources, on an architecture where the
output has a size of its own. Today it has none: it is whatever the window is, laid out around the
first camera. Both features hit that first, so it is fixed first.

## Staging

- **S1. The screen.** A fixed-size offscreen image that everything routed `to screen` draws into;
  the window only shows it. Built 2026-11-28 (see "S1 as built"); not yet run in the app.
- **S2. Fit per source.** Each source (camera, video file) placed in the screen by its own aspect,
  each with its own camera-space mapping in place of the single `transform`. Not designed.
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
