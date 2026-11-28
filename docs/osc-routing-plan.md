# OSC Send/Receive Path: Study and Cleanup Plan

Findings from reading the full outbound path — `cvgl_lua_MainProcess::sendOSCBundle` →
`SuperColliderManager::processSCMessages` → the four `cvglUDPServer` send variants — plus the
listener loop, on 2026-08-08. Nothing here is currently breaking the show; this is a study list.

Everything below was confirmed by reading the code, not by running the app. Where a claim is a
hypothesis rather than something the source states outright, it says so.

## Context: named destinations, one listener

*(As of 2026-11-16; the sections below describing the old keys and sockets are the study that led
here.)*

- **Named destinations** (`osc.destinations`) — each one persistent *connected* socket, opened at
  startup; `scsynth` (bulk traffic: re-resolving the route per send measured ~110µs vs ~10µs) and
  `sclang` are the two the app itself uses.
- **The listener socket** `m_recv_fd` — doubles as a *sender* for anything whose reply must come
  back to us, since scsynth replies to the source address and this is the only socket we read.
  `/notify` and `/getBuffers` go out this way.

Only `proj/sc-dev`, `sc-basic`, `svg-score-player` and `basic-test` configure `scsynth`, which is
why several items below are latent rather than active.

## Order of work

| | item | status |
|---|---|---|
| 1 | Dropped general-destination messages when scsynth is configured | **Agreed 2026-11-16: named destinations**, see below |
| 2 | `/sclang/` rewrite only happens when scsynth is configured | Fixed by named destinations |
| 3 | `/sclang/` keys copied but not erased | Fixed by named destinations |
| 4 | `recvfrom` result stored in `size_t` | Small fix, worth doing |
| 5 | Receive loop gated on the *send* socket's buffer size | Study |
| 6 | `processSCMessages` early-returns before removing keys | Small fix |
| 7 | Misleading `/error` on any general-destination send failure | Small fix |
| 8 | Assorted minor | Housekeeping |
| 9 | OSC `/cue` has no range check; a bad value leaves no cue loaded | Logged 2026-11-16, small fix |

---

## Agreed 2026-11-16: named destinations

Taken off hold for this part only (items 1-3); items 4-9 stay on hold. The consumer that made
it concrete is the `/anim/*` status protocol (`docs/app-status-protocol.md`): the app now sends
to the inspector console as well as to sclang and scsynth.

```json
"osc": {
  "receive_port": 8888,
  "destinations": {
    "scsynth": { "ip": "127.0.0.1", "port": 9999 },
    "sclang":  { "ip": "127.0.0.1", "port": 57200 },
    "console": { "ip": "127.0.0.1", "port": 7773 }
  },
  "status": [ "console" ],
  "voice_group": 1500
}
```

- **Every destination is optional and named.** Each gets one persistent connected socket,
  opened at startup (the reason scsynth already has its own, `cvglUDPServer.hpp:46-55`, now
  applies to all). `ip` must be a dotted quad or a resolvable host; `port` an int.
- **Routing a cue's output:** an address `/<name>/x` whose `<name>` is a configured destination
  goes to that destination as `/x`, with the bundle's timetag, and is **removed** from the bundle.
  This happens whether or not scsynth is configured (items 2 and 3).
- **`scsynth` is reserved and keeps the `/sc/` prefix** (the one exception to prefix = name):
  `/sc/*` goes through `processSCMessages` exactly as now (sort by `/sc/NNNNN/`, `/sc/sc_timetag`,
  one raw bundle). No Lua change. No `scsynth` destination = `/sc/*` is warned and dropped like
  any other unrouted address.
- **Later (2026-11-28): `cv`, `gl`, `video` and `anim` are refused as destination names too**,
  alongside `sc`, because they are the roots of the engine's own parameters
  (`docs/osc-namespace-plan.md`). A destination with one of those names would take every message
  meant for that root.
- **`sclang` is the destination the boot handshake uses:** `/getBuffers` is sent to it from the
  listener socket so sclang replies to `receive_port`, as now. `/notify` and the other scsynth
  queries likewise go to `scsynth` from the listener socket.
