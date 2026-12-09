# Runtime synth chaining — plan brief

> **Note 2026-12-01:** the chain bus pool described here (fixed `width` x `count` slots) was replaced by
> exact-width claims from one pool of channels; see `docs/chain-bus-pool-plan.md`.

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

> **Status: LANDED, 2026-08-15.** Everything in sections 1–5 is built and
> tested (`tests/sc/test_chain.scd`, `servers/tests/test_main.cpp`'s
> `test_supercollider_chain_buses`, the chain section of
> `servers/tests/lua/test_sc_lib.lua`). See **As built** at the end for the
> four places the implementation departs from what is written below, and why.

Lets Lua assemble a chain of synths at spawn time (source -> distortion ->
filter, etc.) as a single logical unit: private buses between stages, one
group owning the whole chain, and the chain's own lifetime decided by
whichever stage's phrase naturally ends it. Builds on
`docs/phrase-param-design.md` (`~phraseLib.phrase`, `Param`, `sc_lib.phrase`)
and the current `~synthOutputWrapper`/`~synthInputWrapper` contract in
`ServerFramework.scd` (offer keys are `\aux`, `\render`, `\placed`).

## Design summary (context for why each piece exists)

- **Chain-link buses are private and ephemeral** — unlike `~sends`
  destinations (boot-declared, named, permanent), a chain-link bus belongs to
  one running chain instance and must not collide with a concurrent chain's
  buses or with any `~sends` destination.
- **No server-side allocation needed.** A bus is an integer, not an object —
  unlike a pooled envelope buffer (`/b_alloc`, async), a chain bus pool can be
  a pure arithmetic mapping (`bus = base + slot * width`) computed once at
  boot, with ownership tracked client-side exactly like the existing
  envelope-buffer pool tracks `(node, argName) -> slot`.
- **One factory, not a special-case SynthDef category.** Every def keeps
  using `~synthOutputWrapper`/`~synthInputWrapper`; chain linking is one more
  offer key (`\link`) and one more `from:` shape (a raw bus, not just a
  `~sends` name), not a parallel system.
- **One group per chain, not N tracked node IDs.** Every stage in a chain
  spawns into one freshly-allocated group; freeing the group frees every
  stage, and releasing that node's owned chain-bus slots happens automatically
  through the existing generic `onNodeEnd` cleanup — no group-aware
  bookkeeping needed anywhere.
