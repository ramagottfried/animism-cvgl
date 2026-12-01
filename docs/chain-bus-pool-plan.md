# Chain bus pool plan: width-aware, sized by the server

Status: **built 2026-12-01; unit suites green; booted on tzara (sclang and the app agree: 4028 ch at 68..4095).** Sections 3-10 were agreed in discussion. Two items
that came up while writing it were settled in chat afterwards (2026-12-01): `sendsTop` has no floor
at `firstPrivateBus`, and the boot throws on an empty pool. Spans both
repos: `animism-cvgl` (C++ allocator, FFI, `lua-lib/lib/sc/chain.lua`) and `~/Documents/SuperCollider`
(`lib/` boot and routing). Both halves land together, because the `/sc/chainBusPool` message
changes shape.

## 1. Why

`sc_lib.chain` ran out of chain buses with one simple instrument: tzara's `keyboard-dev.lua`
builds one 14-stage `sc_lib.patch()` voice per piano note. Each voice claims 12 buses, each one
channel wide, but the pool hands out fixed 16-channel slots. So each voice reserves 192 channels and
uses 12. The default pool (16 x 128) holds about 10 voices. Tzara works around it with
`chainPoolCount: 512` and `numAudioBusChannels: 16384` (about 40 voices).

Nodes are not the limit. A voice is 15 node IDs (14 stages + its group). The app's ID range is
4000-10000 (`include/SuperColliderManager.hpp:38`), about 400 voices, and `maxNodes` is 16384.

After this change, each bus is claimed at exactly its width. The pool is every audio bus left above
`~sends` and `~nodes`. At the default `numAudioBusChannels: 4096` that is about 3900 channels, or
about 320 of those piano voices. There is no fixed slot width, so no HOA order is capped.

## 2. What changes, in one paragraph

The pool stops being `count` slots of `width` channels and becomes `(base, channels)`. The app
allocates a contiguous run of exactly the width each bus needs (first fit over a per-channel
occupancy array) and frees it when the chain's group ends, as now. `chain.lua` computes every
bus's width from the send map, and refuses a chain when a width is unknown. The `~nodes` private
buses move from above the pool to just above `~sends`, so the pool can run to the last bus.
`chainPoolWidth`/`chainPoolCount` are removed. `~writeControls` also writes the send map, so a
body's changed width reaches Lua when the body is saved, not at the next boot.

## 3. Bus layout at boot (SC repo)

Bus numbers are addresses; their order only decides how they are handed out.

```
before:  hardware + ~sends | chain pool (width x count) | ~nodes link buses | unused
after:   hardware + ~sends | ~nodes link buses | chain pool (everything up to numAudioBusChannels)
```

`startNodes` runs once per boot (its only caller is `FrameworkBoot.scd:179`), so the end of the
`~nodes` buses is fixed for the boot.

`lib/FrameworkRouting.scd`:
- New `sendsTop: { |self, sends, server| }`: the first bus above every `~sends` entry (`bus + chans`,
  the expression now inline in `packChainBusPool`, including its "run packSends first" throw).
  No floor at `firstPrivateBus`: `validateSends` runs first and already throws on an empty `~sends`
  and on any destination in the hardware range, so the boot never reaches the case.
- `packChainBusPool: { |self, base, numAudioBusChannels| }` returns `( base:, channels: )`, where
  `channels = numAudioBusChannels - base`. It throws when `channels < 1`, naming
  `serverOptions.numAudioBusChannels`. It prints `---- chain buses: <channels> ch at <base>..<last>`.
  It takes the number rather than the server so tests need no server. Rewrite the comment block
  above it: the `width`/`count` text and the stale `adaptWidth` sentence go.

`lib/FrameworkBoot.scd`, boot sequence:
- Delete the `packChainBusPool` call at line 140.
- Line 163-164: `self.buildLinkCopies(server, self.linkCopyWidthsFor(~nodes))` (section 8).
- Line 172: delete `~writeSendMap.();`, because `~writeControls` now writes it (section 9).
- Line 179-180: `startNodes(..., busBase: self.sendsTop(~sends, server))`.
- Directly after `startNodes`: `~chainBusPool = self.packChainBusPool(self.nodeBusTop,
  server.options.numAudioBusChannels);`.