- **No prefix, or an unknown one: warn and drop**, one yellow `[osc]` line per address
  (`warnUnroutedOnce`), except engine parameters `setMainParams` consumed (`handledLocally`).
  There is no default destination. A cue that wants sclang writes `/sclang/x`.
- **One prefix, one destination.** No message is sent to several destinations; `status` is the
  only fan-out, and it is not cue output.
- **`status`:** a list of destination names that receive the app's `/anim/*` status messages.
  Absent or `[]` = no status sent. A name not in `destinations` is a config error.
- **The old keys are errors**, each naming its replacement: `send_ip`/`send_port` ->
  `destinations.sclang`, `scsynth_ip`/`scsynth_port`/`sc_ip`/`sc_port` ->
  `destinations.scsynth`. The app exits with the message rather than run with a silently
  different routing. Every `config.json` in the repo is migrated in the same change.
- `voice_group` and `receive_port` are unchanged.

## 1. Non-`/sc/`, non-`/sclang/` messages are dropped when scsynth is configured

`servers/lua_core/cvgl_lua_MainProcess.cpp:712-744`. In the `m_scsynth_port > 0` branch, `/sclang/*`
messages are *copied* into `sclang_bundle` and only that bundle is sent. `bundle` — everything that
was neither for scsynth nor prefixed `/sclang/` — is never sent anywhere. The `else` branch
(`:748`, no scsynth configured) sends the whole bundle.

This changed in `534bcda` ("added handlers for sclang, fixed init osc out race condition…"). The
pre-refactor sender ended with:

```cpp
if (m_sc_manager.processSCMessages(bundle, scBuffer) > 0) { /* send to SC */ }
if (!bundle.getMap().empty()) { cvglUDPServer::sendBundle(bundle); }   // not carried over
```

**Why it is not urgent.** Most of what `sc-dev`'s cues emit is consumed locally by `setMainParams`
(`:708`) before routing — `/track/reset` is a real `cvglCV` parameter (`src/cv/cvglCV.cpp:226`), as
are `/hull/color`, `/contour/*`, `/lua_shape/*`. What is lost is the *echo* of those to the general
destination, and nothing currently listens for it. The addresses with no local handler
(`/vca/gain`, `/filter/cutoff`, `/synth/release`) live in `proj/basic-test`, which has no
`scsynth_port` and so takes the `else` branch.

**Open question before changing anything:** whether the echo to Max is wanted at all, and in what
form. Keeping stripped `/x` flowing to Max may well be deliberate — Max may want to see the same
messages sclang gets. Decide that first; the fix follows from the answer, not the other way round.

**2026-11-15: the drop is now reported, and the routing has a proposed shape.** The answer to the
question above: the other output would be Max or a WFS server, and nothing uses it today. So
nothing is routed yet, but the drop is no longer silent. `cue_app::sendCueOutput`
(`servers/lua_core/CueAppSetup.cpp`, where this code now lives) prints one yellow `[osc]` line per
address that is not `/sc/`, not `/sclang/` and not an engine parameter. `lua_core` passes a
predicate over `m_params` so that `/hull/color` and the like, which `setMainParams` consumes
without removing, are not reported. `lua_cli` has no engine parameters, so a cue's visual
parameters are reported there, once each.

**Proposed, not agreed: named destinations in `config.json`.** When a Max patch or a WFS server
becomes a real consumer, replace the hardcoded `/sclang` prefix with a table of destinations, each
an address prefix mapped to an ip and port, with `/sclang` as one entry among them:

```json
"osc": {
  "destinations": {
    "sclang": { "ip": "127.0.0.1", "port": 57200 },
    "max":    { "ip": "127.0.0.1", "port": 7400 },
    "wfs":    { "ip": "192.168.1.20", "port": 58100 }
  }
}
```

A cue would then write `/max/foo` or `/wfs/source/1/xy`, and the prefix would be stripped on the
way out as `/sclang` is now. To settle when this is designed:

