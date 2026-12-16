# System Architecture: `animism-cvgl`

This document outlines the architecture of the rendering engine, focusing on the roles and responsibilities of each major component and the key data flows that drive the system.

## 1. Core Design Philosophy

The architecture is built on several key software engineering principles:

***Separation of Concerns:** Each class has a single, well-defined responsibility.
    *   `LuaCoreProcess`: Handles application lifecycle and owns the `CueRunner`.
    *   `CueRunner`: The central engine that coordinates the `Scene`, Lua scripting, audio, and input.
    *   `Scene`: Manages the state of all renderable objects and acts as a high-level API.
    *   `Renderer`: A stateless "worker" responsible only for executing OpenGL draw commands.
    *   `SuperColliderManager`: Manages the SuperCollider server state, including ID allocation and resource cleanup.
    *   `ShaderSpec`: An "expert" blueprint that encapsulates all knowledge about a specific shader program.

* **Data-Driven Design:** The system is configured through data rather than hardcoded logic. `Drawable` objects are defined by `ShaderSpec` blueprints, and their state is held in simple `Attributes` structs.

* **Polymorphism:** A common base class, `Mesh`, provides a unified interface for different types of geometry (e.g., standard triangulated meshes, extruded lines). This allows the `Scene` and `Renderer` to handle them without needing to know the specific concrete type.

* **Service Discovery:** The `IControllable` / `Parameter` pattern (collected once into a `ParameterRegistry`) creates a self-documenting system where subsystems can "advertise" their controllable parameters. This decouples the `MainProcess` from the implementation details of the `Scene` and `CVPipeline` modules.

* **Audio State Consistency:** The `SuperColliderManager` maintains synchronization between the C++ application and the SuperCollider server. Node IDs and buffer reservations are reclaimed on `/n_end` from scsynth; a periodic leak sweep reclaims them if that notification was lost.

## 2. Key Components & Responsibilities

### a. `LuaCoreProcess` - The Application Controller

