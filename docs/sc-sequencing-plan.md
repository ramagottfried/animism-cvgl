# SC Sequencing: Buffer Safety, Library Cleanup, Clock Contention

> **Note:** `Sequencer`, `Cursor` and `Voices` in this plan were replaced by `lib.Sequence` / `lib.Tracker`
> (`docs/sequence-redesign-plan.md`; `Sequencer:toXY` is now `Sequence:toXY`, same arguments and output;
> `from_array` is gone, use `Sequence.times`). Passages below record what was done at the time and are
> not rewritten; `lua-lib/lib/Sequence.lua` is authoritative.

Plan arising from a review of the Lua `Sequencer` / `lib.sc` layer against the server-side
`SeqLib` engine (`~/Documents/SuperCollider/lib/SeqLib.scd`).

## Context: the division of labor

Worth stating explicitly, because most decisions below follow from it.

Sequencing happens in two places, deliberately:

- **Server (`SeqLib`)** owns micro-time. A phrase is shipped as one `s_new` carrying its whole
  trajectory as breakpoint buffers; `Phasor.ar`/`Sweep.ar` drives a normalized 0-1 phase and each
  parameter is read at audio rate via `IndexInBetween.ar(xBuf, phase)` -> `IndexL.ar(yBuf, idx)`.
  `granubuf` runs ten of these off one phase. Nothing the client could schedule comes close --
  grain triggers at `Impulse.ar(1.0/trigRateSig)` where `trigRateSig` is itself a curve.
- **Client (Lua)** owns macro-shape and event dispatch. Because the material is video-synced,
  nothing is known in advance; events go out over OSC as soon as the CV produces them and carry
  whatever jitter that implies. That is accepted, not a defect. The pattern in `proj/sc-dev/sc-3.lua`
  -- a `loop=1` voice held open while `n_set` continuously updates offsets from contour analysis --
  is the intended shape of this.

Two send modes, both supported: a **phrase** (whole trajectory, server runs it) or an **event**
(single `s_new`/`n_set`, fired now).

Consequence: client-side latency scheduling (OSC timetags, lookahead) is **not** wanted. It was
considered and rejected -- see "Rejected" below.

## Order of work

| | item | status |
|---|---|---|
| 0 | **Dedupe the two pooling loops** (item 1, prerequisite) | **DONE** -- `M.resolve_args` is the single choke point. |
| 1 | **`sc_lib.env{}` -- structural x/y pairs, terminated on expansion** (item 1) | **DONE** |
| 2 | **Stable per-arg slots, pool ownership** (item 2) | **DONE** -- `poolBufferFor(node, argName)`. |
| 3 | **Shrink the timer's lock scope** (item 3) | **DONE** |
| 6 | **A voice group of our own** (item 6) | **DONE** -- app no longer clears group 1. |
| 4 | **Retire the demand engine** (item 4) | Not started. Housekeeping. |
| 5 | **`Sequencer` -> `SeqLib` bridge** (item 5) | **`toXY` landed 2026-08-26** — tested, not yet heard through a real cue. Expanded below. |

Items 1 and 2 were one piece of work in two stages -- 2 is unsafe without 1.

### What landed for items 0-2

C++ (`SuperColliderManager`):

- `poolBufferFor(nodeID, argName)` -> `{bufnum, isNew}`. A `(node, arg)` pair keeps the same slot for
  the node's lifetime; `isNew` is true only on the claiming call, so callers know whether the synth
  still needs pointing at the bufnum.
- Slots released in `onNodeEnd` (so both `/n_end` and the Janitor fallback reclaim them) and in
  `clearAllNodes`.
- `configurePool(size)` and `poolSlotsInUse()`; all three bound in the FFI and declared in
  `lua-lib/cvgl_annotations.lua`.
- Exhaustion logs `Buffer Pool 100% Full!` and returns -1 rather than recycling a live slot.

Lua (`lib/sc.lua`):

- `M.env(data, opts)` accepting `{x=,y=}` or a list of `{phase, value}` pairs, with `x`/`y` as
  plain `lib.vector`-metatabled arrays; `:expand(key)`, `:resample(n, ease)`, `:reverse()`.
- `M.resolve_args(output, node_id, args)` -- the single choke point. `spawn`, `spawn_persistent` and
  `set` all route through it; `M.get_pool_buffer` is gone and `M.process_args` is a shim.
- Termination applied in `expand`, not construction, so manipulating `x` cannot invalidate it.
- A repeat update sends only `/b_setn` -- no new slot, and no `/n_set` at all when nothing but
  buffer contents changed.

Cues: 18 envelope pairs across `proj/sc-dev/sc-{1,2,3}.lua` migrated to `<name>Env`. The migration
also dropped `freqSlideBuf` / `ampSlideBuf`, which are not `sineSlider` arguments at all -- each was
consuming a pool slot to set a parameter that does not exist.

Tests: `servers/tests/lua/test_sc_env.lua` (43 assertions, `luajit servers/tests/lua/test_sc_env.lua`)
covers construction, expansion/termination, resample/reverse, and that a second update to the same
node claims no new slot and emits no `/n_set`.

Startup behaviour, measured on a real boot (app first, server started by hand afterwards):

```
[SuperColliderManager] Envelope buffer pool not mapped yet -- buffer args are being dropped ...
[SuperColliderManager] Envelope buffer pool mapping arriving from scsynth.
[SuperColliderManager] Envelope buffer pool ready: 512 slots mapped (6 buffer args were dropped
                       while waiting for the server).
```

512 of 512 -- the ~512-message `/envBufMap` burst arrives complete, so the partial-map path is a
canary rather than a live problem. The 6 dropped args are cue spawns from before the server existed;
that OSC went to a port nobody was listening on, so nothing was lost musically.

The window that would actually matter is scsynth up but the map not yet sent: spawns reach the
server with bufnum 0 (the null buffer) for envelope args. It is milliseconds wide, and the drop
counter is what would reveal it -- a large count, or any count appearing while the server is already
running, means that window is being hit.

Both boot orders self-recover, so no retry logic is needed: booting the server pushes the whole map
(`makeEnvBufPool`), and the app's startup `/getBuffers` makes sclang re-send it
(`ServerFramework.scd:152`).

Pool sizing needs no change yet: the C++ default (512), `makeEnvBufPool`'s default (512) and
`M.configure_pool`'s default (512) already agree, and `numBuffers` is 2048. Raise them together when
polyphony demands it -- see "Pool sizing, once ownership exists" below.

---

## 1. Pool buffers are fixed at 128 frames but only partially written

**Priority: high.** Produces plausible wrong output rather than an error.
**Status: confirmed by measurement** — `tests/sc/test_index_in_between.scd`.
**Blocks item 2:** in-place buffer rewriting is only safe once x tables are terminated, otherwise a
shrinking rewrite re-exposes this same defect inside a single voice.

### Problem

`M.spawn` has two paths onto the server, but only one of them is used anywhere:

| path | sized to data | owned / reclaimed | async-safe | used by cues |
|---|---|---|---|---|
| `args = {...}` -> `process_args` -> `get_pool_buffer` (`lib/sc.lua:163`) | **no** -- fixed 128 | **no** -- blind ring | yes | **all of them** |
| `buffers = {...}` -> `alloc_buffer` (`lib/sc.lua:196`) | yes | yes -- freed on `/n_end` | **no** -- `/b_alloc` race | **none** |

