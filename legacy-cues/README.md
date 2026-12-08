# legacy-cues: the C++ cues, kept for porting

**The animism piece's cues are here.** Read this before porting animism (or acker, plastisphere)
to Lua cues.

Nothing here builds, and nothing here is maintained. The code is as it was on 2026-12-08 (tag
`legacy-servers`). The engine it was written against has moved on: the `cvgl` class prefix is
being dropped, and `cvglContext`'s transform and resize callback were removed earlier, which is
when these apps stopped building. Read the cues for what they do, not as code to compile.

## What is where

- `animism/`: the animism piece as a C++ app.
  - `cues/`: one file per cue; `AnimismCues.hpp` declares them. `cues/backup/` was already set
    aside in the original.
  - `cvglMainProcess.cpp` / `.hpp`: the main loop (cue order and switching, camera, OSC, which
    shaders load).
  - `cvgl_main.cpp`: startup.
- `zhdk/`: the ZHdK version of animism. Every one of its cue files is byte-identical to
  `animism/cues/`, so only what differs is here: `cues/ZhdkCues.cpp` / `.hpp` (its cue list), its
  main process and its startup.
- `acker/`, `plastisphere/`, `dev/`: cue files of other pieces (they were in `backup/`).
- `lib/`: engine classes the cues use that are no longer in the engine. `cvglCues` (the C++ cue
  base class every cue derives from), `cvglRandom`, `cvglLookupFigure`, `cvglMixer`,
  `cvglProfile`.
- `shaders/`: shaders the C++ apps loaded that are no longer in `shader-lib/`.
  `luma_alpha_color.fs`, `screen_vignette.fs`, `vertex.vs`, `thick_line.*` (were
  `shader-lib/backup/`); `flow_repos.fs` (was `src/shaders/`; the feedback loop's flow displace
  replaced it on 2026-11-23). `fragment.fs`, which `animism/cvgl_main.cpp` names, is
  `luma_alpha_color.fs` under its pre-2021 name. `crop_fragment.fs` is still in
  `shader-lib/engine/`.

## Engine classes still in the engine, changed since

The cues also use classes the engine still has: `cvglObject`, `cvglHelperFunctions`, `MapOSC`,
`cvglContext`, `cvglCV`, `cvglFramebuffer`, `cvglShader`, `cvglUDPServer`, the camera classes,
`cvglAnalysisData`. To read the version the cues were written against, read it at the tag:

```bash
git show legacy-servers:include/cvglContext.hpp
```

## The whole tree as it was

Tag `legacy-servers` (commit `f2c5c3c`) has everything, including what is not copied here:
`servers/basic` (a minimal example app), and the rest of `backup/` (an old Max/MSP Lua cue engine,
"Lunar", and `cv.jit.contours.cpp`).

```bash
git show legacy-servers:servers/basic/cvgl_MainProcess.cpp     # one file
git worktree add ../animism-legacy legacy-servers              # the whole old tree, beside this one
git fetch origin tag legacy-servers                            # a clone that lacks the tag
```
