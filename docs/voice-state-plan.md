# Voice state over a Sequencer — note-on / sustain / note-off

> **Superseded:** `Sequencer`, `Cursor` and `Voices` were removed and replaced by `lib.Sequence` and
> `lib.Tracker` (`seq:tracker{}`; see `docs/sequence-redesign-plan.md` and the header of
> `lua-lib/lib/Tracker.lua`). This document is kept as the history of the design.

**Status:** landed as `lua-lib/lib/Voices.lua` (since replaced by `lib/Tracker.lua`), used by `lua-lib/lib/SvgScore.lua`
(see "As built" at the end). The text below is the design as written; where it says
"member", the code says "event" (see "As built").

**Driver (superseded 2026-09-19):** `lib/SvgScore.lua` + `proj/svg-score-player/score.lua` now
play the export through `lib.sc` — `docs/score-to-sound.md`. What follows is the state when this
was written: `proj/svg-score-player/score-1.lua` prints events but cannot play them. It needs
to know when an event is new, when the playhead leaves it, and how to drive a bezier curve
without resending its table every tick.

---

## 1. Why a Cursor is not enough

The Cursor stays underneath and keeps its whole job — `loop`, `rate`, `offset`, `wrapped`,
`oneshot`/`trigger`, and the sequence-local time. None of that gets rewritten. What it cannot
carry is note **state**, and the score says why. Measured on
`proj/svg-score-player/exported-score.lua` (from `svg-parse-to-data`'s `system-test.svg`):

| fact | number |
| --- | --- |
| events / members | 52 / 77 |
| members **outliving the gap to the next event** | **43 (56%)** |
| max members sounding at once | 10 |
| max members in one event | 4 (note + slur + hairpin + curve) |
| member types | note 57, curve 7, dynamic 5, hairpin 5, rest 2, slur 1 |

So:

- **An event is a simultaneity, not a voice.** `Cursor.changed` fires once for an event whose
  `events` array holds four members with four different lifetimes.
- **`changed` moving to the next `idx` is not a note-off.** Deriving `-1` from it cuts 56% of
  the notes short.
- **`Cursor.delta` is the gap to the next onset** — a different number from a member's
  `duration`, and a chord's members disagree with each other about it (a tied note beside an
  untied one), so no single per-event number could be right.
- **Voices overlap** (up to 10). One active `idx` cannot represent that.

Lifetime is a **member**-level fact. That is the gap, and it is the whole gap.

## 2. Shape: `1` new / `0` sustaining / `-1` ended

The composer's existing convention, adopted directly. One list, one loop:

```lua
for _, v in ipairs(voices:at(cueTime)) do
    if     v.state ==  1 then v.data.node = spawn(v.member, v.dur)
    elseif v.state == -1 then release(v.data.node)
    else                      drive(v.member, v.phase) end
end
```

