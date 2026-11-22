# Parameter setter audit (step 5a of mainprocess-composition-plan.md)
Read-only audit of every `Parameter` registered through `initMainParamHandlers`; read at commit `c415fc8`, 2026-11-16. Measurement only, no fixes proposed.

Classes: A = declared `std::atomic`; B = plain scalar / `glm` vector; C = container, `std::string` or allocating write; D = GL call or GL-owned object. "Guarded" on a C row means the writer and the readers I found both take the same mutex.

## What the `param::` helpers generate

(`include/ParameterHelpers.hpp`)
- `Float/Int/Bool(addr, desc, var)`: setter is `var = x` on the captured reference. Class is that of `var` (atomic -> A, plain -> B). `Bool` on a float uniform stores 0/1.
- `Float/Int/Bool/String(addr, desc, get, set)`: setter is the supplied lambda; classified by what the lambda does.
- `Color`: `var = glm::vec4(...)` (B). The only allocation is a temporary vector inside `getRGBA` that lives on the calling thread.
- `FloatArray`, `Raw`: the supplied lambda. `Trigger`: calls the supplied lambda.
- `String` setters receive a `std::string` that is a temporary owned by the calling thread; the string itself is not shared state.

## Counts

120 parameter registrations (a processor's `/gauss/sigma`, `/invert` etc. count once per processor).

| source | A | B | C | D | total |
|---|---|---|---|---|---|
| `cvgl_lua_MainProcess::getParameters` | 5 | 3 | 0 | 0 | 8 |
| `cvglCV::getStrategyParams` | 0 | 1 | 0 | 0 | 1 |
| `cvglCV::getParameters` | 3 | 1 | 1 | 0 | 5 |
| ProcessorBasic | 5 | 0 | 2 | 0 | 7 |
| ProcessorCanny | 7 | 0 | 0 | 0 | 7 |
| ProcessorDenseFlow | 3 | 0 | 2 | 0 | 5 |
| ProcessorDifference | 4 | 0 | 2 | 0 | 6 |
| ProcessorTextureSynthesis | 7 | 0 | 3 | 0 | 10 |
| ProcessorGraphSeg | 9 | 0 | 0 | 0 | 9 |
| ProcessorSEEDS | 7 | 0 | 0 | 0 | 7 |
| ProcessorTextureEnergy | 6 | 0 | 0 | 0 | 6 |
| `cvglScene::getParameters` (incl. all ShaderSpec params) | 0 | 47 | 2 | 0 | 49 |
| **total** | **56** | **52** | **12** | **0** | **120** |

Of the 12 C rows, 11 are mutex-guarded on both writer and reader side; 1 is unguarded (`/model/path`). **Corrected 2026-11-21:** rows 2-3 and 4-6 below are not fully safe; see "Corrections". No setter makes a GL call or touches a GL object: D = 0.

## Parameter table

Reader thread column: GL = GL/draw thread, cam = camera/preprocess thread, ana = analysis worker.

### cvgl_lua_MainProcess::getParameters (servers/lua_core/cvgl_lua_MainProcess.cpp)

| address | setter writes | class | readers |
|---|---|---|---|
| `/use/camera` | `useCameraID` -> `m_use_camera_id` (`std::atomic<int>`) | A | cam, GL, timer (`captureFrame`) |
| `/video/movie/frame` | `cvglVideoPlayer::setFrame` -> `manual_frame.store()` (atomic by use) | A | video player loop thread |
| `/video/loop` | `cvglVideoPlayer::setLoop` -> `m_loop` (`std::atomic<bool>`) | A | video player loop thread |
| `/camera/flip` | `cvglCameraBase::setFlip` -> `m_flip` (`std::atomic<int>`) | A | cam (`cvglCameraBase.cpp:5`) |
| `/video/enable` | `m_draw_frame` (plain `bool`) | B | GL (`draw`) |
| `/video/black` | `m_draw_black` (plain `bool`) | B | GL (`draw`) |
| `/video/mirror_gui` | `cvglGUI::setMirrorX` -> `m_mirror_x` (plain `bool`) | B | GL (`cvglGUI.cpp` :158, :174) |
| `/analysis/resize` | `m_resize` (`std::atomic<float>` in cvglCV.hpp) | A | cam (`cvglCV::preprocess`), GL (`resizeFactor()`) |

### cvglCV::getStrategyParams / getParameters (src/cv/cvglCV.cpp)

| address | setter writes | class | readers |
|---|---|---|---|
| `/use/preprocess` | `m_use_preprocess` (`std::atomic<int>`) and `m_active_processor` (plain `ICVProcessor*`); reads immutable `m_processor_keys` | B | cam (`preprocess`), ana trigger (`triggerAnalysis`), GUI/GL (`getActiveProcessor`) |
| `/track_radius` | `m_track_radius` (plain `double`, cvglCV.hpp) and `ICVProcessor::setTrackRadius` -> `m_track_radius` (plain `double`) on all 8 processors; worst = B | B | ana (`ICVProcessor::analysisThread`) |
| `/min_size` | `m_minsize` (`std::atomic<float>`) | A | cam/ana (`triggerAnalysis`) |
| `/max_size` | `m_maxsize` (`std::atomic<float>`) | A | cam/ana |
| `/parents_only` | `m_parents_only` (`std::atomic<bool>`) | A | cam/ana |
| `/track/reset` | `ICVProcessor::resetTracking` on all 8: under `m_track_lock`, `m_prev_data = AnalysisData()` and `std::fill(m_id_used)` | C (guarded) | ana (`analysisThread` takes `m_track_lock` at ICVProcessor.cpp :287, :584) |

### ICVProcessor::getParameters implementations

All members below are declared `std::atomic` unless stated. Readers: the processor's `process`/`takeAnalysisJob` on the cam thread, except where noted.

| processor | addresses | setter writes | class | count |
|---|---|---|---|---|
| Basic | `/analysis/color_mode`, `/invert`, `/thresh`, `/gauss/sigma`, `/gauss_sigma` | `m_color_mode` int, `m_invert` bool, `m_thresh` double, `m_gauss_sigma` int plus derived `m_gauss_ksize` int (two separate atomic stores) | A | 5 |
| Basic | `/erosion`, `/dilation` | `setKernel`: `m_erosion_size`/`m_dilation_size` (atomic int), then under `m_mutex` reassigns `cv::Mat m_er_element`/`m_di_element` (`getStructuringElement` allocates) | C (guarded; reader copies the Mat under `m_mutex`, ProcessorBasic.cpp :71-73) | 2 |
| Canny | `/invert`, `/canny/min`, `/canny/max`, `/canny/edge_mask/h`, `/canny/edge_mask/v`, `/gauss/sigma`, `/thresh` | `m_invert` bool, `m_min_thresh`/`m_max_thresh` float, `m_edge_mask_h/v` int, `m_gauss_sigma`+`m_gauss_ksize` int, `m_thresh` double | A | 7 |
| DenseFlow | `/flow/preset`, `/gauss/sigma`, `/thresh` | `m_preset` int, `m_gauss_sigma`+`m_gauss_ksize`, `m_thresh` double | A | 3 |
| DenseFlow | `/erosion`, `/dilation` | `setKernel` as in Basic (ProcessorDenseFlow.cpp :27-38); reader under `m_mutex` :62-64 | C (guarded) | 2 |
| Difference | `/analysis/color_mode`, `/invert`, `/gauss/sigma`, `/thresh` | `m_color_mode` int, `m_invert` bool, `m_gauss_sigma`+`m_gauss_ksize`, `m_thresh` float | A | 4 |
| Difference | `/erosion`, `/dilation` | `setKernel` as in Basic (ProcessorDifference.cpp :23-34); reader under `m_mutex` :84-86 | C (guarded) | 2 |
| TextureSynthesis | `/model/width`, `/model/height`, `/model/scale`, `/model/threshold`, `/model/channel`, `/model/mode`, `/model/blur` | `m_input_width/height`, `m_threshold`, `m_channel`, `m_combine_mode` (atomic int), `m_output_scale`, `m_blur_sigma` (atomic float) | A | 7 |
| TextureSynthesis | `/model/path` | `m_model_path_pending` (plain `std::string`, no lock) then `m_reload_model` (atomic bool); getter reads plain `m_model_path` | C (unguarded) | 1 |
| TextureSynthesis | `/model/layer/index` | under `m_net_mutex`: `m_layer_index` (atomic) and `m_layer_name = m_layer_names[idx]` (`std::string`) | C (guarded) | 1 |
| TextureSynthesis | `/model/layer` | under `m_net_mutex`: `m_layer_name = s` (`std::string`) | C (guarded) | 1 |
| GraphSeg | `/analysis/color_mode`, `/seg/scale`, `/seg/sigma`, `/seg/min_size`, `/seg/process_res`, `/filter/radius`, `/filter/eps`, `/temporal/alpha`, `/unsharp/amount` | `m_color_mode`, `m_process_res`, `m_guided_radius` (int); `m_seg_scale`, `m_seg_sigma`, `m_seg_min_size`, `m_guided_eps`, `m_temporal_alpha`, `m_unsharp_amount` (float) | A | 9 |
| SEEDS | `/analysis/color_mode`, `/seeds/num_superpixels`, `/seeds/num_levels`, `/seeds/iterations`, `/seeds/merge_thresh`, `/seeds/weight_color`, `/seeds/weight_texture` | atomic int / float members | A | 7 |
| TextureEnergy | `/analysis/color_mode`, `/texture/sigma`, `/thresh`, `/invert`, `/erosion`, `/dilation` | atomic int / float / bool members (`m_erosion_size`, `m_dilation_size` are plain atomic ints here, no Mat) | A | 6 |

### cvglScene::getParameters (src/gl/cvglScene.cpp) and ShaderSpec::bindParameters (include/StandardShaderSpecs.hpp)

The scene registers 11 drawables (Frame, Mask, AutoContour, TexturedContour, AutoHullFilled, AutoHull, AutoMinRect, LuaShape, LuaBezier, DefectLines, DefectDots). `drawable.mesh->getParameters()` is the base `cvglObjectBase` stub returning `{}` (cvglObjectBase.h :30); no override exists. Every attribute member below is a plain field of the drawable's `Attributes` struct, read on the GL thread in `ShaderSpec::setupUniforms` during `cvglRenderer::draw`.

| address (prefix per drawable) | setter writes | class | readers | covers |
|---|---|---|---|---|
| `/<prefix>/enable` | `cvglScene::setEnabled` -> `m_drawables[name].enabled` (plain `bool` in an `unordered_map` value; `count()` check first, no insert) | B | GL (`cvglRenderer.cpp:15`, `cvglContourGeometryExtractor.cpp:14` called from `updateFromAnalysis` in `draw`) | 11 |
| ScreenShaderSpec `brightness`, `contrast`, `saturation`, `gamma`, `vignette/fadeSize`, `drawRange/feather` | `float` members | B | GL | 6 x 2 drawables (Frame, TexturedContour) = 12 |
| ScreenShaderSpec `vignette/xyr` | `glm::vec4 vignette_xyr_aspect` | B | GL | 1 x 2 = 2 |
| ScreenShaderSpec `drawRange/x`, `drawRange/y` | `glm::vec2 drawRange_x/_y` | B | GL | 2 x 2 = 4 |
| SolidShaderSpec `color` | `glm::vec4 color` | B | GL | 4 drawables (contour, hull/filled, defect/line, defect/dot) |
| LineExtrudeShaderSpec `color` | `glm::vec4 color` | B | GL | 4 drawables (hull, minrect, LuaShape, LuaBezier) |
| LineExtrudeShaderSpec `width` | `float width` | B | GL | 4 |
| MaskOverlayShaderSpec `color` | `glm::vec4 color` | B | GL | 1 (Mask) |
| MaskOverlayShaderSpec `invert` | `float invert` | B | GL | 1 |
| `/defect/line/width`, `/defect/dot/radius`, `/defect/min_depth` | `m_defect` fields (plain `float`) | B | GL (`updateFromAnalysis` -> `m_geometry_extractor.build`) | 3 |
| `/lua_bezier/resolution` | `m_lua_bezier_resolution` (plain `int`) under `m_lua_geometry_lock` | B (guarded) | GL (`applyLuaGeometry`, takes the same lock) | 1 |
| `/lua_shape/points` | under `m_lua_geometry_lock`: `m_lua_shape_points.clear()` + `emplace_back` loop (`std::vector<cv::Point2f>`), `m_lua_shape_dirty` | C (guarded) | GL (`applyLuaGeometry`, called at cvgl_lua_MainProcess.cpp `draw`) | 1 |
| `/lua_bezier/points` | same on `m_lua_bezier_points`, `m_lua_bezier_dirty` | C (guarded) | GL | 1 |

## C and D rows in detail

There are no D rows.

1. `include/cv/processors/ProcessorTextureSynthesis.hpp:28`, `ProcessorTextureSynthesis::getParameters`, `/model/path` (UNGUARDED). The setter assigns `m_model_path_pending = s` (`std::string`, heap allocation) with no lock, then sets atomic `m_reload_model`. `ProcessorTextureSynthesis::process` (.cpp :63-65) on the cam thread reads `m_model_path_pending` in `loadModel(...)` when the flag is set. Two messages in quick succession, or a message landing while `loadModel` copies the string, is a data race on a `std::string`. Separately, the getter (`:25`) returns plain `m_model_path`, which `loadModel` writes (.cpp :38) on the cam thread; that read is the GUI/get path only.
2. `include/cv/processors/ProcessorTextureSynthesis.hpp:44`, `/model/layer/index` (guarded). Writes `std::string m_layer_name` under `m_net_mutex`; `process` holds the same mutex (try_lock, .cpp :68) while reading it (:112-121). No race found; a contended lock skips a frame.
3. `include/cv/processors/ProcessorTextureSynthesis.hpp:60`, `/model/layer` (guarded). Same member and mutex as row 2.
4. `src/cv/processors/ProcessorBasic.cpp:21-35`, `ProcessorBasic::setKernel`, `/erosion` and `/dilation` (guarded). Reassigns `cv::Mat m_er_element`/`m_di_element` under `m_mutex`; the reader copies the Mat under the same mutex (:71-73). The size atomic is stored before the Mat and read by the reader outside the lock; see "uncertain".
5. `src/cv/processors/ProcessorDenseFlow.cpp:27-38`, `ProcessorDenseFlow::setKernel`, `/erosion` and `/dilation` (guarded, reader :62-64). Same shape as row 4.
6. `src/cv/processors/ProcessorDifference.cpp:23-34`, `ProcessorDifference::setKernel`, `/erosion` and `/dilation` (guarded, reader :84-86). Same shape as row 4.
7. `src/cv/cvglCV.cpp:205` (`cvglCV::getParameters`) -> `src/cv/processors/ICVProcessor.cpp:273`, `ICVProcessor::resetTracking`, `/track/reset` (guarded). Replaces `m_prev_data` (`AnalysisData` containing vectors) and fills `m_id_used` under `m_track_lock`; `analysisThread` copies both under the same lock (:287) and writes back under it (:584).
8. `src/gl/cvglScene.cpp:330-342` (`cvglScene::getParameters`), `/lua_shape/points` (guarded). `clear()` and `emplace_back` on `m_lua_shape_points` under `m_lua_geometry_lock`; `applyLuaGeometry` (:414) takes the same lock.
9. `src/gl/cvglScene.cpp:352-362`, `/lua_bezier/points` (guarded). Same as row 8 on `m_lua_bezier_points`.

Row counts: rows 4-6 cover 6 parameters, row 7 one, rows 8-9 two, rows 1-3 three: 12 total.

## Corrections (2026-11-21)

Found while drafting step 5b, read at `22c9561`. The classes are unchanged; the "guarded" claims were too strong.

- **Rows 2-3 (`/model/layer/index`, `/model/layer`) are not fully guarded.** The setters read `m_layer_names` and write `m_layer_name` under `m_net_mutex`, but `loadModel` (ProcessorTextureSynthesis.cpp :26-59, called from `process` on the cam thread) reassigns `m_net`, `m_layer_names`, `m_layer_name`, `m_layer_index` and `m_model_path` **without** taking `m_net_mutex`. A layer message arriving while a model loads is a container race. Together with row 1, switching models live can crash. The getter for `/model/path` (GUI) reads `m_model_path` while `loadModel` writes it.
- **Rows 4-6 (`setKernel`) can leave a lasting mismatch**, not just the one-frame stale read listed under "uncertain". The compare (`target_size_atomic.load() == new_size`) and the store happen outside `m_mutex`, and only the Mat regeneration is inside it. With two writers, thread A stores 3, thread B stores 5, B regenerates the 5-kernel, then A regenerates the 3-kernel: the result is size 5 with the 3 Mat. Resending 5 hits the "unchanged" early return, so the mismatch persists until a different value arrives. The fix is to do the compare, store and regenerate under `m_mutex`, and read the sizes inside the same lock.

## Not verified / uncertain

- `cvglVideoPlayer::manual_frame` declaration was not opened; it is classified A because the setter calls `.store()` and the loop calls `.load()`.
- `setKernel` stores the atomic size before taking `m_mutex` and reassigning the Mat, and `process` reads the size outside the lock but the Mat under it. A reader between the two sees a new size with the old Mat. Whether the old Mat can be empty when size > 0 (e.g. before the constructors' `getStructuringElement` at Basic :13-16 etc. run) was not traced; it is a stale-value question, not a container race.
- `/gauss/sigma` (all processors that have it) stores `m_gauss_sigma` and `m_gauss_ksize` as two separate atomic stores, so a reader can see a new sigma with the old ksize. Each is A individually.
- `/use/preprocess`: `m_active_processor` is a plain pointer written on the setter's thread and read on the cam thread (`preprocess`, a local copy is taken at cvglCV.cpp :109) and the trigger path (`triggerAnalysis`). Processors are never destroyed while running, so I classified it B (torn pointer read is not realistic on this platform, but the read is formally unsynchronised). Whether a processor switch while an analysis job for the previous processor is in flight is safe was not traced. (Since 2026-11-21 the pointer is `std::atomic`, stored before `m_processor_generation` is bumped; see `docs/lua-core-health-check.md`, "Overlay flashes between cues".)
- `m_camera_providers` (vector of `shared_ptr`) is read by the `/camera/flip`, `/video/*` setters without a lock. I did not verify that it is never modified after startup.
- `m_drawables` (`unordered_map`) is read by `setEnabled` and iterated on the GL thread. I did not verify that no drawable is registered after init (a rehash during a lookup would be a C-class hazard).
- `drawable.attributes` pointers captured by reference in `bindParameters` lambdas: assumed stable for the life of the scene.
- Reader threads for `m_draw_frame`, `m_draw_black`, `m_mirror_x`, and shader attributes were taken from `draw()` / `cvglGUI` call sites; I did not enumerate every other reader. `/analysis/resize` is also read through `resizeFactor()` on an unspecified thread.
- `cvglCV::m_color_mode` (plain `int`, cvglCV.hpp :119) is not registered as a parameter (each processor owns its own atomic `m_color_mode`).
- The Lua/timer/MIDI paths that call `setMainParams` were not traced; the writer thread is therefore "any", per the plan.
