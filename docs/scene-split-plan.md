# Splitting `Scene` — plan

Status: **built** (agreed and built 2026-12-10). Step (i) landed: `Scene.cpp` split into the files
below, functions moved byte for byte; the four file helpers several of them share went to
`gl/SceneHelpers.hpp` (now `gl/scene/`). `FlowField.cpp`, `Sources.cpp`, `ShaderLibrary.cpp` and
`UserOperations.cpp` held their areas' `Scene::` functions until steps (iii)-(vi) made them classes.
Step (ii) landed: the shared types are `scene_plan::` in `gl/scene/ScenePlan.hpp`.
Step (iii) landed: `FlowField` (`gl/scene/FlowField.hpp`) holds the flow state and registers the
`/gl/flow/` parameters; `Scene` keeps `flowInUse()` and tells it. The per-render struct is
`scene_plan::RenderInfo`, holding only what a reader uses so far (the quad, the scene time).
Step (iv) landed: `Sources` (`gl/scene/Sources.hpp`) holds the camera and CV textures, the
placements and each render's maps (made by `place(screen_size)` at the top of `render`; they stay
in `Sources`, not `RenderInfo`, because `analysisToScreen()` is read between renders), registers
`/video/<n>/fit|area`, and hands its images out as `TexRef`s (`cvTex`, `cameraTex`). `Scene` keeps
the `cv_` masks, the `frame` drawable's texture and `cvTexturesInUse`/`camerasInUse`.
Step (v) landed: `ShaderLibrary` (`gl/scene/ShaderLibrary.hpp`) holds the built-in specs (read
through `specs()`), their programs until `registerPrograms` hands them to the renderer, the folders,
the ISF prelude and reload on save. A render's reload has two halves: `applyShaderChanges(renderer)`
re-reads the prelude, recompiles the built-ins and returns the other changed files (`Changes`), which
`Scene::applyOperationChanges` gives to the operations (`m_told_new` stays with them). One
observable difference: when a single render's batch holds both a built-in's file and an operation's,
the built-ins' lines print first, where before they interleaved in path order.
Step (vi) landed: `UserOperations` (`gl/scene/UserOperations.hpp`) holds the operations (read through
`list()`), their programs, value inputs and targets. `Scene::loadOperations` gives it the segments
already taken under `/gl/`; `Scene::runUserPass` resolves an operation's images into `TexRef`s and
calls `run`. Value and image inputs are one list in file order, so `parameters` takes a function
that makes an image input's parameter (`Scene`'s, in `Names`). `RenderInfo` gained the screen size,
the no-colour texture, the frame index (`Scene` still counts it) and `dt`.
Lands before G5 (`docs/compositing-framework-plan.md`,
persistent buffers), so that G5 is built in the user-operation code's own file.

## Goal

`src/gl/Scene.hpp` (496 lines) declares one class with 15 nested types; `Scene.cpp` is 2632 lines.
Split it along the areas it already has, with **no change in behaviour**: the same public API (the
tests and `LuaCoreProcess` use only that; nothing is a `friend`), the same parameters in the same
order, the same log text. `Scene` stays the owner of the renderable world (ARCHITECTURE.md §2); the
pieces it owns move into their own files.

## What the code says (read 2026-12-10)

Mapped by a scan of which members and methods each `Scene.cpp` function touches. Line numbers are
`Scene.cpp`'s as of `d205d52`.

