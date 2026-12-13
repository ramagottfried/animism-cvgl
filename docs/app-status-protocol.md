# App status protocol (`/anim/*`)

Status: implemented, 2026-11-16 (`servers/lua_core/AppStatus.{hpp,cpp}`, wired in
`CueAppSetup.cpp`, `cvgl_lua_MainProcess.cpp`, `LuaCliProcess.cpp`). Tests in `servers/tests/test_main.cpp`
(`test_anim_status`, `test_cue_status_callback`). Deviations from the design are listed under
"As implemented".

The anim app (`lua_core`, and `lua_cli` where it applies) reports its own state (current cue,
cue list, MIDI devices, cameras) to any app that listens. The first listener is the inspector
console (`SuperCollider/tools/synth-inspector/console`), which shows it in an App screen plus a
one-line header. Other apps will listen later, which is why the prefix names the **sender**.

Facts below about the current code come from an audit of it on 2026-11-16 (file:line as of that
day). The send/receive cleanup in `docs/osc-routing-plan.md` is on hold; this design is kept out
of its way (see "Relation to osc-routing-plan").

## Cue control: `/cue n` or `/cue "<name>"`

A listener changes cue by sending plain `/cue n` (int32) to the app's `osc.receive_port`, the
same message `lua_cli` sends; `/cue "<name>"` (a string) enters a cue by name
(`docs/cue-by-name-plan.md`). Step +1/−1 is computed by the listener from the last
`/anim/cue/current`. No control message of its own.

How `/cue` behaves (`CueRunner::oscToLua`), and so what a listener must respect:

- It is not intercepted before Lua: `/cue` also reaches the new cue's `update()` as an event and
  is merged into `state`.
- A value equal to the current cue does nothing to the cue (the tick still runs).
- **A string is a cue name** (`/cue "test-speakers"`, `/cue "dev/foo"`): a file in the cue folder
  or `lua-lib/cues/`, listed in the cue order or not. A listed cue is entered by its number; an
  unlisted one has number 0 in `/anim/cue/current`. A name with no file changes nothing.
- **Send an int that is in `/anim/cue/list`, or a name.** A float is truncated; a missing
  argument reads as 0. Cue 0 or a number with no cue closes the running cue and leaves none
  loaded (`loadCue` has already called `close()` and dropped the refs). Keyboard and
  MIDI guard `< 1`; the OSC path does not. A guard in the app is a separate, small fix (see Open).

## Transport

- **Destinations:** `osc.status`, a list of names from `osc.destinations` (see "Agreed
  2026-11-16: named destinations" in `docs/osc-routing-plan.md`), e.g. `"status": ["console"]`
  with `"console": { "ip": "127.0.0.1", "port": 7773 }`. Every status message goes to every listed
  destination, on that destination's socket. Absent or `[]` = no status sent.
- **Not cue output:** status is sent directly to those sockets, never through the cue output
  routing (`sendCueOutput`), `ParameterRegistry::apply`, or the `/sc/` handling.
- **The console listens on 7773** for the app; 7772 stays sclang's. It learns the app's
  receive port from `/anim/hello`.
- **Inbound `/anim/query`** is removed from the bundle by the receive callback, after
  `stripSCInternalMessages` and before `ParameterRegistry::apply`/`oscToLua`, so it never fires a cue tick
  or reaches `state`. Every other `/anim/*` (`/anim/black`) is a parameter: it
  stays in the bundle and reaches `ParameterRegistry::apply` and beyond like any parameter message (in
  `lua_cli`, which has no registry, it reaches the cue as an ordinary message). Both servers
  duplicate the receive sequence (`cvgl_lua_MainProcess.cpp:436-457`, `LuaCliProcess.cpp:81-90`),
  so the handler is one shared
  function in `cue_app` that both call. A test like `test_main.cpp:867-915` (`/sc/groups`) checks
  it.
- **One address per device/camera.** Outbound `MapOSC` overwrites a second message to the same
  address, inbound keeps the first, and message order inside a bundle is unspecified. So nothing
  here relies on order or repeats an address.

## App -> listeners

| address | args | sent |
|---|---|---|
| `/anim/hello` | `receivePort:i projectDir:s` | at startup, then once a second (heartbeat) |
| `/anim/cue/list` | `name:s ...` (index 0 = cue 1) | at startup, after any cue load that changed it, in a snapshot |
| `/anim/cue/current` | `number:i name:s loaded:i` | every time a cue is loaded, in a snapshot; number 0 is a cue not in the order |
| `/anim/midi/<device>` | `open:i port:s mapPath:s` | when ports are opened (startup), in a snapshot |
| `/anim/video/<id>` | `name:s type:s found:i active:i w:i h:i` | at startup, in a snapshot |
| `/anim/bye` | none | on clean shutdown |

- `loaded` = 0 when the cue's Lua failed to load (or the number has no cue). A reload (file
  watcher, keyboard) is a new `/anim/cue/current` with the same number; there is no flag for it.
