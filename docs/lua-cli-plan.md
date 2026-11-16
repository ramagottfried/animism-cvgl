# lua_cli: a windowless cue runner

Status: landed 2026-10-09. Verified against a UDP listener standing in for scsynth (/notify, /g_deepFree, /s_new from the prompt); not yet heard on a booted server.

How to use it: `lua-cli.md`.

## Goal

Run Lua cues against SuperCollider without the OpenCV/GL window, which is blank noise
when no video is involved. MIDI input, OSC in/out, the timer tick and cue hot-reload all
keep working. The terminal is a REPL in the spirit of sclang: cue navigation commands,
and any other line is evaluated as Lua in the live cue state.

`lua_core` is untouched; video work comes back to it.

## Shape

A new CMake target `lua_cli`, sources in `servers/lua_cli/`, linked against `libcvgl`
and compiling `servers/lua_core/ConfigLoader.cpp` (it lives there, not in `libcvgl`).
Linking `libcvgl` still pulls in GLFW/OpenCV as libraries; nothing opens a window or a
camera.

Why this works without copying much: MIDI input is owned by `CueRunner`
(`openPorts` + `processMidiMessage`), as are the timer thread, the file watcher and the
Janitor. What `cvgl_lua_MainProcess` adds for SC is setup order plus ~60 lines of OSC
plumbing (`receivedBundle`, `sendOSCBundle`).

### Setup, in this order (mirrors `cvgl_lua_MainProcess::init`)

1. `ConfigLoader::load` (same argv handling as `cvgl_lua_main.cpp`: project dir or config file).
2. `cvglUDPServer::init(receive, send, sendIP)`, `openSCSendSocket(scsynth ip, port)`.
3. `SuperColliderManager`: `setUDP`, `setSCAddress`, `setVoiceGroup`, `init()`, `reset()`.
4. `CueRunner` (default cue 0, `clock_rate`, MIDI device names), `loadMidiMap` per
   device, `loadKeyboardMap` is skipped (no key events without a window), `setOSCSender`.
5. Default cue via `oscToLua({"/cue", default_cue})`.
6. `cvglUDPServer::start()` last.

Camera, shader, scene, GUI and CV config keys are ignored. If `clock_rate` is 0, print a
warning: no timer means nothing ticks except OSC/MIDI input.

### OSC

- **receive:** `processInputBundle` → `stripSCInternalMessages` (return if false) →
  `oscToLua`. No `setMainParams` and no GUI log.
- **send:** same routing as `cvgl_lua_MainProcess::sendOSCBundle` minus `setMainParams`:
  `/sc/...` → `processSCMessages` → the `scsynth` destination; `/<name>/...` to that named
  destination with the prefix stripped; anything else warned and dropped (named destinations,
  `docs/osc-routing-plan.md`).

### REPL (main thread, stdin)

| input        | effect                                                         |
|--------------|----------------------------------------------------------------|
| `<integer>`  | go to that cue                                                 |
| `n` / `p`    | next / previous cue (previous clamps at 1)                     |
| `r`          | reload the current cue (same as the keyboard map's `reload_cue`) |
| `.<key> ...` | press and release each named key (keyboard_map.lua names; `.A` adds shift), as `"key"` events |
| `h`          | print the command list                                         |
| `q`, EOF     | quit                                                           |
| empty        | nothing                                                        |
| anything else| evaluated as Lua                                               |

Lua eval, a new public `CueRunner::evalLua(const std::string&)`, under `m_luaLock`:
compile `"return " .. line` first, and fall back to `line` as a statement if that fails
to compile (the `lua` REPL's rule). Results are printed with `tostring`, tab-separated.
Errors are printed with a traceback, and the process keeps running. During the call,
globals `output` (a fresh `cvgl.MapOSC`) and `state` (the runner's state cache) are set,
so `sc_lib.spawn(output, {...})` works from the prompt. What the call writes to `output`
is sent after the lock is released, the way `keyToLua` does it. A cue's `local`s are not
reachable; that is inherent to Lua, not a limitation to work around.

Line editing is out of scope; run it under `rlwrap` for history and arrow keys.

### Shutdown

SIGINT/SIGTERM via `sigaction` without `SA_RESTART`, so a blocked `getline` returns and
the loop exits. Then, as in `cvgl_lua_MainProcess::stop`: `freeVoiceGroup`,
`registerForNotifications(false)`, `cvglUDPServer::close()`, destroy the runner.

### Launching

`launch_animism.sh` takes the binary to run from the environment variable `CVGL_BIN`
(default `lua_core`), so `CVGL_BIN=lua_cli ./launch_animism.sh sc-dev` starts `lua_cli` the
same way as `lua_core`.

## Later (noted, not planned)

- A `"window": false` config flag in `lua_core` itself, giving one binary for both. Blocked
  today because `cvgl_lua_MainProcess` uses the GL context, `m_scene` and `m_gui` without
  checks in `init`/`run`/`draw`; it would mean restructuring that class. Revisit when
  video work resumes, if two binaries turn out to be a nuisance.
- A VS Code keybinding sending `/cue <this file>` over OSC. Works with either binary.
- MIDI *output*. There is none anywhere in the engine today; only input exists.

## Decided against

- Adding a line-editing dependency (linenoise/readline): `rlwrap` gives the same result
  with no new dependency.