- **The chain's lifetime is decided by the audio graph, not by Lua polling.**
  `doneAction: 7` ("free this synth and every other node in its enclosing
  group") lets one stage's natural phrase-end take the whole chain with it.
  *(That reading of 7 is wrong — see **As built**; it is 14.)*
  Because `onNodeEnd` in `SuperColliderManager.cpp` already handles cleanup
  for **any** node ID regardless of what caused the `/n_end` — see
  `onNodeEnd` calling `releasePoolSlotsLocked(id)` unconditionally, then the
  persistent-node reverse lookup, then buffer release — a group-cascade free
  needs zero new C++ cleanup logic. Confirm during implementation that
  scsynth sends one `/n_end` per child node when a group is freed (expected,
  but verify empirically before relying on it — a quick scratch test
  spawning 2-3 synths in a group, freeing the group, and counting `/n_end`
  arrivals).

## 1. SC side — `ServerFramework.scd`

### 1a. New `\link` offer on `routeRenders`

Sibling to the existing `\aux`/`\render`/`\placed` keys, for a direct
single-bus write with no gain-slot indexing (a chain link is plumbing, not a
mixed/placed render):

- Extend the offer-key validation list: `[\aux, \render, \placed, \link]`.
- Body: `if (offers[\link].notNil) { Out.ar(offers[\link][\to], offers[\link][\sig]); fed.add("link->" ++ offers[\link][\to].asString) }`.
  No `gainFor`, no `adaptWidth` call required (a chain link is always
  1-to-1 by construction — the pool's fixed `width`), but DO still run
  `adaptWidth` if practical, for the same reason every other write does: a
  channel-count mismatch should throw at compile time, not sound wrong later.

### 1b. `routeInput` accepts a raw bus, not just a `~sends` name

`from:` currently only resolves Symbols against `~sends`. Add a branch: a
non-Symbol entry (Integer, or an already-built control) is treated as a
private bus with **no derivable width** — so `offers[\chans]` becomes
*required* in that case (there's no `~sends` entry to read `chans` from).
Construct a synthetic `dest` Event (`( name: nm, bus: nm, chans:
offers[\chans], auxBus: false )`) and let `readWidth`/`In.ar` proceed
unchanged from there.

### 1c. `phrase()`'s `doneAction` becomes configurable

In `PhraseLib.scd`, `~phraseLib.phrase`'s `driverGate` is currently:
```
driverGate = EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate, doneAction: 2)
```
Change to `doneAction: cfg[\doneAction] ? 2` — default unchanged, so every
existing def is unaffected. A chain's terminal stage sets `doneAction: 7` to
end the whole chain when its own phrase completes. *(14, not 7 — see **As
built**.)*

### 1d. Reserve the chain-bus pool range, export it

In the boot script, after `~serverFramework.packSends(~sends)` runs (so the
pool sits above everything `~sends` claimed):

```
~chainBusPool = (
    base:  <last ~sends bus> + <last ~sends chans>,
    width: 2,     // fixed per pool; add a second pool if mono is ever needed
    count: 64     // generous, not precisely sized -- same reasoning as ~envBufs' 512
);
```

Send it to C++ once at boot, alongside the existing `/sc/groups` message
(same `server.sendBundle`/`NetAddr` pattern already used for that):
```
target.sendMsg("/sc/chainBusPool", ~chainBusPool[\base], ~chainBusPool[\width], ~chainBusPool[\count]);
```

## 2. C++ side — `SuperColliderManager.hpp` / `.cpp`

Mirrors the existing envelope-buffer pool (`m_poolSlotOwner`,
`m_poolSlotByNodeArg`, `m_poolArgsByNode`, `poolBufferFor`,
`releasePoolSlotsLocked`) — same shape, no `/b_alloc` round-trip needed since
a chain bus number is pure arithmetic once base/width are known.

### 2a. New members (`.hpp`, alongside the envelope-pool members ~line 90-100)

```cpp
int m_chainBusBase = -1;
int m_chainBusWidth = 0;
int m_chainBusCount = 0;

std::vector<int> m_chainBusSlotOwner;               // slot -> owning node ID, or -1
std::map<std::pair<int, std::string>, int> m_chainBusSlotByNodeArg;
std::unordered_map<int, std::vector<std::string>> m_chainBusArgsByNode;
```

### 2b. New methods

```cpp
/**
 * Configure the chain-bus pool from the SC boot script's /sc/chainBusPool
 * message. Pure arithmetic mapping (bus = base + slot * width); unlike
 * poolBufferFor there is no async allocation to wait for.
 */
void configureChainBusPool(int base, int width, int count);

/**
 * Get the chain bus this (node, argName) pair uses, claiming a slot on first
 * request -- same contract as poolBufferFor: returns {busNumber, isNew}, or
 * {-1, false} if the pool is exhausted or unconfigured.
 */
std::pair<int, bool> poolChainBusFor(int nodeID, const std::string &argName);
```

`releaseChainBusesLocked(id)` — private, same pattern as
`releasePoolSlotsLocked`, called from inside it.

### 2c. Hook into `onNodeEnd`

In `.cpp`, `onNodeEnd` (~line 279), add the chain-bus release call
immediately next to the existing pool-slot release, same unconditional
placement (runs for every node ID, in or out of the `m_minId..m_maxId`
range, same reasoning as the comment already there for
`releasePoolSlotsLocked`):

```cpp
void SuperColliderManager::onNodeEnd(int id)
{
  std::lock_guard<std::mutex> lock(managerMutex);
  releasePoolSlotsLocked(id);
  releaseChainBusesLocked(id);   // <-- new
  ...
```

### 2d. Boot-message handling — `processInputBundle`

Same idiom as the existing `/sc/groups` handling (~line 607-619): parse
`/sc/chainBusPool`'s three integer args, call `configureChainBusPool(...)`.
Add `"/sc/chainBusPool"` to whichever internal-message address list
`stripSCInternalMessages` uses (see the list at ~line 334 that already
includes `/sc/reset`, `/envBufMap`, etc.) so it doesn't leak into the cue
system's per-frame Lua tick.

## 3. Binding glue (locate before implementing)

Wherever `sc:poolBufferFor`, `sc:nextID`, `sc:groupID` etc. are currently
exposed to Lua (not in `SuperColliderManager.hpp`/`.cpp` — a separate
binding layer, sol2/LuaBridge-style) needs one more exposed method:
`sc:poolChainBusFor(nodeID, argName)`, mirroring the existing
`sc:poolBufferFor` binding exactly. Find that file before starting the Lua
work below; nothing in `sc.lua` can call the new C++ method until it exists.

## 4. Lua side — `sc.lua`

### 4a. `M.spawnGroup(output, params)`

New, small. Allocates a node ID the same way `spawn` does (`sc:nextID`,
though a group likely wants no Janitor `registerNode` call at all — a
group's lifetime is fully decided by its children/an explicit free, not an
independent expected duration; confirm this assumption doesn't break
`runJanitor`'s reclamation logic before skipping registration). Sends a raw
`/g_new`:

```lua
function M.spawnGroup(output, params)
    local group_id = sc:nextID("group", 0)
    local add_action, target_id = resolve_order("spawnGroup", params)
    if not target_id then return nil end
    output:add(prefix("/g_new"), group_id, add_action, target_id)
    return group_id
end
```

### 4b. `M.chain(output, cfg)` convenience

Composes `spawnGroup` + N `poolChainBusFor` claims + N `spawn` calls with
`group = groupID` and the resolved bus numbers wired as `chainBusOut`/`in`
across stages. Exact shape (stage list, how a stage declares which arg is
its output-select vs input-select) needs a short design pass against how
`synths/*.scd` link-capable defs actually name their controls (`chainBusOut`
on the output side per the earlier `\link` discussion; raw `in`/`in2` on the
input side per `routeInput`'s existing numbering) — write this after 1a/1b
land and a real link-capable SynthDef exists to test against, rather than
guessing the shape blind.

## 5. Migration / testing checklist

1. Implement 1a-1c in `ServerFramework.scd`/`PhraseLib.scd`. Add/extend
   the SuperCollider repo's `test/test_renders.scd` (already exercises `routeRenders` directly
   per its existing pattern) with cases for `\link` and raw-bus `from:`.
2. Empirically verify group-free `/n_end` cascade behavior (see design
   summary above) with a throwaway scratch test before relying on it in 4b.
3. Implement 2a-2d in `SuperColliderManager.hpp`/`.cpp`. Add a unit test
   mirroring however `poolBufferFor`/`releasePoolSlotsLocked` are currently
   tested (if at all) — claim a chain bus for a node, end the node, assert
   the slot is free again.
4. Locate and extend the Lua binding layer (3).
5. Implement 4a/4b in `sc.lua`.
6. Write one real link-capable SynthDef (e.g. a minimal `distortStage`) in
   `synths/`, using `\link`/raw `from:`, to validate the whole path
   end-to-end before generalizing to more chain-capable defs.
7. Update `docs/phrase-param-design.md` or this file with the final
   `M.chain(cfg)` shape once 4b's design pass (see 4b note) is resolved.

## As built

Four departures from the brief above, all in the same direction: the brief was
written before the SynthDef-side contract had been settled, and 4b explicitly
deferred it.

**`doneAction: 7` is wrong; it is 14.** The brief describes 7 as "free this
synth and every other node in its enclosing group". Per `Done.schelp`, 7 is
`freeSelfToHead` — this synth and all *preceding* nodes in the group — so a
terminal stage using it would free the earlier stages and leave the group
itself behind, leaking a group and a bus slot per chain. 13 (`freeAllInGroup`)
has the same problem from the other side. **14 (`freeGroup`)** is "free the
enclosing group and all nodes within it", which is the behaviour the design
wants and does not depend on where in the group the ending stage sits.
`tests/sc/test_chain.scd` §4 measures both the explicit-free and the
doneAction-14 cascade, including that scsynth reports `/n_end` for the group
node itself — the check item 2 of the checklist asked for.

**The link's default bus is -1, not 0, and both ends clamp-and-mute.** The
brief did not say what an unset `linkOut`/`in` should be. Zero is the obvious
answer and it is the wrong one: bus 0 is hardware output 0, so a stage
auditioned on its own would arrive at a speaker unplaced and ungained, or read
the main outs back into itself. `~serverFramework.linkWrite`/`linkRead` write
`Out.ar(bus.max(0), sig * (bus >= 0))` and the mirror for reading, which cannot
be a build-time branch because the bus is a control. Considered and rejected:
reserving a never-written "null" slot inside the pool, which would have needed a
fourth key on `~chainBusPool` — a config-shape change, and one that still costs
a bus.

**`\link`'s `to:` is optional, defaulting to a generated `\linkOut` control.**
The brief's `Out.ar(offers[\link][\to], ...)` required every def to name its own
output control, which would have made the writer side asymmetric with the reader
side (where `routeInput` generates `in`/`in2`/...) and would have forced
`M.chain` to know each def's control name. Generating it means `chain` needs no
per-def knowledge at all: the convention is `linkOut` out, `in` in. An explicit
`to:` still works, as the escape hatch for a def that wants several outputs.
Built with `??` rather than `?` — `?` evaluates both sides, which would have
registered a phantom `linkOut` control on every def that named its own bus.

**`~chainBusPool` is derived by a framework helper, not by arithmetic in the
boot script.** `~serverFramework.packChainBusPool(sends, width, count, server)`
takes the send map as an argument (so it reads no globals and
`tools/audit_globals.py` stays quiet), derives `base` as the top of `~sends`,
and throws if the pool would run past `numAudioBusChannels` — where a bus simply
does not exist, unlike an output channel past the device, which scsynth allocates
happily. The Event it returns has exactly the three keys the brief specified.

**`M.chain` is a DAG, not a line — `stages[i].from`.** The brief's 4b deferred
the shape, and a flat list turned out to under-serve the mechanism: nothing at
the server or wrapper level stops several effects reading one chain bus, because
`In.ar` does not consume a bus. Only the API said no. `from` names the earlier
stage a stage reads (by `name` or index), absent means the previous one, `false`
means none. Buses are therefore allocated **per writer that someone reads**, not
per adjacent pair, so a source feeding three effects costs one slot and a leaf
gets no `linkOut` at all. Restricting `from` to earlier stages makes list order a
topological order for free: a cycle cannot be written down, and spawning to the
tail always lands a reader after what it reads. `stage_ids` is now returned
indexed by position *and* by name.

**`doneAction` belongs on a control, not baked into the def.** Discovered while
writing the example cue: `distortStage` originally hardcoded 14, which makes
*every* instance end its chain — so a three-stage series would live only as long
as its shortest phrase, and a fan-out would be killed by whichever leaf finished
first. It is `\doneAction.kr(2)` instead, and the cue sets
`sc_lib.done.freeGroup` on the one stage whose ending should end the chain —
`sc_lib.done` being a by-name mirror of SuperCollider's `Done` class that throws
on an unknown key, since a nil would drop the argument and leave the chain
running rather than fail. `EnvGen` reads the input when the envelope
completes, so a control reaches it exactly as a literal does; asserted in
`test_chain.scd` §5, which also documents why that assertion has to pass the cfg
as a *function* — an Event written as an argument is built before the callee
runs, so `\doneAction.kr` would evaluate outside the SynthDef and die with
"Message 'addKr' not understood".

Two smaller notes. `spawnGroup` does **not** Janitor-register its group, per the
brief's own suspicion: a group has no expected duration of its own, and
registering it with any would hand its ID and its chain buses back while the
chain was still playing. So a chain nothing frees leaks until the app quits,
exactly as a `spawn_persistent` voice does. And `M.chain` claims every link bus
*before* writing `/g_new`, so a chain that cannot be built costs nothing at all
rather than leaving a group in the bundle to be freed again.