- whether `send_ip` / `send_port` stay as a default destination or go away (the project is
  pre-release, so going away is allowed);
- whether an address with no matching prefix is an error, a warning as now, or goes to a default;
- whether one message may reach several destinations (the "Max sees what sclang gets" case above);
- one persistent connected socket per destination, for the reason scsynth has its own;
- items 2 and 3 below fall out of it: the prefix would be honoured whether or not scsynth is
  configured, and a routed message would be removed from the bundle.

This is a config API change, so it is to be designed with a real consumer in hand, not built ahead
of one.

## 2. `/sclang/` rewriting only happens when scsynth is configured

Same block — the prefix-strip lives *inside* `if (m_scsynth_port > 0)`. Under `basic-test`,
`midi-test`, `stress-test` (no `scsynth_port`), `outputBundle:add("/sclang/getBuffers", 1)` goes out
to the general destination with the literal address `/sclang/getBuffers`, and the `OSCFunc`
registered on `/getBuffers` (`~/Documents/SuperCollider/lib/ServerFramework.scd:226`) never fires.

The prefix is an addressing convention. Whether it is honoured should not depend on whether scsynth
happens to be configured. Note `proj/sc-dev/sc-1.lua:17` and `sc-3.lua:14` send it — those run under
sc-dev, where it works — so this is latent.

## 3. `/sclang/` keys are copied, not erased

`:734` inserts into `sclang_bundle` without `bundle.removeMessage(addr)`. Invisible today *because*
of item 1 — `bundle` is never sent. Fix item 1 without this and every `/sclang/x` goes out twice,
once as `/x` and once as `/sclang/x`. Whatever is decided in item 1, this has to be decided with it.

## 4. `recvfrom` result stored in `size_t`

`src/udp/cvglUDPServer.cpp:579`:

```cpp
size_t read = recvfrom(m_recv_fd, buf.data(), m_max_buf_size, 0, NULL, NULL);
if (read) { ... o.inputOSC(read, buf.data()); }
```

`recvfrom` returns `ssize_t`. `-1` becomes `SIZE_MAX`, `if (read)` is true, and the OSC parser is
handed a 2⁶⁴-byte length. `select()` makes an error unlikely — EINTR is the realistic path, and an
unconnected socket does not receive ICMP errors — but the fix is `ssize_t` plus `if (read > 0)`.

## 5. The receive loop is gated on the *send* socket's buffer size

`resizeSendBuffer()` (`cvglUDPServer.cpp:164-186`) reads `SO_SNDBUF` off `m_fd` and stores it in
`m_max_buf_size`. `loop()` (`:545`) then uses that value both to size the *receive* buffer and as a
liveness guard: `m_max_buf_size == 0` prints `"no open port!"` and returns, so the app receives
nothing at all even though `m_recv_fd` opened fine. Failing to reach the general destination would
silently disable all OSC *input*.

Two smaller things in the same function: `int res = 0;` is never assigned from either `getsockopt`,
so both `if (res == -1)` checks are dead code; and the buffer ends up 4–8 MB on the heap for
datagrams that cannot exceed 64 KB.

Related, and **hypothesis only**: `SO_RCVBUF` on the listener is never raised while `SO_SNDBUF` is
set to 4 MB. Default UDP recvspace on macOS (~42 KB) should comfortably hold the ~128-datagram
`/envBufMap` boot burst, so this probably does *not* explain the "some `/envBufMap` messages were
lost in the boot burst" warning at `src/sc/SuperColliderManager.cpp:526` — but it is the only
unbounded-burst path into the app and the cheapest thing to rule out if that warning ever fires.

## 6. `processSCMessages` early-returns before removing keys

`src/sc/SuperColliderManager.cpp:778-785`: `if (scMessages.empty()) return 0;` sits *before* the
`keysToRemove` erase loop. A bundle whose only `/sc/` entry is `/sc/sc_timetag` keeps that key.
Harmless while item 1 stands (nothing downstream sends `bundle`); it becomes a leak to the general
destination the moment item 1 is fixed.

## 7. Misleading `/error` on any general-destination send failure