`buffers = {...}` appears in zero cues; the only occurrences in the repo are the branch itself
(`lib/sc.lua:226-231`) and the usage comment at `lib/sc.lua:411`. `M.alloc_buffer` has exactly one
caller (that branch), and `sc:allocBuffer` in the FFI is reachable only through it. So the entire
owned/correctly-sized buffer path is dead code, and every buffer the cues actually send is a
partially-written 128-frame pool slot.

Pool slots are pre-allocated 128-frame buffers (`ServerFramework.scd:105`); `M.set_buffer` sends
`/b_setn bufnum 0 #data ...` (`lib/sc.lua:79`). That `count` argument scopes the **write**, not the
buffer — a buffer's length is fixed at `/b_alloc` and there is no per-write length metadata. The
frames past the write keep whatever the previous occupant left.

`IndexInBetween.ar` sizes its scan from `BufFrames`, so it has no way to know `#data`.

### Measured behavior

From `tests/sc/test_index_in_between.scd`, using the live numbers at `proj/sc-dev/sc-1.lua:54`
(`freqTimeBuf = {0.0, 0.5}`, `freqValBuf = {12500, 100}` written into 128-frame slots):

| case | phase 0.25 | phase 0.75 |
|---|---|---|
| index, unterminated x | 0.5 (correct) | **127.0** — the end of the buffer |
| freq, fresh slot | 12500 -> 100 correctly | **0 Hz** (reads the zeroed tail) |
| freq, recycled slot | — | **85.76 Hz** — the previous occupant's envelope |
| freq, terminated x | correct | 100 Hz (holds last value) |

The recycled figure is not approximate. After the short write, xBuf reads
`[0, 0.5, 0.0639, 0.158, ...]` — no longer ascending. The scan finds no value >= 0.75 until the old
table's `1.0` at index 8, landing at index `7 + (0.75-0.41)/(1.0-0.41)` = 7.576, and `IndexL`
interpolates the old y values 80 -> 90, giving 85.76. Predicted and measured agree to 0.5 Hz.

That is the failure mode worth fearing: no error, no silence, just a different and entirely
plausible envelope depending on who used the slot last.

Also measured: `/b_setn` of 2 values into a 128-frame buffer leaves `numFrames` at 128, frames 2+
untouched, and a long-then-short write leaves an *ascending* leftover tail — i.e. one that still
looks like a valid breakpoint table (`tests/sc/test_buffer_semantics.scd`).

### Scope

- **Affected:** time/x buffers whose last value is below the maximum phase. These are the only
  buffers `IndexInBetween` scans.
- **Not affected:** value/y buffers (indexed, not searched — a bad index comes from a bad x).
- **Not affected:** buffers read at fixed integer indices, e.g. `auxAmpBuf` via
  `Index.kr(busBuf, i)` in the output wrapper. A 5-element mix table in a 128-frame slot is fine,
  and this is by far the most common pooled buffer in the current cues.

`perc_envs` tables mostly dodge this by ending at 1.0, but not reliably — `envs.rate[0].x` ends at
0.996633, so the last 0.3% of every one of those phrases reads leftover data.

### Why the show sounds fine today

Worth recording, because it explains the ordering of this plan: the bug is real and measured, yet
nothing sounds broken. Three things are masking it.

1. **The dominant pooled buffer is immune.** `auxAmpBuf` is read at fixed indices, never scanned.
   In `sc-3.lua` it is the *only* table sent — the persistent `granubuf` voices use scalar offsets
   and no envelope tables at all, and every `sineSlider` spawn with envelope buffers is inside a
   commented-out block or behind `if nil and source == "timer"`.
2. **The one live envelope pair is correctly terminated by luck.** `sc-1.lua:58` sends
   `ampTimeBuf = {0.0, 0.5, 1.0}` — it ends at 1.0, and a terminator of exactly 1.0 is sufficient
   (measured: correct through phase 0.99 and at the final sample). So the parameter that decides
   whether you hear anything is right.
3. **The broken parameter's failure is inaudible in this configuration.** `freqTimeBuf = {0.0, 0.5}`
   is unterminated, so freq collapses to 0 Hz from phase 0.5 onward — but `sineSlider` computes
   `SinOsc.ar(freqSig) * ampSig`, a 0 Hz sine is silence, and the amp envelope is fading 0.5 -> 0.0
   across exactly that half. The result reads as a downward zap that fades out, which is plausibly
   the intended gesture.

It stops being masked as soon as any of those change — in particular when `perc_envs` drives
`granubuf`, where the collapse value is not benign: `trig = Impulse.ar(1.0 / trigRateSig)` with
`trigRateSig` collapsing toward `\trigRateOffset.kr(0)` is a division by zero, and `bufSig`
collapsing to 0 silently selects the null buffer.

### Fix

Padding to 128 is not an option: 512 bytes per buffer x 20 envelope buffers for a `granubuf` spawn
is ~10 KB in one bundle, well past a comfortable datagram. One extra breakpoint is enough, since
phase is clipped to 0-1 (`SeqLib.scd:75`).

Terminator value: **1.0 is sufficient** and is what the currently-working `ampTimeBuf` relies on
(measured correct through phase 0.99 and at the final sample). `1.001` is also verified and costs
nothing, so use it for margin against float comparison at the clip boundary.

### Chosen fix: make the x/y pair a structure

Terminating is not something to remember -- it is something the pair should not be able to omit. So
the pair becomes one value:

```lua
sc_lib.spawn(output, {
    def = "granubuf",
    args = {
        macroDur   = 2,
        ampOffset  = 0.0, ampScale = 0.8,
        ampEnv     = sc_lib.env(percEnvs.amp[0]),
        rateOffset = 0.5, rateScale = 1.5,
        rateEnv    = sc_lib.env(percEnvs.rate[0]),
    }
})
```

`<name>Env` expands to `<name>TimeBuf` + `<name>ValBuf`, terminated, both written into the same
bundle. Beyond termination this also:

- kills the mismatched-length bug class outright -- x and y cannot desync if they are one value;
- enforces the same-bundle invariant that `test_xy_bundle_atomicity.scd` proved is load-bearing;
- composes into inline table literals, which a two-return-value helper does not;
- reads next to `ampOffset` / `ampScale`, which already carry the same prefix.

Viable now only because no real piece depends on the current form yet, so cues can simply be updated.

**`env` stays thin.** `lib/vector.lua` already puts elementwise `+ - * / ^ %` and comparisons on
plain arrays, scalar or pairwise (`vector.lua:8`), plus named `scale`, `clip`, `fold`, `scale_clip`,
`mtof`, `dbtoa`. So bulk manipulation needs no new API -- keep `x` and `y` as vector-metatabled
arrays exposed as plain fields (the pattern `Sequencer:init()` already uses at `Sequencer.lua:226`):

```lua
local e = sc_lib.env{ x = percEnvs.amp[0].x, y = percEnvs.amp[0].y }
e.y = e.y * 0.8
e.y = vec.clip(e.y, 0, 1)
```

`env` therefore needs only four responsibilities:

1. tag itself with a metatable the pooling code recognizes;
2. hold `x` and `y` as vector-metatabled arrays, as plain fields, not behind accessors;
3. expand to `<name>TimeBuf` / `<name>ValBuf`, terminated, into one bundle;
4. provide only what `vector.lua` structurally cannot -- operations involving the x/y *relationship*:
   `resample(n, ease)`, `reverse()`, possibly `timeScale()`.

Accept both input shapes so `perc_envs.lua` needs no rewrite: `{x = {...}, y = {...}}` as stored
today, or a list of `{phase, value}` pairs for hand-written envelopes.