| # | Area | State | Functions | Reaches into |
|---|---|---|---|---|
| 1 | Shader files and reload | `m_shader_specs`, `m_shaders`, `m_shader_paths`, `m_resolved`, `m_prelude(_path)`, `m_builtin_files`, the listener and watcher, `m_reload_lock`, `m_changed_files`, `m_told_new` | `defineShaderSpecs`, `resolveShaderFile`, `reportMissingShaderFile`, `loadShaders`, `watchShaders`, `shaderFileChanged`, `ShaderFileListener`, `reloadBuiltIn`, `applyShaderChanges` (L1256-1685, less 2) | `m_renderer` (`registerShader` on reload); `m_ops` (a changed `.fs` goes to `reloadOperation`) |
| 2 | User operations | `m_ops` (`UserValue`, `UserOperation`) | `loadOperations`, `reloadOperation`, `runUserPass`, `operationParameters`, `isOperation`; helpers `segmentAfterRoot`, `nameFits`, `reservedName` | 1 (prelude, folders, `resolveShaderFile`); `builtInParameters` (the reserved names); `resolveTex`; `m_quad`, `m_no_color`, `m_screen_size`, `m_scene_time`, `m_frame_index`; `nameParam`, `texChoices` |
| 3 | Flow | `m_flow_attrs`, `m_flow`, `m_dis`, `m_flow_pending`, `m_field_valid`, `m_field_time` | `forgetFlow`, `newCameraFrame`, `runFlowPass`, `flowInUse`, `flowFieldTexture` (L1135-1253) | `m_quad`, `m_renderer`, `m_shader_specs`, `m_scene_time`; `flowInUse` runs `plan()` |
| 4 | Sources: cameras, placements, CV textures | `Placement`, `m_placements` + `m_placement_lock`, `m_analysis_camera/size`, this render's maps (`m_analysis_to_screen`, `m_analysis_area`, `m_camera_to_screen`, `m_camera_areas`, `m_vel_to_screen`), `CvTexSlot`, `m_cv_tex_names`, `m_cv_textures`, `CameraSlot`, `m_display_slot`, `m_camera_slots` | `placementOf`, `setCvTexNames`, `setCvTextures`, `setCameraCount`, `setAnalysisCamera`, `setAnalysisFrame`, `setCameraFrame`, `uploadSlot`, `cameraIndex`, `cvTexturesInUse`, `camerasInUse` (L1728-1847); the maps are made at the top of `render` | `m_masks` (each CV name adds a `cv_` mask), `m_shader_specs` (`cvmask`), `m_drawables` |
| 5 | Chain planning | `Names`, `EntryKind`, `ChainEntry`, `Plan`, `Lookup`; `m_names` + `m_names_lock`, `m_warned` | `names`, `warnOnce`, `parseChain`, `plan`, `texLookup`, `maskLookup`, `consumerIndex`, `targetChoices`, `texChoices`, `nameParam` | 2, 4, `m_masks`, `m_drawables`, `m_feedback_attrs`. No GL |
| 6 | Passes | `Target` / `m_targets`, the loop pair, `m_mix` + `m_mix_attrs`, `MaskProducer` / `m_masks`, `m_absent_mask`, `m_no_color`, `m_quad`, `m_feedback_attrs`, `TexRef` | `syncTargets`, `runLoopPass`, `runMixPass`, `runMaskPass`, `resolveMask`, `resolveTex`, `resolveConsumers`, `consumerDrawable`, `consumerAddress`, `getTexture`, `findMask`, `maskIndex` | everything above |
| 7 | Drawables and geometry | `m_drawables`, the draw-order cache and flag, `m_pass_list`, `m_geometry_extractor`, `m_defect`, the Lua geometry state + `m_lua_geometry_lock` | `registerDrawable`, `setEnabled`, `sortDrawables`, `clearDynamic`, `uploadAll*`, `updateGeometry`, `updateFromAnalysis`, `updateWithQuad`, `updateWithBezier`, `applyLuaGeometry` | `m_shader_specs`; `m_names` (a drawable's default `/to`) |
| 8 | Parameters | — | `builtInParameters` (L2230-2554, 325 lines), `getParameters`, `operationParameters`, `nameParam` | every area |

`init` and `render` orchestrate all of them.

So 1-4 each have their own state and a short list of what they need, while 5-7 share their names and
tables in every direction: `plan` reads the operations, masks, drawables and sources; `resolveTex`
reads the sources, targets, loop, `mix`, masks and operations. 8 is one function over everything.

## Proposal

- **Four classes, each in its own files, owned by `Scene`:** 1 `ShaderLibrary`, 2 `UserOperations`
  (beside `IsfOperation`), 3 `FlowField`, 4 `Sources`. Each holds its state and its lock, and
  registers its own parameters, with one exception: an operation's image inputs are tex names in
  `Names` (`op_images`), which `render` copies once under `m_names_lock` so a frame sees one
  consistent set; those stay with `Scene`'s other name parameters, and `UserOperations` registers
  only its value inputs.
- **`Scene` keeps 5-7**, the compositing core whose names reach every part, with its code split
  across `Scene.cpp` (`init`, `render`, drawables and geometry), `SceneChain.cpp` (5),
  `ScenePasses.cpp` (6) and `SceneParameters.cpp` (what is left of 8). The types 5 and 6 share
  (`Names`, `EntryKind`, `ChainEntry`, `Plan`, `Lookup`, `TexRef`) move out of the class into
  `gl/scene/ScenePlan.hpp`, as `scene_plan::Names` and so on (agreed 2026-12-10).
- **What a component needs from `Scene` is passed in, not reached for.** `Scene` resolves an
  operation's images (it owns the plan) and hands `UserOperations` the `TexRef`s to draw with; it
  works out whether flow is in use and tells `FlowField`; it gives `UserOperations` the reserved
  names. The render-time values (screen size, quad, no-colour texture, scene time, frame index) go in
  a small struct built at the top of each render.

## Open questions (recommendation first)

Agreed in chat 2026-12-10: items 1-5 as recommended.

1. **How deep.** The proposal above: four classes where the boundary is already clean, a file split
   where it is not.
   - Alternative: a file split only — one class, several `.cpp`, the shared types moved to a header.
     Pure moves, no interfaces, but `Scene.hpp` still declares every member.
   - Alternative: classes for 5-7 too. Interfaces through the compositing core, which W (runtime
     instances) will reshape.
2. **Parameters.** Each class registers its own; `Scene::getParameters` concatenates them in
   today's order. Checked by comparing the addresses `getParameters()` returns, in order, before and
   after (a one-off comparison, not a committed fixture). Alternative: keep one `builtInParameters`.
3. **Names.** `ShaderLibrary`, `UserOperations`, `FlowField`, `Sources`; `SceneChain.cpp`,
   `ScenePasses.cpp`, `SceneParameters.cpp`; `ScenePlan.hpp`. All in `src/gl/scene/` (agreed 2026-12-10, with
   `src/gl/window/` for the windows and recording; the GL toolkit stays at `src/gl/`).
4. **Steps**, one commit each, each building with `./tests/run_cvgl_tests.sh` green: (i) split
   `Scene.cpp` into the files, a pure move; (ii) the shared types to `ScenePlan.hpp`; then one class
   at a time, (iii) `FlowField`, (iv) `Sources`, (v) `ShaderLibrary`, (vi) `UserOperations`. A worker
   builds each step; each diff is audited before the next.
5. **Log text stays as it is**, `[Scene]` prefixes included, even where the code that prints it
   moves into another class.

## Docs on landing

- ARCHITECTURE.md §2: the `Scene` summary and the component list.
- CLAUDE.md: "registering it in `Scene::defineShaderSpecs`" (the built-in shader recipe) if
  `defineShaderSpecs` moves to `ShaderLibrary`; the `Scene` line under Core objects.
- `docs/compositing-framework-plan.md`: a rename note at the top, like the 2026-12-06 one, for
  functions that moved out of `Scene`.
- CHANGELOG.md: one short entry (no behaviour change).

## Decided against

- A file split only (one class, several `.cpp`): `Scene.hpp` would still declare every member, which
  is the problem this plan exists for. (item 1)
- Classes for chain planning, the passes and the drawables: interfaces through the compositing core
  ahead of W, which will reshape them. (item 1)
- One `builtInParameters` kept whole. (item 2)
- A committed fixture of the parameter order: a one-off comparison is enough for a move. (item 2)
