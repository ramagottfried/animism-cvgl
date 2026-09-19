# score-to-sound.md — from a drawn score to synth parameters

The layer between `lib/Voices.lua` and `lib/sc.lua`. `Voices` says *which members are sounding
right now*; `sc_lib` says *how to spawn and drive a synth*. This document says how a `hairpin`
drawn across five notes becomes an amplitude — and, first, what a cue has to write to make that
happen.

Companion reading: `svg-parse-to-data/REFERENCE.md` §3 (the voice record, the 1/0/-1 invariant,
the three phases) is the authority for what a member carries. This file does not restate it.

**Status (2026-09-19):** built. `lua-lib/lib/SvgScore.lua` is the library, `proj/svg-score-player/score.lua`
the cue, `servers/tests/lua/test_svgscore.lua` the resolver test (71 assertions, `luajit` from the
repo root). Verified headless under `drive.lua`: all 59 spawns on `system-test.svg` carry the same
amp envelope `score-2.lua` computed, except where a dynamic *steps* inside a note — see §2.2, where
the library is right and `score-2` was not. Nothing has been heard through a booted server yet.
The module is `SvgScore`, not `Score`, so the name says what it reads. Build-order steps 1–3 are
done; §4.2 and §4.4 remain.

---

## 1. The cue

A cue decides three things: **which score**, **which instrument is which synth**, and **what the
drawn dynamics mean**. Everything else is resolved for it.

```lua
local SvgScore = require("lib.SvgScore")
local cue = {}

-- instrument -> synth. The score names the instrument; this decides what it IS.
local ORCH = {
    fl  = { def = "sinewave",   args = { freq_mode = 1 }, send = { encoded = 1.0, reverb = 0.2 }, curves = { breath = "lpFreq" } },
    cb  = { def = "sinewave",   args = { freq_mode = 1 }, send = { encoded = 1.0, reverb = 0.1 } },
    foo = { def = "noiseSynth", send = { encoded = 1.0 }, curves = { env = "lpFreq" }, amp = 0.6 },
    mod = { def = "noiseSynth", send = { encoded = 1.0 }, curves = { env = "lpFreq" }, amp = 0.6 },
}

-- what the drawn dynamics mean, for these synths
local DYN = { ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0 }

local player

function cue.init(output)
    player = SvgScore.load("exported-score"):player{ orch = ORCH, dyn = DYN }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    if source == "timer" then player:tick(output, cueTime, analysis) end
end

function cue.close(output) player:stop(output) end
return cue
```

That is a complete, playable cue. `SvgScore.load` reads the export and its `-info.lua` sidecar
(tempo); `:player{}` drives `Voices` over it and, at each note's onset, builds the
`sc_lib.phrase` from the ORCH entry and spawns it.

### 1.1 `ORCH` — instrument → synth

Which synthdefs exist, which args they take and which mix sends are live are **engine state**,
and change independently of the drawing. The score names the instrument and states its
technique; `ORCH` decides what that instrument *is*. Per entry:

| key | meaning |
| --- | --- |
| `def` | the SynthDef the instrument spawns |
| `send` | the `sc_lib.mix{}` table for its `outAmpBuf` |
| `curves` | alias from a drawn curve's name to a synth arg. **Only needed for a page drawn before the name-is-the-param convention** (§2.3): a curve named `lpFreq~` needs no entry |
| `amp` | a fixed level for a voice that carries no dynamics track (a curve-only voice) |
| `args` | plain extra spawn args, merged into every spawn of this instrument — `{ freq_mode = 1 }` is how `sinewave` is told its `freq` is MIDI. Added while building: the def's own flags are engine state like `def` and `send`, and without a place for them the §1 cue played `sinewave` at 53 Hz |
| `legato` | slur → one node (§4.4, not built). An interpretation, so it is per instrument |

Anything else the cue puts on an entry is carried through untouched and reaches its handlers as
`r.orch`, so a piece can hang its own per-instrument facts here without the library knowing.