**Terminate at expansion, not at construction.** If `env{}` appended the terminator immediately,
`e.x = e.x * 0.5` would silently scale it to 0.5 and re-break the scan. Applying it in the expansion
step means manipulation cannot invalidate it, and the env stays exactly the data that was authored.

**Escape hatch.** For a synth that does not follow the `TimeBuf`/`ValBuf` convention, allow explicit
naming (`sc_lib.env(data, { time_key = "envX", val_key = "envY" })`), and leave the raw
`ampTimeBuf = {...}` form working. `env{}` should be the good path, not the only path.

**Do not grow combinators on `env`.** `Sequencer` already has `map`, `scale`, `reverse`, `mapTimes`,
`concat`, `slice`, `filter`, all pure. The split: `env` is a thin carrier that gets elementwise ops
free from `vector.lua`; anything richer goes through `Sequencer` and item 5's `toXY`, which returns
an `env`. That makes item 5 concrete rather than speculative.

**Curves.** `makeXYParam` has no curve support -- only `Select.ar(interp, [Index.ar, IndexL.ar])`,
stepped or linear, as a per-parameter flag (`SeqLib.scd:101`), and the TODO at `SeqLib.scd:84-92`
wants more. `perc_envs.lua` already carries unused `curve` arrays. The answer is to bake curves into
extra breakpoints client-side via `resample`, so the server only ever needs linear and all of
`lib/easing.lua` becomes available server-side with no SC change.

### Prerequisite: one pooling choke point

There are currently two places that write pooled buffers:

- `process_args` (`lib/sc.lua:171`) -- used by `spawn` and `spawn_persistent`
- `set`'s own inline loop (`lib/sc.lua:329`) -- duplicated code

Any fix applied to only one of them misses the other, and `set` is precisely the
live-voice update path item 2 depends on. Dedupe them first. Item 2 needs the same single choke
point for `poolBufferFor(node, argName)`, so this is shared work, not overhead.

### Rejected alternatives

- **Option A -- automatic termination keyed on the `fooTimeBuf`/`fooValBuf` naming.** Zero cue
  changes, but fails silently when a synth uses other names, has no opt-out, and as sketched had two
  real bugs: it missed `set` entirely, and it depended on `pairs()` order (if `ampValBuf`
  is visited before `ampTimeBuf`, y is pooled un-terminated while x gains the terminator, so the
  final segment interpolates toward a stale frame).
- **Option B -- an explicit `M.breakpoints(x, y)` helper at each call site.** No magic, but it is
  per-piece discipline forever, worst exactly where it matters most (ten pairs on a `granubuf`), and
  returning two values breaks the inline table literals the cues are written with.

Both share the same weakness: failure is silent and looks like success. Whichever path is taken,
warn when a `*TimeBuf` table arrives with a last value below 1.0 and was not terminated -- that
converts the silent-failure mode into a visible one, which is most of what makes this bug expensive.

### Done when

- A `sineSlider` spawned with an unterminated-looking envelope holds its last value for the rest of
  the phrase instead of dropping to 0, identically on a fresh and a recycled slot. The measurements
  in `tests/sc/test_index_in_between.scd` show what those two cases produce today (0 Hz and
  85.76 Hz), so the fix can be checked against them directly.
- The three assertions in `test_index_in_between.scd` that describe the unterminated cases are joined
  by ones proving a terminated table round-trips correctly. (Those three were `~hazard` while this
  item was open; they are `~ok` now, describing the constraint rather than a live defect.)
- `spawn`, `spawn_persistent` and `set` all write pooled buffers through one function.

---

## 2. The pool ring has no ownership

**Priority: high.** Same root as item 1 -- both are consequences of the pool path.
**Depends on item 1.**

### Problem

`get_pool_buffer` calls `sc:nextRingID("buf_pool", 0, 512)`, which is a bare counter: increment,
wrap, return (`src/sc/SuperColliderManager.cpp:154-167`). No owner, no liveness check. Compare
`allocBuffer`, which keeps `bufferAllocationMap`, links the buffer to a node ID, and reclaims
through `onNodeEnd` (`src/sc/SuperColliderManager.cpp:247`).

Every table-valued arg burns one slot. `granubuf` has 10 params x 2 buffers + `auxAmpBuf` = **21
slots per fully-specified spawn**, so the ring wraps after ~24 of them.

The server reads those buffers continuously at audio rate, so the invariant is: a buffer's hold time
must be shorter than the time to burn 512 slots.

- One-shot `sineSlider` at 0.3 s: fine.
- `loop=1` `granubuf` holding perc envelopes across a 20 s gesture: **not** fine. ~24 more
  envelope-carrying spawns -- a few seconds of active CV -- and its `ampValBuf` is overwritten
  mid-phrase with another voice's data. The voice keeps running with the wrong envelope.

Not yet biting in `sc-3.lua` only because its persistent voices use scalar offsets and no envelope
tables, and because the sustain branch re-sends `auxAmpBuf` every frame, re-pointing each voice at a
fresh slot before the old one wraps. It bites as soon as `~changePercEnv`-style envelope switching
(`SeqSynths.scd:401`, eight buffers on a persistent looping voice) is driven from Lua -- which is
what `perc_envs.lua` exists for.

Note the pool exists for a real reason: `/b_alloc` is asynchronous, so a `/b_setn` in the same
bundle can land before the buffer exists (`lib/sc.lua:127`). Pool slots are pre-allocated, so there
is nothing to race. "Just use `alloc_buffer`" reintroduces that.

### Fix

Two changes. The first removes the pressure on the ring; the second makes the ring correct. Neither
is independent of item 1 -- see the prerequisites under fix 1.