- Line 189: `["/sc/chainBusPool", ~chainBusPool[\base], ~chainBusPool[\channels]]`.

`lib/FrameworkNodes.scd` `startNodes`: record `self.nodeBusTop = buses[\nextBus]` (the first bus
`planBuses` left free; it equals `busBase` when no link needs a bus). Its one reader is the boot line
above.

`lib/ServerFramework.scd:552-556` (the re-send in answer to `/getBuffers`): send the same two
numbers.

## 4. Boot config (SC repo)

- `lib/FrameworkBootDefaults.scd`: delete `chainPoolWidth`, `chainPoolCount` and their comments. Line
  30's comment becomes "~sends + ~nodes' private buses; the chain bus pool is all the rest".
- `resolveBootConfig` (`FrameworkBoot.scd:16`) checks removed keys before unknown ones. Given
  `chainPoolWidth` or `chainPoolCount`, it throws: "the chain bus pool has no width or count any more: it is
  every bus above ~sends and ~nodes, up to serverOptions.numAudioBusChannels. Remove the key; raise
  numAudioBusChannels if chains run out."
- `start_sc_server_example.scd:409-410`: delete both keys. Keep `numAudioBusChannels: 1024`, and change
  its comment to say the chain pool is what is left.
- Tzara's `start_sc_server.scd:113` (`chainPoolCount: 512`) has to go, and the comment on 114 is
  wrong after this. That file is outside the paths this session can write, so it is the user's edit.
  Its boot throws with the message above until then.

## 5. The message

`/sc/chainBusPool base channels`: two integers, which used to be three. It is sent at boot with
`/sc/reset`, and again in answer to `/getBuffers`. An old boot script talking to a new app (or the
reverse) fails loudly on the argument count, as section 6 says.

## 6. The allocator (C++)