A stave's `meta` label — Lua source carried verbatim in the export — stays the escape hatch for
mapping that is genuinely *score* state (a curve's output range, one curve driving two args).

### 1.2 `DYN` — the dynamic vocabulary

`DYN = { p = 0.2, f = 0.7, … }` lives in the cue, not in the library and not in the score.
`Voices` and `Sequencer` deliberately know no field names, and the parser carries dynamic strings
verbatim on purpose because a number is instrument- and synth-dependent. A string the table does
not have is warned about at load and ignored. `DYN.mf` is the level a note reads when nothing has
been authored by the time it asks.

### 1.3 Handlers — overriding what the player does

The player dispatches every member's `1` / `0` / `-1` to a handler table keyed by member type,
`{ note = { on=, hold=, off= }, curve = {…}, … }`, the same shape `score-1`/`score-2` use today.
**The library ships the defaults; the cue replaces any it wants to.** The defaults are generic —
`note.on` spawns the ORCH def with the resolved params; `note.off` frees a **persistent** note
whose key is still registered — the release for a note the realtime context kept alive past its
baked `dur` (a longer `dur` set from `hold`, a looping def). A note that ended itself has had its
key reclaimed on `/n_end` and is left alone, and a transient note is never touched. A tail (an
l.v., a fade) is an `off` override with `sc_lib.release` on `r.key`; `hold` does nothing — and anything that reads as *this piece's* interpretation goes in the
cue's own table. The table is an argument to `:player{}`, so it is per cue, per piece.

```lua
player = SvgScore.load("exported-score"):player{
    orch = ORCH, dyn = DYN,
    handlers = {
        note = {
            on = function(v, r, output)
                r.params.pan = sc_lib.param(mouseX())      -- one decision, then the default spawn
                SvgScore.handlers.note.on(v, r, output)
            end,
            hold = function(v, r, output, analysis)        -- live mapping onto a sounding note:
                sc_lib.set_persistent(output, { key = r.key, args = {
                    amp = sc_lib.param{ offset = analysis.flow, scale = 1 },  -- shifts the baked crescendo (§2.4)
                } })
            end,
        },
        slur = { on = function(v, r) print("slur", r.inst, v.t0, v.t1) end },
    },
}
```

What makes this light is that a handler receives **resolved** material, not a raw member. `v` is
the `Voices` record (`t0`, `t1`, `dur`, `phase`, `state`, `member`, `data`); `r` is what the
player resolved before calling anyone:

| `r.` | |
| --- | --- |
| `inst` | the instrument name |
| `orch` | its ORCH entry, verbatim |
| `params` | the synth args as `sc_lib.param`s — `freq`, `amp` sliced from the expression BPF (§2.2), every context curve sliced under its arg name (§2.3). A handler edits this table before spawning |
| `dur` | the note's duration in **seconds** (§2.5) |
| `key` | the persistent key, set only when the instrument is spawned persistent |
| `role` | for a `curve`: `"context"`, `"standalone"` or `"xy"` (skipped) |
| `trace` | the source strings §1.4 prints, one per param |
| `member` | the raw member, same as `v.member` |

Members that are consumed at load — `dynamic`, `hairpin`, a context `curve` — have **no default
handler**: by the time the player is ticking they have already become part of a note's `amp` or
`lpFreq`. A cue may still attach one, to trace what was authored where, as `score-2` does.

**A `note.hold` override is what makes the instrument persistent.** A handler that sets a
sounding note needs a key to set it by, so the player spawns with `spawn_persistent` for any
member type whose handler table has a `hold`, and `r.key` is filled. Without one the note is
baked at onset and its `0` ticks are never dispatched (§2.4). No second flag; the library reads
the decision off the handlers table.

### 1.4 Seeing what it resolved

The risk of this shape is opacity — a note sounds wrong and the cue cannot see why. So nothing the
library does is hidden:

- `player{ trace = true }` prints one line per onset naming which source fed which param:
  `on   fl   midi=67 dur=1.200s  freq <- midi 67.00  amp <- expr 0.20..0.70 (3 pts)  lpFreq <- curve breath (sampled 17)`.
  The same strings are on `r.trace`. The full payload is
  `sc_lib.describe(r.orch.def, SvgScore.spawnArgs(r))` — `spawnArgs` builds exactly the args
  table the default `on` spawns (phrase + `outAmpBuf` + the entry's `args`), so `describe`
  reads what will be sent rather than a reconstruction.
- `r` is a plain table. A handler can print it, or hand it to `describe`.
- `SvgScore.handlers.*` are short, exported functions. The override idiom is copy, then edit.
- `score:expression(inst, t)` and `score:curve(inst, name, t)` are public, so a cue can ask "what
  would `fl` be reading right now" from a key press without going through a handler.

---

## 2. The library: `lib/SvgScore.lua` — how it resolves

The score's parameters do not have the same scope as its notes. A dynamic is a point that stays
in force. A hairpin is a span crossing several notes. A drawn curve is a span over a whole stave.
A technique is sticky running state. Meanwhile **sound is made per note** — one spawn, one set of
args. So something has to resolve differently-scoped, overlapping sources into the args of a note
that happens to sit under them. That is what `SvgScore.load` does, once, before anything plays.

### 2.1 What the parser already joined, and what it did not

| kind | joined by | members / fields |
| --- | --- | --- |
| **per-note facts** | the parser, already on the note | `technique`, `articulations`, `slur` roles, marking channels |
| **functions of time** | `SvgScore.load`, here | `dynamic`, `hairpin`, layer `curve` |

The parser joins what is a note's own property and leaves what is genuinely a function of time as
a function of time. So the resolver exists only for the second row, and it is **one operation
for all of it: slice a time function over a note's span.**

`load` scans the raw score array — not `Voices`, which only ever exposes what is sounding at one
instant, while a hairpin's `to` dynamic can sit arbitrarily far past its own tip. Two passes:
first which instruments carry notes at all (a curve's classification in §2.3 depends on it, and a
curve can sit earlier in time than the note that marks its instrument); then the expression
breakpoints, the ramps, and the curve Lookups.

### 2.2 Expression: dynamics + hairpins are ONE breakpoint function per voice

**A hairpin is not attached to notes.** Per voice, the dynamics and hairpins compose into a single
expression BPF over the whole page:

- a **dynamic** is a breakpoint — `{ time, DYN[value] }`;
- a **hairpin** says the segment between two breakpoints **ramps** instead of **steps**, from
  `DYN[from]` at its own `time` to `DYN[to]` at its `endTime`; where `from`/`to` is nil the
  endpoint is the *hold* reading at that time (the last breakpoint at or before it, ignoring
  ramps — using the full `level()` there would have a ramp's endpoint depend on itself);
- **a ramp's own arrival `(endTime, y1)` is itself a breakpoint.** Without this the hold below has
  nothing to hold, and a note starting after the tip but before the next authored dynamic reads
  the default instead of the value the wedge just arrived at. Found while building `score-2.lua`,
  where the first `cb` note read `{0.5, 0.7, 0.5, 0.5}` — dropping back down after its own
  crescendo.

```
level(t) = a ramp covering t      -> lerp(y0, y1, (t - t0) / (t1 - t0))
           otherwise              -> the last breakpoint at or before t   (hold; a dynamic steps)
           nothing authored yet   -> DYN.mf
```

A note reads its own slice, and because the BPF is piecewise linear the slice is **exact**: the
note's two endpoints plus every breakpoint and ramp edge strictly inside its span, at their true
phases. **A step inside the span takes two points**, the level just before the knot (1e-6 beats
earlier) and the level at it — the envelope buffer interpolates linearly between its points, so a
single point at the knot would turn a subito `p` into a ramp from the previous knot. Found while
testing: on `system-test.svg` a `cb` note's `f` at phase 0.81 was reached by an unauthored 2.2 s
crescendo in `score-2.lua`; the library steps. A slice that is flat within epsilon becomes a scalar param rather than a one-point
envelope. **A hairpin spanning five notes needs no special case**: each note slices the part under
it and the ramps concatenate back into the whole crescendo by construction. A note that begins
before a hairpin and ends inside it gets a slice that is partly flat and partly ramping — which is
correct, and falls out rather than being handled.

This is also what the parser already believes: it emits dynamics and hairpins as a per-voice
*track* rather than as note fields, and states that a hairpin "carries no loudness of its own —
it is a shape between two points".

**`toTime` is not the arrival.** A hairpin's `to` dynamic can sit far past the wedge's tip (up to
12.871 beats, on `system-test.svg`). The ramp arrives at `to`'s value at **`endTime`**, the drawn
tip, and holds flat from there; the `to` dynamic is its own breakpoint at `toTime` carrying the
same value, so the hold is continuous. Ramping all the way to `toTime` would mean the wedge's
drawn end is not where the level arrives, which is not what is drawn.

**A *written* hairpin has no `endTime`** (`cresc.`/`dim.` as text — the parser's P7). Nothing was
drawn to end it, so it carries only `toTime`, and for it `toTime` *is* the arrival, being the
only end the marking has (`svg-parse-to-data/REFERENCE.md` §1.4). The ramp end is therefore
`m.endTime or m.toTime`. `score-2.lua` reads `m.endTime` alone and would raise on the first such
page — none in the harness has one yet. Applied in the library, not in `score-2`.

### 2.3 A layer curve is the same operation

A `curve` member on a voice that **also has notes** (`fl-breath` on `fl`) is a context source, not a
sound. It is sliced over the note's span exactly as the expression BPF is — the only difference is
*how*, and the difference is forced:

- the **expression BPF is piecewise linear**, so a slice is **exact**;
- a **drawn curve is bezier**, so a slice must be **sampled**, because **`sc_lib.param` has no
  bezier form** — its constructor accepts a constant, `offset`/`scale`, or parallel `x`/`y`, and
  `Param:expand` emits only `_offset`/`_scale`/`_interp`/`_timeBuf`/`_valBuf`. The sample count
  is the player's `curveSamples` (default 16), a fidelity knob only.

  Both *ends* of the exact route exist: this repo's `Lookup.lua` performs the packed bezier, and
  `~/Documents/SuperCollider/lib/PhraseLib.scd`'s `makeLookupParam` takes a `bezierBuf` straight to
  `PhraseLookup.ar`. Only the Lua middle is missing — §4.2.

The Lookups are built at load, not at the curve's own `1` tick: `Voices` guarantees order within
one voice but not across voices, so a note can need its context curve before the curve's onset
has been dispatched. A note entirely outside its context curve's stave gets no reading from it
(no param), rather than a clamped edge value pretending to be one.

**Which param a curve drives: the curve's name is the param name.** `amp~`, `lpFreq~`, `rate~` —
the exported `name` is the synth arg, identity mapping, no export change. Explicit authoring over
a heuristic, and it costs nothing at draw time. `ORCH.<inst>.curves` aliases a page drawn before
this convention (`system-test.svg`'s curves are named `breath`, `traj`, `env`).

**A curve on a voice with NO notes is a sound of its own** (`foo`, `mod`), and spawns at the stave's
own time for the stave's duration, its own curve sliced over its full span, at `ORCH.<inst>.amp`.
That test is on the voice, not the member: a voice holding no note members has nothing for its
curve to be a layer *of*.

**`xy` curves have no readout yet.** `Lookup:at()` solves y as a function of x, so a trajectory has
no 2D value. Four of `system-test.svg`'s five `fl` curves are `xy`. Skipped loudly, in both roles.

### 2.4 Two ways to drive a param: baked on the server, or from Lua

A resolved time function can reach the synth two ways, and **the choice is per param, made in
the cue**, not a rule of the library:

| | **server** — bake the envelope into the spawn | **Lua** — read the function each tick and set the node |
| --- | --- | --- |
| how | leave it in `r.params`; `sc_lib.phrase` sends the whole slice as a `_timeBuf`/`_valBuf` pair | a `hold` handler reads `score:expression(r.inst, beat)` / `score:curve(…)` (or live input) and calls `sc_lib.set_persistent` |
| runs on | the server's clock, audio rate, one message | the timer tick, frame rate, one message per tick |
| needs | a phrase param in the def (`<name>_valBuf` …) | a persistent node, and only a plain control in the def |
| use when | the note's whole shape is known at its onset — the notated case | the def has no phrase param for that arg; the score value is to be **combined with live input**; or the cue wants to intervene mid-note |

The server path is the default because the score is static data and `Voices.phaseAt(v, t)` reads
any live voice at an *arbitrary* time — at a note's `1` everything the score says about its whole
future is already available, so the player samples it there and the crescendo runs at audio rate
instead of being nudged at the frame rate. The Lua path is what `hold` is *for*: **realtime
mapping from what the score cannot know ahead** — sensors, analysis, a performer — and it is a
first-class use, not a leftover. Which is why a `hold` handler is the persistence switch (§1.3).

**The two compose on one node, through the existing API.** `sc_lib.param(x)` for a number is
`{ offset = x, scale = 0 }` and expands to `_offset`/`_scale` alone, no buffer (`sc.lua`,
`M.param` / `Param:expand`). So on a note spawned with a baked `amp` envelope:

- `set_persistent{ amp = sc_lib.param(x) }` — scale 0 kills the buffer term: **pins** `amp` at
  `x`, the baked envelope is overridden from here on;
- `set_persistent{ amp = sc_lib.param{ offset = x, scale = 1 } }` — **shifts** the running envelope
  by `x`; `{ scale = s }` alone **rescales** it. The score keeps playing the shape, Lua modulates it.

That is the "combine with live input" row without a mixer stage: bake the notated crescendo,
let a sensor push against it. Nothing here is new machinery; it is what `_offset`/`_scale` were
for (`docs/phrase-param-design.md`).

Consequences:

- a note whose params are all baked is a one-shot spawn and its `0` ticks are never dispatched;
- a note with a `hold` handler is spawned persistent, its baked params still bake, and `hold`
  pins, shifts or rescales whichever of them it touches;
- an l.v. states no release by design, so its tail is the cue's to decide.

### 2.5 Beats → seconds happens at the spawn

`time`/`duration` in the export are **beats**; `sc_lib.phrase{ dur = … }` is **seconds**. The
conversion is one multiplication when `r.dur` is filled (`v.dur * 60 / bpm`), and the BPM comes
from the page's `-info.lua` sidecar, read by `SvgScore.load`. Whether the stream itself should become
seconds is still open — `svg-parse-to-data/PLAN.md` P1.

### 2.6 The player

`score:player{ orch, dyn, handlers, trace, curveSamples, start, catchUp, loop }` wraps a
`Sequencer:from_array(score, "time")` and its `:voices{}`. `handlers` merges **per function** over
`SvgScore.handlers`, so `note = { hold = f }` keeps the default `on`. `dyn` is applied by
`score:resolve(dyn)`, which `:player{}` calls — public, so the BPF can be read with no player
(`SvgScore.new(stream, { bpm = })` for a stream that is not a file, as the test does). `player:tick(output, cueTime, analysis)`
converts cue time to beats, asks `voices:at(beat)`, resolves each `1` into an `r`, and dispatches
`on`/`hold`/`off`. `player:stop(output)` runs `voices:allOff()` through the same `off` handlers so
nothing leaks on a cue change. `start`/`catchUp`/`loop` are the working knobs `score-2` carries
today, unchanged.

---

## 3. Decided against

| rejected | why |
| --- | --- |
| the library hands the cue a resolved note and the cue spawns | makes every cue carry the spawn boilerplate; the default `note.on` *is* that boilerplate, and a cue that wants it different overrides it |
| a per-instrument `hold` on the ORCH entry, beside the handlers table | two override points for one thing. ORCH stays pure mapping; anything per-instrument inside a handler is `r.inst` or a field the cue put on its own ORCH entry |
| a `persistent = true` flag | already implied by a `hold` handler existing; a second flag can disagree with it |
| one delivery rule for every param — always bake, or always drive from Lua | the two are per-param and compose on one node (§2.4); a rule would take away exactly the mixing the `_offset`/`_scale` design provides |
| handlers that *wrap* the default automatically | replacing is simpler to reason about, and calling `SvgScore.handlers.note.on` from inside an override gives the wrap when wanted |
| keeping the resolution in the cue "so it stays visible" | it was the visibility problem: 651 lines to find 30 decisions. §1.4 is the visibility answer |
| a heuristic mapping curve → param (by shape, by position) | the name is the param; explicit at draw time, zero cost |
| ramping a hairpin to `toTime` | the drawn tip is where the level arrives (§2.2) |

---

## 4. Open items

### 4.1 Written hairpin — `endTime or toTime`

Stated in §2.2. One expression; lands with the library. Needs a fixture page with a textual
`cresc.` to be more than a reading of the parser docs.

### 4.2 A bezier form for `sc_lib.param`

Would make a curve slice exact instead of sampled (§2.3), and is what a `gliss~` under §4.4 would
want as well — so it should land **before** §4.4 rather than after, or the phrase work builds on
sampling that then has to be replaced. Both ends exist; the missing piece is `sc_lib.param`
accepting a `Lookup` (or its packed table) and `Param:expand` emitting a `_bezierBuf` for
`makeLookupParam`.

### 4.3 A 2D readout for `xy` curves

`voice-state-plan.md` §4's TODO. Until then `xy` curves are skipped.

### 4.4 Slurred notes as one sounding voice — designed, not built

**The unit of voicing is the PHRASE, not the note; an unslurred note is a phrase of one.** A slur
means one bow, one breath — one continuous sound whose pitch changes — so a slurred run should be a
single sustaining node spawned at the first note's onset and released after the last note's end,
rather than N spawns with N attacks.

This **simplifies** the model rather than adding a case. Once a slurred run is one voice, its
**pitch is a function of time over the phrase span**, which is the identical operation §2.2 and
§2.3 already perform for amplitude and for drawn curves: slice a time function over the sounding
span. Every synth arg then arrives the same way — amp from the expression BPF, `freq` from the
phrase's own pitch BPF, timbre from a drawn curve. Stepped by default (`interp = 0`; a slur is
legato, not portamento), interpolated where a `gliss~` is drawn. Precedent:
`proj/sc-dev/seq-toxy-test.lua` spawns one node with
`freq = sc_lib.param(seq:toXY("midi"), { interp = 0 })`.

Two consequences fall out rather than being handled: only the phrase head takes an attack, and an
articulation *under* a slur (portato) modifies the amp function instead of re-triggering.

**Mechanism: `Voices`' own `span` override.** `opts.span = (member, t0, event) -> t0, t1` may
return `nil` to drop a member from the index. Return the phrase span for a phrase head and `nil`
for every interior note, and the merge needs no new library machinery. Interior pitches are not
lost — the phrase's pitch BPF is precomputed from the score array at load, like the expression BPF.

**It is a per-instrument choice, not a rule** — `ORCH.<inst>.legato`. A slur is one bow on a
string instrument, but it is also used as a long phrase mark over notes that are separately
articulated, and the parser deliberately does not distinguish the two.

**Known limitation, verified in the data:** the emitted `slur` member carries only `endTime` and
`instrument` — **no id** — and a note's `slur` field is a bare role array (`{"start"}`, `{"stop"}`,
`{"stop","start"}` for a chain). Phrases therefore reconstruct correctly from the role arrays only
while slurs in one voice do not overlap. Two overlapping slurs could not be told apart without an
id on both ends, which would be an export change in `svg-parse-to-data`.

---

## Build order

1. **DONE** — `lua-lib/lib/SvgScore.lua`: `load` (+ sidecar), the two-pass scan, expression BPF with
   `endTime or toTime`, curve classification, `expression()`/`curve()`/`sliceExpression`/
   `sliceCurve`, default handlers, `player{}` with `tick`/`stop`/`trace`. Lifted from
   `score-2.lua`, which is the reference implementation of §2 — its comments explain the
   mechanism at length and need not be carried over wholesale.
2. **DONE** — `proj/svg-score-player/score.lua`: the cue in §1, replacing `score-1.lua` and `score-2.lua`
   (nothing left for `score-1` to be compared against). `drive.lua` drives it headless as before,
   now with the engine globals stubbed so the default spawn path runs and prints its `/s_new`s.
   `score-1.lua` and `score-2.lua` are deleted; they were never committed.
3. **DONE** — `servers/tests/lua/test_svgscore.lua`: the `cb` `{0.5, 0.7, 0.5, 0.5}`
   case, a written hairpin, a note straddling a wedge and one straddling a step, a context curve
   outside its stave, the persistence switch, per-function handler merge, `stop()`.
4. Then §4.2, then §4.4, each as its own pass.