1. **Give each voice a stable slot per buffer-valued argument, rewritten in place.** The mapping is
   `(node id, synth arg name) -> slot`, claimed on first use and released on `/n_end`. Note "arg
   name" means `auxAmpBuf` / `ampValBuf`, not the persistent-voice key like `"granu_7"`.

   The problem was never that routing is a buffer -- it has to be, since a buffer is the only way to
   pass a variable-length list and the number of sends is system-dependent. The problem is that a
   *fresh* slot is claimed on every call, when the semantics are "the contents of this voice's
   vector changed". The synth arg holds a bufnum, i.e. a pointer; today every update allocates a new
   object and re-points the synth at it, abandoning the old one to the ring.

   This applies to **every** buffer-valued arg, not just routing. `~changePercEnv`
   (`SeqSynths.scd:401`) sets 8 buffers on a live looping voice; under this scheme each arg name
   gets one slot and every later envelope swap is a `/b_setn` into slots the voice already owns.
   A persistent `granubuf` therefore holds at most 21 slots (20 envelope + 1 routing) for its whole
   lifetime regardless of how many updates it receives. That bounded holding set is what makes
   ownership workable at all -- with fresh-slot-per-update, a 20 s gesture at 60 fps would hold 1200
   slots.

   It also collapses one-shot and persistent into one mechanism: a one-shot is a voice that writes
   each arg once before dying. `spawn` and `set` both go through
   `poolBufferFor(node, argName)`; release is `/n_end` either way.

   Routing alone drops from ~180 slots/second to zero ongoing consumption.

   Three prerequisites, one measured and two structural:

   - **Single-buffer writes do not tear.** Measured: `/b_setn` against a UGen reading the same
     buffer produced exactly 2 distinct values across 750 control blocks with 400 concurrent writes
     (`tests/sc/test_bsetn_atomicity.scd`). So in-place rewriting is safe and double-buffering is
     unnecessary for tearing. (Double-buffering does have one real use case -- see the datagram
     ceiling below -- just not this one.)
   - **x and y must update together, and bundling is what achieves it.** Measured
     (`tests/sc/test_xy_bundle_atomicity.scd`): swapping a breakpoint pair 400 times while reading
     it produced **0** mismatched samples when both `/b_setn` went in one bundle, and **120**
     mismatched samples when sent as two separate messages -- every one of them reading the new x
     table against the old y table. That is ~16% of control blocks during a swap, and the result is
     a wrong lookup, not a blend.

     This is already correct by construction, because `M.set_buffer` writes into the single per-tick
     `MapOSC` bundle (the `/sc/%05d` address prefix is what lets duplicate addresses coexist). But
     it is now a **load-bearing invariant, not an implementation detail**: anything that splits a
     tick's writes across bundles or sends them as separate messages reintroduces the defect.
   - **Item 1 is a hard prerequisite, not an independent fix.** Overwriting a 15-point x table with
     an 8-point one leaves frames 8-127 holding the old breakpoints, and `IndexInBetween` scans into
     them exactly as it does across a recycled slot. Terminating the x table at 1.0 stops the scan
     before it reaches the stale region. Without item 1, in-place envelope rewriting reintroduces
     hazard 1 *within a single voice*.

   **Open risk: the datagram ceiling.** Because pairing depends on one bundle, a swap whose writes
   do not fit in a single datagram would have to be split, breaking it. A fully-specified `granubuf`
   is 20 envelope buffers; at ~15 breakpoints each that is roughly 2.4 KB and fine, but at the
   128-frame maximum it is on the order of 11 KB. This only matters for in-place rewriting of a
   **live** node -- a `spawn` has no reader yet, so a split bundle is harmless there. If it ever
   does arise, the fix is double-buffering: write the new pair into a second set of slots, then
   `n_set` the bufnums, which makes the swap a single pointer change and removes the ordering
   requirement entirely. Worth measuring where the real ceiling sits (scsynth's receive buffer)
   before assuming it is a problem.

   Not solved by this: N voices spawned with identical envelopes each get their own copy, so the
   same data is re-sent per voice. Memory is irrelevant; it is N x the OSC traffic. Content
   addressing (hash the table, share a slot, refcount it) would fix it, at the cost of complicating
   ownership. An optimization, not a correctness issue -- worth knowing about only if envelope
   traffic ever becomes the bottleneck.

   Rejected ideas, recorded so they are not revisited:

   - *Shared preset buffers for routing mixes.* Too context-dependent; the send layout must stay
     agnostic across pieces and systems.
   - *Caching the last mix and skipping unchanged writes.* Meaningless for a self-freeing one-shot,
     where every spawn is a new node whose buffer must be written anyway.
   - *Splitting the ring* into a blind region for one-shots and a reserved region for persistent
     voices. It confines the liveness check rather than avoiding it, and once that check exists you
     already have fix 2, which makes the partition redundant.

2. **Teach the pool ownership** (the actual fix). Back `poolBufferFor(node_id, argName)` with a
   `map<pair<int,string>, int>`: return the existing slot if this `(node, arg)` pair already has
   one, otherwise walk the ring skipping slots whose owner is still alive. Erase the node's entries
   through the existing `/n_end` hook. The Lua side already has both values at the call site --
   `M.spawn` computes `node_id` before calling `process_args`, and the arg name is the loop key:

   ```lua
   if type(v) == "table" then
       local buf_id, is_new = sc:poolBufferFor(node_id, k)
       M.set_buffer(osc_bundle, buf_id, v)
       if is_new then target_map[k] = buf_id end   -- point the synth at it only once
   end
   ```

   This is cheaper than it sounds: the ownership machinery already exists and is *also* dead, since
   nothing calls `allocBuffer` — `bufferAllocationMap`, the owner link, and the reclaim in
   `onNodeEnd` (`src/sc/SuperColliderManager.cpp:210-212, 247-278`). The work is wiring existing
   code to the path that is actually used, not building it.

   One wrinkle: `allocBuffer` works over a hardcoded bufnum range (`m_minBufferId = 1025`,
   `m_maxBufferId = 1536`, `include/SuperColliderManager.hpp:58-59`), whereas pool bufnums are
   whatever sclang's allocator handed out, reported back via `/envBufMap`. Those ranges are
   unrelated, so an owned pool must track liveness by **slot index**, reusing the reclaim hook but
   not `bufferAllocationMap`'s addressing.

   Afterwards the pool is strictly better than `alloc_buffer` on every axis, and `alloc_buffer` is
   only needed for buffers larger than 128 frames — at which point the dead `buffers = {...}` branch
   can either be deleted or documented as the large-buffer escape hatch.

### Pool sizing, once ownership exists

Ownership changes what the pool size *means*. Today exhaustion is bounded by **rate** -- the ring
recycles on a counter, so a bigger pool only moves corruption further out in time (512 -> 4096 turns
"corrupts after ~2.8 s" into "corrupts after ~22 s"). That is a bad trade on its own: it converts a
reliably reproducible defect into a rare one.

With ownership, exhaustion is bounded by **concurrency** -- concurrent voices x buffer args per
voice -- and it announces itself, since `allocBuffer` already returns -1 and logs
`Buffer Pool 100% Full!`. Only then is pool size the right knob:

- 21 args per fully-specified `granubuf` -> 512 slots is ~24 simultaneous voices, 4096 is ~195.
- Cost is negligible: 128 frames x 4 bytes = 512 B, so 4096 slots is ~2 MB against
  `memSize = 8192 * 32` (256 MB).

Three places must agree and nothing currently checks them against each other:
`m.options.numBuffers` (2048 today), `makeEnvBufPool`'s `size` (`ServerFramework.scd:105`), and
Lua's `M.configure_pool` (`lib/sc.lua:148`).

### Done when

- A persistent `loop=1` voice holding envelope buffers survives an arbitrary number of subsequent
  spawns without its envelopes changing.
- A voice that receives N envelope updates holds the same slot count as one that receives a single
  update.
- Exhausting the pool produces the `Buffer Pool 100% Full!` diagnostic rather than silent
  corruption.

---

## 3. Timer thread holds the Lua lock across work that doesn't need it

**Priority: medium.** Reduces frame-path latency without touching `clock_rate`.

### Problem

`clock_rate: 1000` is wanted -- sequences composed independently of the CV clock, and pieces that
run with no camera at all. So the fix is not to slow the clock but to shrink what it holds.

Two things run *inside* `m_luaLock` on every tick (`src/lua/LuaShowRunner.cpp:707-726`), and the
frame path waits on that same recursive mutex (`src/lua/LuaShowRunner.cpp:352`):

- `m_oscSender(...)` -- a UDP `sendto` syscall, executed under the lock.
- `runJanitor()` -- takes its own `managerMutex` and scans every active node, 1000x/s, testing a
  condition with a 500 ms safety margin (`src/sc/SuperColliderManager.cpp:220-232`).

### Fix

Copy the outgoing bundle under the lock, send after releasing it. `m_sharedSafeOutput` is shared with
the frame thread, so the copy is required; it is cheap next to a syscall.

```cpp
MapOSC toSend;
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  // ... driveCueTick(..., "timer") ...
  if (!m_sharedSafeOutput.getMap().empty()) toSend = m_sharedSafeOutput;
}
if (m_oscSender && !toSend.getMap().empty()) m_oscSender(toSend);
```

Decimate the janitor to ~10 Hz and move it outside the Lua lock -- behaviourally identical given the
500 ms margin. Check that `onNodeEnd` touches only manager-side state before moving it; it looks
like pure C++ bookkeeping but it is worth a glance.

### Related edge case

`runJanitor` is only ever called from `timerLoop`. A project with `clock_rate: 0` disables the timer
entirely (`src/lua/LuaShowRunner.cpp:122`), so the lost-`/n_end` fallback never runs and any dropped
node-end leaks its ID and buffer reservations for the life of the process. If that config is
realistic, hang the janitor off the frame path as well.

---

## Test system for SuperCollider assumptions

**Status: built** — `tests/sc/`, see `tests/sc/README.md`. Not a numbered work item; it is what
items 1 and 2 are verified against.

Headless sclang tests so that claims about server-side behavior are measured rather than reasoned
about. `./tests/sc/run.sh` boots a real scsynth per file and filters the boot noise down to
PASS/FAIL lines; `lib/harness.scd` provides assertions plus a `~render(dur, func)` that runs an `.ar`
graph into a `RecordBuf` and hands back the samples, so tests read actual values and depend on
nothing being audible.

Current coverage:

- `test_buffer_semantics.scd` — `/b_setn` does not resize a buffer; frames past the write are
  untouched; a long-then-short write leaves an ascending leftover tail.
- `test_index_in_between.scd` — `IndexInBetween.ar` scans the full allocated length; what an
  unterminated table produces on a fresh vs. recycled slot; that terminating at 1.0 or 1.001 fixes it.
- `test_bsetn_atomicity.scd` — `/b_setn` does not tear against a UGen reading the same buffer, so a
  pooled buffer can safely be rewritten in place rather than double-buffered (item 2, fix 1).
- `test_xy_bundle_atomicity.scd` — two `/b_setn` in one bundle are read as a pair (0 mismatches);
  the same writes sent as separate messages are not (120 mismatched samples, all new-x-against-old-y).
  Bundling is load-bearing for in-place envelope swaps (item 2, fix 1).
- `test_group_topology.scd` — which groups a clientID-1 boot actually creates, that everything we
  make lands in group 1, that `/g_freeAll 1` therefore takes the persistent fx with it, and the
  properties the voice-group fix relies on (item 6).

The harness has three outcomes, not two: `PASS` (an assertion of correct behavior held), `HAZARD`
(an assertion of known-broken behavior held — the defect is still there; read as red, does not fail
the run), and `FAIL` (a PASS broke, *or* a HAZARD stopped holding, which means the defect was fixed
or SuperCollider changed under us).

**The suite is green.** It was not while items 1 and 2 were open — five hazards, in
`test_buffer_semantics` and `test_index_in_between`. Those assertions still hold and still run, but
they were reworded and moved to `~ok` once the fixes landed: `/b_setn` leaving the rest of a buffer
untouched, and `IndexInBetween` scanning to `BufFrames`, are scsynth working as specified and will be
true forever. What they measure now is the *constraint `sc_lib.env` exists for*, not a defect
anyone will fix. Leaving them as hazards would have meant the suite could never go green, and the
outcome would have stopped carrying information. A `HAZARD` reappearing means something real is
outstanding in our code.

Worth adding:

- **Datagram ceiling** -- how large a bundle scsynth will accept before packets are dropped or must
  be split. Determines whether a full 20-buffer envelope swap on a live voice can stay in one bundle
  (see the open risk under item 2, fix 1).
- As the fixes land: that a terminated pair produced by `lib/sc.lua` round-trips correctly (item 1),
  and that a persistent voice's pooled buffers survive N subsequent spawns (item 2).

---

## 6. A voice group of our own

**Status: DONE.**

### Problem

`SuperColliderManager::reset()` sent `/g_freeAll 1` — reasonable on its face, since that is where
every voice lived (`lib/sc.lua` defaulted `group_id` to 1). But group 1 is *shared*: the boot
script's persistent synths go there too, because `startPersistentSynth` uses
`newMsg(1, args, \addToTail)`.

So the app deleted the reverb. Not on quit — `stop()` only sends `/notify 0` — but on the next
*launch*, since `reset()` runs at startup and on every `/sc/reset`. Symptom: start the app while the
server is already running and everything is silent (or dry, depending on the cue's `auxAmpBuf` mix)
until the server is rebooted by hand. This was the other half of the "restarting the app gives me
silence" report; the unmapped buffer pool was the first half.

### Measured behavior

`tests/sc/test_group_topology.scd`, against a server booted the way `start_sc_server.scd` boots it
(`Server(name, addr, opts, 1)`, `maxLogins = 2`):

| | |
|---|---|
| groups after boot | 1 **and** 2 — scsynth makes one default group per login |
| `m.defaultGroup.nodeID` for clientID 1 | 67108865, i.e. `(1 << 26) + 1` — a *third* group, and empty |
| parent of the persistent synth | 1 |
| parent of a lua voice | 1 |
| `/g_freeAll 1` | frees both; group 1 itself survives |

Two incidental findings. The extra group in `plotTree` is group 2, and nothing ever goes into it.
And `quick_cmds.scd`'s `g = m.defaultGroups[0]` addresses node 67108865, which holds none of our
synths — `g.set(\reTrigHz, 12)` has never done anything.

`maxLogins` is load-bearing for reproducing any of this: at the default of 1, scsynth hands back
clientID 0 no matter what was requested.

### Fix

A group the app owns exclusively, at the head of group 1 so voices still run before the fx at its
tail. `config.json` `osc.voice_group` (default 1500) is the authoritative value.

Ownership is split so that neither side has to guess:

- **The boot script creates it** — after its own `m.freeAll`, before the persistent synths. It runs
  on every server boot, so ordering is guaranteed there and nowhere else.
- **The app only clears it.** `reset()` sends `/g_freeAll <voice_group>`, never `/g_freeAll 1`.
- **`lib/sc.lua` spawns into it**, reading the number back through `sc:voiceGroup()` rather than
  duplicating it, so the group the app clears and the group voices land in cannot drift apart.

`/sc/reset` moved to the **end** of `~bootServer`. It used to be the first thing sent, which meant
the app resynced against a server that was about to have `m.freeAll` run on it — under the new
scheme that would wipe the voice group straight back out again. Sending it last also means `/notify`
re-registration lands on a fully-built server.

Two details that decided the shape:

- **`MapOSC` is an `unordered_map`**, so messages inside one bundle have no guaranteed order. That
  rules out the obvious `/n_free` + `/g_new` pair in `reset()` — it could serialize the wrong way
  round and leave no group at all. (`lib/sc.lua`'s `/sc/NNNNN/` prefix exists for exactly this.)
- **`/fail` is the only signal available.** The app cannot query synchronously during startup, so
  if the group is missing — an out-of-date boot script, say — scsynth's
  `/fail /g_freeAll "Group 1500 not found"` drives `ensureVoiceGroup()`, which sends the `/g_new`.
  A duplicate `/g_new` is measured harmless (it neither replaces the group nor frees its children),
  so the repair path cannot make things worse if it fires spuriously.

**Repair is scoped to that one case on purpose.** scsynth also reports
`/fail /s_new "Group 1500 not found"` — measured — which would let the app rebuild a group that
vanished *mid-session*. It deliberately does not. Mid-session the group can only have gone because
something removed it after boot (a hand-run `m.freeAll` is the realistic way), and that wants
attention rather than papering over. `reportSCFailure` logs every other `/fail` in red instead,
throttled to once per distinct failure per 5s since a missing group fails every spawn, and names the
likely cause when the message mentions the voice group. Until this, the app swallowed `/fail`
entirely: scsynth said so in its own post window and nothing appeared on our side.

`proj/sc-dev/quick_cmds.scd` is the realistic trigger and now says so — a bare `m.freeAll` takes the
reverb and the voice group with it, so the file leads with `/g_freeAll <voice_group>` (voices only,
fx and group left standing) and notes that a full `m.freeAll` wants `~bootServer.()` after it.

`reset()` also moved ahead of the default-cue trigger in `cvgl_lua_MainProcess::setup` — the cue's
`init()` spawns synths, so the group has to exist first.

### Follow-ups from running cue 2

Owning a group made it obvious what was accumulating in it, which surfaced three more things.

**Persistent voices outlived the app.** A synth with a `doneAction` frees itself; a `granubuf` with
`loop = 1` does not, so quitting left the group playing with no client to control it. `stop()` now
calls `freeVoiceGroup()`. Only a clean quit — a crash still leaves them until the next launch clears
the group.

**Abandoned spawns leaked pool slots.** `resolve_args` pools per arg, so a synth with three buffer
args that fails on the third was still holding two slots for a node that will never exist and will
never send `/n_end`. For `spawn` the Janitor eventually reclaims them; for `spawn_persistent`, which
is not Janitor-tracked, they leaked for the life of the process — turning a transient pool failure
into a permanent one. New `sc:releaseNode(id)` (FFI over `onNodeEnd`) hands everything back; a
caller-supplied `node_id` is left alone.

**`M.kill` never detected an unknown key.** It tested the second return of
`sc:persistentID(key, false)`, which is `false` whether or not the key was found — the id (`-1`) is
what says. The guard was dead code and `/n_free -1` went to the server. `M.set` had the
same dead branch, caught by its second check.

That error also printed only the resolved id, always `-1`, so it never said which voice was missing,
and it printed per call inside a per-contour loop at frame rate. It now names the key, prints once
per key, and names the two causes — because they are different problems:

- the key's `spawn_persistent` never ran. A cue that takes over mid-gesture never saw the note-on:
  `sc-2.lua` spawns on `noteOn_idx` and updates on `sustain_idx`, so every contour already being
  tracked at the cue change goes straight to the update branch with a key that was never created.
  Inherent to the cue's logic; whether to adopt or ignore stale contours is a musical decision.
- the spawn was skipped because the pool could not serve it. Distinguishable by the unthrottled red
  `Buffer Pool exhausted` line from the manager — if that is absent, it is the first cause.

Still open: **nothing frees the previous cue's voices on a cue change.** Switching away from cue 2
mid-gesture leaves its granubufs playing. Arguably a feature for crossfades, so left alone; sweeping
the voice group on cue transition is a one-line change if that turns out to be wrong.

### Done when

- [x] `reset()` clears only the voice group.
- [x] `lib/sc.lua` defaults `group_id` to `sc:voiceGroup()`.
- [x] Boot script creates the group and sends `/sc/reset` last.
- [x] `/fail`-driven repair when the group is missing.
- [x] `tests/sc/test_group_topology.scd` green; `test_sc_env.lua` asserts the spawn target.
- [x] Voice group freed on quit.
- [x] Abandoned spawns release their pool slots and node ID.
- [x] Unknown persistent keys are reported by name, once, and act on nothing.

---

## 7. SynthDef argument contract

**Status: DONE.** Generator in `ServerFramework.writeSynthControls`, manifest at
`proj/<name>/synth_controls.lua`, check in `lib/sc.lua`.

**Extended 2026-08-08 to the other direction:** an argument the SynthDef *has* and the cue never
sends. For a phrase param that is not a default left alone — an unset `<name>ValBuf` reads the null
buffer, so the param collapses to `<name>Offset`'s default, and to a hard zero when that is 0 as
well. `spawn` warns for that case; `sc_lib.describe(params)` prints the resolution of every param,
including the non-phrase buffer args (`auxAmpBuf`, `bufNum`) whose unset default of 0 silences a
voice outright. `test_cue_args.lua` reports the same thing statically as an advisory `unset` count —
not a failure, since a param may be driven later by `/n_set`, which a source scan cannot observe.
Rationale and the deliberate non-warnings: `CHANGELOG.md`, 2026-08-08.

### Problem

Nothing validates `s_new` argument names. scsynth ignores an argument a SynthDef does not have —
no error, no reply, and on the Lua side a pooled buffer is consumed to set a parameter that does not
exist. The SC and Lua sides are coupled entirely by hand, and the only symptom is that the sound is
subtly not what the cue says it is.

### Findings on first run

A static scan of the cues against the generated manifest found **four argument names `sineSlider`
does not have** — but all of them in code that is currently disabled, so nothing audible is affected
today:

| cue | sends | `sineSlider` actually has | reachable? |
|---|---|---|---|
| `sc-1.lua:85, 88, 108` | `fScale`, `fOffset` | `freqScale`, `freqOffset` | no — `if nil and source == "frame"` |
| `sc-1.lua:86, 89, 109` | `aScale`, `aOffset` | `ampScale`, `ampOffset` | no — same block |
| `sc-1.lua:153`, `sc-2.lua:146`, `sc-3.lua:147` | `aScale` | `ampScale` | no — inside `--[[ ]]` |

**Since fixed** in `sc-1.lua` (`freqOffset`/`freqScale`/`ampOffset`/`ampScale`). Nothing audible
changed, because the block does not run — but note that when it *is* re-enabled it will now behave
as written: `freqScale = 0.0` and `ampScale = 0.0` will actually take effect, where previously the
misspelled names left the SynthDef defaults of `1.0` in place and the envelope kept contributing.
The commented-out blocks in `sc-1/2/3.lua` still contain `aScale`; they are not scanned (comments
are stripped) and will fail the test if uncommented, which is the intended behaviour.

This also shows what the runtime check *cannot* do: it only sees arguments that are actually sent,
so dormant code is invisible to it. The static scan is complementary rather than redundant, and is
the only one of the two that can check a block before it is switched on — which is exactly when you
would otherwise re-enable it, listen for a change, and hear nothing.

It is now `servers/tests/lua/test_cue_args.lua`, and **any mismatch fails** — there is deliberately
no allowlist. An argument the server will discard is a bug whether or not the block it sits in
currently runs, and a tolerated-mismatch list gets read attentively for about a week and then becomes
furniture. So the four were renamed in `sc-1.lua` rather than tolerated.

The scan parses literal tables only, and strips comments first — commented-out cue code is not
code. Anything built dynamically (`args[k] = v`, a `def` held in a variable) is skipped silently, so
a clean run is evidence about the literal call sites and nothing more.

### Design

- **Generated, not hand-maintained**, and rewritten on every boot from `SynthDescLib`, so it cannot
  drift from the running server. `~reloadSynths.(); ~writeControls.();` refreshes it without a boot.
- **Lua, not JSON** — the only consumer is Lua and LuaJIT has no JSON parser. Every key is emitted
  as `["name"]`, because `reverb` has an argument called `in` and the first version of the file
  would not parse.
- **Checked after `env` expansion**, so the names checked are the ones scsynth sees
  (`freqTimeBuf`, not `freqEnv`).
- **Warned once per `(def, arg)`** — these run in per-contour loops at frame rate. Measured 3.6ns
  per `resolve_args` call, roughly a thousandth of the FFI call and `/b_setn` already in that
  function.
- **Fails open.** No manifest means no checking and one note saying so, so a fresh checkout works.

`set` is covered by recording the def against the node ID at spawn. Only persistent
voices are tracked — they are killed explicitly, so the entry can be removed, whereas a transient
spawn self-frees on `doneAction` and would leave one behind forever. Node IDs are recycled, so
`spawn` clears any entry for an ID it is handed before using it. The map is lost on module reload,
which just means checking resumes at the next spawn.

**`rate` is not a type.** It is the *control's* rate, not the meaning of its value: `reverb`'s `in`
is `rate = "control"` and carries an audio bus number. Bus numbers, buffer numbers and frequencies
are indistinguishable in the manifest, so it can catch a wrong *name* but never a wrong *kind* of
value.

---

## 4. Retire the unused demand engine

**Priority: low.** Housekeeping.

`SeqLib` ships two engines; only one is used. `makeDriver`/`makeParam` (`SeqLib.scd:13-51`,
`TDuty.ar` + `Dbufrd` + `Demand.ar` + `VarLag.ar`) are referenced by no synth --
`granubuf`, `sineSlider` and the plot examples all use `makePhasorDriverAndParams`.

Decision: **generate variation in Lua rather than adopt demand.** Demand's genuine advantage is
unbounded non-repeating material on the server (`Dbrown`, `Dxrand`), which matters because a
`loop=1` phasor voice repeats identical content and eventually stops reading as texture. But
Lua-side generation gives the same variety with material that can be inspected, transformed with the
`Sequencer` combinators, and reused -- and `phraseStart`/`phraseEnd` are already arguments on every
driver (`SeqLib.scd:56`) and currently unused, so a looping voice can be handed a different read
window per trigger for free:

```lua
sc_lib.set(output, "granu_" .. id, {
    phraseStart = math.random() * 0.5,
    phraseEnd   = 0.6 + math.random() * 0.4,
    t_trig      = 1,
})
```

Action: move `makeDriver`/`makeParam` to a backup/examples file so the library has one story.
Also note `makeParam` takes a `loop` argument it never uses (`SeqLib.scd:34`).

---

## 5. Bridge `Sequencer` to `SeqLib` breakpoints

**Priority: promoted 2026-08-26.** Written up when item 5 was still speculative ("falls out of
the above, not needed yet"); more fluid SC phrase composition is wanted now, which is exactly
this. The design below corrects two things the original sketch got wrong once checked
against the code as it stands today, and settles one open question (looping) the sketch didn't
address at all.

**Naming has moved since this doc's item 1 was written.** Everywhere below that used to say
`sc_lib.env{}` is now `sc_lib.phrase{}` (`lib/sc.lua`'s `Param`/`M.param`) -- `env{}` was the name
at the time item 1 landed and was later renamed; this doc hadn't been updated to match. Checked
directly against `lib/sc.lua` rather than trusted from the earlier text in this file.

### What's the same as the original sketch

The Lua `Sequencer` (`_dur`, `interp`, `_ease`, phase-driven read, and real combinators --
`reverse`, `mapTimes` for swing, `concat`, `filter`, `slice`) and `sc_lib.phrase`'s envelope shape
(`x`/`y` parallel arrays -> `<name>TimeBuf`/`<name>ValBuf`) are the same breakpoint model at two
rates, with no converter between them today. Curves still resolve the same way: sample the eased
cursor client-side into extra breakpoints, so the server only ever needs linear interpolation and
all of `lib/easing.lua` becomes usable server-side with no SC change -- confirmed against
`Phrase:resample`'s own comment ("PhraseLib only interpolates linearly, so a curve is baked into
extra points here"), which already does exactly this for a hand-authored `param`; `toXY` is the
same idea one level up, baking a `Sequencer`'s per-segment `_ease` (or a passed-in fallback) into
breakpoints instead.

### What's different from the original sketch, and why

1. **Returns ONE value, not two.** The sketch returned `x, y` as two separate return values. Item
   1 in this same doc explicitly rejected exactly that shape for `M.breakpoints(x, y)` --
   *"returning two values breaks the inline table literals the cues are written with"* -- and the
   whole point of `sc_lib.phrase{}` existing as a single-value carrier was to keep composing inline.
   A `toXY` that returns two values reintroduces the problem item 1 solved. Fixed: return one
   plain table, `{x = {...}, y = {...}}`.
2. **No new code needed in `lib/sc.lua` at all.** `M.param`'s doc comment already lists
   `M.param{ x = {...}, y = {...} }` as a directly-accepted input shape (`lib/sc.lua:280`). So
   fixing point 1 above means `toXY`'s output composes as `sc_lib.phrase(mySeq:toXY("freq"))`
   with zero glue code -- the "bridge" is that the two shapes already match, not a conversion
   function. The original sketch's framing ("item 5's `toXY`, which returns an `env`") had the
   right instinct but the wrong mechanism (an actual `Param` object) where a plain compatible
   table is simpler and doesn't need `Sequencer.lua` to know `Param` exists at all -- see next
   point.
3. **`Sequencer:toXY` must not depend on `lib.sc`.** `Sequencer.lua` is used outside SC pieces
   entirely -- animism-cvgl's Lua/cue layer has already carried real pieces through a Max backend,
   not just SC, so `Sequencer` is deliberately backend-agnostic (this is also just
   [[lua-lib-is-multi-project]] applied to this specific module). Returning a plain `{x=, y=}`
   table (point 1) rather than an `sc_lib.Param` object (point 2) is what keeps this true --
   `Sequencer.lua` gains no new `require`, and a Max-backed piece can call `toXY` and get useful
   breakpoint data too, without a `Param` metatable meaning anything to it.
4. **Looping, unaddressed by the sketch, resolved: `toXY` always captures exactly one cycle.**
   `Sequencer:duration()` is the one-cycle extent regardless of how a caller later plays the
   sequence back, and `toXY` samples `[0, duration())` in one pass -- it does not take a `loop`
   option and does not know about `Cursor`'s live-playback `loop`/`rate`/`trigger` machinery,
   which is for a *different* use (Lua dispatching OSC events live off its own clock). Repetition
   is either the server phrase's own `loop` control (replays the identical baked shape) or, if
   variation per repeat is wanted, a *fresh* `toXY` call per trigger from Lua -- which is exactly
   what item 4 above already decided in place of adopting SC's demand-rate generators ("Lua-side
   generation gives the same variety... and can be inspected, transformed, reused"). `toXY` is not
   the place to encode that variation; regenerating the envelope per cycle is.

### Design

Below is the design as first landed (`n` required). **Refined 2026-08-26, after landing, once
actually used**: resampling onto an evenly-spaced grid only matters
when a per-segment `_ease` needs extra points baked in to approximate a curve server-side --
`PhraseLib` interpolates linearly by default, and adding points ON an already-straight segment
changes nothing about the sound. For the common case (no ease, or a synth using `interp = 0` for
stepped playback), one breakpoint per *event*, at its own native time, is exact and cheaper. `n`
is now optional: omitted, `toXY` samples once per event (`self:length()` points) instead of a
fixed grid; given, it resamples onto `n` evenly-spaced phase points exactly as below. See
`lua-lib/lib/Sequence.lua` (was `Sequencer.lua`) for the current implementation (this block is left as landed, not
kept in sync line for line -- the code is authoritative for exact behavior).

```lua
--- Samples this sequence's `key` field at `n` evenly-spaced phase points across
--- one full cycle (`[0, self:duration())`), producing plain breakpoint arrays
--- ready for `sc_lib.phrase{}` -- e.g. `sc_lib.phrase(mySeq:toXY("freq", 64))`.
--- Per-segment `_ease` (or opts.ease as a fallback) is baked into the sampled
--- values, same as Phrase:resample does for a hand-authored envelope -- the
--- server only ever needs linear interpolation either way.
---@param key string  The event field to sample. Must be numeric at every
---       point `at()` would return non-nil for, or this errors naming the
---       key and the offending phase rather than writing NaN/0 silently.
---@param n number  Breakpoint count, >= 2. Kept well under the pool buffer's
---       128-frame ceiling -- Phrase:expand may add one terminator point, so
---       validate n (+1) against whatever that limit's real name turns out
---       to be (see "Open, to resolve during implementation" below).
---@param opts? {ease?: function}
---@return {x: number[], y: number[]}
function Sequencer:toXY(key, n, opts)
    assert(n and n >= 2, "Sequencer:toXY needs n >= 2")
    local dur = self:duration()
    assert(dur > 0, "Sequencer:toXY: sequence has zero duration, nothing to sample")

    local cur = self:cursor{ interp = true, ease = opts and opts.ease }
    local x, y = {}, {}
    for i = 0, n - 1 do
        local phase = i / (n - 1)
        local r = cur:at(phase * dur)
        local v = r and r.event and r.event[key]
        assert(type(v) == "number",
            ("Sequencer:toXY: %q is not a number at phase %.3f (got %s)")
                :format(key, phase, r and r.event and type(r.event[key]) or "nil event"))
        x[i + 1], y[i + 1] = phase, v
    end
    return { x = x, y = y }
end
```

Lives in `Sequencer.lua`, next to the other combinators. Uses a `Cursor` rather than repeated
`self:at(t)` calls for the same reason `Sequencer:at`'s own doc comment gives -- O(1) amortized
per read walking forward through ascending `sortedTimes`, instead of O(log n) per call.

### Resolved during implementation

- **The pool buffer's 128-frame ceiling.** Confirmed against `ServerFramework.scd`'s
  `makeEnvBufPool` (`bufSize=128` default) -- no Lua-visible constant exists (`sc.lua` never
  receives this number from the server), so rather than import a dependency into `Sequencer.lua`
  for one integer, `toXY` carries its own local `POOL_SLOT_FRAMES = 128`, commented as mirroring
  that default. `toXY` hard-errors when `n + 1` (the terminator `Phrase:expand` always appends,
  since a `toXY` output always ends exactly at phase 1.0) exceeds it, rather than clamping or
  silently truncating. **Still open:** what an oversized `/b_setn` actually does against a
  128-frame buffer server-side was not measured -- not needed, since `toXY` never lets one reach
  the server, but worth a `tests/sc/` probe if a future caller bypasses `toXY`'s guard some other
  way.
- **What `lib_vector.interpolate` does when a key is present on one side of a segment and absent
  on the other.** Read directly (`lib/vector.lua:311-330`) rather than guessed: it iterates only
  `pairs(a)` (the earlier event), so a key missing from the *later* event passes the earlier
  event's value through unchanged (held, not interpolated toward anything), while a key present
  only on the *later* event never appears in the result at all -- genuinely asymmetric, confirmed.
  This doesn't need special-casing in `toXY`: the second case is exactly what its "not a number"
  assertion already catches (`r.event[key]` reads `nil`), so the asymmetry surfaces as a clear
  error naming the phase rather than a silent wrong answer. Covered by the "non-numeric key"
  test case in `test_sequencer.lua`, built from this exact shape (key absent from the earlier
  event).

### Rejected (recorded so they aren't re-proposed)

- **`toXY` returning an `x, y` pair, or a real `sc_lib.Param` object.** See points 1-3 above.
- **Baking cross-cycle variation into `toXY` itself** (e.g. an internal `loop` option that
  reseeds per pass). Item 4 already decided this belongs in Lua, as a fresh call per trigger, not
  inside the sampler.
- **Solving the separate phase-read-back gap (server knows its gesture-position, Lua doesn't) as
  part of this item.** Still true and still open (`SendReply.kr` on `driver.phase`, or trusting
  both sides run the same breakpoints since `toXY` makes that true by construction) but it's a
  distinct problem from authoring the breakpoints in the first place -- not blocking, not solved
  here.

### Done when

- [x] `Sequencer:toXY(key, n, opts)` exists, matches the design above (one return value, no
  `lib.sc` dependency, one-cycle sampling, per-segment `_ease` respected, clear errors for
  `n < 2`, zero duration, a non-numeric key, and now also `n` overflowing the 128-frame pool
  ceiling). `lua-lib/lib/Sequencer.lua`, new "SC bridge" section. `n` refined to optional
  2026-08-26 (see "Design" above) -- omitted, samples one point per event instead of a grid.
- [x] `sc_lib.phrase(mySeq:toXY("freq"))` composes inline with no wrapper code, and the
  resulting `<name>TimeBuf`/`<name>ValBuf` sent to the server matches `toXY`'s output by
  construction. Checked end to end with a real `sc.lua` `M.param(...):expand(...)` call (not just
  read from source): a `reverse()`d `fromSteps` sequence through `toXY(16)` produced the expected
  `freq_timeBuf`/`freq_valBuf` pair with the `1.001` terminator appended. (Since 2026-09-19 the
  pair is `freq_xBuf`/`freq_yBuf` and the appended point is the `-1` end mark PhraseLookup
  reads — `CHANGELOG.md`.)
- [x] `servers/tests/lua/test_sequencer.lua` covers: a known-shape sequence produces the exact
  expected `x`/`y` arrays; a per-segment `_ease` changes the sampled values where expected; the
  three error paths (`n < 2`, zero duration, non-numeric key) fire with a message naming the
  actual problem; and one round-trip test composing a `Sequencer` combinator (`reverse`) then
  `toXY`-ing the result, confirming the composed shape survives the bridge. All green
  (`luajit servers/tests/lua/test_sequencer.lua`).
- [ ] **Not yet done.** An actual short phrase, composed with `Sequencer` combinators and driving
  a real synth body through `toXY` + `sc_lib.phrase`, has been heard -- not just tested. This is
  the real point of the exercise, not a formality; see the surrounding discussion that promoted
  this item for why. Needs a real cue and a booted server -- next session.

---

## Rejected

**OSC timetag / lookahead scheduling.** Would eliminate client-side onset jitter by stamping bundles
`now + latency` so scsynth executes them at an exact sample (`MapOSC::computeTimetag` and
`bundle:setTimetag` already exist, `src/osc/MapOSC.cpp:476`, `src/lua/ffi/MapOSC_FFI.cpp:304`;
`m_timetag` currently defaults to 1 = immediate, `include/MapOSC.hpp:408`).

Rejected because the material is video-synced: nothing is known before it happens, so there is
nothing to schedule ahead. Intra-phrase timing is already sample-accurate on the server, and phrase
onsets are gestural rather than metric. Would only be worth revisiting for metric downbeats -- and
even then a server-side master phasor that voices sync to is the better answer, since the server
already owns time.

**Cursor `rate` phase discontinuity.** `Cursor:at` computes `lt = (t - offset) * rate`
(old `Sequencer.lua`, since replaced by `Tracker`, which does no rate conversion), so changing `rate` mid-flight teleports the playhead. Worth fixing
with an accumulating local time if live rate control is ever wanted; not currently used that way.

**Lowering `clock_rate`.** See item 3 -- the fast clock is wanted; the lock scope is the real target.