`include/SuperColliderManager.hpp` / `src/sc/SuperColliderManager.cpp`. Same lock (`managerMutex`)
and same ownership model (a claim belongs to the chain's GROUP, released on its `/n_end`).

Members replacing `m_chainBusWidth`, `m_chainBusCount`, `m_chainBusSlotOwner`, `m_chainBusSlotByNodeArg`:
```cpp
int m_chainBusBase = -1;
int m_chainBusChannels = 0;                    // 0 = not configured
std::vector<uint8_t> m_chainBusUsed;           // per channel: 1 claimed, 0 free
struct ChainBusClaim { int start; int width; }; // start is relative to base
std::map<std::pair<int, std::string>, ChainBusClaim> m_chainBusClaims;
// m_chainBusArgsByNode stays: node -> keys, for release.
```
Occupancy is a flag, not an owner ID: nothing read the owner in the old slot vector either.

- `configureChainBusPool(int base, int channels)`: `base < 0` or `channels < 1` is a red error and
  leaves the pool unconfigured. The same numbers with the array already sized return early and keep the
  claims (the `/getBuffers` re-send). Otherwise it sets the geometry, `assign(channels, 0)`, and clears the
  claims and `m_chainBusArgsByNode`.
- `std::pair<int, bool> poolChainBusFor(int nodeID, const std::string &key, int width)`:
  - `width < 1`: red error, `{-1, false}`.
  - Existing claim with the same width: `{base + start, false}`. With a different width: red error naming
    both, `{-1, false}`. Only a `chain.lua` bug can reach this.
  - Unconfigured: the existing warn-once, `{-1, false}`.
  - Otherwise first fit: scan `m_chainBusUsed` for the first run of `width` free channels, mark it,
    record the claim and the key under the node, and return `{base + start, true}`.
  - No run found: red line naming the key, node and width, free channels of total, and the
    largest free run, and saying "raise serverOptions.numAudioBusChannels in the boot script, or free
    chains". `{-1, false}`. That replaces "Raise the count in packChainBusPool".
- `releaseChainBusesLocked(id)`: for each key the node holds, zero `[start, start + width)` and
  erase the claim.
- Voice-group reset (`:1216-1222`): clear claims and `m_chainBusArgsByNode`, zero `m_chainBusUsed`,
  keep the geometry (the comment there already says why).
- `struct ChainBusPoolState { int channels; int inUse; int largestFree; }; ChainBusPoolState
  chainBusPool() const`: `inUse` and `largestFree` are computed by a scan when called. `channels == 0`
  means unconfigured. That is unambiguous because the boot refuses an empty pool (section 3).
- Delete `chainBusWidth()` and `chainBusesInUse()`.
- `onChainBusPool` (`:840`): expects exactly 2 integers. The error text says "(base, channels)".
- Rewrite the member comment block (`hpp:136-148`): `bus = base + slot * width` is gone.

A scan of at most `numAudioBusChannels` bytes per claim costs microseconds. A free list that
merges adjacent runs is the upgrade if that ever shows in a profile (section 12).

## 7. FFI and annotations

`src/lua/ffi/SuperColliderManager_FFI.cpp`:
- `sc:poolChainBusFor(group_id, key, width)` with `luaL_checkinteger` for `width`. Still returns
  `bus, is_new`.
- `sc:chainBusPool()` returns `channels, in_use, largest_free`. Its readers are `chain.lua`'s exhaustion
  warning and the tests.
- Remove `chainBusWidth` and `chainBusesInUse` from the method table.

`lua-lib/cvgl_annotations.lua:191-200`: same three changes. `.luarc.json` needs nothing: these are
methods on the existing `sc` global.

## 8. `lua-lib/lib/sc/chain.lua`

**Every bus is claimed at its exact width.** In `chain()`, after the fade block (`:1424-1482`) and
before the `claim` loop (`:1533`), compute `width[key]` for every key in `plan.keys` and every fade
key. Each is the MAX over every use recorded against it:

| use | contributes |
|---|---|
| `plan.out[i] == key` | out width of stage i (`out_widths[def]`) |
| `plan.out_named[i][ctl] == key` | 1 |
| `plan.ins[i]` entry `{arg, key, off}` | `off + ` stage i's in width at `arg` (`in` = 1st, `in<k>` = k-th of `in_widths[def]`) |
| `plan.maps[i]` entry `{ctl, key, off}` | `off + 1` |
| copy `c.src == key` | `(c.src_off or 0) + c.width` |
| copy `c.dst == key` | `c.width` |
| fade dest `d.key == key` | `d.w` |

Any contribution that is nil (a def the send map does not list) **refuses the chain** before
anything is claimed. The message names the stage, its def, and "not a ~synthDefs-built def, or the send
map predates it (reboot, or save its body)". With no send map at all, the message says to boot the
SC server. There is no fallback width. `in_widths_of` is local to `resolve_stage_links`, so hoist it
or pass the widths out on `plan`.

`claim(key)` calls `sc:poolChainBusFor(group_id, key, width[key])`.

The four places that fall back to the pool width:
- `pool_width()` (`:23-26`): delete.
- `warn_no_chain_pool` (`:36`): takes `(key, width)` and reads `sc:chainBusPool()`. `channels == 0`
  keeps the "not told" message. Otherwise it says "needs <width> ch for '<key>': <free> of <channels> free,
  largest run <largest>" plus the `numAudioBusChannels` hint. Same once-per-module-load rate.
- Reader wider than writer (`:872-900`): the condition becomes `not p.cable` (allowed: the key is
  sized to the reader, and the channels nobody writes read as silence). A `k->` cable stays refused.
  The comment loses "pool slot".
- `send_width` (`:980`) and `copy.width` (`:1073`): drop the `pool_width()` fallback. The existing
  refusals stay, and their text loses "and no chain bus pool width".
- Fade wider than the pool (`:1461-1467`): delete.
- Doc comments that describe slots: `:3`, `:236-300` (the reader-wider sentence), `:1128-1135`,
  `:1240-1266`. Grep the file for `slot width` and `pool slot` when done.

## 9. `linkCopy`/`linkFade` widths and the send map

`linkCopyWidthsFor(nodes)` (`FrameworkNodes.scd:961`) loses `poolWidth`. Its widths become
`{1} ∪ outWidths.values ∪` the `~nodes` link widths it already collects. A copy or fade is always
one writer's width, or 1 for a cable, so that covers every chain. For tzara that is {1, 2, 4, 6}
instead of 1..16.

`buildLinkCopies(server, widths, sync = true)`: `~rebuildSynths` (`FrameworkRepl.scd:181`), after
`loadOrBuildSynths`, builds the out widths not yet in `linkCopyWidths` with `sync: false`.
`~rebuildSynths` is called from the IDE outside a Routine, and the rebuilt defs themselves are not
synced either.

`~writeControls` (`FrameworkRepl.scd:351`) calls `~writeSendMap.()` **first**, before
`synth_controls.lua`. Writing that file already reloads the cue, and the map has to be current by
then. Every rebuild path calls `~writeControls`: boot, BodyWatcher (`BodyWatcher.scd:163`), and the
documented manual `~rebuildSynths.(); ~writeControls.();`. Lua picks the map up because a written `.lua`
in the project reloads the cue, which clears `lib.sc.*` (`lua-lib/lib/sc.lua:19`), and `sends.lua`
re-requires the map.

**Accepted gap:** between a rebuilt def reaching the server and the cue reload, a chain spawned
from a def whose width changed gets the old width for its whole life. Estimated tens of milliseconds:
the file writes, plus FSEvents at zero latency (`extern/efsw/src/efsw/WatcherFSEvents.cpp:50`), plus
nothing further, since `driveCueTick` checks the reload flag before every tick, MIDI included
(`CueRunner.cpp:787`). This window only exists while editing. Not measured yet (section 13).

## 10. Tests

- `servers/tests/test_main.cpp` `test_supercollider_chain_buses` (`:785`), rewritten. Cases:
  - Unconfigured: `-1`, and `channels == 0`.
  - `configure(100, 32)`; claim `(7001,"a",1)` → 100 new, again → 100 not new; `(7001,"b",16)` → 101;
    `(7002,"c",4)` → 117.
  - The same key with another width → -1. Width 0 → -1.
  - Release 7001 → claim `(7003,"d",17)` → 100 (the freed run is reused whole).
  - Fragmentation: a width above `largestFree` but below free → -1, and `chainBusPool()` reports both
    numbers.
  - A same-numbers reconfigure keeps claims, different numbers drop them, and the voice-group reset
    drops claims and keeps the geometry.
  - A 3-integer `/sc/chainBusPool` is rejected.
- `servers/tests/lua/test_sc_lib.lua`:
  - `FakePool` (`:71-80`) becomes width-aware first fit, with `chainBusPool()` replacing
    `chainBusWidth`. Fix up the existing bus-number assertions (`:961-1100`), since buses are packed now.
  - New assertions:
    - 12 one-wide links claim 12 channels in total.
    - A reader wider than its writer sizes the key to the reader.
    - A cable read in place at `+k` gets a key at least `k+1` wide.
    - A named bus takes the max of its writers and readers.
    - A def missing from `out_widths` refuses with no claims left, and so does a missing send map.
    - Exhaustion releases what was claimed and warns.
- `tests/sc/test_chain.scd:265-277`: `packChainBusPool(base, n)` and `sendsTop`, without a server.
  Includes the throw for an empty pool.
- Run: `cvgl_tests`, `luajit servers/tests/lua/test_sc_lib.lua`, `tests/sc/run.sh` (at least
  `test_chain`). Then boot sc-dev and tzara and check the printed pool line.

## 11. Docs

- `CLAUDE.md:636` (reader wider: "inside the writer's own pool slot" → its bus is sized to the
  reader) and `:667-668` (`packChainBusPool(sends, width, count, server)` → the pool is everything above
  `~sends` and `~nodes`, sent as `(base, channels)`).
- `ARCHITECTURE.md:111` (`base + slot * width`), `:118` (`chainBusWidth`, `chainBusesInUse`), `:934`.
- `docs/synth-chaining-plan.md`: a status note pointing here. Do not rewrite its body (it is the
  record of what was agreed then).
- `CHANGELOG.md`: the breaking config keys, the message, the FFI, the refusal of an unknown width, and
  the send map now written on rebuild.
- SC repo: the comments in `FrameworkBootDefaults.scd`, `FrameworkRouting.scd` and `FrameworkNodes.scd`
  that name width or count. Its older plan docs and briefs that mention the pool are history, so leave
  them.

## 12. Decided against

- **Fixed slots, any size.** Every slot is as wide as the widest bus, and each one-channel bus is a
  slot. That waste is the problem, and choosing a width means picking an HOA order cap.
- **Packing several buses into a slot in Lua.** Judged hacky in discussion: Lua would be doing
  allocation that belongs to the allocator.
- **One contiguous block per chain, laid out by Lua.** The same thing as packing. Per-key claims keep
  the C++ API shape (plus a width) and the release path unchanged.
- **Buddy allocation.** It rounds up to powers of two, which wastes about half of HOA widths 25/36/49.
- **A free list that merges runs.** Correct but more code than a byte scan needs at these sizes.
  Revisit only if a profile shows the scan.
- **`~nodes` buses counted down from the top, pool in between.** It works just as well. Packing
  all three blocks upwards in order is simpler, and nothing is counted from the top.
- **A `firstPrivateBus` floor in `sendsTop`.** It would guard a state the boot already refuses twice
  (`validateSends`: empty `~sends`, a destination in the hardware range).
- **Booting with an empty pool** (warn, send `channels 0`). It needs a third C++ state, "configured but
  empty", beside "not told", plus its own warning text. Throwing keeps `channels == 0` meaning only
  "not told".
- **A fallback width for a def the send map does not list.** A guessed width that is too narrow is
  cross-talk into another voice. Refusing names the actual problem.
- **Closing the edit gap with a widest-of-old-and-new map written before the defs.** It is more code
  for a window of milliseconds that only exists while editing.
- **Compiling a patch into one SynthDef** (one node per voice, no chain buses). Deferred, not
  rejected. It is a CPU optimisation for a fixed, many-voice patch, to take up once CPU is measured to
  be the limit. Its blocker is that the cores read parameters as `NamedControl`s, which collide when
  one core appears twice in a def. It complements this pool rather than replacing it.

## 13. Follow-ups

- Measure the edit gap: timestamp BodyWatcher's `bodyWatcher: rebuilding` line and the app's
  `Watcher detected modification` line for one save.
- Then remove tzara's `numAudioBusChannels: 16384` if 4096 serves.

## 14. Design checklist (CLAUDE.md audit, run on this spec)

1. **Fields and readers.**
   - `base` and `channels`: read by C++.
   - `width[key]`: read by `claim`.
   - `channels`, `in_use` and `largest_free`: read by the warning and the tests.
   - `nodeBusTop`: read by the boot line in section 3.
   - `ChainBusClaim.width`: read by release and by the same-key check.
2. **Fresh reader.** The pool geometry is current whenever it is read. The send map is a snapshot
   of compiled defs, and section 9 makes every rebuild rewrite it.
3. **Triggers.** The send map is written when defs compile (boot and `~rebuildSynths` through
   `~writeControls`). The pool is packed after the last bus below it is known (after `startNodes`).
4. **Gathered = used.** Occupancy is a flag. The old owner ID had no reader, so it was dropped.
5. **Lifecycle.**
   - A claim before configure is refused.
   - A reconfigure with new numbers drops claims, and so does `/sc/reset`.
   - A failed chain releases what it claimed (`:1527`).
   - An old boot script talking to a new app (or the reverse) fails loudly on the argument count.
6. **Change detection with one call site.** The configure idempotence check has two senders (boot
   and `/getBuffers`), so it is not dead code.
7. **User input as identifiers.** None. Keys are generated by `chain.lua`.
8. **Comments that claim properties.** The stale `adaptWidth` comment and the "pool slot" comments in
   `chain.lua` are on the edit list (sections 3 and 8).