A voice record is one **member** with a lifetime: `state`, `member`, `event`, `t0`/`t1`/`dur`,
`phase` (0..1 within its **own** span, not the Cursor's segment), `age`, `evIdx`/`memIdx`, and
`data` — an empty table created at `1`, handed back untouched every tick, dropped after `-1`.
That is where the node id and the prebuilt `Lookup` live.

The returned list is grouped **`-1`, then `0`, then `1`**, so a caller with a fixed voice pool
can free a slot and reuse it in one pass.

### Lifetime rules, in order (overridable)

| member has | span |
| --- | --- |
| `duration` (a length) | `[t0, t0 + duration]` |
| `endTime` (absolute — hairpin, slur) | `[t0, endTime]` |
| neither | a **point**, `dur == 0` |

### The invariant

**Every voice sees `1` exactly once, then `0` on each tick it sustains, then `-1` exactly
once.** No guards at the call site; a node cannot leak. Three consequences, all deliberate:

- A voice the playhead **jumps clean over** in one tick still gets `1` on that tick and `-1` on
  the next, rather than vanishing. One tick of latency on a burst, against never leaking a node.
- A **point** (a `dynamic`) gets `1` then `-1` with `dur == 0`. Act on the `1`, ignore the `-1`.
  Folding it into the invariant beats a second one-shot list to remember.
- On a **backward seek**, everything sounding gets `-1` first, then whatever *covers* the new
  time gets a fresh `1` — so scrubbing lands you inside the notes sounding there. Points are
  **not** re-fired on a seek (re-triggering every dynamic while scrubbing is noise).
  `onSeek = false` waits for the next real onset instead.

**Two cases this bullet originally swept in with the seek, and neither is one** (found while
building; `Voices.lua`'s header is the current statement of both):

- A **wrap** is continuous playback across the modulus, not a jump. Treated as a seek it drops
  the cycle's unreached tail *and* every point at the top of the cycle — so a looping score's
  downbeat dynamics fire once and never again. A wrap flushes the tail (admitted `_expire`,
  since its `t1` lies past the wrap and ordinary expiry can never reach it) and then restarts
  the forward window from index 1.
- A tick whose cursor reads **nil** parks the playhead *outside* the sequence; the next real
  reading is a forward resume, not a jump. Read as a seek it loses every member that both
  started and ended in between — measured at **4 of 77 voices** on the real score swept from
  `t = 0` at a `3.0` tick, which breaks the invariant outright. `parked` is checked **before**
  `wrapped`, since a nil tick still advances the Cursor's cycle counter and a parked playhead
  has no tail to flush. What stays a seek: a genuine backward jump, and a fresh `Voices` first
  read mid-score.

Built from a **span index**, not from `changed`: a span sweep is exact under a skipped frame, a
seek and a wrap, none of which an edge-triggered flag survives. `stepQueue` is not needed.

## 3. This layer takes no position on how a voice is performed

The composer's decision (2026-09-06), and it is what fixes the boundary: *"some events will
have layers running that affect other parameters — spawn then update some parameters as the
voice sustains; other times it might be a single send to SC with buffer envs to be all
performed there — this is a case by case decision."*

So the spawn strategy is **per-event** and cannot be central. `Voices` delivers state + phase +
`data` and decides nothing. A fire-and-forget voice has no tick handler and sends nothing on
`-1`; a sustaining one reads the `0` ticks it was already getting for free. The player gets a
**dispatch table keyed by member `type`**, each entry `{ on = fn, tick = fn?, off = fn? }` —
`tick`/`off` absent means fire-and-forget, at zero cost.

Relevant server-side fact: `~phraseLib.phrase` is duration-driven — `dur` runs the phasor,
`gate` falls past phase 1, `driverGate` carries `doneAction: 2`. **Spawning with `dur` already
is note-on + note-off.** The Lua `-1` then earns its place for the other cases: cutting voices
on stop/seek/loop, synths that don't self-terminate, and ending per-tick parameter drives.

## 4. Curves — the table is built once per voice, never per tick

A curve member's lifetime is its stave's span, so it is a voice like any other; no second
mechanism. Composer's choice: **build the Lua path now, leave the server path as a documented
second branch.**

- **Now (Lua):** `Lookup:new(member.lookup)` once — at cue load, since the score is static and
  there are 7 curves — stashed on `v.data`. Per tick, `lk:at(v.phase).y` → send **one float**.
  The bezier table never crosses the wire.
- **Later (server):** at `state == 1` only, `sc_lib.spawn{ buffers = { bezierBuf =
  member.lookup.bezier } }` — pooled against the node, freed with it — and then send nothing
  per tick; `BezierEnv`/`BezierXY` runs from its own phasor at audio rate. Needs the UGen wired
  into a SynthDef.

### TODO — a 2D readout for `Lookup:at()` on an `xy` path

`Lookup:at()` on a bezier always runs `_bezierSolveY` — **y solved as a function of x**. For
`path_mode = "xy"` (`traj-frame-4`, which doubles back in x) that is an *envelope* reading of a
*trajectory*, not the 2D point at arc length, and `Lookup.lua` has no 2D readout. The 5 `env`
curves are fine; the 2 `xy` ones are **skipped by `score-1.lua` with a printed reason** until
this exists.

Careful with the word: `Lookup:at()` already **reports `mode = "xy"`**, and that is a different
thing entirely — it means the `x`/`y`-array *representation*, where phase reads in `x`'s own
units. What is missing is a 2D *readout*, on either representation.

The fix looks small and local. `_bezierStep` (`Lookup.lua` ~line 412) already resolves the
segment index `i` and the local phase `u` before it solves; an `xy` path needs the cubic
evaluated at `u` directly, returning both coordinates and doing **no solve at all**. Open
questions before building it: what carries the second coordinate out (`r.y` is one float —
a sibling `r.val2`/`r.y`, or a `{x, y}`?), and whether the caller declares 2D per Lookup (an
option, from `path_mode`) or per call. Related: the known `_bezierSolveY` divergence at
`x'(0) = 0` (unbracketed Newton, 4 iterations) — see `svg-parse-to-data`'s `PLAN.md` A3;
a 2D readout sidesteps it for `xy`, and leaves it standing for `env`.

## 5. Where it lives

Its own module, `lua-lib/lib/Voices.lua`, reached as **`seq:voices{}`** — a factory on
`Sequencer` alongside `seq:cursor{}`, with `Sequencer.Voices` exported the way
`Sequencer.Cursor` and `Sequencer.Lookup` already are. That is "wrapped into the Sequencer" at
the API surface, without putting one exporter's field names (`events`, `duration`, `endTime`)
inside `Sequencer.lua`, which is a general container — they stay options.

No require cycle: `Voices` takes a sequence *instance* and calls `seq:cursor()` as a method, so
it never requires `Sequencer`.

### Options (`:new` / `seq:voices`)

`catchUp = false` (added 2026-09-06, the composer's ask) declines a span the playhead has
already LEFT when the forward window reaches it — a frame hitch, a loop's unreached tail, or
playing in from before the first event. What still fires keeps the invariant exactly; there is
simply less of it. Starting mid-piece needs **no** option: the first tick of a fresh `Voices`
is a seek, which already admits only what is sounding there.


| option | default | meaning |
| --- | --- | --- |
| `members` | `"events"` | key holding the member array on an event |
| `duration` | `"duration"` | key holding a member's own length |
| `endTime` | `"endTime"` | key holding a member's absolute end |
| `span` | — | `(member, t0, event) -> t0, t1`. Full override; `nil` drops the member |
| `filter` | — | `(member, event) -> boolean`. Cheaper way to drop members |
| `onSeek` | `true` | resume mid-note after a discontinuity |
| `cursor` | `{}` | passed straight to `seq:cursor{}` — loop, rate, offset, clip, oneshot |

An event with **no** member array is treated as one member, so a `fromSteps` or hand-built
sequence gets lifetimes too rather than silently indexing nothing.

## 6. Build order

1. **DONE** — **`lua-lib/lib/Voices.lua`**: span index + the `1/0/-1` sweep. The untracked draft
   was rewritten against §2's invariant, plus the wrap and parked corrections recorded there.
2. **DONE** — **`Sequencer:voices(opts)`** + `Sequencer.Voices` export in `lib/Sequencer.lua`.
3. **DONE** — **`servers/tests/lua/test_voices.lua`**, headless: `luajit
   servers/tests/lua/test_voices.lua` from the repo root. 107 checks, sections A–J. Covers the
   invariant at four tick rates on a hand-built sequence and three (0.05 / 0.37 / **3.0**) on
   the real `exported-score.lua`; the coarse jump; wrap, backward seek, `onSeek = false`, and
   the parked resume including its `wrapped` collision; points; grouping; the `data` stash; and
   the §1 counts (52 events, 77 spans, max 10 concurrent).
4. **DONE (printing, no SC yet)** — **`proj/svg-score-player/score-1.lua`**: the per-`type`
   dispatch table (§3) over `note` / `rest` / `dynamic` / `hairpin` / `slur` / `curve`, each
   `{ on, hold?, off? }`; `env` curves build their `Lookup` once at the `1` and stash it on
   `v.data`, `xy` curves print a skip reason (§4's TODO). Working knobs at the top:
   `START_BEAT`, `CATCH_UP`, `LOOP`, `BPM`. Run it headless with
   `luajit proj/svg-score-player/drive.lua [seconds] [fps]` — no engine, no OSC, no SC.
   Still to do here: the SC sends themselves, and `sinewave`'s notes (`freq_mode = 1` takes
   MIDI directly, `dur` in seconds).
5. **DONE** — **`lua-lib/lib/examples/sequencer_examples.lua`**: section 6, `voices_lifetimes`
   and `voices_pool`, both in `run_all`.

## 7. Not in scope here

The **beats → seconds** conversion. `score-1.lua` hardcodes `BPM = 50` as a placeholder; the
page states its own tempo and it does not reach the `.lua` yet. That is `svg-parse-to-data`'s
`PLAN.md` **P1**, which also has to decide *which clock a measure's time comes from* — a
measure carries `startX`/`endX` but no `time`. Independent of this work; both are blocked on
the composer, not on each other.

---

## As built

- **Names.** The export's data is `{ {time=, events={ {type="note", ...}, ... }}, ... }`, and the
  code reads each inner entry as an *event*. So where this document says "member" the code says
  **event**, and where it says "event" (the simultaneity) the code says **onset**. A voice record
  carries `event`, `onset`, `index` (position within the onset) and `key = "<onset>:<index>"`; the
  `members` option is `events`; `span(event, t0, onset)` and `filter(event, onset)`. An onset is
  one `Sequencer` event, so a `Sequencer`'s own word "event" is unchanged.
- **Measurements behind the header's rules.** On the real export, 43 of 77 events (56%)
  outlive the gap to the next onset and up to 10 sound at once, which is why `changed` is not a
  note-off (§1). A parked playhead read as a seek lost 4 of 77 voices, which is why a nil cursor
  reading sets `parked` and the next reading runs the forward window from index 1, ahead of the
  wrap branch (§2, The invariant).
- **Why not inside `Sequencer.lua`.** The exporter's field names (`events`, `duration`,
  `endTime`) stay options of `Voices`, so the container does not take on one exporter's
  vocabulary. `seq:voices{}` is the entry point, the way `seq:cursor{}` is.
- **Where each thing is documented.** Options in `---@class VoicesOpts`, record fields in
  `---@class VoiceRecord`, the invariant and the wrap/seek/parked rules in the header of
  `Voices.lua`. `:live(pred)` and `Voices.phaseAt` have their own docstrings.