- The cue order file is re-read on every cue load, and saving it (it sits in the watched cue
  directory) reloads the current cue, so an edited order reaches listeners as soon as it is saved.
- `port` is the system MIDI port the device's config name matched as a substring, "" when none did.
- `<device>` is the `midi` config key as is: keep keys to letters, digits, `-` and `_`. A space or
  `/` makes an invalid or misleading OSC address.
- `/anim/cue/current` is sent from the end of `CueRunner::loadCue`, which every path goes
  through: `/cue`, keyboard, MIDI action, default cue at startup, file-watcher reload. That runs
  under `m_luaLock`; sending there is fine because the status sender is a bare `sendto` on its
  own socket (the close output is already sent under the lock today, `CueRunner.cpp:580-583`).
- "Connected", on the listener side, = a packet from the app in the last 3 s.

## Listeners -> app

| address | args | effect |
|---|---|---|
| `/anim/query` | none | the app sends one snapshot bundle (everything above except `/anim/bye`) to **every** status destination |
| `/cue` | `n:i` or `name:s` | the existing cue switch, above |

The reply goes to all destinations, not to the asker, because the receive loop does not record
who sent a packet (`recvfrom(..., NULL, NULL)`, `cvglUDPServer.cpp:579`). The snapshot is small
and only sent on request, so the other listeners getting it too costs nothing.

## App changes this needs

1. Named destinations (`docs/osc-routing-plan.md`), which provide `osc.status` and the sockets.
2. A status sender over those sockets (`send(MapOSC)` to each listed destination), owned by the
   main process, plus a 1 Hz heartbeat for `/anim/hello`.
3. `CueRunner`: a status callback, called at the end of `loadCue` with number, name, loaded.
   Cue names for `/anim/cue/list` come from the Lua `CueManager`.
4. `MidiManager::openPorts` reports **per device** (open or not found, which port matched)
   instead of one bool (`include/MidiManager.h:33`). The map path comes from `config.midi`.
5. Cameras: from what `updateCameraStatus` receives (`CameraRuntimeParams`: id, width, height,
   active, found) plus name/type from the `cameras` config.
6. A shared `/anim/*` receive handler (removes `/anim/query` and answers it), called by both
   servers.

## As implemented

- `AppStatus` takes a sink function (the app passes `cvglUDPServer::sendBundleToDestination`), so
  it is testable without sockets. Each event is its own one-address bundle. It remembers the last
  state of each kind for the snapshot.
- In `/anim/hello`, `projectDir` is the project root argument.
- The heartbeat is a thread inside `AppStatus`: hello at `start()`, then every second.
  `/anim/bye` is sent from `stop()`, called from each process's `stop()`; a crash or `kill -9` sends none.
  Nothing is sent after the bye (the sender closes under the same lock), so a query or cue load
  still in flight during shutdown cannot make the app look connected again.
- Every load sends `/anim/cue/current`, then offers the cue list; the sender sends the list only
  when it differs from the last one sent. A cue number with no cue (or Lua that failed) reports
  `loaded` 0; `name` is the cue's canonical name (the order file's entry, or the name a cue not in
  the order was entered by), or "" when a number has no cue.
- The embedded `CueManager` Lua reads the order file in `load_order`, which `load` and `lookup` call
  first and `CueRunner` calls once at startup, so the list is known before the first cue loads.
  `names` only reads the stored order.
- MIDI: `MidiManager::openPorts` returns a `PortResult` (device, open, matched port) per requested
  device. `mapPath` is the `ui.midi` path from config, as rebased by `ConfigLoader`.
- Cameras: `updateCameraStatus` has one call site (`initGui`, once at startup), so camera status
  is sent there and in a snapshot; nothing re-sends later, because nothing else reports
  changes. `name`/`type` follow
  the GUI's fallback naming. `lua_cli` has no cameras, so its snapshot has none.
- `handleAnimMessages` returns false when nothing is left in the bundle, and the callers return,
  as they do for `stripSCInternalMessages`.

## Relation to osc-routing-plan

This builds on that plan's named destinations (agreed 2026-11-16, to be built first). Its other
open items still affect all inbound OSC, status included: `recvfrom`'s -1 read into a `size_t`
(item 4), and `MapOSC::inputOSC` not bounds-checking bundle element sizes, so a malformed packet
can throw on the listener thread.

## Open

- Range guard on OSC `/cue`: logged as item 9 of `docs/osc-routing-plan.md`, not scheduled.
- One console at a time is assumed.