* **Responsibility:** To act as the OS-level application wrapper. It manages the window, the `CueRunner`, and the main loop.
* **Key Interactions:**
    * **Owns** the `CueRunner`, `GLWindow`, and `Scene`, and holds the UDP server and the CV engine as members (`m_udp`, `m_cv`, declared first so they are destroyed last; `m_cv` is a `unique_ptr` made in `init()` right after the config loads, because `paths.models` is its constructor's argument). It inherits from nothing.
    *   Every thread that enters it is wired in `init()`: `m_cv->setGeometryCallback` / `setMappingCallback` (analysis threads, set before the cameras start) and `m_udp.setReceiveCallback` (the listener thread, set immediately before `m_udp.start()`).
    *   **The console thread** (`cue_app::CueConsole`, `src/app/CueConsole.hpp`, member `m_console`): started at the very end of `init()` only when stdin is a terminal, and stopped first in `stop()`, before `cue_app::disconnect`, so no console command spawns a voice after the app's voices are freed. It `select()`s on stdin and a wake pipe, runs each line (cue commands, `/address args` lines through `receivedBundle` as a second caller beside the UDP thread, else `CueRunner::evalLua`), and never quits the app; end of input closes only the console.
    *   **The GUI** (`GUI`) owns two ImGui + ImPlot contexts: the operator window's (view 0: the inspector, with its "Cue" menu (choose an entry to enter that cue), and object labels; `imgui.ini`) and the **Analysis window**'s, a separate GLFW window sharing view 0's GL context. The Analysis window is not a view: it is not in `Views`, never shows the picture, never paces, and its swap uses interval 0; `presentAnalysis()` renders and swaps it after `swapAll`. It holds the "CV Analysis" parameter section, Raw OSC Data, the OSC log and the plots (the inspector keeps every parameter section, CV Analysis included). It gets the app's key callback only (keys reach cues as in the operator window, gated by `wantsKeyboard(window)`; clicks and the cursor do not). Each public call sets its own ImGui/ImPlot context and leaves the operator one current. Every frame each free ImGui window is capped to its display and kept on it. `docs/analysis-window-plan.md`.
    *   Forwards GLFW input events to the `CueRunner`, after filtering out the keys it claims for itself (§8a) and anything the inspector wants. Cursor movement is the exception: it is stored for polling rather than forwarded (§7d).
    *   Each analysed camera frame is handed to `CueRunner::frameDataToLua()`, and what the cue wrote comes back to be routed (engine parameters, OSC out).
    *   `GLWindow` owns view 0's window and the app's one GL context (no multisampling: only the view blits and ImGui draw into it); `framebufferSize()` is that window's framebuffer in pixels ((0, 0) with no window, and while it is minimised); `capToWorkArea` shrinks a window size to the primary monitor's work area. The screen's size is decided at boot (`screen.size` in the config, else the first camera's, else 1280x720). `Views` (`src/gl/Views.hpp`, member `m_views`, declared after `m_recorder` so it is destroyed before it, the scene and `context`) opens the windows (`screen.views`, one by default: the whole screen, today's window): view 0 through `context`, the others GLFW windows sharing its objects, each blitting its region of the screen texture through a read FBO made in its own context, turned by the view's `flip` (`none`, `x`, `y`, `xy`; the blit's destination edges swapped, the other views and the recording untouched). It also owns per-view fullscreen and the loop's pacing. `draw()` measures `dt` between renders and hands it to `Scene::render(dt)`, tells the scene the analysed frame's camera and size when a new frame is taken (`setAnalysisCamera`, the camera id from `CVPipeline::analysisFrameCamera()`), publishes the analysed placement's `to_screen` to Lua's `cameraToScreen`, builds the GUI frame (`GUI::buildFrame`) and ends with a `glFlush` so the other views' contexts see the screen. Nothing is presented from inside `draw()`. The scene owns the `/gl/chain` targets, the loop's buffers and their parameters (scene-owned GL objects, like its mask and flow targets).
    *   **The main loop** (`run()`): `glfwPollEvents()`, `draw()`, `m_views->drawAll(...)` (each view cleared, its region blitted, the GUI drawn on view 0, then flushed, in config order), `m_views->waitForTick()`, `m_views->swapAll()`, then `m_gui.presentAnalysis()` (the pacing view first, then the others in config order). `waitForTick` waits for the next refresh of the display under the pacing view's window, through a `CVDisplayLink` on macOS (remade when the window moves to another display; no tick for 100 ms presents anyway, one yellow line per streak). Without a link (not macOS, or one cannot be made, in red) the pacing view's swap, at interval 1, paces the loop and `waitForTick` returns at once. So the picture shown at a tick is the one rendered after the tick before: one refresh of added latency. Every view but the first has a hidden cursor and refuses to close; keys and clicks arrive from every view, a click or the cursor position mapped through that view's region (and its flip), and the inspector's want-keyboard / want-mouse gating applies only to the GUI's view (view 0). Design: `docs/output-plan.md`, S4 (flips: S5).
*   **Recording:** `Recorder` (`src/gl/window/Recorder.hpp`, member `m_recorder`, declared after `m_scene` so it is destroyed first, while the GL context lives) records the screen. `draw()` calls `m_recorder->update(&screen, glfwGetTime())` once per loop, after the scene block and before the views are drawn (`nullptr` while the window shows black: `/anim/black`, the wait for the first camera frame). `/anim/record` and Cmd+R set its request; `update` acts on it. Each start opens `<project>/recordings/<date-time>.mov`; `stop()` calls `finish()` after the status `bye`. The `record` config block (`codec`, `rate`) is read by its constructor. `Recording.hpp` holds the pure parts (the frame schedule, the ffmpeg arguments, the size rule, the file name). Design: `docs/output-plan.md`, S3.
*   **Shutdown:** there is one exit path, `run()` returning into `stop()` — `cue_app::disconnect` (free the voice group, `/notify 0` from the listener socket, `/anim/bye`), then finishing the recording, joining the camera threads, closing the socket. `Cmd+Q` (GLFW's macOS menu turns it into a window-close request) and the window close button reach it through `context.shouldClose()`; `SIGINT` (Ctrl-C in the terminal) and `SIGTERM` reach it through `cue_app::installShutdownSignals` (`src/app/ShutdownSignal.hpp`, shared with `lua_cli`), whose handler does nothing but set the flag `cue_app::shutdownRequested()` returns, which the same loop polls. The handler is deliberately that thin: it can run on any thread at any point, so freeing SC nodes or printing from it risks deadlocking against a lock the main thread is holding. A **second** Ctrl-C restores the default disposition and re-raises, the escape hatch if the graceful path wedges.
    **The cue keeps ticking while `stop()` runs** — the timer thread, the OSC listener, analysis tasks and MIDI all run until their owners stop — and every tick sends its output *after* releasing `m_luaLock`, so freeing the voice group cannot by itself stop a spawn that is already on its way out. `SuperColliderManager::leave()` closes that gap: cue `/sc/` output goes through `sendCueMessages` under a shared lock, and `leave()` takes the lock exclusively (waiting for a send in progress) and marks the manager left before it frees the groups; from then on cue `/sc/` messages are dropped. Parameters are not gated: `~LuaCoreProcess` joins the analysis workers and then destroys the `CueRunner` (its timer, MIDI and file-watch threads) before any member, because a tick's parameters reach the `Scene` and the `Recorder`. `launch_animism.sh` `exec`s the binary so no wrapper shell sits between the terminal and the handler.

#### `lua_cli` - the windowless alternative

* `servers/lua_cli/` (`LuaCliProcess`, holding a `UDPServer m_udp` and receiving through its callback) is a second application controller for work with no video: the same setup steps as `LuaCoreProcess::init` (config, UDP + scsynth socket, `SuperColliderManager`, `CueRunner`, default cue, then `start()` last; `lua_core` starts the default cue only once the scene and its parameters exist), which both apps call from `src/app/CueAppSetup.hpp` (namespace `cue_app`), but no cameras, GL context, scene, GUI or keyboard map. MIDI, OSC in/out, the timer tick and cue hot-reload all live in `CueRunner`, so they work unchanged. Outgoing OSC goes through the shared `cue_app::sendCueOutput`; `lua_cli` has no parameters to apply it to.
* The main thread waits (`run()`, a 100 ms sleep loop) until SIGINT/SIGTERM; when stdin is a terminal the same `cue_app::CueConsole` as `lua_core` reads it on a thread of its own: `<int>`, `c <name>`, `n`, `p`, `r`, `h`, `.<key> ...` (a press and a release per name, through `keyToLua`, so a cue's `"key"` handlers work without a window), `/address args` (an OSC message through `receivedBundle`), and any other line goes to `CueRunner::evalLua`, which evaluates it under `m_luaLock` with `output` and `state` set as globals and sends what was written to `output` after releasing the lock. Shutdown is SIGINT/SIGTERM (`installShutdownSignals()`; a second one force-quits, as in `lua_core`); Ctrl-D only closes the console. Then the same `cue_app::disconnect` as `lua_core`. Start it with `CVGL_BIN=lua_cli launch_animism.sh`. Usage: `docs/lua-cli.md`; design: `docs/lua-cli-plan.md`.

### b. `Scene` - The World Model

* **Responsibility:** To manage the state of everything that can be rendered. It is the single source of truth for the "world" and provides a high-level API for the `MainProcess`.
* **Key Interactions:**
    * **Owns** the `Renderer`, the screen (`Screen`: the fixed-size multisampled image everything routed `to screen` draws into, resolved to a texture), all `Drawable` objects, and four parts with classes of their own in `src/gl/scene/`: `ShaderLibrary` (the `ShaderSpec` blueprints, the shader folders' files and reload on save), `UserOperations`, `FlowField` (the flow pass and its field) and `Sources` (the camera and CV textures, and the placements). `Scene` passes a part what it needs, a render's values in a `scene_plan::RenderInfo`; each part registers its own parameters, except an operation's image inputs, which are tex names and so the scene's. The built-ins' `Shader` programs are in the renderer's map, each user operation's in the operation. The compositing core is `Scene` itself: planning `/gl/chain` (`SceneChain.cpp`), the passes (`ScenePasses.cpp`) and the parameters (`SceneParameters.cpp`), sharing the types in `ScenePlan.hpp`.
    * **`init(shader_paths, screen_size)`:** Refuses a screen size over the GPU's texture or renderbuffer maximum, makes the screen, creates the `Renderer`, defines the `ShaderSpec`s, reads and compiles each spec's two files, and registers all the `Drawable` objects that will exist in the world (e.g., `frame`, `auto_contour`, `auto_hull`). Nothing is embedded: a file such as `engine/mix.fs` is taken from the first folder in `shader_paths` (`paths.shaders`, default `["shader-lib/"]`) that holds it, a copy in a later folder printing one line naming both. A file no folder holds makes `init` return false, naming the file and every folder searched; a failed compile does too, naming the spec and both paths. `ShaderLibrary` keeps the resolved paths per spec for reload.
    * **User operations (G4):** `loadOperations()` (GL thread, after `init` and before `getParameters`) loads each `.fs` directly in a listed folder (not recursive; folders in order, names sorted) whose file starts with an ISF-shaped JSON header, as a `UserOperations::Operation`: its name (the stem), path, parsed header (`IsfDesc`, `parseIsf` in `src/gl/scene/IsfOperation.cpp`, no GL), its own program, its input values, and its `GL_RGBA16F` target. One whose header says `"PERSISTENT": true` (`Operation::persistent()`) has a pair of `GL_RGBA32F` targets instead: `run` swaps them before drawing, so `target` is always this frame's output and `last`, which the shader reads as the image `LASTFRAME` (texture unit 8; transparent past the screen's edge), the frame before's. `/gl/<name>/clear` sets `clear_pending` (an atomic, so any thread), and the next `run` empties both first; making the pair sets it too. A stem that is not `[a-z0-9_]+` or starts with `_` (a target's mark), is a built-in's `/gl/chain` word or a tex name (`screen`, `motion`, `cv_*`, `camera*`), equals a segment the scene uses directly under `/gl/`, or an earlier folder already has, is not loaded and warns; so is a file with no header. A header that fails to parse leaves the operation with no inputs and no program, and code that fails to compile leaves it with its parameters and no program; either way its name stays an operation, not a target. The compiled source is `assembleSource`'s: the file to its `#version` line, the prelude `engine/isf_prelude.glsl` (placement of image inputs, `TIME`, `TIMEDELTA`, `FRAMEINDEX`, `RENDERSIZE`, `unpremultiply`), `#define LASTFRAME 8` in a `PERSISTENT` file, a `#define` per image input (its texture unit) and a uniform per other input, a `#line` so compile logs give the file's own line numbers, then the rest of the file. The list of operations never changes size after loading, so the parameters' captured pointers stay valid. Spec: `docs/compositing-framework-plan.md`, G4 spec.
    * **Reload on save:** `watchShaders()` (called by `MainProcess` after `getParameters`) starts one `efsw` watcher over every listed folder, recursive; its callback (efsw's thread) only adds the path to `m_changed_files` under `m_reload_lock`, through `shaderFileChanged(path)`, which tests call directly. At the start of `render` (GL thread) the set is swapped out and each path handled, the built-ins' and the prelude by `ShaderLibrary::applyShaderChanges`, the rest by `UserOperations::applyChanges`: a built-in's file recompiles every spec naming it (`addShader` replaces the program; every pass looks the program up each frame, so nothing holds the old one); the prelude recompiles every operation; an operation's file is re-parsed and, when its inputs (names and types) are the same, recompiled with its values kept (other header changes apply at restart), else it prints `inputs changed: restart to apply` (or `PERSISTENT changed: restart to apply`; a persistent operation that recompiles keeps its pair); a new `.fs` prints `new shader: restart to load`. A failed parse or compile keeps the old program and prints why. The listener is declared before the watcher, so the watcher (whose destructor joins its thread) goes first, and `~ShaderLibrary` resets it before anything else.
    * **Mask producers:** a table of named producers (`cv_<name>` for each known CV tex, then `lumakey`, `motion`, `mask_combine`), each with the shader spec it runs (`MaskProducer::shader`: its own name, or `cvmask` for a CV entry), that spec's attributes (the `/gl/lumakey/`, `/gl/motion/` and `/gl/mask_combine/` parameters; `cvmask` has none) and a scene-owned `GL_RG8` target at the screen's size, plus a 1x1 "absent" mask (value 1, coverage 0) that stands in for no mask and for unknown names. The `cv_<name>` masks and `motion` are *sources*: made before any `/gl/chain` entry and readable from anywhere. `lumakey` and `mask_combine` are `/gl/chain` operations, read only by what is listed after them (earlier-only), so no cycle can be written: `lumakey` keys any tex (`/gl/lumakey/in`), `mask_combine` combines two masks (`/gl/mask_combine/a` and `/b`). `made` says a producer ran this frame (cleared at the start of every `render`), and `getTexture(name)` returns its target then (0 otherwise), for tests. The names (`/gl/chain`, every drawable's `/to`, `/gl/feedback/in`, `/gl/lumakey/in`, `/gl/feedback/pregain/mask`, `/gl/feedback/fb/mask`, `/gl/mask_combine/a`, `/gl/mask_combine/b`, `/gl/mix/a`, `/gl/mix/b`, `/gl/mix/amount/mask`, the layers' and fills' `tex` and the layers' `mask`) live in one `Names` struct, written on any thread and copied once per use on the GL thread by `names()` under `m_names_lock`; a name that cannot be read has no data and warns once per address and name (`m_warned`).
    * **Layers and fills:** the drawing consumers are four layers (`layer_1`..`layer_4`, OSC `/gl/layer/N/`, draw orders 2-5), the `contour` and the filled hull (`/gl/hull/filled/`); all use the `fill` shader (`FillShaderSpec`: `color`, `invert`, and `channels`, `fill_map`, `fill_bounds`, `premultiplied`, `screen_size` and the layer mask with its own map and bounds, set by the scene). Each names a tex in `/gl/<prefix>/tex` (`/gl/layer/N/tex`, `/gl/contour/tex`, `/gl/hull/filled/tex`): `cv_<name>` (the active processor's tex, camera space, placed by the analysed camera's placement), a GL mask (`lumakey`, `motion`, `mask_combine`: screen space, a two-channel value/coverage, so no data is transparent), `feedback` (the loop), `mix` or a target `/gl/chain` lists (screen space, premultiplied, which the shader undoes), `camera` (the analysed frame, placed by the analysed camera's placement) or `camera_<n>` (camera n's newest frame, placed by camera n's own), both camera space; `""` draws nothing on a layer and the solid colour on a fill. A layer is a screen-space drawable and always covers the screen; it reads a camera-space tex at the screen position through that image's `map` (screen texcoords to image texcoords) inside its `bounds`, so the picture shows where its source sits and nothing is drawn outside it. A screen-space tex has the identity map. A camera-space tex whose source is unplaced (no frame yet) has no data. `/gl/layer/N/mask` crops a layer: its alpha times what the named tex would show as alpha (a mask's value times its coverage, a colour tex's alpha, a mono tex's value; no data hides), `/gl/layer/N/mask/invert` flipping it. `setCvTexNames` and `setCameraCount` (after `init()`, before `getParameters()`) give the known names; `setCvTextures` uploads each CV tex of a set once; `setAnalysisFrame` and `setCameraFrame` (GL thread) upload the `camera` and `camera_<n>` slots, and `frame` shows the `camera` slot's texture. Before each target's pass and the screen's, `resolveConsumers()` resolves each consumer drawn there into its attributes and `external_texture`, by earlier-only at that position (a name listed at or after it draws nothing there and warns once). `cvTexturesInUse()` and `camerasInUse()` are the CV names and camera ids that a drawable or stage that runs names (the plan's). Passthrough publishes nothing, so no CV tex shows then.
    * **`updateFromAnalysis()`:** Encapsulates the logic for updating the scene based on CV data. It clears old dynamic geometry, loops through analysis results, calls `updateGeometry` on the appropriate `Drawable` objects, and finally calls `uploadAllDynamic()`. A drawable registered `is_static` is not touched: the `frame` quad, and `lua_shape` / `lua_bezier`, whose geometry belongs to the cue and stays until `/gl/lua_shape/points` / `/gl/lua_bezier/points` replace it. `applyLuaGeometry()` applies new Lua points once per draw (`lua_core`'s main loop), whether or not a camera frame arrived.
    * **Placements (S2):** a source is a camera id; each has a placement, an area of the screen (`/video/<n>/area`, `x y w h` in 0-1, top-left origin) and a fit inside it (`/video/<n>/fit`, `fit` or `fill`), both registered by `setCameraCount`. The setting is a `Sources::Placement` (`fit`, `area`, read with `placementOf(id)`). `cameraToScreen()` (`Transform2D.hpp`) turns an image size, the screen's size, the area and the fit into a `Transform2D` (camera 0-1 to screen 0-1, `q = p * scale + offset`, Y down), or nullopt when a size is not positive (the image's, the screen's or the area's); `ndcMatrix()` is the vertex shader's `transform_matrix`, `sampleMatrix()` the shaders' screen-to-camera read, and `visibleBounds()` the part of the source the area shows. The same type is the screen-to-window map (`screenToWindow()`). `setAnalysisCamera(camera_id, size)` names the camera the analysis frame, the CV textures, the flow field and the geometry come from, and the display frame's size; `render` has `Sources::place` read each source's `Placement` once at its top and build `m_analysis_to_screen` and each `camera_<n>`'s `m_camera_to_screen` (with `m_analysis_area` / `m_camera_areas`, the area copies the transforms were made from, which every reader in that render uses), and `analysisToScreen()` returns the analysed one. A drawable is screen space (the four layers, `lua_shape`, `lua_bezier`: identity transform, no scissor) or camera space (`frame`, the contour, the hulls, the min rect, the defects: the analysed `cameraToScreen`'s `ndcMatrix()`, scissored to its area, skipped while it is unplaced). `lua_shape` and `lua_bezier` points are screen 0-1; Lua's `cameraToScreen(x, y)` maps a point in the analysed frame to screen 0-1.
    * **`render(dt)`:** Encapsulates the logic for rendering a frame. It sorts the `Drawable` objects by draw order (stable; ties by name; `/gl/<prefix>/order` sets it) and computes the frame's `Plan` from the names and the enabled flags: `/gl/chain`'s accepted entries in run order (targets: the user's own names, which start with `_`, up to 8; any other word must be an operation, else it is ignored and warned about; `lumakey`, `mask_combine`, `feedback`, `mix`; the screen implicit and last), which entries run (`feedback`, and each compiled persistent user operation, whenever it is listed; any other when something that runs reads it, marked in one pass from the screen back to the first entry, since every read points earlier), which source masks are needed, the positions each enabled drawable is drawn into (`/gl/<prefix>/to`: `screen` and/or listed targets), whether flow is in use, and the cameras and CV texes in use. Nothing caches the plan: `render`, `newCameraFrame`, `cvTexturesInUse` and `camerasInUse` each compute it. It then makes or frees the targets (`GL_RGBA16F` at the screen's size, fixed at `init`; the loop's two `GL_RGBA32F` buffers are made when `feedback` first runs and freed when it is unlisted, and `mix`'s and each user operation's `GL_RGBA16F` target, or persistent pair, likewise), runs the flow pass, the needed source masks (a `cv_<name>` mask maps that CV tex from camera space into screen space through the analysed placement's map and bounds, its grey level (a colour tex's brightness) as the value, no data outside the placed picture or while the latest set lacks the tex; `motion` keys the flow field on speed), then each entry that runs, in `/gl/chain` order: a target is cleared and its drawables drawn into it through `Framebuffer::bind()`'s separate blend, which stores premultiplied colour; `lumakey` keys `/gl/lumakey/in` on luma (any tex, read through its map and bounds) and `mask_combine` combines two earlier masks by `/gl/mask_combine/op` (an input without data taking no part), each into its own `GL_RG8` target (R value, G coverage; coverage 0 = no data, read as 1 by the gains); `feedback` is a fullscreen pass drawn by the scene itself, not a `Drawable` (the target `/gl/feedback/in` names, times `/gl/feedback/pregain` and its mask, over the previous loop buffer faded by `k` and its mask as `fb * m^(60 dt)`; `/gl/feedback/clear` empties both buffers at the pass's next run), whose output is the tex `feedback` that a layer shows; `mix` is another, `mix(a, b, w)` of `/gl/mix/a` and `/gl/mix/b` (any tex, read through its map and bounds, as a layer at white shows it: premultiplied, no data transparent) with `w` = `/gl/mix/amount` times the alpha of the tex `/gl/mix/amount/mask` names (no data 0), clamped to 0..1, into the tex `mix`; a user operation (`runUserPass`) is a fullscreen pass of its own program into the tex `<name>`, its image inputs (`/gl/<name>/<NAME>`, any tex) resolved earlier-only and read through their maps as `mix`'s are (`_isf_map0..7`, `_isf_bnd0..7`), on units 0-7, with `TIME`, `TIMEDELTA`, `FRAMEINDEX` (a counter of `render` calls) and `RENDERSIZE` set. Last it binds and clears the scene's own screen (a fixed-size 4x-multisampled `GL_RGBA8` `Screen`, the size from `init`) with the app's blend, draws the drawables routed to `screen` into it and resolves it into a texture (`getTexture("screen")`). Nothing about the window enters `render`, so a resize or a minimised window changes nothing rendered. `present(window_pixels)` blits that texture, fitted whole and centred with black bars (`fitRect`, `Transform2D.hpp`), into the window's framebuffer. `k` comes from `/gl/feedback/decay` (seconds to -60 dB, using `dt`) unless `/gl/feedback/fb` > 0 overrides it. Design: `docs/gl-feedback-plan.md`, and `docs/compositing-framework-plan.md` (G3, G3-mix, G4, G5).
    * **Flow and displace (G1):** `newCameraFrame(frame, captureSeconds)` (GL thread, before `render`) feeds GPU optical flow while `feedback` is listed in `/gl/chain` and `/gl/feedback/displace/amt` is not 0, or the `motion` mask is needed (`flowInUse()`, from the plan): the frame is area-resized to `/gl/flow/height` rows, converted to luma and uploaded into `FlowField`'s `FlowTargets` (two `GL_R8` textures with their capture times, and a `GL_RG16F` field, sized by the camera frame, not the screen). The next `render` runs `flow.fs` on the last two frames (hsflow or normal flow, `/gl/flow/*`; `/gl/flow/method 2` instead runs OpenCV DIS on the CPU and uploads its result into the same field) when they are within 1 s of each other, writing a field in camera texcoords per second; the interval comes from the capture times, not the GL thread. The `feedback` pass then resamples the previous loop buffer along that field by `amt * dt` (through the analysed placement's map and bounds, so a letterboxed frame displaces only inside the frame area; a field older than 1 s of scene time, or one from before flow was last out of use, is not used). Flow reads the camera frame itself, not the `Frame` drawable's texture. Design: `docs/compositing-framework-plan.md`.
    * **`getParameters()`:** Implements the `IControllable` interface: `builtInParameters()`, then each user operation's (`/gl/<name>/clear` for a persistent one, then `/gl/<name>/<NAME>` in header order: a tex name for an `image` input, else a value with the header's range and default). `builtInParameters()` assembles a complete list of controllable parameters by asking each drawable's `ShaderSpec` to `bindParameters()` to that drawable's attributes, prefixing the result with the drawable's `osc_prefix`, generating `/gl/<prefix>/enable`, `/gl/<prefix>/order` and `/gl/<prefix>/to` for every drawable, and adding the scene's own controls (like `/gl/chain` and `/gl/defect/min_depth`). The tex dropdowns take their choices from a function (`Parameter::choices`), so they list the targets `/gl/chain` lists now.

### c. `Renderer` - The Stateless Worker

* **Responsibility:** To be a pure, stateless "worker" that takes a list of objects and draws them. It has **no knowledge** of specific shader types, uniform names, or application logic.
* **Key Interactions:**
    *   Its `draw()` method receives a list of `Drawable` objects, a map of `ShaderSpec`s and the current `RenderContext`, which carries the analysed `cameraToScreen` and `cameraScissor`.
    *   It iterates through the drawables and performs a simple, generic loop for each one:
        1.  Gets the correct `Shader` program.
        2.  Gets the correct `ShaderSpec` blueprint.
        3.  Calls `current_shader->use()`.
        4.  Sets common uniforms like the `transform_matrix`: the identity for a screen-space drawable, the context's `cameraToScreen->ndcMatrix()` (with `cameraScissor` enabled, and the drawable skipped while there is no `cameraToScreen`) for a camera-space one.
        5.  Delegates to the expert: `spec->setupUniforms(...)`.
        6.  Binds the texture (if any): `external_texture` when non-zero (a GL texture the drawable does not own, such as the tex a layer shows: a target, the loop's ping-ponging buffer, a mask), else its own `texture`.
        7.  Calls `mesh->draw()`.

### d. The `ShaderSpec` Hierarchy - The Experts

* **Responsibility:** Each concrete `ShaderSpec` (e.g., `SolidShaderSpec`, `LineExtrudeShaderSpec`) is the "expert" on a single shader program. It acts as a self-contained blueprint.
* **Key Interactions:**
    * **`vertexFile()` / `fragmentFile()`:** Name its two shader files, relative to a shader folder (`"engine/basic_vertex.vs"`); `ShaderLibrary` resolves and compiles them.
    * **`createAttributes()`:** Knows the structure of the uniform data its shader requires and provides a factory to create it.
    * **`createMesh()` / `drawMode()`:** The mesh type its vertex layout expects and the primitive it is drawn with. The defaults (`FillMesh`, `GL_TRIANGLES`) suit most shaders; `LineExtrudeShaderSpec` overrides both. `Attributes::setColor()` is the matching hook for a drawable's default color, a no-op for a shader that has none. Between them the scene never branches on a shader's name.
    * **`setupUniforms()`:** This is the most critical method. It knows the exact names and data types of its uniforms. It takes a generic `Attributes*` pointer, safely casts it to its own concrete `Attributes` type, and makes the specific `shader->set...()` calls.
    * **`bindParameters(attributes)`:** Returns the OSC-controllable parameters for one drawable's attribute block (e.g., `color`, `width`), as ordinary `Parameter`s built with the `param::` functions. Addresses are leaf names; the scene adds the drawable's prefix.

### e. The `Mesh` Hierarchy - The Geometry Containers

* **Responsibility:** To manage the vertices and indices for a piece of geometry and handle its upload to the GPU.
* **Key Interactions:**
    *   The `Mesh` class defines the polymorphic interface, most importantly the pure virtual `update()` method.
    *   `FillMesh` implements `update()` to handle batches of polygons, perform triangulation using `earcut`, and manage both vertex and index buffers.
    *   `LineMesh` implements `update()` to handle batches of polygons (usually just one for a single hull) and generate the extruded vertices required by the `line_extrude.vs` shader.

### f. `CueRunner` - The Engine
* **Responsibility:** To run the show's cues: it owns the Lua state, loads and hot-reloads cue files, and turns every input into one call of the current cue's `update()`.
* **Key Interactions:**
    * **Entry points, one per input:** `frameDataToLua` (camera frame), `oscToLua`, `keyToLua`, `mouseToLua`, `processMidiMessage` (the MIDI callback) and `timerLoop` (the clock thread). They are called from different threads. Each builds its event, takes `m_luaLock`, and calls the one private tick path, `runTick(event, [analysis,] source)`; what the cue wrote is sent with `sendOutput` after the lock is released (the frame path returns it to its caller instead). Two ticks on different threads can therefore send in the opposite order to the one they ran in: open, `CHANGELOG.md` Future improvements 24.
    * **The cue list:** `cueList()` returns a `CueList` snapshot (the cue order's names, the `lua-lib/cues` names, the current cue's number and name) for the inspector's "Cue" menu and the console's `l`. It has its own mutex (`m_cueListMutex`) and never takes the Lua lock, so the render thread does not wait on a tick. Lock order: the Lua lock, then the list mutex; nothing holding the list mutex calls anything that takes the Lua lock. The order, number and name are written at the end of every `loadCue` (and once in `initializeCueSystem`); the shared names are scanned in the constructor and by the file watcher's thread on any Add, Delete or Moved under the shared folder (compared as realpaths). `~CueRunner` destroys the watcher before its other members. `GUI::setCueList` per frame; a choice is `GUI::takeCuePick()`, sent by `LuaCoreProcess::draw` as `/cue` through `oscToLua`.
    * **`runTick()`:** Copies the event and the analysis into member storage (so a cue that wrongly keeps a reference past `update()` reads stale data rather than freed stack), runs `driveCueTick`, and returns the output bundle. A frame tick passes its own analysis; every other tick reads the latest frame's from a lock-free snapshot. Analysis a deselected CV processor made (its `n_processor_changes` is not the current `processorChangeCount()`, §3d; `lua_core` wires this with `setProcessorChangedFn`, asking `CVPipeline::processorChanged`) runs no frame tick, and the other ticks read empty analysis in its place until the new processor's first frame. Nothing else drops a frame: a cue change or hot reload does not.
    * **Closing open contours (`closeOpenContours`):** `frameDataToLua` keeps the set of contour ids the cue has an open note-on for (`m_openContourIds`, from the frames it ran; note-offs then note-ons of each) and the `n_tracking_restarts` of the last such frame. On the first frame after a tracking restart (processor change, passthrough, `/cv/track/reset`; §3a) it rewrites that frame's `prev_id` / `noteOff_prev_idx` to every open id, since the frame's own tracking was reset, so every note-on a cue sees gets one note-off. It runs before the analysis snapshot is stored, so timer/osc ticks see the same lists, modifies the frame in place (the inspector shows what the cue saw), skips stale frames, and survives cue changes and reloads (it describes the tracking stream).
    * **Instance events (`deriveInstanceEvents`):** `frameDataToLua` keeps the ids of each point set (a points model's result) in the last frame the cue ran (`m_seenInstanceIds`, which survives cue changes and hot reloads) and fills the set's started / continued (instance indices) and ended (ids) lists by comparing them with this frame's. Done at delivery, after the stale-frame return and before the cache, because a person has nothing to do with the processor: an event riding on a dropped frame would never reach the cue.
    * **`driveCueTick()`:** The cue lifecycle for one tick: hot reload if a file changed (`reloadIfChanged`), re-enter the cue after a SuperCollider boot (`reenterIfSCBooted`), hold the first cue until the server has answered (`holdFirstCue`), then `init()` once after a cue change and `update()`. While no cue has been entered (cue number 0: startup, before `startDefaultCue`) the first two do nothing.
    * **A cue's start (`setCueStartFn`):** on the tick where a cue's file has loaded and its `init` (if any) ran without an error, the start function is called after `init` and before `update`, with the tick's output and `entered`: true when the cue was entered, false when it was loaded again (`m_cueEntered`, set by `enterCue`, cleared by a start, so a cue entered with an error in it counts as entered once fixed). `lua_core`'s adds `/gl/reset` and `/cv/reset`, and `/gl/clear` if entered, so a cue inherits no setting from the one before (§4a). `lua_cli` sets none.
    * **`setGlSettings()`:** makes the Lua global `gl_settings` (every `/gl/` setting's address, and each user operation's image inputs) that `lua-lib/lib/gl.lua` checks a patch against. `lua_core` calls it once the parameters are collected.
    * **`enterCue()`:** The one way to switch cue (OSC `/cue`, MIDI map action, keyboard map, startup default): sets the cue number, clears `state`, restarts the cue clock and loads the cue; its `init()` runs on the next tick.
    * **Resource Management:** It integrates the `SuperColliderManager` so cues can allocate node IDs and pool buffers without tracking them. Note that reclamation is driven by the *synth* ending (`/n_end`), not by the cue changing — a cue transition frees nothing on its own, so a cue that spawns persistent voices is responsible for killing them.
    * **Hot Reloading:** Watches the filesystem and automatically reloads Lua cues when they change.

### g. `SuperColliderManager` - The Audio Guardian
* **Responsibility:** To abstract the SuperCollider server state and provide safe resource management.
* **Key Features:**
    * **ID Pool:** Manages a pool of Node IDs (4000-10000) to avoid collisions. A full pool refuses (`getNextId` / `nextID` return -1, `persistentID` returns `-1, false` and registers no key) rather than reusing a live ID, as the Buffer Pool bullet after it does for buffers; the refusal is reported once per episode.
    * **Buffer Pool:** Two allocators, not interchangeable. `poolBufferFor(node, argName)` hands out a **pre-allocated** slot owned by that `(node, synth arg name)` pair for the node's lifetime — so a per-frame update rewrites the same buffer in place instead of consuming the pool, and the slot is released on `/n_end`. Exhaustion is therefore bounded by concurrency (voices x buffer args) rather than update rate, and it reports (`Buffer Pool 100% Full!`) instead of recycling a buffer a running synth is still reading. `allocBuffer(node)` allocates a fresh bufnum and needs the caller to send the asynchronous `/b_alloc` — only for buffers larger than a pool slot (128 frames). The pool is addressed by logical slot index and unusable until scsynth reports the slot -> bufnum mapping via `/envBufMap`; server startup is manual, so both boot orders recover on their own. A **third** allocator,
`poolChainBusFor(node, linkName, width)`, hands out private buses for runtime synth chains — same
ownership shape (one `(node, name)` pair, released on `/n_end`) but no server round-trip at all,
since a bus is an integer: a first-fit claim of exactly `width` contiguous channels inside the
`(base, channels)` run `/sc/chainBusPool` carries (every audio bus above `~sends` and `~nodes`). Owned against the chain's *group*, so `onNodeEnd` needs no group-aware bookkeeping;
`clearAllNodes` drops the claims and keeps the geometry, which is still the boot script's truth
after a voice-group clear.
    * **The leak sweep:** Reclamation is driven only by `/n_end` from scsynth (`processInputBundle` -> `onNodeEnd`); there is no timeout. scsynth queues node notifications in a 1024-entry FIFO drained once per audio callback and drops overflow silently, so a burst of ended nodes (a pedal release ending hundreds of chains) loses most of its `/n_end`. `tick()` therefore polls `/status` every 2 s while an ID older than 2 s is held; if the server reports <= 200 nodes and the app holds more such IDs than that, it sends `/g_queryTree 0 0` and reclaims every allocated ID the tree lacks that is more than 2 s old (younger ones may have an `/s_new` still in flight), chain buses included, via `onNodeEnd`. The 200-node gate keeps the reply under macOS loopback's 9216 B datagram limit (a synth entry is <= 43 B) and away from scsynth's 64 KB audio-thread reply buffer. The query is also skipped when the reported nodes plus the IDs the app allocated since the `/status` exceed 200, so a chord landing in between cannot overflow it. The sweep does **not** send `/n_free` — it reclaims client-side IDs and buffer reservations only, and cannot kill a synth that is genuinely stuck on the server; it also heals only once the server is nearly empty. A node that was never created (a spawn abandoned because its buffers could not be resolved) gets no `/n_end` either, and the sweep reaches its ID only once the server is nearly empty — so `releaseNode(id)` runs the same cleanup explicitly, exposed to Lua so `lib/sc.lua` can hand back what a failed spawn already claimed.
    * **The Voice Group:** All dynamic voices are spawned into a group the app owns exclusively (default 1500, the boot script's `~groups` `\source -> 1500`). `reset()` empties the *clearable groups* with `/g_freeAll`: the list the boot script sends with `/sc/reset`, voice group first. `config.json` `osc.voice_group` is only the value until that message arrives, because the boot script assigns the IDs and a number mirrored in config would eventually not match. Never group 1, which is shared with the boot script's persistent synths (reverb, delay) (`tests/sc/test_group_topology.scd`); and a boot script must not nest its own groups under a clearable group, which the clear would delete. The boot script creates the groups; a `/fail` saying one is missing (at startup, or after a hand-run `m.freeAll`) is reported in red by `reportSCFailure` and never repaired, because the boot script decides where groups sit (`docs/sc-routing-plan.md`). `lib/sc.lua` reads the voice group back via `sc:voiceGroup()`. `freeVoiceGroup()` empties the clearable groups on a clean quit, so persistent voices with no `doneAction` do not outlive the app. Every other named group the boot script declared in `~groups` (`fx`, `decode`, `master`, ...) arrives separately over `/sc/groups`, sent alongside `/sc/reset` **and re-sent in answer to `/getBuffers`** — the server is started by hand, so an app that launched after it would otherwise get `-1` for every name and silently fall back to the voice group. Those are never in `m_clearGroupIDs` — reset() must never empty a group holding persistent nodes — but `sc:groupID(name)` resolves any of them for `lib/sc.lua`'s `group`/`order` params. Both `/sc/groups` and `/sc/chainBusPool` are consumed by `processInputBundle` and then stripped, so neither reaches a cue's `update()` (`test_supercollider_boot_messages`).
    * **Leaving:** `leave()` is the app's last word to the server. Every cue's `/sc/` output reaches scsynth through `sendCueMessages`, from whichever thread ticked; after `leave()` that drops what it is given, and `leave()` waits out a send already in progress, so no voice is spawned after it `/g_freeAll`s the clearable groups. Then `/notify 0`. Both programs call it from `stop()`, through `cue_app::disconnect`.
    * **FFI Exposure:** Provides C-style bindings so Lua scripts can directly request IDs/Buffers (`sc:nextID()`, `sc:poolBufferFor()`, `sc:configurePool()`, `sc:poolSlotsInUse()`, `sc:voiceGroup()`, `sc:groupID(name)`, `sc:releaseNode()`, `sc:poolChainBusFor()`,
`sc:chainBusPool()`, which returns channels, in use and the largest free run) without managing the state themselves. Declared for the LSP in `lua-lib/cvgl_annotations.lua`.

---

## 3. CV Architecture & Threading Model (New)
The Computer Vision (CV) subsystem has been re-architected to be **asynchronous** and **thread-safe** while maintaining high performance (1080p @ 60fps).

### a. The Asynchronous Pipeline
To prevent heavy CV analysis from blocking the main render loop (and camera driver), analysis happens on a dedicated background thread pool.

```
[Camera Thread (DeckLink/Webcam)]
 |
 +-> [processFrame()] -> cacheCameraFrame(), then CVPipeline::processFrame (try-lock on m_process_lock)
      |
      +-> [Preprocess] (resize; then each running processor in list order: reset it if it did not run on the last frame, `ICVProcessor::run`) -> the first one's in-use CV textures (`mask`, `display`, ...), moved into the back `CvTexSet` with the frame
      |
      +-> [analyzeFrame()] (still under m_process_lock; drops the frame when shutting down or when
           |               kMaxQueuedFrames frames are already queued)
           |
           +-> [analysisInput() of each running processor] -> it hands over its buffers (Zero-Copy
           |                              move); passthrough hands over nothing
           |
           +-> [ThreadPool Enqueue] -> ONE pool task per frame, passthrough included; returns immediately
                          |
                          v
                [Analysis thread (pool)]
                  |
                  +-> [m_contours.analyzeContours()] (Find Contours in the first processor's image,
                  |                                   hulls; passthrough: empty data)
                  |
                  +-> [ContourSet::measureStats(statLayers(inputs))] -> per-contour pixel stats, over
                  |                                   every running processor's layers
                  |
                  +-> [stampResult] -> the FrameStamp: frame_time, n_processor_changes,
                  |                    n_tracking_restarts, frame_interval, aspect
                  |
                  +-> [processResult()]
                        |
                        +-> geometry callback (geometryToGL: publishes to a SwapBuffer; runs here, in any order)
                        |
                        +-> [NewestGate m_tracking.offer(seq)] -> one frame at a time
                              |
                              +-> [m_contours.measureShapes()] (per-contour geometry, centroids)
                              +-> [m_contours.track()] (ids, noteOn/noteOff; starts from empty history
                              |                        when the frame's n_tracking_restarts is new)
                              +-> [PointsModel::latest()] each points model's newest result, attached
                              |                        as AnalysisData::point_sets
                              +-> mapping callback (processMapping: the cue's "frame" tick)

[GL Thread, draw()]
 |
 +-> [frameToGL()] when a camera frame was accepted since the last draw: swaps the frame buffers, takes the results and the inspector bundle, and returns which of the three are new (`IsNew`)
 +-> [updateContours()] every draw: rebuilds the scene's contours on new results, clears them when the processor changed
```

The passthrough frame tick (no processor) runs on a pool thread, like any other analysis, not on the
camera thread. Tracking runs right after analysis on the same pool thread; there is no re-queue
behind other waiting work.

Analyses finish in any order, but tracking compares a frame with its predecessor, so it must see
frames in order and one at a time. `analyzeFrame` stamps each analysis with a sequence number
(frame order, since it runs under `m_process_lock`) and `processResult` offers it to
`NewestGate` (`src/utils/NewestGate.hpp`, `CVPipeline::m_tracking`). The gate never runs
two items at once, drops an item older than the last one taken, and when several are waiting runs
only the newest; so under load a cue skips to the newest analysis rather than receiving every one.
`offer` never waits: a pool thread that finds the tracker busy leaves its item for the thread
running it and returns to the pool. A passthrough frame offers an empty analysis the same way, and
falls under the same queue-full drop as any other frame.

A processor's whole part in this is `analysisInput()`, which returns an `AnalysisInput`: the
threshold image contours are found in, and a `layers` function that makes, on the analysis thread,
the named images (`StatLayer`s) the contours' pixel stats are measured over. Processors whose
layers are "color channels + focus layers of one image" return `colorLayers(image, color_mode)`,
where `color_mode` is the pipeline's one `/cv/color_mode`;
Canny adds its edge image, DenseFlow its flow layers (masked by its motion mask, so a still interior
does not dilute them) and `moving` (that mask as 0 and 1), TextureSynthesis its threshold, a
described image model (`models/<name>.json`) its mask, 0-255, named `<name>`.

With several processors running (§3d), the first one's threshold image is the one searched, and
`CVPipeline::statLayers` joins all their layers in list order, keeping the first of two with one
name. Nothing is matched between them: every processor sees the same resized frame, so a contour
from one covers the same pixels in another's layers. TextureSynthesis's images are its model's size,
so it runs alone (`ICVProcessor::runsAlone`).

Everything after that is `ContourSet`
(`src/cv/ContourSet.hpp`, `CVPipeline::m_contours`): `analyzeContours` finds the contours,
`measureStats` measures each one filled over every layer (a layer with a mask counts only the masked
pixels; a contour inside another counts for both), `measureShapes` measures the shape, and `track` follows the contours from frame to frame.
`focus(i)` is computed in `measureShapes` from the layers named `edge_strength` and `intensity`
(`appendFocusLayers`), so a processor without them reads focus 0. An empty threshold returns an
empty input and must leave the processor's other buffers untouched, so a skipped frame costs
nothing.

**Points models.** A description with a points decoder (`decoder.kind` `"movenet"` or `"mediapipe_hand"`, `models/movenet.json`, `models/mediapipe_hand.json`) is a `PointsModel` (`src/cv/models/PointsModel.hpp`), not a processor: selected by `/cv/models`, with its own thread. The kinds are one table, `src/cv/models/ModelKinds.cpp`: a row is a kind name and a factory, and the factory's type (`image` or `points`) says which setting the kind feeds; a factory parses its description, checks the network files are there and loads them. A points kind is a `PointsKind` that the `PointsModel` runs: the `PointsModel` owns the thread, the selection, newest-wins and the newest result; the kind owns its networks and its history. `processFrame` offers every frame to each selected model, whose kind prepares it on the camera thread (`PointsKind::prepare`; MoveNet fits it into the network's input with `fitImage`, so the model thread never reads the camera's `UMat`; `mediapipe_hand` copies the whole frame, because where it crops is known only from the last result, on the model thread) and leaves it for the model's thread, newest wins. That thread runs the kind (`PointsKind::run`) and keeps its newest result. MoveNet gives the instances ids that stay the same from result to result by position (`InstanceIds`, by `matchNearest`, the loop `ContourSet::track` also uses); `mediapipe_hand` tracks from its own landmarks: each hand is cropped from its last landmarks, the palm detector runs only while fewer than `max_instances` hands are tracked, and a detection that overlaps a tracked hand is dropped. `runTracking` attaches every model's newest result to the frame it is tracking, after the contours, as a `PointSet` in `AnalysisData::point_sets`; a result can be older or newer than that frame's contours. The started / continued / ended lists are not made there: `CueRunner::deriveInstanceEvents` compares ids with the last frame the cue ran (§2f).

**The tracking restart count.** Tracking history lives in the `ContourSet`, so a processor switch or `/cv/track/reset` must start it afresh without racing frames in flight. `CVPipeline` keeps `m_n_tracking_restarts`, bumped by a change of the first processor (in `selectProcessors`, beside `m_n_processor_changes`) and by `/cv/track/reset` (which empties nothing itself); `CVPipeline::processFrame` stamps it on each analysis as `AnalysisData::n_tracking_restarts`. The history carries the count of the frame it was made from, so `ContourSet::track`, which the gate runs one frame at a time, empties it when a frame's count differs: the first frame after a restart is tracked against empty history (all note-ons, no note-offs). `m_select_lock` makes the processor change count, tracking restart count and list of processors change together and be read together in `CVPipeline::processFrame`: without it no load order makes the three consistent, and a frame stamped with an old tracking restart count but a new processor change count (or the reverse) would let a cue see one frame tracked against stale history. Lock order is `m_process_lock` then `m_select_lock`. `CueRunner::frameDataToLua` closes what the cue left open (§2f).

### b. Thread Safety Strategy
The system uses a "Three-Lock" strategy to manage concurrency between the Camera Driver, Main Thread, and Worker Threads; a small `m_select_lock` (taken inside `m_process_lock` by `CVPipeline::processFrame`, and by `selectProcessors`, `isRunning`, `processNames` and `/cv/track/reset`) keeps a frame's processor change count, tracking restart count and processors consistent. A fourth stage, `NewestGate`, orders tracking and the mapping callback (see the pipeline above); it is not a lock the other threads wait on.

1.  **`m_process_lock` (The Gatekeeper):**
    *   **Scope:** `CVPipeline::processFrame()`
    *   **Mechanism:** `std::try_to_lock`
    *   **Purpose:** Enforces that **only one camera** can effect the CV state at a time. If the engine is busy (or a second camera thread tries to enter), the frame is dropped prevents Race Conditions and Segfaults.

2.  **`m_frame_lock` (Display Sync):**
    *   **Scope:** Swapping `m_frame_back` to `m_frame_front`.
    *   **Purpose:** Ensures the GUI always displays a complete, tearing-free image. Each frame buffer carries the frame's capture time (`CVPipeline::processFrame`'s `frame_timestamp`) and the two swap together; `swapFrameBuffers()` returns whether it swapped, `analysisFrameTime()` reads the front's (GL thread). `draw()` hands the front frame and its capture time to `Scene::newCameraFrame` on a swap, and uploads it as the `camera` tex (`setAnalysisFrame`) once per new frame while `/video/enable` is on (a swap while it is off is uploaded when it comes back on, so off freezes `camera` for every reader). Every camera's `processFrame` keeps its newest frame (`CachedFrame`, under `m_camera_frames_lock`, held only to copy a header and a count) while an enabled layer or fill names `camera_<n>`; `draw()` publishes `camerasInUse()` and uploads each in-use frame once per new count (`setCameraFrame`). The CV texes swap with the frame (`CvTexSet`, front and back, same lock), so a tex always matches the frame under it; `draw()` uploads a set when its time differs from the last uploaded (`Scene::setCvTextures`, not gated by `/video/enable`) and tells the camera thread which names to make (`setTexturesInUse(cvTexturesInUse())`, under `m_textures_in_use_lock`).

3.  **`SwapBuffer` (Result Sync):**
    *   **Scope:** `geometryToGL` / `processMapping` (the app's handlers for `CVPipeline`'s geometry and mapping callbacks) publish; `frameToGL` takes, once per draw when a camera frame was accepted (it moves the frame buffers, the results and the inspector bundle; `updateContours` then runs every draw).
    *   **Mechanism:** `SwapBuffer<T>` (`src/utils/SwapBuffer.hpp`): a front and a back value, a mutex held only for the move or swap, and a "ready" flag. `m_analysis_results` carries the geometry, `m_inspector_bundle` the bundle the inspector shows (`frameToGL`'s `inspector_bundle` flag tells `GUI::update` the bundle is new, so the plots' `PlotStore` records each bundle once).
    *   **Purpose:** Hands the worker thread's results to the GL thread, which reads the front value without a lock.

    **The display link's thread (not a lock, one more thread).** On macOS `Views` runs a `CVDisplayLink` for the pacing view's display; its callback runs on a thread of its own and does one thing: takes the tick mutex, increments the tick count and notifies a condition variable. `waitForTick` (main thread) waits on that count. Nothing else is shared. The link is stopped before the mutex and the condition variable are destroyed.

4.  **Recording (`Recorder`):** one writer thread and one child process. The GL thread reads each kept frame back through a ring of 3 pixel-pack buffers, each with a fence, and later copies a signalled one into one of 8 frame buffers and queues it (at most 8 entries); it never waits on the GPU. The writer thread pops entries and writes them whole to the pipe of an `ffmpeg` child (`posix_spawn`, its own process group, `FD_CLOEXEC` on the pipe so nothing else leaks into it). The two share one mutex (the queue and the free list); a full queue drops the frame (a repeat of the one before, counted). When the queue is closed and empty the writer closes the pipe and waits for ffmpeg up to 5 s, then kills it. ffmpeg dying or a full disk fails the recording and the show goes on.

### c. Performance: The "Zero-Copy" Move
To achieve 60fps at 1080p, we avoid deep copying memory (`cv::Mat::clone`) wherever possible.

*   **Standard Strategy (`std::move`):**
    In `analysisInput`, we use `std::move(m_threshold_output)` to transfer the buffer's pointer to the worker thread. This is instantaneous (~0ms) vs Cloning (~14ms).
    *   *Used by:* every processor except `ProcessorTextureSynthesis`, which hands over a
        `clone()` of its threshold.

*   **Exception (`clone`):**
    `ProcessorDifference` requires the **Previous Frame** for its history, so `process()` keeps
    `m_prev_frame = m_resized.clone()`. That clone is what lets `analysisInput` move `m_resized`
    to the worker afterwards without losing the history. It is slightly slower but algorithmically
    correct.

### d. Processor Selection
`CVPipeline`'s constructor builds every processor at boot, each under a short key (`basic`, `difference`,
`canny`, `denseflow`, `texturesynthesis`, `graphseg`, `seeds`, `textureenergy`). Building them all up
front means switching mid-performance never stalls on construction, e.g. the ONNX model load.
Each `models/<name>.json` found in the folders `paths.models` lists adds one more, a `ProcessorImageModel` under the file's stem (`"basic selfie"`): its network loads at boot and is checked there (one 1x3xHxW float input, a test forward pass), and a description whose network file is not fetched (`scripts/fetch_models.py`) is skipped with one yellow line. A description of a points kind (`movenet`, `mediapipe_hand`) makes a `PointsModel` instead, selected by `/cv/models` and run on a thread of its own (§3a); `/cv/process` refuses its name and `/cv/models` an image processor's. The kinds are the table in `src/cv/models/ModelKinds.cpp` (`docs/adding-a-model.md`). A description holds one or more network blocks (the top level, or `detector` and `landmarks` for `mediapipe_hand`); a block has a `fit` (`stretch` or `pad`: scaled to fit and centred, the rest black, the border taken off the output again; not the landmark block of a hand) and, for a network whose input size is free, a `size`; every kind reads input size, layout and element type from the loaded network (`ModelInput`).
`/cv/process` lists the ones to run by key, separated by spaces (`"basic denseflow"`), or `"none"` for
passthrough. The first finds the contours and publishes the CV textures; every one's layers are
measured over those contours. They run one after another on the camera thread. A list that cannot run
(an unknown key, `none` with others, `texturesynthesis` with others) prints why and leaves the
running ones as they were. The order the processors are built in only sets the GUI dropdown, so a
cue's choice survives reordering or adding processors.

Changing the first processor bumps `CVPipeline::processorChangeCount()` and the tracking restart count (§3a);
changing only the others does not, since the contours are the same ones.
`CVPipeline::processFrame` reads the change count, restart count and list of processors together under `m_select_lock`, hands the list to both `preprocess`
and `analyzeFrame`, and stamps the counts on the result (`AnalysisData::n_processor_changes`);
the GL thread treats geometry whose change count is not the current one (`CVPipeline::processorChanged`) as outdated, clearing it at the next draw and
dropping it until the new processor's first result, and `CueRunner` skips such a frame's tick
(§2). That is the only thing that hides geometry: a cue change that keeps the processor does not. TextureSynthesis runs its network through a
`ModelRunner` (`src/cv/models/`), which owns the network and its lock, the `<prefix>/path` setting
and its reload (on the camera thread, at the next frame), and the output names `forward` takes; the processor owns
what goes in and what is made of the output. The default model path is relative, resolved against
`$ANIMISM_ROOT`. A `.tflite` path loads with OpenCV's TFLite importer, any other with its ONNX one.

---

## 4. Key Data Flows

### a. Data Flow: Parameter Discovery (Startup)

A parameter is a `Parameter` (`src/params/IControllable.hpp`): an address, a description, a type,
one setter taking the OSC message and one getter for the GUI. They are written with the `param::`
functions in `src/params/ParameterHelpers.hpp`, one call per parameter, named for its type:

```cpp
param::Float("/cv/canny/min", "Set Canny min threshold.", m_min_thresh, 0.0f, 255.0f);   // a variable
param::Int("/video/source", "...", [this] { return id(); }, [this](int v) { use(v); }); // get + set
```

Parameters are collected once at startup into one `ParameterRegistry` (`src/params/ParameterRegistry.{hpp,cpp}`), which OSC dispatch, the
ImGui panel and the printed API listing all read:

```
[MainProcess::initMainParamHandlers()]  -> builds m_params (ParameterRegistry), one section per owner
 |
 +--> "Main"            <- MainProcess::mainParameters()  (/video/source, /anim/black, /cv/resize, ...)
 +--> "CV Analysis"     <- CVPipeline::getParameters()        (/cv/track_radius, /cv/min_size, ...)
 +--> "CV Analysis"     <- each processor's getParameters(), visible only while it runs
 +--> "Scene / Shaders" <- Scene::getParameters()
       |
       +--> for each Drawable in m_drawables:
       |     +--> [spec->bindParameters(*drawable.attributes)]  -> { "color", "width", ... }
       |     +--> prefix each: kOscRoot + "/" + drawable.osc_prefix + "/" + leaf   e.g. "/gl/hull/width"
       |     +--> generate kOscRoot + "/" + drawable.osc_prefix + "/enable"
       |
       +--> the scene's own params: /gl/defect/min_depth, /gl/lua_shape/points, ...
```

Sections sharing a name are drawn under one GUI header. Parameters sharing an address all receive
a message to it, whether their section is visible or not. No `/cv/` address is shared: each
processor's are under its own name (`/cv/basic/thresh`, `/cv/denseflow/thresh`), so a message sets
that processor whether or not it is running.

**Result:** `m_params.apply(bundle)` dispatches a whole OSC bundle, one O(1) lookup per address. A bundle
is unordered, so `apply` sets the order: resets, then settings, then actions (the triggers).

**Resets.** `addReset(section, prefix)` adds the action `<prefix>reset`; `lua_core` adds `/gl/reset` and
`/cv/reset`. `rememberStartValues()`, at the end of `initMainParamHandlers`, stores every value as it
is then. A reset sets each parameter under its prefix back to that value, hidden sections' too, unless
the same bundle names it or it has not moved. `/gl/clear` is the scene's own action: it empties the
feedback loop and every persistent operation's trails. Of the drawables only `frame` starts
on, so after a reset alone the screen shows the camera image.

**Threads.** A setter runs on whichever thread delivers the value, often several at once: the OSC
listener (`receivedBundle`), every cue tick's sender (`sendOSCBundle`, after `m_luaLock` is
released) and the main thread (GUI widgets). So a setter only stores, and the thread that owns the
work (GL, cv) applies it; no setter calls GL. What it stores is an atomic, a field under its owner's lock (`m_names_lock`,
`m_lua_geometry_lock`, `m_placement_lock`, `m_select_lock`, a processor's own mutex), or a plain
shader attribute that the GL thread reads with no lock on purpose (`ShaderSpec::Attributes`: a
scalar does not tear, a vec can mix old and new components for one frame).

**Editor completion** (`docs/osc-completion-plan.md`). Right after the API printout,
`initMainParamHandlers()` writes `<project>/osc_types.lua` from the finished registry
(`cue_app::formatOscAutocomplete`, `src/lua/OscAutocomplete.{hpp,cpp}`): a LuaLS `OscAddress` alias with one
literal per address (every section, visible or not, triggers and write-only included; sorted; each
with type, range and description). The file is rewritten only when its text differs, since the
project folder is the watched cue folder and a rewrite is a cue reload. `lua_cli` builds no registry
and writes none. `lua-lib/cvgl_annotations.lua` types `MapOSC:add/exists/get` with `OscAddress`;
`scripts/nvim/animism-dev.lua` completes `["/...` table keys, which lua_ls does not.
After `setGlSettings` it writes `<project>/gl_types.lua` the same way (`docs/gl-patch-completion-plan.md`):
`lib.gl`'s `types_code` makes the text from `gl_settings` plus what the app passes in
(`cue_app::formatGlTypesInfo`: each `/gl/` setting's type, range, description, start value and
choices; the source names; the user operations' `DESCRIPTION`), so the naming rules stay in `lib.gl`.
It types `p.<name>` and each call's settings table; `lua-lib/lib/gl/types.lua` is the hand-written half.

**Address roots** (`docs/osc-namespace-plan.md`). Every engine parameter address starts with one of
four roots, by what it controls: `/cv/` (`CVPipeline`, every processor as `/cv/<processor>/<setting>`,
and `/cv/resize` from the main process), `/gl/` (`Scene` only: drawables, built-in shaders, `/gl/chain`, user operations as
`/gl/<op>/<input>`), `/video/` (the main process: `/video/source`, `/video/<n>/flip` per camera, `/video/enable`,
`/video/movie/*`) and `/anim/` (the app: `/anim/black`, `/anim/record` (write-only: no getter, so not in the panel or the settings dump), and the status protocol's
`/anim/query`). A literal address is written in full; where the scene composes or quotes one it takes
the root from `Scene::kOscRoot`. An operation's name is refused only if it is a segment the scene
already owns directly under `/gl/`, so `shader-lib/invert.fs` loads as `/gl/invert/...`. `/cue`, `/sc/...`, `/<destination>/...` and the `/midi/*` input events stay at the root,
and `ConfigLoader` refuses `sc`, `cv`, `gl`, `video` and `anim` as destination names.

### b. Data Flow: Rendering a Frame

This flow describes the sequence of calls to render a single frame.

```
[MainProcess::draw()]
 |
 +-> [Scene::render(dt)]   (into the scene's screen, fixed size)
      |
      +-> [sortDrawables()]
      |
      +-> (the plan; then the flow pass if a camera frame arrived, the needed source masks, and each /gl/chain entry that runs, in order: a target's drawables, lumakey, mask_combine, the feedback pass, mix, a user operation's pass; then the screen pass into the screen, resolved to a texture)
      |
      +-> [Renderer::draw(drawables, specs, context)]
           |
           +-> for each Drawable 'd':
                |
                | 1. getShader(d->shader_name)
                | 2. getSpec(d->shader_name)
                | 3. shader->use()
                | 4. shader->setMat4("transform_matrix", ...)
                | 5. spec->setupUniforms(shader, d->attributes, context)  // The expert sets its uniforms
                | 6. texture->bind()
                | 7. mesh->draw()                                         // The mesh draws itself
 |
 +-> [Recorder::update(screen, now)]  (after the scene, before the views draw: collects finished readbacks, starts/stops on the request, schedules this loop's image into a pixel-pack buffer with a fence)
 |
 +-> [GUI::update()], [beginFrame / drawInspector / buildFrame], [buildAnalysis()  (the Analysis window's own ImGui context, CPU only)], [glFlush()]

[run(), then]
 +-> [Views::drawAll()]   (per view: clear, blit its region of the screen texture; the GUI on view 0; flush)
 +-> [Views::waitForTick()]  (the pacing view's display refresh)
 +-> [Views::swapAll()]
```

### c. Data Flow: Handling an OSC Message (e.g., `/gl/hull/width`)

This flow describes how a parameter change is processed.

```
[MainProcess::receivedBundle()]
 |
 +-> m_params.apply(bundle) -> runs the setters registered for "/gl/hull/width".
      |
      | // Built at init by LineExtrudeShaderSpec::bindParameters for the hull drawable's
      | // attribute block, so it writes that drawable's `width` directly.
```

---

## 5. Extensibility: How to Add a New Shader

The architecture is designed to be easily extensible. To add a completely new shader with new controllable parameters, you only need to:

A fullscreen effect that reads texes and writes one does not need this: it is a user operation, a `.fs` file with an ISF-shaped header in `shader-lib/` or a project's own shader folder, which becomes a `/gl/chain` word with its parameters from the header and no C++ (§2b; `shader-lib/invert.fs` is an example). The steps below are for a built-in: a shader that draws a `Drawable`'s geometry.

1.  Create a new `MyNewShaderSpec` class in `StandardShaderSpecs.hpp`, inheriting from `ShaderSpec`, and put its files in `shader-lib/engine/`.
2.  Implement its `vertexFile`, `fragmentFile`, `createAttributes`, `setupUniforms`, and `bindParameters` methods; override `createMesh`/`drawMode` only if it does not draw a standard triangle mesh, and `Attributes::setColor` if it has a color.
3.  Add it to the `m_specs` map in `ShaderLibrary::defineShaderSpecs`.
4.  Register a `Drawable` that uses its `tag::Name` in `Scene::init`, giving it an OSC prefix if its name is not the address you want:

    ```cpp
    registerDrawable({.name = object::AutoHull,
                      .shader = LineExtrudeShaderSpec::tag::Name,
                      .color = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f),
                      .draw_order = 10,
                      .osc_prefix = "hull"});
    ```

The rest of the system (`MainProcess`, `Renderer`, OSC handling) will automatically discover and use the new shader without any further modification.

---

> **Spatial convention (user's, Spat style):** azimuth 0 = front, positive = RIGHT; elevation +90 = top; cartesian x = right, y = front. Applies to `~speakers` and every pan body's `pos`; see `CLAUDE.md`.

## 6. Project Configuration & Cue System

### a. Project Structure

Projects are stored in `proj/<project-name>/` directories. Each project contains:

```
proj/my-show/
├── config.json          # Main configuration file
├── set-cue-order.lua    # Ordered list of cue names (hot-reloadable)
├── cue_1.lua            # Individual cue files
├── cue_2.lua
├── shaders/             # Project-specific shaders (optional)
└── assets/              # Project-specific assets (optional)
```

### b. Configuration (`config.json`)

The main configuration file defines all runtime settings:

```json
{
  "osc": {
    "receive_port": 8888,
    "destinations": {
      "scsynth": { "ip": "127.0.0.1", "port": 9999 },
      "sclang":  { "ip": "127.0.0.1", "port": 57120 }
    },
    "voice_group": 1500
  },
  "lua": {
    "package_paths": ["lua-lib/?.lua", "lua-lib/lib/?.lua"],
    "default_cue": 1,
    "cue_directory": "./",
    "cue_order_file": "set-cue-order",
    "clock_rate": 1000
  },
  "ui": {
    "keyboard": "lua-lib/keyboard/keyboard_map.lua",
    "midi": {
      "nanoKONTROL2": "lua-lib/midi/nanoKONTROL2.lua"
    }
  },
  "paths": {
    "shaders": ["shaders/", "shader-lib/"],
    "models": ["models/"]
  },
  "cameras": [...]
}
```

**Key sections:**
- **`osc`**: Network communication settings.
    - `receive_port`: where the app listens.
    - `destinations`: name -> `{ip, port}`, each optional, each one persistent connected socket. A cue's `/<name>/x` is sent to that destination as `/x` (timetag kept) and removed from the bundle; no prefix or an unknown one is warned once and dropped (no default destination). `scsynth` is reserved and keeps the `/sc/` prefix, and `sc`, `cv`, `gl`, `video` and `anim` are refused as destination names (each is an engine root): the audio server, `/notify` and node/buffer traffic. `sclang` is where `/getBuffers` goes (from the listener socket, so the reply reaches `receive_port`); its port must match sclang's `NetAddr.langPort`, which shifts to 57121, 57122… when more than one sclang is running. The old `send_ip`/`send_port`/`scsynth_*`/`sc_*` keys are an error. Design: `docs/osc-routing-plan.md`.
    - `status`: list of destination names for the `/anim/*` status messages (`AppStatus`, `src/app/AppStatus.{hpp,cpp}`, created in `CueAppSetup.cpp` `newAppStatus` and wired by `connectAppStatus`: hello, heartbeat, cue list and current cue, MIDI and camera state (`/anim/video/<id>`), bye, and a snapshot in answer to `/anim/query`, the only `/anim/*` the handler removes from an incoming bundle; `docs/app-status-protocol.md`).
    - `voice_group`: node ID of the group dynamic voices are spawned into and cleared (default 1500) until the boot script's `/sc/reset` lists the clearable groups; also what a server booted without the boot script uses. Must not collide with a synth node ID.
- **`lua`**:
    - `package_paths`: List of paths to search for Lua modules (replaces standard `package.path`).
    - `cue_directory`: Path identifying the project roots.
    - `default_cue`: the cue the app starts on: a number (its place in the cue order) or a name (a cue file found as `/cue "<name>"` finds it, listed or not); absent or 0, none.
    - `clock_rate`: Frequency of the internal high-precision timer (Hz).
- **`paths`**:
    - `shaders`: shader folders, searched in order for every shader file, each resolved as other config paths are; absent means `["shader-lib/"]`. A project lists its own folder first, so its operations sit beside the shared ones (and a name it shares with a later folder is taken from it, printed at boot). `shader_directory` is no longer read: it warns once.
- **`ui`**: Input device mappings.
    - `midi`: Object `{ "<port-name substring>": "<map path>" }` (e.g., `{ "nanoKONTROL2": "lua-lib/midi/nanoKONTROL2.lua" }`). Each key MUST be a substring of a port name found by `midi_probe`; it is also the device name a cue sees in `/midi/device`.
- **`cameras`**: Array of video sources.
    - `type: "cv"`: Standard webcam (OpenCV VideoCapture). Use `camera_probe` to find the correct `id`.
    - `type: "decklink"`: Blackmagic capture card.
    - `type: "movie"`: Video file path for testing; a relative path resolves like other config paths (project folder first).
    - `flip` (optional, on any camera type): `"none"` (default), `"x"` (left-right mirror), `"y"` (upside down) or `"xy"`. Turns each frame as it arrives (`CameraBase::applyFlip`, in the capture callback of `CVCamera`, `DeckLinkCamera` and `VideoPlayer`, which flips a held frame at delivery), before analysis, so the picture, contours and every analysis value agree. A number or any other string is FATAL at load. Live per camera: `/video/<n>/flip` (a camera that failed to open has none). A view's `flip` (`screen.views[].flip`, same four names) turns only that view's copy of the screen. Design: `docs/output-plan.md`, S5.

## 7. Hardware Discovery Tools

Since hardware device IDs can change (especially webcams and MIDI ports), the project includes two CLI tools to query the system.

### a. `midi_probe`
Run this tool to list all connected MIDI input devices and their port names.
* **Usage:** `./midi_probe`
* **Output:** `[0] nanoKONTROL2 SLIDER/KNOB`
* **Action:** Copy the exact name string into your `config.json` as a key of the `midi` object.

### b. `camera_probe`
Run this tool to list all available video capture devices compatible with OpenCV/AVFoundation.
macOS only: the names come from AVFoundation, so the target is not built elsewhere.
* **Usage:** `./camera_probe`
* **Output:**
    ```
    Device 0: FaceTime HD Camera
    Device 1: USB Camera
    ...
    [Index 0]: AVAILABLE (FaceTime HD Camera) Resolution: 1280 x 720
    ```
* **Action:** Use the numeric index (e.g., `1`) in your `config.json` cameras list (`"id": 1`).

### c. Cue System Architecture

The cue system is managed by `CueRunner` with an embedded `CueManager`:

```
[CueRunner] 
 |
 +-> [Embedded CueManager (Lua)]
 |    |
 |    +-> load(name, number)
 |    |    |
 |    |    +-> require("set-cue-order")  // re-read on every load
 |    |    +-> name = canonical(order[number]), or the name held
 |    |    +-> loadfile(searchpath(name, CVGL_CUE_PATH))  // read afresh
 |    |    +-> returns module, name, number (0 = not in the order)
 |    |
 |    +-> lookup(name)  // a /cue "<name>": canonical name, index, found
 |
 |
 +-> [Drivers] 
 |    |
 |    +-> [Timer Thread] (periodic) ------+
 |    |                                   |
 |    +-> [Main Loop] (per frame) --------+---> driveCueTick() -> cue:update()
 |    |                                   |
 |    +-> [Event Handlers] (OSC/MIDI) ----+
 |
 +-> [File Watcher]
      |
      +-> Watches the project folder and lua-lib/cues for changes
      +-> Triggers m_cueNeedsReload flag
```

**Cue names.** The current cue is held by its canonical name (`m_currentCueName`: one trailing `.lua` stripped, `/` as `.`, so `dev/foo`, `dev/foo.lua` and `dev.foo` are one cue) and its number, which is 0 for a cue the order does not list. Every reload (a save, the SC boot re-entry, `r`) loads that name again and looks its number up in the order as just re-read; the held number wins when the order still names the file there. `/cue` takes an int or a string: a string goes through `CueManager:lookup`; a listed cue is entered by its number, an unlisted one by name, and a name with no file (or one leaving the cue folders: absolute, `~`, `..`) is refused with nothing changed. A name is found only in `CVGL_CUE_PATH`: the cue folder, then the repo's `lua-lib/cues/` (`CueRunner`'s `sharedCueDirectory`, watched like the project), not through `package.path`; the cue folder stays on `package.path` so a cue can still `require` a sibling module.

**Cue Order File (`set-cue-order.lua`):**
```lua
return {
  "cue_1",    -- Index 1
  "cue_2",    -- Index 2
  "intro",    -- Index 3 (can use any name)
}
```

**Cue File Structure:**
```lua
-- cue_1.lua
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
  -- Called once when cue starts
  return { ["/some/param"] = 0.5 }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  -- Called every frame/tick/event
  -- 'output' is a MapOSC object to write commands to
  output:add("/output/param", value)
end

return cue
```

### d. Lua Timing & Input Sources

The `cue.update` function receives precise timing information and an event source identifier.

**Function Signature:**
```lua
function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
```

**Timing Variables:**
* **`pieceTime` (seconds):** The total time elapsed since the application started. This is monotonic and commonly used for global synchronization.
* **`cueTime` (seconds):** The time elapsed since the *current cue* was loaded. This resets to 0.0 whenever a new cue is triggered or reloaded. It is perfect for scheduling localized animations or envelopes.

**Event Sources (`source`):**
The `update` function is called multiple times per "tick" from different contexts. The `source` argument tells you why it was called:
* **`"frame"`**: Called once per video render loop (approx 60fps). Use this for visual updates.
* **`"midi"`**: Called immediately when a MIDI message is received.
* **`"osc"`**: Called immediately when an OSC message is received.
* **`"timer"`**: Called by the high-precision internal timer thread (if enabled). Use this for tight musical timing that shouldn't fluctuate with frame rate.
* **`"key"`**: Called on a key press or release that `keyboard_map.lua` has *not* claimed (see §8a). Auto-repeat is not forwarded.
* **`"mouse"`**: Called on a mouse button press or release.

**Keyboard event (`source == "key"`):**

| address | type | notes |
|---|---|---|
| `/key/code` | int | GLFW key code |
| `/key/name` | string | same identifier `keyboard_map.lua` uses (`"space"`, `"r"`); empty for keys outside that vocabulary |
| `/key/state` | int | 1 = press, 0 = release |
| `/key/mods` | int | GLFW modifier bitmask |
| `/key/shift`, `/key/ctrl`, `/key/alt`, `/key/cmd` | int | 0/1, so Lua needn't pick the bitmask apart |

**Mouse click event (`source == "mouse"`):**

| address | type | notes |
|---|---|---|
| `/mouse/button` | int | GLFW button number |
| `/mouse/name` | string | `"left"`, `"right"`, `"middle"`, else `"button_N"` |
| `/mouse/state` | int | 1 = press, 0 = release |
| `/mouse/x`, `/mouse/y` | float | normalized 0-1 over the window (y from the top) |
| `/mouse/px`, `/mouse/py` | float | pixels, for addressing the camera image directly |
| `/mouse/mods` + `shift`/`ctrl`/`alt`/`cmd` | int | as for keys |

**`plot(name, value [, id])`** (`Utility_FFI`, with `printc`, `mouseX`, `ntom`, `cameraToScreen`) records a
post-mapping value in the GUI's Analysis window (its Plots) from any tick source. It writes to `PlotStore::global()`, a
process-wide store (mutex-guarded rings): the GUI is destroyed before the cue runner's timer thread is
joined, so a store owned by the GUI would be written after its destruction. A first-seen name opens the
window (`PlotStore::getNewGroup`, read in `drawInspector`); under `lua_cli` nothing reads it.

**Mouse position is polled, not pushed.** Continuous cursor movement does *not* call `update` — the
GLFW cursor callback only stores the position (two atomics, no Lua call), and cues read it via the
`mouseX()` / `mouseY()` globals, normalized 0-1, from whatever tick they like: every `"frame"`,
every `"timer"` tick, or inside a `"key"`/`"midi"` handler. This is the same division SuperCollider
makes with `MouseX.kr` (a per-block poll, no event dispatch), and it means a fast drag costs nothing
regardless of whether any cue is reading. Discrete clicks dispatch as events because they are rare
and carry intent; movement does not because it is neither.

Both are normalized over the **screen** (the fixed-size image the piece renders, `Scene`'s
screen), not the window: the cursor, which GLFW reports in window points, is mapped through the
rect the view's region of the screen occupies in that view's window (`screenToWindow(...)->inverse()`, `Transform2D.hpp`; a view's region is `screen.views[].region`, the whole screen by default); a view with a `flip` is read back through it, so the value is the screen point under the cursor in the flipped picture. Over a view's black bar the
value passes the region's edge, into the neighbouring region's coordinates (it is not clamped), so a shape drawn at `mouseX(), mouseY()` sits under the
cursor. `/mouse/px`, `/mouse/py` are screen pixels. Because no move events are delivered while the
cursor is outside the window, the last position simply holds.

---

## 8. Input Mapping System

### a. Keyboard Mappings (`KeyboardParser`)

Keyboard shortcuts are defined in Lua configuration files and parsed by the C++ `KeyboardParser`:

```lua
-- keyboard_map.lua
return {
  [1] = { action = "cue", value = 1 },
  [2] = { action = "cue", value = 2 },
  ["="] = { action = "cue_next" },
  ["-"] = { action = "cue_prev" },
  r = { action = "reload_cue" },
}
```

**Supported actions:**
- `cue` (with `value`) - Jump to specific cue number
- `cue_next` - Advance to next cue
- `cue_prev` - Go to previous cue
- `reload_cue` - Reload current cue from disk

**A key in this map is claimed, and never reaches a cue.** It is eaten on release as well as press,
so a cue never sees a release with no matching press — and it has to work this way, since these
actions call `loadCue()`, tearing down the very cue the event would have been delivered to. The
exception is an inspector text field being typed into: the cue-nav keys go to the field then. The
window-level shortcuts are claimed the same way, and are all `Cmd` chords so the bare letters stay
available as show triggers: `Cmd+C` (capture frame), `Cmd+I` (inspector), `Cmd+A` (Analysis window), `Cmd+F` / `Cmd+W`
(enter / leave fullscreen of the focused view, ignored on the Analysis window: on macOS the window's own, as its green button, on the monitor it is on), `Cmd+P` (print settings: console, clipboard and the run's settings log), `Cmd+Q`
(quit, through the macOS menu rather than the key callback: `Cmd+Esc` never reaches the key
callback on macOS, so it cannot be a shortcut). A bare `c`, `a`, `f`, `w` or `esc` reaches the cue. (Ctrl-C in the
terminal quits by the same path — see §2a — but is a signal, not a key event, so no cue sees it.)

`Cmd+P` and the panel's "Print settings" button print what the current cue has to send to look as it
does now, and copy it to the clipboard: an `output:set({...})` block, then the `/gl/` settings as a
`lib.gl` patch (written by `gl.patch_code`, which `CueRunner::patchCode` calls under the Lua lock).
The block holds every visible panel parameter that no cue start resets (`/video/`, `/anim/`), and of
those it does reset (`/gl/`, `/cv/`) the ones that differ from their start value or the baseline and
that the patch does not send. They also rewrite the run's log, which lists every visible parameter:
`<project>/logs/cvgl-settings-<start time>.txt` (also autosaved every 2 s when it changed, and
written first thing in `stop()`). A trailing `-- was X` marks a value that differs from the
baseline, taken on the main thread once a cue's start has been applied (`sendOSCBundle` sees its
`/cv/reset`).
`src/lua/SettingsDump.{hpp,cpp}`; `docs/settings-dump-plan.md`.

Every *other* key reaches the current cue as a `"key"` event (§7d). Because that split is invisible
at the keyboard, each layer prints what it claims, once, at boot:

```
Keyboard reserved for cue nav: -=cue_prev, 1=cue 1, ..., ==cue_next, r=reload_cue
Keyboard reserved by the window: cmd+c=capture frame, cmd+i=inspector, cmd+a=analysis window, cmd+f=fullscreen, cmd+w=exit fullscreen, cmd+p=print settings, cmd+q=quit
```

Between them that is the complete set of keys a cue will never see, so binding a trigger to a taken
key is caught by reading two lines rather than by wondering why nothing fires. The window's set
lives in one table (`kAppShortcuts` in `LuaCoreProcess.cpp`) that both the claim test and the
print read from, so the printed list cannot drift from the enforced one.

### b. MIDI Mappings (`MidiParser`)

MIDI controllers are mapped via Lua configuration and handled by the C++ `MidiParser`. The parser converts raw MIDI bytes into structured OSC-like messages (`/midi/*`) before passing them to the Lua engine.

```lua
-- nanoKONTROL2.lua : top-level keys are MIDI channels (1-16)
return {
  [1] = {
    cc = {
      [0] = { type = "fader", name = "fader_1" },
      [16] = { type = "knob", name = "knob_1" },
      [32] = { type = "button", name = "solo_1", action = "/cue +1" },
      -- 14-bit: MSB on CC 1, LSB on CC 33 (CC n and n+32)
      [1] = { type = "knob", name = "enc_1", bits = 14 },
    },
    note = {
      [36] = { name = "pad_1" },
    },
  }
}
```

**Key concepts:**
- One `MidiParser` per device: `CueRunner` keeps a parser per config key, and every `MidiMessage` carries the key of the port it came from, so two controllers using the same channel/CC do not collide. A device with no map still delivers the raw fields.
- Every event carries `/midi/device` (the config key). Other fields: `/midi/type` (`"cc"`, `"note"`, `"nrpn"` or `"rpn"`), `/midi/channel`, `/midi/raw`, `/midi/normalized`, and for CC `/midi/cc`, `/midi/value`; for notes `/midi/note`, `/midi/velocity`, `/midi/on`. When the control is mapped: `/midi/name`, and for CC `/midi/control_type`.
- `bits = 14` (default 7) pairs CC n (MSB, n must be 0..31) with CC n+32 (LSB). The MSB is held and produces no event and no cue tick; the LSB produces one event as CC n with `/midi/value` 0..16383, `/midi/normalized` = value/16383, and `/midi/raw` of the LSB message. Before any MSB has been seen the MSB is taken as 0. Invalid `bits`, n >= 32, or a map that also defines CC n+32 are reported in red at load (the latter drops the n+32 entry).
- `nrpn` and `rpn` sub-tables (beside `cc` and `note`) are keyed by parameter number 0..16383 (`(MSB << 7) | LSB`) and take the same fields as `cc`, including `bits`. The parser tracks CC 99/98 (NRPN) and 101/100 (RPN) per channel (no event) and turns Data Entry CC 6 (MSB) / CC 38 (LSB) into one event with `/midi/type` `"nrpn"` or `"rpn"`, `/midi/nrpn` or `/midi/rpn` (the parameter number), `/midi/value`, `/midi/normalized` and, when mapped, `/midi/name` and `/midi/control_type`. 7-bit parameters emit on CC 6; 14-bit ones hold CC 6 and emit on CC 38. Unmapped parameters still emit, as 7-bit. A 127/127 selection is null (CC 6/38 are plain CCs). A `cc` entry on 98..101 keeps that CC plain on its channel; `nrpn`/`rpn` entries together with a `cc` entry on 6, 38 or the select CCs refuse the whole map at load (red). CC 96/97 (increment/decrement) are not handled.
- `action` supports only `/cue +N`, `/cue -N` and `/cue N`. It fires for buttons on press (value > 0) and for notes on note-on; for a 14-bit control it fires on the completing LSB.

---

## 9. Lua Library (`lua-lib/`) and SuperCollider Integration

The shared Lua library provides utilities and input mappings:

(`CHANGELOG.md` lives at the repo root. It covers the project as a whole, these modules
included — read it before relying on an API, since several have changed in breaking ways.)

```
lua-lib/
├── cvgl_annotations.lua    # LuaLS type annotations for the C++/FFI surface
├── lib/                    # Utility modules
│   ├── Sequence.lua        # Time-keyed segments (build / compose / pure reads: steps, times, at, toXY)
│   ├── Lookup.lua          # Bezier/breakpoint table reader (mirrors the PhraseLookup UGen)
│   ├── Tracker.lua         # seq:tracker{}: 1/0/-1 event state over a Sequence (start / sustain / end)
│   ├── PhraseLang.lua      # Phrase strings: each character -> a generated event, read by phase or index
│   ├── SvgScore.lua        # Drawn score (svg-parse-to-data export) -> per-note facts for an instrument definition + player
│   ├── ScalePlayer.lua     # Pitch-scale helper
│   ├── RandomWalk.lua      # Stochastic value generator
│   ├── KeyboardTracker.lua # Keyboard state tracking
│   ├── DataTracker.lua     # Value stream tracking: history, smoothing, velocity, gestures; MIDI/OSC banks
│   ├── WFS.lua             # Wave field synthesis helpers
│   ├── sc.lua              # SuperCollider spawn/buffer wrapper: facade over sc/ (see note below)
│   ├── gl.lua              # gl.patch(): a cue's GL picture as expressions -> /gl/ settings
│   ├── easing.lua          # Animation easing functions
│   ├── vector.lua          # Vector ops + operator metatables
│   ├── table.lua           # Table utilities (deepCopy, obj2string, ...)
│   ├── random.lua          # Randomness helpers
│   ├── osc.lua             # OSC helpers
│   ├── json.lua            # JSON encode/decode
│   ├── utils.lua           # Aggregates table/vector/osc/random into one table
│   └── examples/           # Runnable, engine-free usage examples
│       └── sequencer_examples.lua
├── keyboard/               # Keyboard mapping configs
│   └── keyboard_map.lua
└── midi/                   # MIDI device mapping configs
    └── nanoKONTROL2.lua
```

**Note:** The `engine/` folder previously in lua-lib is deprecated. The cue manager is embedded in C++, and a show's cues belong in project folders. `lua-lib/cues/` holds cues any project can use, reached by name (§6).

### Sequence and SuperCollider conventions

Two conventions worth knowing before writing cue code against these modules:

-   **`Sequence` event keys beginning with `_` are metadata** (`_dur`, `_ease`); everything else is your payload and is never touched. **What `_dur` means depends on which way you built the sequence.** With `Sequence.steps`, durations are primary and times are *derived* by accumulating them — `_dur` is the organizing quantity, every event has one, and that's what makes the result loop and concatenate flush. With `Sequence.times` (explicit times), onsets are primary and already imply each event's length (a segment runs to the next event's start by default), so `_dur` there is optional: an override, plus a terminator on the **last** event, which has no next start to measure against and is what defines where the sequence *ends*. Either way an event is a spawned object carrying its own duration in its payload (possibly a whole sequence in itself, such as an envelope); `_dur` is what the sequencer needs to lay events out, not necessarily how long the spawned thing runs. Use `Sequencer.payload(event)` or skip `_` keys when splatting an event out as OSC. A `Sequencer` is data; a `Cursor` (`seq:cursor{...}`) is a playhead over it, so one sequence can feed several readers independently.
-   **Send SuperCollider messages through `lib.sc`**, not by hand. `sc_lib.spawn(output, { def = "...", args = {...} })` handles node IDs, ordered OSC address prefixes, and pooled buffers for table-valued args. Hand-writing `/sc/NN/s_new` and `/b_setn` bypasses the buffer pool and its async-alloc protection. The SynthDef key is **`def`**, not `name`.
-   **Voices land in the voice group, not group 1.** `spawn` defaults `group` to `sc:voiceGroup()`; group 1 is shared with the boot script's persistent fx synths and is not the app's to clear. `group` also takes a name from the boot script's `~groups` (`"fx"`, `"source"`, `"decode"`, ...) — passing `1` puts the voice back in with the fx. `before`/`after` place a voice relative to another node (by node ID or `spawn_persistent` key) instead, overriding `group`; `sc_lib.order` repositions an already-running node the same way via `/n_order`, with no rebuild. Note the app frees its voice group on a clean quit but *not* on a cue change — a cue's voices keep sounding until it kills them, which lets transitions overlap.
-   **A curve goes through a `d.phrase` stage built with `sc_lib.phrase{...}`**, never as hand-written `xBuf`/`yBuf` pairs and never on another synth's control (`phrase` is the only SynthDef with curve buffers): `d.phrase("env", sc_lib.phrase{ x = {...}, y = {...} }, { to = "src.freq" })`. `IndexInBetween` scans a buffer's *allocated* length rather than the number of values written, so an x table stopping short of phase 1.0 silently reads the previous occupant's data; and x/y must land in one bundle or a swap can pair a new x with an old y. `Phrase` handles both. Controls of the `phrase` def itself (`modDepth`, `loop`, ...) can ride on the spec and are lifted into the stage args by `d.phrase`. Measured in `tests/sc/`; rationale in `docs/sc-sequencing-plan.md` and `docs/phrase-param-design.md`. All buffer writes funnel through `M.resolve_args`, which is where new spawn/set paths belong.

Examples for both live in `lua-lib/lib/examples/`; regression tests are in `servers/tests/lua/test_sequence.lua` and `test_tracker.lua`, and `lib.gl`'s in `test_gl_patch.lua` (run standalone with `luajit servers/tests/lua/test_sequence.lua`).

### SuperCollider: where the code lives, and what runs where

The reusable SuperCollider code is **outside this repo**, at `~/Documents/SuperCollider/`:
`lib/ServerFramework.scd` (server creation, the
envelope buffer pool `makeEnvBufPool`, sample loading, CmdPeriod), `lib/Speakers.scd`
(`~speakerLib`: speaker geometry), `lib/Hoa.scd` (`~hoaLib`: ambisonic orders and decoder matrices), `lib/Vbap.scd` (`~vbapLib`: VBAP buffers), `lib/SampleManager/` (buffer loading, and PartConv's frequency-domain IR buffers —
`preparePartConv`/`swapPartConv`; it warns, and still loads, when a file's rate is not the
server's, since `Buffer.read` does not resample and an impulse response is filter coefficients that
nothing corrects), `lib/BodyWatcher.scd` (the synth edit loop, below), and `synths/`
(`granubuf`, `granScrub`, `sineSlider`, `bufPlayer`, `reverb`, `noiseSynth`, `lpMoog`,
`distSaturate`, `distTube`, `convBFormat`, `compressor`, `downsampFilter`, `outputStage`, `delay`,
`pitchAutoTune`, `pitchTrack`, `pitchQuantize`, `sawChord`, the pan bodies `panLinear`/`panRing`/`panVbap`/`hoaEncode`/`hoaDecode`, plus the never-loaded tutorial `_exampleBody.scd`). Since 2026-08-23 none of those
files calls `SynthDef(...).add`: each registers a width-taking BODY
(`~synthBodies[\name] = { |inChans, entry| ... }`) and the boot script's `~synthDefs` array compiles one
SynthDef per entry, which is what lets one file be two effects at two widths.
`proj/sc-dev/` keeps only the project-specific parts — `start_sc_server.scd`, `perc_envs.scd`,
`synth-test.scd`, `quick_cmds.scd`. `start_sc_server.scd` is two labelled blocks: **SETTINGS**
(ports, sample path, `~projDir`, `~synthDefs`, `~autoWatchSynths`, `~nOuts`, `~speakers`,
`~sends`, `~nodes`,
`~helpExtraRows`) and **MECHANICS** (make the server, define `~bootServer`). The REPL-facing helpers — `~rebuildSynths`,
`~writeControls`, `~writeSendMap`, `~writeVenue`, `~watchSynths`, `~sendNamed`/`~sendFor`,
`~synthOutputWrapper`, `~help` — are *not* project code: `ServerFramework.scd` defines
them when it loads and they read those settings at call time (which is why they are Functions
rather than values — `~venueDir`'s default is derived from `~libPath`, still nil at load).
A boot writes three generated files: `synth_controls.lua` and `sc_send_map.lua` into `~projDir`
for the Lua side, and `venue/venue.json` into the SuperCollider repo for the Python
decoder-design toolkit — that last one deliberately *not* in `~projDir`, which the cue
hot-reloader watches. `proj/sc-dev/backup/` is an
old monolithic snapshot kept as reference, not live code.

**Sequencing is split between client and server on purpose.** Phrases run on the server at
sample rate: a `phraseDriver` stage produces a normalized 0–1 phase, and each `phrase` stage reads a
breakpoint envelope (`xBuf`/`yBuf`) or a Bezier buffer (`bezierBuf`) at that phase through
`PhraseLookup`, so a curve can modulate at rates no client could schedule. (The older in-def
`lib/PhraseLib.scd` was archived to the SC repo's `z_backup/` on 2026-10-31.) Lua therefore ships a whole *phrase* as buffers in a single `s_new` and
the server owns micro-timing; Lua owns macro-shape and event dispatch, holding a `loop=1` voice open
and updating its offsets from CV analysis at frame rate.

Because the material is video-synced, nothing is known before it happens, so events go out as soon
as the CV produces them and client-side latency scheduling (OSC timetags) is deliberately unused.
The server is started by hand, so either boot order must work — it does, and the app reports
`Envelope buffer pool ready: N slots mapped` once the `/envBufMap` handshake completes. The other
half of that handshake is `/sc/reset`, which `~bootServer` sends **last**, after its own `m.freeAll`
and after creating the voice group; the app answers by clearing that group and re-registering for
`/notify`. That clear frees every voice the running cue made, so the runner then **re-enters the cue**
(`init` again, `cueTime` from 0, `close` skipped since its voices are already gone) once the envelope
pool is mapped again, or after 2 s for a project with none (`SuperColliderManager::getCueReload`,
polled in `reenterIfSCBooted`). Without it an SC reboot under a running cue left it silent until the cue was
left and re-entered. Sent earlier — as it used to be — the app would resync against a server that was about to
be wiped. The opposite start order has no reset to wait for, so the runner holds the
**first** cue (`init` and `update`) until the server has answered `/getBuffers` — envelope pool mapped —
or 2 s have passed (`SuperColliderManager::readyForFirstCueInit`, polled in `holdFirstCue`); run any
earlier and its spawns are refused for want of the pools, with nothing to run it again.

Full analysis, measurements and open items: `docs/sc-sequencing-plan.md`, with the server-side
assumptions measured in `tests/sc/` (and, for the SC framework, the SuperCollider repo's `test/`).

### Dev notes: SuperCollider gotchas

Things that cost real debugging time. Each one produced silence or wrong sound with no error, which
is why they are written down rather than left to be rediscovered.

**`osc.destinations.sclang.port` must match `NetAddr.langPort`, and langPort moves.** sclang takes the next free
port from 57120, so a second instance — the VS Code extension running alongside the IDE, say — lands
on 57121 and a third on 57122. `config.json` hardcodes one number, so with several instances running
the app can be talking to a *different* sclang than the one you are typing into. `/getBuffers` goes
unanswered, the envelope buffer pool never maps, and there is no sound. The boot script prints the
real value (`Ready -- sclang port: N`); check it, and quit stray instances.

**`/notify` goes to scsynth; `/getBuffers` goes to sclang.** Two different processes, two different
ports. Sending the pair as one bundle to the general destination means the registration silently
never happens and `/n_end` never arrives, so node reclamation quietly degrades to the leak sweep
(only when the server is nearly empty). `/notify` must also be sent *from the listener socket* — scsynth records the source address
of the request and replies there, and deregistering from any other socket is refused as "not
registered", leaking the login until the server restarts.

**The app asks for the buffer map once at startup**, from `SuperColliderManager::init()`. What is
not normal is a steady 2s cadence: that is `requestBufferMapIfUnmapped()` retrying because no
`/envBufMap` ever came back. Open questions in the send/receive routing, none currently
show-affecting, are collected in `docs/osc-routing-plan.md`.

**`MapOSC` is an `unordered_map`.** Messages inside a single bundle have no guaranteed order.
Anything order-dependent must be sent as separate bundles or go through `lib/sc/core.lua`'s
`/sc/NNNNN/` numeric prefix, which `processSCMessages` sorts before serializing.

**`sc:persistentID(key, false)` answers `{-1, false}` for an unknown key.** It is the *id* that says
"not found"; the second return is `false` either way. Guards written against the boolean never fire
— that is how `/n_free -1` reached the server for a while. A cue that spawns on note-on and updates
on sustain will legitimately hit unknown keys after a cue change, having never seen the note-on for
contours already being tracked, so `lib/sc/core.lua` reports these once per key rather than per frame.

**SynthDef arguments and cue code are coupled by hand — but now checked.** scsynth ignores an
`s_new`/`n_set` argument a SynthDef does not have: no error, no reply, and on the Lua side a pooled
buffer consumed to set a parameter that does not exist. `ServerFramework.writeSynthControls` exports
what the loaded SynthDefs accept to `proj/<name>/synth_controls.lua` on every boot, and `lib/sc/args.lua`
warns once per `(def, arg)` for anything unknown. Note it can only see arguments actually *sent*: a
static scan of the cues caught `fOffset`/`fScale`/`aOffset`/`aScale` (the synth has
`freqOffset`/`freqScale`/`ampOffset`/`ampScale`) in blocks that are currently disabled, which the
runtime check would never reach. See `docs/sc-sequencing-plan.md` item 7.

**Regenerating the manifest reloads the cue by itself.** `proj/<name>/` *is* the watched cue
directory (`config.json` `cue_directory`, watched recursively by `CueRunner`), and
`handleFileAction` accepts any modified `.lua` in it — so `~writeControls.()` writing
`synth_controls.lua` sets `m_cueNeedsReload`, the cue reloads, it clears
`package.loaded["lib.sc"]`, and `lib.sc` re-reads the manifest. Confirmed on macOS: efsw's FSEvents
backend tests its Add/Modified/Delete flags as independent `if`s
(`extern/efsw/src/efsw/WatcherFSEvents.cpp:74-96`), so an in-place truncate-write raises
`Actions::Modified` regardless of what else the event carries. The cost is that a manifest write is
a full cue reload: `cueTime` resets and `cue.init` re-runs, so anything `init` spawns is spawned
again and nothing is freed. Negligible while the `sc-dev` cue `init`s only print; it is what decides
when an idempotent `writeSynthControls` becomes worth building.

**The whole edit loop runs itself.** `~watchSynths.()` loads `lib/BodyWatcher.scd` and polls the
BODY files `~synthDefs` names every 0.1s from sclang, running `~rebuildSynths.([changed])` then
`~writeControls.()` when one changes — which reloads the cue by the paragraph above, so saving a
`.scd` is the entire gesture. Keyed by body rather than by def, because one file can back several
`~synthDefs` entries at several widths: one save has to rebuild all of them, or one instance keeps
its old graph silently. `~bootServer` starts it last, after the defs are compiled and after the
persistent synths, so a boot that failed earlier never leaves one polling and the priming scan sees
the files the server was actually built from; `~autoWatchSynths = false` opts out for a show, where
an accidental save resetting `cueTime` matters more than the convenience. `~bodyWatcher.unwatch`
stops it (not `.stop` — `Event:stop` is a real method and shadows the key). It compares a hash of the file contents rather than `File.mtime`, whose
whole-second resolution would permanently miss a second save inside the same second; a consequence
is that a save changing no bytes triggers nothing at all. A def that fails to compile leaves the old
one loaded and the manifest describing it, and the watcher posts `NOT rebuilt: [name]` so that
stays visible rather than silent. Design, measurements and the two silent hazards that shaped the
implementation: `docs/synthdef-watcher-plan.md`.

**An argument you never sent is an active value, not a default left alone.** The mirror image of
the above, and the more expensive one, because the cue looks complete. A phrase param
resolves as `PhraseLookup(phase, xBuf, yBuf, …) * scale + offset`, so with `yBuf` at
its default of 0 the read lands on buffer 0 — the 128-frame zeroed null buffer that
`ServerFramework allocNullBuffer` pins there — the buffer term is 0, and the param sits at
`offset`'s default. Where that is also 0 the param is a hard zero for the whole phrase, which
into a rate input is silence or a frozen sample rather than a quiet sound: `noiseSynth` without
`downSampEnv` gives `Impulse.ar(0)`, one impulse ever, so `Latch.ar` holds a single sample and the
voice is a DC click. `lib/sc/args.lua` warns at spawn for both unconditional cases — a
phrase param at hard zero, and an unsent buffer arg defaulting to 0 — while `sc_lib.describe(params)`
prints the resolution of every param on demand. A non-zero default is a sentinel, not a null-buffer
read, and is left alone. Details and the deliberate non-warnings are in `CHANGELOG.md`.

**Panning method is a per-synth decision; the venue is a project setting.** There is no panning
library: each method is a body in `~/Documents/SuperCollider/synths/` — `panLinear` (a line of
channels), `panRing` (equidistant speakers, wrapping `PanAz`), `panVbap` (explicit speaker angles in
degrees, the sc3-plugins Pulkki UGen) with `~synthDefaults[\name] = ( speakers: \main, ... )`, and `hoaEncode` (ambisonics over the
atk-sc3 quark) with `order: 1`. Each reads `in: 1`, writes `out:`, and has
one `pos` `.ar` control, in **degrees** for every method; a pan is MONO in (`fixedInChans`), so a
stereo source is two pan nodes fed `'0->'`/`'1->'` cables. A pan body is built per geometry as an ordinary `~synthDefs` entry —
`( name: \renderVbapMain, body: \panVbap, inChans: 1, speakers: \main )` — so one voice can be VBAP'd
over a house ring while another plays a stereo pair and a third feeds differently-ordered subs. What
the boot script's venue blocks own is the *geometry*: the named `~speakers` configs (`channels`, plus
Spat-style positions -- `azim`/`ad`/`aed`/`xy`/`xyz` -- for VBAP), turned into speaker buffers by
`~vbapLib.buildSpeakerBuffers` (`lib/Vbap.scd`, loaded by `ServerFramework.scd`) before the defs
compile. A body's build keys sit flat on the `~synthDefs` entry and must be keys of the body's
`~synthDefaults[\name]` (which also gives each its default, so an entry may omit it); an unknown key
throws. Unless `~preloadAllSynthDefs = false`, every `synths/` body not named in `~synthDefs` is also
compiled from its defaults (an Event there overrides keys, e.g. `( order: 3 )`).

**Ambisonic decoding is the exception, and it proves the rule.** Encoding is per source, but a
decoder is one node reading one shared B-format bus and rendering it to one speaker array — venue
infrastructure, like `~speakers` and the persistent `\reverb`. A B-format bus is simply a `~sends`
destination whose WIDTH is `(order+1)²` — there is no separate container, and no `hoaOrder` key
either: order fully determines
an ambisonic format — and its `chans` is derived, `(order+1)²`. A decoder is an ordinary `~synthDefs`
entry (`body: \hoaDecode`, whose matrix is resolved when it compiles) run by an ordinary
`~nodes` entry; `~hoaLib.checkDecoders` is the boot step that checks them, alongside `buildSpeakerBuffers` and
for the same reason — the decode matrix and the harmonic count bake in at build time — and
`~bootServer` starts each as a persistent fixed-ID node at the **tail of group 1**, after the voice
group. **Several decoders may read one bus**, which is the point of decoding per venue: one encode,
several renders (an array plus a stereo monitor downmix, say), with `~soloDecoder.(\name)` putting
one of them on outs 0.. and muting the rest for A/B-ing. A stereo array cannot decode first order
at all (it needs W, X and Y, hence three speakers minimum), so a two-speaker decode is a downmix
for balance and mono-compatibility, not a spatial render.

**Spatialisation is chain stages, not part of a SynthDef.** A def offers its raw signal —
`( out: sig )` — onto its own `\out` bus, and names no speaker array, no ambisonic format, no panning
method and no bus. Placing is its own `~nodes` entry that names its source with `from:`,
`( def: \renderVbapMain, from: \vox, to: \mainPre, args: [ \pos, -30 ] )`,
or a plain chain stage `{ def = "renderVbapMain", to = "main", args = { pos = } }` (its source lists it in its own `to`), which names a pan body built as above, so the
same def can be VBAP'd across a house rig in one piece and encoded to B-format in another with no
edit. Effect sends are likewise chain stages: `{ name =, def = "send<W>"/"sendDup<W>", to =, args = { amp = } }` is a
`send<W>`/`sendDup<W>` body (`synths/send.scd`, `sendDup.scd`) onto any `~sends` destination. The
old `render:` offer, `~renders`/`renders:`, `~stages`, output gain slots, `outAmpBuf`, the `aux:` offer
and the `~sends` `auxBus:` flag are gone, and a leftover one throws naming its replacement. A
`hoaEncode` entry's `order:` is what that rendering *produces*: below the destination's own order it
writes a **prefix** of the bus — harmonics 0..(order+1)²−1 and no further, the higher ones being
genuinely zero for that source — which is the mirror of the prefix *read* below, and how the
B-format reverb returns an order-1 tail onto the order-3 bus. A def that mixes internally
(`granubuf`, `granScrub`) reads per-grain gains on its input bus instead (its `inChans` is also its output width), written by
a pan body spawned with `gainsMode = 1` (a source that pans a unit signal) and named by `from:`. Positions are **degrees** throughout, because the config picks the method and a
channel-index position would change meaning when a piece re-routes an instrument. Gains fold in
ahead of the panner: one multiply per sub-source rather than per output channel.

**The pull side mirrors it, and names even less.** A def says how many inputs it reads and how
wide — `~synthInputWrapper.value(( in: 1, chans: 2 ))` — and never *which*: the bus becomes an
`in` control (`in2`, … for N), filled by whoever starts the node (a `~nodes` entry's `reads:`, or
`sc_lib.chain` for a link). The width bakes in, since `In.ar`'s numChannels must be a build-time
literal though its bus may be a UGen. That is what lets one compiled def be several independent
effects: a second `~nodes` entry with a different `reads:`, not a second `.scd` file. Every bus
defaults to **−1**, "not connected", read through `linkRead` so an unpointed reader is silent rather
than hearing hardware output 0. **Nothing is summed**, and no flag asks for it: one input returns
the bare signal, N return an array of N held apart. There is **no input gain** (deleted 2026-10-01:
`inAmpBuf`, `gainSlot`, the `~nodes` `in:` key and `sc_lib.dynamic_input` are gone; `streams:`/`linkIn:`
throw in favour of `in: N`) — a level lives on the `send`/`sendDup` node's `amp`, and a reader that
wants its own adds an `amp` control. The def and the destination are checked against each other in
`startNodes`, the first moment both exist: `routeInput` records each def's input widths as it
compiles (`inWidths`), and a `reads:` pointing at a destination *narrower* than the def reads
throws, as does a list whose length is not the number of inputs the def takes. A short read stays
legal — a prefix of a wider bus is how a lower-order effect works. `validateReaders` reads the
`~nodes` entries' `reads:` at boot, alongside `~hardware` (a decoder is a `~nodes` entry).

**A chain is one group, not N tracked voices.** `sc_lib.chain(output, { stages = {...} })` spawns
each stage to the tail of one fresh group — list order is execution order — and wires them with
private buses: a def offering `link: ( sig:, chans: )` or `out:` gets an `out` bus control, and a def
reading `in:` gets the usual `in` control, which chain sets by bus number. It is a DAG rather
than a line: the WRITER declares every connection: a stage's `to` (a string or a list; a list is fan-out) names the stages that
read it (`"stage"` for `in`, `"stage.in2"` for a second input, `"stage.freq"` to map a control), so one source can feed several
effects in parallel off one bus (`In.ar` does not consume one, so buses are allocated per
writer, not per pair), and earlier-only makes list order a topological order so a
feedback loop cannot be expressed. `to` may also name a `~sends` bus, or a **named chain bus** declared by a `{ bus = "harm", to = {...} }` entry
(one pooled bus, summed onto by every writer naming it; writers must precede readers). There is no `inputs`/`from`/`map` and no "previous stage" default. A stage's `doneAction` belongs on a *control* rather than baked
into the def — hardcoded, every instance would end its chain, and a chain would live only as long
as its shortest phrase. A link takes no gain
slot, because it is plumbing between two halves of one instrument rather
than a rendering a cue should be able to level. Both controls default to bus **−1**, which is not
a bus: `linkWrite`/`linkRead` clamp and mute, so an unwired stage is silent instead of reaching
hardware channel 0. The buses come from a pool the boot script derives above everything `~sends`
claimed (`packChainBusPool`, sent as `/sc/chainBusPool` as `(base, channels)`) and the app allocates
first-fit, each bus at exactly its width and with no server round-trip, owning each against the chain's **group**, so
freeing the group hands them back through the ordinary `/n_end` path with nothing group-aware in
`SuperColliderManager`. Nothing frees a chain automatically: either `sc_lib.kill` the group, or
set one stage's `doneAction` to `sc_lib.done.freeGroup` (14) so its ending takes the chain with it —
`sc_lib.done` mirrors SuperCollider's `Done` class by name and throws on an unknown one, since a nil
would silently drop the argument and leave the chain running.
Measured in `tests/sc/test_chain.scd`, including that scsynth reports `/n_end` for the group node
itself and not only for its children.

**A `~sends` destination declares what it carries** — `speakers: <array>` (width from the array),
a number or a **function** resolved at pack time (`{ ~chansOf.(\main) }`, `{ ~hoaChans.(3) }`).
That is all a bus says: what it CARRIES is decided by whoever writes it (a chain's `render:` stage, a
`~hardware` wrapper) and whoever reads it (a `~nodes` entry's `reads:`, a decoder included), so
nothing in `~sends` can disagree with anything elsewhere. Mismatches
throw at SynthDef build time, `validateSends` rejects a bad bus map at boot (overlaps, hardware
ranges) and `validateNodes` is out of scope here. `proj/<name>/sc_send_map.lua`
is generated every boot so the Lua side's bus numbers, widths and node IDs cannot drift from the server's. `lib/sc/sends.lua` is the only reader on the Lua side:
`sc_lib.node("<name>")` resolves a
persistent node's ID out of the same file, and both warn or throw rather than guess when no map
has been generated yet. `bus:` is optional — `packSends` starts a destination where the previous
one ended, deterministically, while an explicit `bus:` anchors it and re-bases everything after.

Everything resolves at SynthDef **build** time, so channel counts and speaker bufnums are fixed when
a def compiles — changing either needs `~rebuildSynths.()`, not an `/n_set`.

`panVbap` is the sc3-plugins Pulkki UGen and the only method here that handles **unevenly** spaced
speakers; it needs a `~speakers` config with positions, from which `~bootServer` builds that
config's `buffer` before the defs compile. It must come from `~vbapLib.makeBuffer` and
**not** from `VBAPSpeakerArray`'s own `loadToBuffer`, which crashes scsynth: for 2D, `vbap.sc`
writes 10 floats per speaker set while `VBAP.cpp` reads and strides 6, so the plugin counts more
sets than exist and parses speaker *indices* out of neighbouring sets' unread data — an index
past the output count writes outside the array. `makeBuffer` repacks to 6 and passes 3D
through untouched. Present in every plugin version checked (2018 through 3.14.0), so it is not
a regression and not fixable by reinstalling.

Design rationale, what has landed, and the open ambisonics work are in `docs/panning-plan.md`.

The SuperCollider repo's `test/test_pan_methods.scd` measures `panLinear`/`panRing` (a constant source through each body,
bus levels compared with the maths); the SuperCollider repo's `test/test_vbap.scd` covers the VBAP body end to end and is a
separate file so a crash there cannot take the other suite with it. Both open by validating their
measurement against a known signal — see the "measuring the
server without fooling yourself" notes in `CLAUDE.md`, which exist because a faulty instrument
here produced a confident and entirely wrong "the UGen is broken" conclusion.

**Bind the module as `sc_lib`, not `sc`.** The global `sc` is the C++/FFI manager that the module
itself calls into, so shadowing it breaks the module from inside.

**`PhraseLib`'s demand-rate engine** (`makeDriver`/`makeParam`, `TDuty`/`Dbufrd`) was never used;
the decision was to generate variation in Lua instead. Retired with the rest of `PhraseLib.scd`
(archived 2026-10-31).

**A misplaced `var` makes sclang discard a whole file, silently.** Running `sclang foo.scd` compiles
the file as a single function body, and sclang requires every `var` declaration to precede every
other statement in a block. `( ... )` is grouping, not scoping, so wrapping declarations in parens
does not open a new block — this is why the same file can work pasted into the IDE (where you
evaluate the block on its own) and do nothing at all from the command line. The failure mode is the
problem: no error, no output beyond the welcome banner, exit status 0. Measured:

| file contents | result |
|---|---|
| `something.load;` then `( var q = 1; "R".postln; )` | silent |
| `something.load;` then `( "R".postln; )` | works |
| `something.load;` then bare `var q = 1;` | silent |
| `( var q = 1; ... )` with nothing before it | works |

Note the rule is about **file-level** code: a `var` at the top of a function body (`{ |sig| var amp =
...; }`) is correct and ordinary. Only declarations outside any braces are affected.

Consequence for this project: `proj/sc-dev/start_sc_server.scd`'s own `~bootServer.();` call sits at
the very END of the file's one `( var udpPort = 9999; ... )` block, after every `var`, so it runs
safely — the trap is about ORDER, not about the call being commented out. The template this was
split from, `~/Documents/SuperCollider/start_sc_server_example.scd`, still keeps a second,
documentation-only `~bootServer.();` line commented out ABOVE its block, as a reminder of what typing
it at the prompt does; uncommenting THAT one would trip the trap, since it precedes every `var`. The
tests in `tests/sc/` avoid file-level `var` entirely and use environment variables, since they must
load `lib/harness.scd` first.

Running sclang from a terminal — REPL behavior, clean shutdown without orphaning `scsynth`, script
structure — is written up in the SuperCollider repo at
`~/Documents/SuperCollider/running-headless.md`, along with `sclang-run.sh`, a standalone launcher
that adds a REPL (line editing, up-arrow history) and a Ctrl-C that shuts down cleanly. Note that
plain `sclang boot.scd` gives **no REPL at all** — with a file argument sclang never reads stdin.
`~bootServer.()` at the prompt re-boots the server without restarting sclang or re-reading the file;
`~reload.()` re-`.load`s the boot script from disk first (so a `~sends`/`~speakers`/`~synthDefs`/etc.
edit takes effect too), then calls `~bootServer.()` itself.

None of that is wired into this repo, and deliberately so: `launch_animism.sh` starts the app only.
Server lifecycle stays a separate, manual thing, for the restart-asymmetry reasons in §10c.

**`maxLogins` decides whether a requested `clientID` sticks.** `ServerFramework.makeOrReuseServer`
asks for clientID 1, but scsynth silently hands back clientID 0 unless `maxLogins` is greater than 1
— and `s.options.maxLogins = 2` in the boot script is what makes it take. It matters because the
client ID determines the node-ID partition and which default groups exist (see the voice group,
above), so removing that line would quietly change the node tree.

## 10. Future Architectural Improvements

### a. Video Player Parameter Refactoring
Currently, the movie parameters `/video/movie/frame`, `/video/movie/loop` and `/video/movie/hold` are handled in `LuaCoreProcess` and operate on the *currently active camera*; the inspector greys them out (`Parameter::available`) while that camera is not a movie.

**Authorized Future Improvement:**
Move these parameters to be instance-specific within `VideoPlayer`.
-   **New Address Scheme:** `/camera/<id>/frame`, `/camera/<id>/loop`
-   **Benefit:** Allows controlling multiple video players simultaneously without context switching.
-   **Implementation:** `VideoPlayer` should implement `getParameters()` and `getStrategyParams()` to expose its own controls directly.

### b. Learn sclang's port instead of hardcoding it

**Problem.** `osc.destinations.sclang.port` must match `NetAddr.langPort`, which is not stable: sclang binds the
first free UDP port from 57120 up, so the IDE takes 57120 and every VS Code window with the
SuperCollider extension shifts the next instance along. Which sclang owns the running server then
depends on the order things were opened in, and pointing at the wrong one fails as *silence* —
`/getBuffers` goes somewhere real and is never answered, so the envelope pool never maps.

Pinning the port (`sclang -u 57200`, see the SuperCollider repo's `sclang-run.sh --port`) fixes the
performance case, where we control the instance. It does not fix development, where the app talks to
whichever editor window's sclang happens to be authoritative.

**Sketch.** Let the boot script announce its own port and have the app retarget:

- boot script: `sendBundle(0, ["/sc/reset", m.addr.port, NetAddr.langPort])`
- app: remember arg 2 as the sclang address, and send `/getBuffers` there

Cheap, because `UDPServer::sendBundleFromListenerTo(bundle, ip, port)` already exists — no socket
reopening and no threading changes. The general send socket stays pointed wherever `config.json`
says; only the sclang-directed message uses the learned address, with `osc.destinations.sclang.port` as the
fallback for the case where the app starts before the server. `processInputBundle` already has a
commented-out block reaching for this.

### c. Dead-man's switch for an app crash mid-performance

**Problem.** The app and SuperCollider are deliberately decoupled (see below), which means a crash in
`lua_core` does not silence the audio — it *freezes* it. `freeVoiceGroup()` only runs on a clean
quit, so a `granubuf` with `loop = 1` keeps playing its last-written envelope buffers forever, with
no client left to change them. For a slow texture that may survive the ~20s of a relaunch; for
anything rhythmic it will not, and it will still be sounding when the relaunched app starts spawning
over the top of it.

**Sketch.** A heartbeat rather than a restructuring. The app sends `/heartbeat` to `osc.destinations.sclang.port`
about once a second; a `SkipJack` in the boot script watches for it and, after ~2s of silence, fades
the voice group out over a second and `/g_freeAll`s it. A crash then degrades to silence instead of
a stuck drone.

Note the app currently sends sclang **nothing** in steady state — only `/getBuffers`, and only while
the envelope pool is unmapped — so the heartbeat is new traffic, not something to hook onto. The
watchdog belongs in sclang rather than as a server-side UGen: detecting "no message for 2 seconds"
is awkward to express at signal rate and trivial in a Routine.

**Deliberately not: having the app boot and own SuperCollider.** It would buy one-command launch and
remove `langPort` drift, but at the cost of the restart asymmetry that decoupling exists for. App
restart is seconds; SC boot is server start plus 512 envelope buffer allocations plus the sample
library. Coupled, every app restart during a show would be audience-audible silence for the whole of
that. Decoupled — and with `/sc/reset`, the voice group and the `/envBufMap` handshake in place —
either process can restart without taking the other down, which is the more valuable property.
A crash watchdog is orthogonal to that choice and helps under either.