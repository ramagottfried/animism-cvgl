# lua-lib changelog

Changes to the shared Lua libraries under `lua-lib/lib/`. Newest first.
Open items are collected in [Future improvements](#future-improvements) at the end.

---

## 2026-07-25 (d) — sc: envelope buffer pool addressed by slot, not absolute bufnum

The pool used to hand out **absolute** bufnums from an assumed free range
(`pool_start = 512`, `pool_end = 1024`), so `nextRingID("buf_pool", 512, 1024)`
returned a bufnum the client had guessed was unused. That only held if sclang's
own buffer counter never landed in the same range.

It is now addressed by **logical slot index** (`0..pool_size-1`). sclang
allocates the real buffers wherever its counter happens to be and reports the
mapping over OSC as `/envBufMap <slot> <bufnum>`; `SuperColliderManager` stores
that in `envBufIdMap` and exposes it to Lua as `sc:getEnvBufId(slot)`, which
returns 0 (the silent null buffer) for a slot the server hasn't reported yet.

- `M.configure_pool(count)` now takes a slot count, not `(start_id, count)`.
- `M.get_pool_buffer` resolves slot -> real bufnum before writing.
- C++ side: `SuperColliderManager::getEnvBufId`, the `/envBufMap` handler, and
  the `getEnvBufId` FFI binding.

*(Written from the code after the fact — correct the framing if the motivation
was something other than the bufnum-collision risk.)*

---

## 2026-07-25 (c) — sc: `spawn` no longer silently ignores a mis-spelled SynthDef

`M.spawn` reads `params.def`, but its own docstring documented the key as
`name`. Six call sites across `proj/sc-dev/sc-1.lua`, `sc-2.lua` and `sc-3.lua`
followed the docstring and passed `name = "sineSlider"` — so `params.def` was
nil, the `or "default"` fallback kicked in, and those spawned SuperCollider's
`default` synth instead. Silently: the cue looked correct and the wrong synth
played.

- Fixed all six call sites to `def = "sineSlider"`.
- Fixed the docstring, which was the source of the mistake.
- `spawn` now warns instead of falling back quietly. A `name` key is accepted
  and used, with a red warning pointing at `def`, so existing cues recover
  rather than break; a missing SynthDef entirely still warns before using
  `"default"`. This matches `spawn_persistent`, which already errored loudly on
  a missing `def`.

Found while converting `cue_3.lua` to the wrapper in (b) below.

---

## 2026-07-25 (b) — Sequencer: **breaking** API cleanup

Follows the entry below, which added the composition layer while keeping the
old surface intact. With the original file recoverable
(`git show HEAD:lua-lib/lib/Sequencer.lua`), the back-compat layer was dropped
in favour of one coherent interface. Both consumers — `proj/basic-test/cue_3.lua`
and `proj/basic-test/cue_seq_test.lua` — were migrated and verified.

### Breaking: metadata keys are now `_`-prefixed

Keys beginning with `_` are the sequencer's; everything else is payload and is
never touched.

| Was | Now |
| --- | --- |
| `dur` | `_dur` |
| `easeFn` | `_ease` |
| `val`, `phase`, `idx`, `EasedPhase`, `scaled_t` injected into payloads | gone — the cursor result carries them as separate fields |

This removes the collision that made a SynthDef argument named `dur` silently
change a sequence's length. `Sequencer.isMeta(k)` and `Sequencer.payload(event)`
are provided for filtering when splatting an event out as OSC —
`cue_seq_test.lua`'s `addr ~= "dur"` special case is gone.

`_ease` is also no longer stringly-typed: a cursor picks it up automatically, so
`ease = "easeFn"` becomes nothing at all. The cursor's `ease` option is now
strictly a function, used as the fallback when an event has no `_ease`.

### Breaking: the legacy lookup family is removed

Removed: `update`, `lookup`, `lookupInterp`, `lookupInterpClipTime`,
`lookupInterpTimeClipRetrigger`, `triggerLoopLock`, `getEvents`,
`getEventsFast`, `unwrapEvent`, `phraseLangLookup`, `phraseLangLookupIDX`.

Replaced by two calls that share one result shape:

- `seq:at(t, opts)` — stateless one-off query, binary search, O(log n).
- `seq:cursor(opts):at(t)` — stateful playhead, O(1) amortized, plus
  `changed`/`wrapped`.

`unwrapEvent` is gone because the `{val=, phase=}` wrapper no longer exists —
`event` is always the event. This also retires the three-different-return-shapes
problem and the `getEventsFast` aliasing hazard on the default path.

`phraseLangLookup`/`phraseLangLookupIDX` are now `Sequencer.phraseLookup` /
`Sequencer.phraseLookupIDX` (module functions; they never used `self`).

### Added

- **`Sequencer.fromSteps(step, events)`** — lays entries out end to end, each
  advancing the timeline by its own `_dur` and falling back to `step`. `step` is
  a *default, not a grid*, so rhythms can be uneven: a dotted note pushes what
  follows it, a bare number is a rest of that length, and `false` is a rest of
  one step. Because every event ends up with a `_dur`, the result loops and
  concatenates flush — which removes the footgun that produced
  `loopDur = 8 * step` in `cue_3.lua`. For explicit absolute times,
  `:from_array` is unchanged.
- **`seq:mapTimes(fn)`** — remaps event times (swing, humanize, warping);
  returning nil drops the event, and collisions shallow-merge.
- **`seq:at(t, opts)`** — stateless lookup, described above.
- **`Sequencer.isMeta(k)` / `Sequencer.payload(event)`** — metadata filtering.

### Migration

```lua
-- before
local seq = Sequencer:new()
seq:from_array({ { time = 0, note = 60 }, { time = 0.1, note = 64 } }, "time")
local loopDur = 2 * 0.1
-- in update():
local t = cueTime % loopDur
local res = seq:update(t)
if res and cue.last_idx ~= res.idx then
    cue.last_idx = res.idx
    local evt = Sequencer.unwrapEvent(res.event)
    ...
end

-- after
local seq = Sequencer.fromSteps(0.1, { { note = 60 }, { note = 64 } })
local play = seq:cursor{ loop = true }
-- in update():
local res = play:at(cueTime)
if res and res.changed then
    local evt = res.event
    ...
end
```

Other substitutions: `seq:lookupInterp(t, "easeFn")` →
`seq:at(t, { interp = true })` with `_ease` on the events;
`seq:triggerLoopLock(trig, t)` → `cursor{ oneshot = true }` plus
`cursor:trigger(t, opts)`; `seq:lookupInterpClipTime(t)` →
`cursor{ interp = true, clip = true, resolve = true }`.

### `cue_3.lua` now goes through the `lib.sc` wrapper

It was hand-rolling SuperCollider messages — three `sc:allocBuffer` calls, three
raw `/sc/NN/b_setn` sends, and a literal `/sc/NN/s_new` — with hardcoded
sequence numbers in the OSC addresses. That is now one `sc_lib.spawn` call:
table-valued args are written to **pooled** buffers and passed to the synth as
buffer numbers, which is what the wrapper exists for and avoids the async
`/b_alloc` race its own comments warn about. Address ordering is handled by the
wrapper's counter instead of being typed in by hand.

While converting, the node duration hint went from `sc:nextID("seq_grain", 1)`
to `duration = 300`. That argument is `durationMs`, but it matters less than it
first looks: reclamation is driven by `/n_end` from scsynth, so with
`doneAction: 2` the synth releases its own ID and buffers when the envelope
ends. The Janitor is only the fallback for a *lost* `/n_end`, and it does not
send `/n_free` — it just reclaims client-side IDs and buffer reservations after
`duration` + a 500 ms safety margin. So `1` meant "recycle this ID ~501 ms after
spawn if nothing was heard back", which was harmless for a ~130 ms envelope;
`300` is simply a less tight margin. Not the unit bug it resembles.

### Verified

Both cues were driven through a stubbed engine (`sc`, `printc`, output bundle)
rather than only parsed: `cue_3.lua` fires exactly 24 triggers over 3 cycles of
its (now uneven) pattern, emits only wrapper-generated `/sc/<n>/…` addresses
with none hardcoded, and ignores non-timer sources; `cue_seq_test.lua` emits its
state changes at 0/1/2/3/4s with no metadata leaking into OSC addresses.
`test_sequencer.lua` was rewritten for the new API — 104 assertions covering the
metadata namespace, uniform and non-uniform `fromSteps`, `mapTimes`, stateless
`at`, and cursor behaviour. `sequencer_examples.lua` is now 17 demos.

---

## 2026-07-25 (a) — Sequencer: composition layer, cursors, bug fixes

> Historical: this entry predates the metadata rename above. Where it says
> `dur` and `easeFn`, current code uses `_dur` and `_ease`, and the legacy
> methods it preserved were removed in 2026-07-25 (b).

Motivation: sequence-building logic lived in the cues rather than the library.
`cue_3.lua` and `cue_seq_test.lua` both hand-rolled step-change detection, and
`cue_3.lua` additionally hand-rolled looping (`cueTime % loopDur`) — the library
had retrigger logic, but only welded onto the interpolating path, so a discrete
step-trigger loop had to be rebuilt at the call site.

Everything below is additive. All pre-existing methods still work and are
covered by tests; no cue changes are required.

### Added — combinators

Sequences are now composable as values. Each of these is **pure**: it
deep-copies events and returns a *new* `Sequencer`, leaving the receiver
untouched, so a phrase can be built once and reused in larger forms without the
pieces aliasing each other.

| Method | Effect |
| --- | --- |
| `seq:shift(dt)` | offset all events in time |
| `seq:scale(f)` | stretch/compress time (scales `dur` too) |
| `seq:slice(t0, t1)` | extract `[t0, t1)`; chain `:shift(-t0)` to rebase |
| `seq:map(fn)` | transform payloads; return `nil` to drop an event |
| `seq:filter(fn)` | keep events matching a predicate |
| `seq:reverse()` | mirror in time about `duration()` |
| `seq:concat(b, …)` | play back to back, offset by each `duration()` |
| `seq:merge(b, …)` | layer on a shared timeline; same-time events shallow-merge |
| `seq:repeatN(n)` | repeat end to end |

`concat` and `merge` also work as module functions
(`Sequencer.concat(a, b, c)`).

**`dur` defines where a sequence ends**, and therefore how the combinators space
things. `duration()` is the largest `time + dur` across all events. An 8-step
0.1s pattern ends at 0.7 unless its events carry `dur = 0.1`, in which case it
ends at 0.8 — which is what makes it loop and concatenate on the beat. Verified
that with `dur` set, the endpoint survives every combinator with no extra
bookkeeping: `repeatN(3)` → 24 events / 2.4s, `concat` → 16 / 1.6s, `slice` and
`filter` both correct.

> An explicit `period` field was prototyped for this and **removed** — `dur`
> already carries the endpoint, and it travels with the events automatically
> instead of needing propagation through nine combinators.

### Added — cursors (playheads)

`seq:cursor(opts)` returns an independent playhead holding all per-reader state,
so one sequence can feed several readers — audio and visuals at different
offsets or rates — without them interfering.

This collapses the previous six lookup methods (a sparse, arbitrary slice of
their own cross product) into one call whose behavior is set by orthogonal
options: `interp`, `ease`, `loop`, `clip`, `oneshot`, `resolve`, `resolveArgs`,
`rate`, `offset`, `copy`.

`cursor:at(t)` returns `nil`, or **one** normalized result shape:

```lua
{ idx, event, phase, changed, wrapped, t }
```

- `event` is always unwrapped — no `{val=, phase=}` wrapper to handle.
- `changed` is true only on the tick the active step changed. This is the
  discrete-trigger primitive both cues were reimplementing.
- `wrapped` is true on the tick a loop came around.

Also: `cursor:trigger(t, opts)` (one-shot playthrough, replacing
`triggerLoopLock`, with `scalar` and `callback`), `cursor:reset()`,
`cursor:set(opts)`, `cursor:isPlaying()`.

The `cue_3.lua` scenario now runs as `pat:cursor{ loop = true }` with no
`cueTime % loopDur` and no `last_idx` tracking — verified at exactly 24 steps
over 3 cycles with no drift.

### Added — misc

- `Sequencer.unwrapEvent(event)` — unwraps the `{val=, phase=}` wrapper the
  legacy methods return. Both cues had this check inline; now shared.
- `seq:setEvent(t, ev)` / `seq:removeEvent(t)` — mutate `times` while keeping
  the derived `sortedTimes` index in sync.
- `Sequencer.phraseLookup` / `Sequencer.phraseLookupIDX` — module-level forms of
  the phrase-language lookups, which never used `self` and previously forced you
  to construct a dummy instance. The `:phraseLang*` methods remain as aliases.
- `Sequencer:new{ times = … }` now indexes automatically; `:init()` is only
  needed after writing into `seq.times` by hand.

### Fixed

- **`callAllFunctions` dropped `args` in recursion**, and no call site ever
  supplied it — generator functions in event tables always received `nil`. Now
  threaded through, and reachable via the cursor's `resolveArgs`.
- **`duration()` only inspected the last event's `dur`**, so an earlier event
  with a long `dur` under-reported the end. Now takes the max of `time + dur`
  across all events — which is also what makes `slice`/`filter` land correctly
  when they drop the final event.
- **`easeFn` crashed the clip/loop/retrigger paths.** `callAllFunctions` invoked
  every function-valued field, including an `easeFn` that survived
  interpolation, calling it as a generator. It's now treated as the reserved key
  it is.
- **`lookupInterp` crashed on scalar events** (`attempt to index a number
  value`) when a time key held a non-table. Now returned as-is.
- **Combinator time arithmetic left float dust.** `reverse` computed
  `0.8 - 0.7 - 0.1` = `-1.1e-16` rather than `0`, so the resulting key no longer
  matched the time you'd look it up by. Computed keys are now snapped to
  nanoseconds — far below any musical resolution, and it lets abutting events
  collide (and therefore merge) as intended.
- **`phraseLookup` at `phase == 1.0`** indexed one character past the end and
  silently fell through to `default`. Now clamped.

### Docs and tests

- `lua-lib/lib/examples/sequencer_examples.lua` — 14 runnable, engine-free demos *(at the time; rewritten in (b), now 17)*
  organised as Building / Composing / Playing / Phrase language / Legacy API.
  Run with `luajit lua-lib/lib/examples/sequencer_examples.lua`.
- `servers/tests/lua/test_sequencer.lua` — ~80 assertions *(at the time; rewritten in (b), now 104)* covering combinators,
  cursors, and back-compat for every legacy method. Standalone, not yet wired
  into `cvgl_tests`; exits non-zero on failure:
  `luajit servers/tests/lua/test_sequencer.lua`.

### Known, deliberately unchanged

- `getEventsFast` (and therefore `:update()`) returns a **live reference** into
  `seq.times`; mutating a returned event corrupts the sequence. Copying would
  defeat the method's purpose — the cursor's `copy = true` is the safe path.
- The legacy lookup family still returns three different result shapes.
- Reserved keys still share the user's payload namespace (see below).

---

## Future improvements

Roughly in priority order within each group. Items resolved by the
2026-07-25 (b) entry have been struck from this list.

### Ergonomics

1. **`seq:quantize(grid)`** — snap events to a musical grid. Pairs naturally with
   the nanosecond snapping already in the combinators, and would cover the
   "round rather than floor" trap that `t / step` division sets for callers
   writing their own `filter` predicates.
2. **A `snapshot()` helper on cursor results.** `at()` reuses its result table
   between calls, and the default `event` is a live reference into the sequence.
   Needed if you want to hold a result across ticks; `copy = true` covers the
   event but not the result wrapper.
3. **Audit the other cues for hand-rolled SC messages.** `cue_3.lua` was
   building `/b_setn` and `/s_new` by hand with literal `/sc/NN/` prefixes when
   `lib.sc` already covers that. Worth a sweep for the same pattern elsewhere —
   `grep -rn '"/sc/' proj` is the quick check.

### Performance

4. **The `interp` path deep-copies the source event every tick.** At the 1000Hz
   clock rate that's real GC churn. It could interpolate into a reusable scratch
   table when `copy = false`, the way the result table already is.
5. **`duration()` is recomputed on every `Cursor:at`** when looping or clipping,
   and it scans all events. Worth caching on the sequence and invalidating in
   `init()`.

### Coverage and follow-through

6. **Run the migrated cues against the real engine and SuperCollider.** They
   were verified against a stubbed `sc`/output bundle
   (`servers/tests/lua/test_cues_basic.lua`), which confirms the sequencing
   logic and OSC shape but not the actual synth behaviour.
7. **The Janitor is not well covered by tests**, and is easy to misread — two
   docs described it as force-freeing stuck synths, which it does not do (it
   sends no `/n_free`; it only reclaims client-side IDs and buffer reservations
   when `/n_end` goes missing). Worth a test that a node whose `/n_end` never
   arrives has its ID returned to the pool after `duration` + 500 ms, and one
   that the normal `/n_end` path reclaims linked buffers. Note pool buffers
   (`get_pool_buffer`) are *not* tracked in `nodeResources`, so the Janitor's
   buffer reclamation doesn't apply to them at all.
8. **Wire `test_sequencer.lua` into a runner** — either into the `cvgl_tests`
   binary or a standalone `make test-lua` — so it isn't only run by hand.
9. **Give the other lib modules the same treatment.** `ScalePlayer`,
   `RandomWalk`, `WFS`, and `KeyboardTracker` have no examples and haven't been
   reviewed for composability.

### Resolved

- ~~Reserved keys collide with event payloads~~ — metadata is `_`-prefixed.
- ~~Legacy lookup family / three return shapes~~ — removed in favour of
  `seq:at` and `cursor:at`.
- ~~`getEventsFast` aliasing hazard~~ — method removed; `copy` opt on cursors.
- ~~Step-pattern constructor~~ — `Sequencer.fromSteps`.
- ~~`map` can't remap time~~ — `seq:mapTimes`.
- ~~O(n) `seqLookup` scan~~ — `seq:at` binary-searches; cursors walk in O(1).
- ~~Migrate the cues~~ — both done and verified.