`cvglUDPServer.cpp:252-257`: any `send()` failure emits `/error "send buffer exceeded max size"`,
including `ECONNREFUSED` when sclang simply is not running — which is the common case — and it is
sent on the socket that just failed. The scsynth path (`:445-467`) already handles this properly,
including the ICMP alternating-failure subtlety, and is the model to copy.

## 8. Minor

- `sendRawBufferFromListenerTo` / `sendRawBufferTo` / `sendBundleTo` use `inet_pton`, so
  `scsynth_ip` must be a dotted quad, while `openSendSocket` uses `getaddrinfo` and accepts
  hostnames for `send_ip`. Inconsistent.
- `sendBundleTo` (`:290`) and `sendRawBufferTo` (`:470`) `socket()` + `close()` per message. Fine on
  today's fallback-only paths; worth knowing before reusing them anywhere hot.
- `m_mutex` in `cvglUDPServer` is declared and never used. Sends are safe unlocked — a UDP datagram
  write is atomic — but the dead member implies a guarantee that is not there. Remove it or use it.
- Leftover `[DEBUG] Routing to sclang:` / `[DEBUG] sent bundle?` `cout`s at
  `cvgl_lua_MainProcess.cpp:732` and `:742`, on the send path.
- `~cvgl_lua_MainProcess` does not call `cvglUDPServer::close()`; the base destructor joins the
  listener thread *after* the derived object is destroyed, and `receivedBundle` touches
  `m_show_runner`, `m_gui`, `m_sc_manager`. Safe today only because `main` always calls `app.stop()`
  (`cvgl_lua_main.cpp:49`) and the one early `return -1` happens before `cvglUDPServer::start()`. A
  `close()` at the top of the derived destructor makes that structural rather than incidental.

## 9. OSC `/cue` has no range check

Logged 2026-11-16 from the OSC audit for `docs/app-status-protocol.md`; not scheduled.
`CueRunner::oscToLua` (`src/lua/CueRunner.cpp:417-424`) calls `getInt()` on `/cue`'s first
argument and `enterCue`s anything that differs from the current cue. A float is truncated; a
string or missing argument reads as 0 (`OSCAtomVector::get` returns `T{}`). For 0 or a number
with no cue, `loadCue` has already called the old cue's `close()` and dropped its three function
refs (`:572-590`) before `CueManager:load_cue` returns nil, so `m_currentCueNumber` points at
nothing and no `update()` runs until a valid `/cue` arrives. Keyboard (`:203`) and MIDI (`:398`)
reject `< 1`; OSC does not, and none of the three checks the upper bound. Fix: on the OSC path,
ignore a non-int argument and a number outside the loaded cue list, with one warning line.
Matters once more than one app can send `/cue` (the `/anim` listeners).

## Not a defect: startup `/getBuffers` count

Recorded here because it is what prompted the review. The app itself asks once, from
`SuperColliderManager::init()` (`src/sc/SuperColliderManager.cpp:42`).

The second request per launch comes from cue code — `outputBundle:add("/sclang/getBuffers", 1)` in
`cue.init` at `proj/sc-dev/sc-1.lua:17` and `sc-3.lua:14`, so one more per cue *load*, hot-reloads
included. **That is a leftover from testing, not part of the design**, and is a candidate for
deletion rather than something to document as behavior. The requests are idempotent either way;
sclang just re-sends the sample map and one `/envBufMap` per buffer.

A third source, `requestBufferMapIfUnmapped()` (`:384`), retries every 2s but only while
`envBufIdMap` is empty, and goes quiet permanently once the first `/envBufMap` lands. **A steady 2s
cadence of `/getBuffers` arriving in sclang is the real warning sign** — it means replies are not
coming back (wrong `send_port` vs `NetAddr.langPort`, most likely).

One rough edge: `init()` sends without arming `m_lastBufferMapRequestNs` (it stays 0), so the
Janitor's first tick ~100ms later sees "never asked" and can fire a duplicate before the reply is
processed — a cold start can legitimately show three. Stamping the timestamp in `init()` removes it.
