# score-to-sound.md — from a drawn score to synth parameters

The layer between `lib/Tracker.lua` and `lib/sc.lua`. (Written against `Voices`, since replaced by
`lib.Tracker`: wherever this document says `Voices`, read `Tracker`; `seq:voices{}` is now
`seq:tracker{}`, `Sequencer:from_array` is now `Sequence.times(SvgModules.toTimes(...))`.) The Tracker says *which events are sounding
right now*; `sc_lib` says *how to spawn and drive a synth*. This document says how a `hairpin`
drawn across five notes becomes an amplitude — and, first, what a cue and its **instrument
definitions** have to write to make that happen.

Companion reading: `svg-parse-to-data/REFERENCE.md` §3 (the voice record, the 1/0/-1 invariant,
the three phases) is the authority for what a event carries. This file does not restate it.

**Status (2026-09-20):** built — build-order steps 5 and 6 landed (the gliss is §2.3a); §4.2 and
§4.4 remain. What changed and
why is §3's "reversed" table. The first live listen (2026-09-19) found the resolver correct and
the cue's mapping opaque: the library was deciding which synth arg a drawn curve *is*, which is
the notation→synth mapping and belongs to the instrument.

---

## 1. The cue and the instruments

A cue decides two things: **which score**, and **which instrument definition plays each stave**.
An instrument definition decides everything about how notation becomes sound for that stave:
what its dynamics mean, what it spawns, what it does while a note sounds. The library's job is
only what neither can do alone — turning the score's differently-scoped sources into per-note
facts (§2).

```lua
-- proj/svg-score-player/score.lua
local SvgScore = require("lib.SvgScore")
for _, m in ipairs({ "lib.SvgScore", "instr.fl", "instr.cb", "instr.foo", "instr.held" }) do
    package.loaded[m] = nil -- dev: a saved instrument file reloads with the cue
end

local ORCH = {
    fl  = require("instr.fl"),
    cb  = require("instr.cb"),
    foo = require("instr.foo"),
    mod = require("instr.held"), -- the same stave type as foo, held and driven per tick (§2.4)
}

local cue, player = {}, nil

function cue.init(output)
    player = SvgScore.load("exported-score-sequence", { score = "exported-score" })
        :player{ orch = ORCH, trace = true }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    if source == "timer" then player:tick(event, analysis, output, state, cueTime, pieceTime, source) end
end

function cue.close(output) player:stop(output) end
return cue
```

```lua
-- proj/svg-score-player/instr/fl.lua
local sc_lib = require("lib.sc")

return {
    dyn = { ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0 },

    on = function(v, r, tick)
        v.data.node = sc_lib.spawn(tick.output, {
            def  = "sinewave",
            args = { sc_lib.phrase{ dur = r.dur, params = {
                         freq = r.pitch,                  -- flat midi, or the drawn gliss
                         amp  = r.curves.breath or r.expr,   -- the drawn breath where there is one
                     } },
                     freq_mode = 1,                           -- sinewave reads freq as MIDI
                     outAmpBuf = sc_lib.mix{ encoded = 1.0, reverb = 0.2 } },
        })
    end,
    -- off: the default releases a persistent voice by r.key; a one-shot ends itself.
}
```

That is a complete, playable cue plus one instrument. Nothing about the spawn is hidden: the def,
the phrase, the extra args and the sends are the instrument's own lines, and `sc_lib.describe`
on that same args table reads what will be sent.

### 1.1 The instrument definition

An entry of `ORCH` is a plain table. It is where the **notation→synth mapping** lives, in full —
there is no default `on`, because an instrument without one has not said what its notes are.
Keys:

| key | | meaning |
| --- | --- | --- |
| `dyn` | required | this instrument's dynamic vocabulary, `{ ppp = 0.05, …, fff = 1.0 }` — §1.2 |
| `on` | required | `function(v, r, tick)`; called once at each sounding event's onset with the score's facts over its span (`r`, §1.3) |
| `hold` | optional | `function(v, r, tick)`; called every tick while the event sounds. **Its presence makes this instrument's voices persistent** — `r.key` is filled and `on` is expected to `spawn_persistent` with it |
| `off` | optional | `function(v, r, tick)`; called at the event's end. The default releases a persistent voice whose key is still registered (`sc_lib.kill` on `r.key`) and does nothing otherwise |
| `legato` | optional | slur → one node (§4.4, not built). An interpretation, so it is per instrument |

Anything else on the entry is carried through untouched and reaches the handlers as `r.orch`, so
an instrument can keep its own tables (articulation → attack time, say) beside its functions.

Instruments live one per file under the project directory (`instr/<name>.lua`, returning the
table) and are `require`d by the cue; two staves that are the same instrument share one file.
The cue directory is watched recursively, so saving an instrument file reloads the cue — but
`require` caches, so the cue clears `package.loaded` for each one first (the loop above).

`:player{}` checks every entry for `dyn` and `on` and errors naming the instrument; a stave whose
instrument has no `ORCH` entry is warned about once and never dispatched.

### 1.2 `dyn` — what the library does with it, and nothing else

The parser carries dynamic strings verbatim because a number is instrument- and synth-dependent:
a flute's `ff` and a noise generator's `ff` are not the same level. So the lookup table is on the
instrument, and the library does exactly two things with it, at load, per instrument:

1. **lookup** — every authored mark `{ t, value = "f" }` on that stave becomes `{ t, dyn.f }`. A
   string the table does not have is warned about and skipped.
2. **hairpin endpoints** — a hairpin ramps from the mark under its start (or the level held
   there) to the mark at its tip (or the level held there), and its arrival becomes a breakpoint.

The result is one **level function per instrument**, `score:expression(inst, t)`: step at a
mark, linear under a hairpin, hold otherwise, `dyn.mf` where nothing has been authored yet
(§2.2 has the exact rules). Why this is done per instrument at load rather than per note in `on`:
a hairpin routinely starts under one note and ends under the next, so its endpoints need the whole
voice. **`r.expr` is that function sampled over the note** — the numeric form of "the dynamics and
hairpins under this note", ready to be a phrase param.

The instrument also gets the **symbols**: `r.dynamics` is the list of marks and hairpins over the
span as authored — `{ { t = 2.3, value = "f" }, { t0 = 2.3, t1 = 3.0, from = "f", to = "p" } }`,
times in score seconds. An instrument that wants `sfz` to mean an attack rather than a level, or
wants its crescendo in dB rather than linear, reads these and builds its own Param; `dyn` and
`r.expr` are then a convenience it ignores.

### 1.3 Handlers — `(v, r, tick)`

Every handler takes the same three arguments.

**`v`** is the `Voices` record (`t0`, `t1`, `dur`, `phase`, `state`, `event`, `onset`, `data`) —
`v.data` is the instrument's per-voice scratch, where `on` keeps the node it made.

**`r`** is what the score says over this event's span, resolved by the player before calling
anyone. It is named for what things are in the *notation*, never for a synth arg:

| `r.` | |
| --- | --- |
| `inst` | the instrument name |
| `orch` | its ORCH entry, verbatim |
| `event` | the raw event, same as `v.event` — `type`, `name`, `midi`, `articulations`, `technique`, `slur` roles, … |
| `role` | `"note"`, or `"standalone"` for a curve on a stave with no notes (§2.3). Context and `xy` curves never reach an instrument |
| `midi` | the note's MIDI pitch, or nil |
| `pitch` | `Param` — the note's pitch **as a function of time** over the note, in MIDI: flat at `midi` for an ordinary note, the drawn curve where a `gliss~` is (§2.3a). Absent on a standalone curve |
| `dur` | the event's duration in **seconds** (§2.5) |
| `expr` | `Param` — the level function §1.2 sampled over the span; a flat slice is a scalar Param |
| `dynamics` | the marks and hairpins over the span, symbolic (§1.2) |
| `curves` | `{ <drawn name> = Param }` — every curve on this stave, as a `bezier` phrase over the curve's server buffer with a `window` of the note's phase span (`SvgScore:curveWindow`), **0..1 as drawn**. Range it by setting the Param's public `offset`/`scale` |
| `key` | the persistent key, present iff the entry has `hold` |
| `score` | the `SvgScore`, for the continuous readers (§1.4) |
| `trace` | the source strings §1.5 prints |

**`tick`** is the cue's own `update` arguments, by name, built once per tick and handed to every
handler that tick: `{ event, analysis, output, state, scoreTime, pieceTime, source }`. `scoreTime`
is whatever the cue passed as the fifth argument of `player:tick` — its `cueTime`, or a warped,
scrubbed or held time of its own making (§2.4). `player:stop(output)` calls `off` with
`{ output = output, source = "stop" }`.

A `hold` reads the score at the transport's current time and drives a sounding node:

```lua
hold = function(v, r, tick)
    local env = r.score:curve(r.inst, "env", tick.scoreTime)          -- 0..1 as drawn, or nil
    if env then
        sc_lib.set(tick.output, r.key, { lpFreq = sc_lib.phrase(40 + env * 60) })
    end
end
```

### 1.4 Three readers of one curve

Every drawn curve is one function of score time, and so is the expression. There are three ways
to read either, and which one an instrument uses is the choice §2.4 describes:

| you want | read | where |
| --- | --- | --- |
| the curve **over this event**, baked into the spawn | `r.curves.env` (x normalized 0..1 over the span) | `on` |
| the curve as a **continuous controller**, followed from Lua at the transport's time | `r.score:curve(r.inst, "env", tick.scoreTime)` | `hold` |
| the curve over **another span** — a whole slurred phrase, its full drawn extent | `r.score:curveWindow(r.inst, "env", t0, t1)` | either |

`r.expr` / `r.score:expression(r.inst, t)` / `r.score:sliceExpression(r.inst, t0, t1)` are the
same trio for the level function. All times are **score seconds**.

A curve on a stave with no notes is dispatched as its own voice — `on` at the curve's start,
`hold` while it lasts, `off` at its end — with `r.curves[r.event.name]` being the whole curve
sampled over its own span. So a drawn curve meant as a fader on some persistent effect is simply
an instrument whose `on` spawns nothing, whose `hold` does `set`, and whose `off` does
nothing. Not a special case; an instrument that never spawns.

### 1.5 Seeing what it resolved

The risk of this shape is opacity — a note sounds wrong and nobody can see why. So nothing the
library does is hidden, and everything the instrument does is its own code:

- `player{ trace = true }` prints a line per `on` naming where each fact came from, and a line
  per `off` (including `player:stop`), so lifetimes are visible; `hold` is not traced. Every line
  starts with the score time:
  `  2.300s on   fl   note midi=67  dur=1.200s  | expr 0.50..0.70 (3 pts)  | breath p1~fl~breath [0.000..0.500]`
  `  3.500s off  fl   note midi=67`.
  The same descriptions are on `r.trace`: `{ expr = desc, pitch = desc|nil (a gliss only), curves = { [name] = desc } }`.
- `r` is a plain table. An instrument can print it, or hand its own args table to
  `sc_lib.describe(def, args)` — the same table it is about to spawn, not a reconstruction.
- `score:expression(inst, t)` and `score:curve(inst, name, t)` are public, so a cue can ask "what
  would `fl` be reading right now" from a key press without going through a handler.

### 1.6 The SynthDef is the instrument model; the instrument definition is the performer

A "flute" is two things, and they live in two places on purpose (decided 2026-09-20; the SC bodies
are being developed in the SuperCollider repo):

- **The instrument model** — breath noise exciting a resonance, the tone emerging, the mix between
  them, a puff or click at the end. Continuous, timbral, the same for every note, and known at the
  onset. This is a **SynthDef body** (`synths/flute.scd`), one node: the noise→tone crossfade is
  sample-accurate under the one expression envelope, there is one rendering position and one gain
  slot, one `/n_end`, and — the point of the score system — the mix is a **phrase param** the
  composer can draw (`breath~` on the flute stave becomes `breath = r.curves.breath`).
- **The articulation** — what *this* note does with that model: staccato shortens the noise,
  an accent makes it louder, a slur interior gets none, an l.v. gets no release. Discrete, per
  note, and already on the event (`r.event.articulations`, `technique`, `slur` — §2.1). Deciding
  the body's control values from those is the **instrument definition's** `on`, from a table it
  keeps on its own entry (`orch.artic = { staccato = { attackNoise = 0.015 }, … }`).

Three consequences:

- **The default shape when nothing is drawn** is the instrument definition's, not the body's. A
  phrase def with no buffer collapses to `offset`, a scalar; so an `on` that wants the
  modelled attack with no `breath~` drawn supplies its own default curve
  (`r.curves.breath or sc_lib.phrase{ x = {0, 0.08 / r.dur, 1}, y = {1, 0, 0} }`). It sits beside
  `dyn`, where the other "what does an unauthored thing do" decisions already are.
- **A note-off sound.** For a event whose end is known at the onset the release puff is the tail
  of the phrase envelope — server. For a *held* voice the end is a Lua event, and
  `~phraseLib.phrase` is phrase-with-known-`dur`, not gate/ADSR: `sc_lib.kill` is instant and
  `sc_lib.release` a fade. A release sound there is either a short one-shot the instrument's `off`
  spawns (cheap, articulation-aware — a key click chosen from `r.event`), or a `gate` stage in the
  body. Start with the one-shot; add a gate only if held notes turn out to matter for the score (§4.7).
- **Composing the flute from two existing nodes in Lua** (`noiseSynth` + `sinewave` from one `on`)
  is a *sketch* — zero SC cost, hear the idea before writing the body — not the instrument. Two
  nodes are two envelopes summing (nothing can be shaped *between* them), two positions, two slots,
  two node IDs to release. §3.

---

## 2. The library: `lib/SvgScore.lua` — how it resolves

The score's parameters do not have the same scope as its notes. A dynamic is a point that stays
in force. A hairpin is a span crossing several notes. A drawn curve is a span over a whole stave.
A technique is sticky running state. Meanwhile **sound is made per note** — one spawn, one set of
args. So something has to resolve differently-scoped, overlapping sources into the facts of a note
that happens to sit under them. That is what `SvgScore.load` does, once, before anything plays —
and it stops there: **the library slices, the instrument maps.**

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
expression BPF over the whole page, through that instrument's `dyn` (§1.2):

- a **dynamic** is a breakpoint — `{ time, dyn[value] }`;
- a **hairpin** says the segment between two breakpoints **ramps** instead of **steps**, from
  `dyn[from]` at its own `time` to `dyn[to]` at its `endTime`; where `from`/`to` is nil the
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
           nothing authored yet   -> dyn.mf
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

A `curve` event on a voice that **also has notes** (`fl-breath` on `fl`) is a context source, not a
sound. It is sliced over the note's span exactly as the expression BPF is — the only difference is
*how*, and the difference is forced:

- the **expression BPF is piecewise linear**, so a slice is **exact**;
- a **drawn curve is bezier and is not sliced**: each exported curve event's `lookup.buffer` names
  a server buffer holding its exact Bezier packing, and `SvgScore:curveWindow(inst, name, t0, t1)`
  returns `sc_lib.phrase{ bezier = <buffer>, window = { p0, p1 } }`, the curve phase the note covers
  (not clamped; the server's loop-0 clamp holds the edge value). Staves continuing across a system
  break share one buffer and form one line, so the window is over the whole line. `curveSamples` now
  only samples a gliss. A lookup with no `buffer` is a stale export and throws at load.

  Both *ends* of the exact route exist: this repo's `Lookup.lua` performs the packed bezier, and
  `~/Documents/SuperCollider/lib/PhraseLib.scd`'s `makeLookupParam` takes a `bezierBuf` straight to
  `PhraseLookup.ar`. Only the Lua middle is missing — §4.2.

The Lookups are built at load, not at the curve's own `1` tick: `Voices` guarantees order within
one voice but not across voices, so a note can need its context curve before the curve's onset
has been dispatched. A note entirely outside its context curve's stave gets no reading from it
(no `r.curves` entry), rather than a clamped edge value pretending to be one.

**The curve's drawn name is how the instrument addresses it — `r.curves.<name>` — and nothing
more.** Which synth arg it drives, and at what range, is the instrument's line:
`lpFreq = r.curves.env`, after `env.offset, env.scale = 40, 60` because `noiseSynth`'s `lpFreq` is
MIDI. A curve the instrument does not mention does nothing. (The 2026-09-19 shape had the library
put every curve into the spawn under its own name, with an alias table for pages drawn before
that — the mapping was in the library, and hidden. §3.)

**A curve on a voice with NO notes is a voice of its own** (`foo`, `mod`): dispatched at the
stave's own time for the stave's duration with `r.role = "standalone"`, its own curve in
`r.curves` sliced over its full span, and `r.expr` from whatever dynamics the stave carries (or
`dyn.mf`). What sounds is the instrument's `on`; the library does not assume a spawn. The test is
on the voice, not the event: a voice holding no note events has nothing for its curve to be a
layer *of*.

**`xy` curves have no readout yet.** `Lookup:at()` solves y as a function of x, so a trajectory has
no 2D value. Four of `system-test.svg`'s five `fl` curves are `xy`. Skipped loudly, in both roles.

### 2.3a A gliss is the pitch's own curve

A `gliss~` drawn from a note is that note's pitch over its span — the same operation as §2.2 and
§2.3 (a time function sliced over the sounding span), with two differences, both forced by what a
staff is.

**The export hands it over in staff steps, not pitch.** The parser (`svg-parse-to-data`
`REFERENCE.md` §1.3 `gliss`) puts a `Lookup` table on the note: x is phase 0..1 over the *note's*
span (from the head to the path's last anchor — the x that already gave the note its duration —
with a flat lead-in segment where the path starts clear of the head), y is staff steps from the head,
a linear rescale of px so the bezier is exact. Beside it rides `semitones = { x = {…steps…},
y = {…} }`: the diatonic ladder around the head, i.e. how many semitones the natural pitch each
integer step away is from the note's own pitch (`-1, 0, 2, 4, 5, 7, 9, 11, 12` from a C).

**y → pitch is diatonic and piecewise-linear, applied per sample.** A continuous staff position
reads through the clef's natural pitches — E→F is one semitone over one step, F→G is two — because
that is the staff the composer drew on; a smooth 12/7 semitones per step was the alternative and
was not chosen. The ladder is nonlinear, so it cannot be applied to the bezier's control points (a
handle routinely overshoots the anchors by many steps, and bending the handles bends the curve);
`SvgScore.pitchOf` samples the Lookup at `curveSamples` and takes each sample's steps through the
ladder: `midi = r.midi + lerp(semitones, steps)`. Anchoring at `r.midi` keeps the note's accidental
and cents; the ladder's offsets are the natural-step distances from there.

The result is `r.pitch`, always present on a note — `sc_lib.phrase(r.midi)` when nothing is drawn —
so an instrument writes `freq = r.pitch` once and never branches on the gliss. Stepped/legato pitch
over a *phrase* (§4.4) is the same Param built from several notes. Sampled today for the same reason
a curve slice is (§2.3); §4.2's bezier form would not make a gliss exact on its own, because the
ladder still has to be applied to the values, so the server would need the ladder as a second
stage — noted there.

The first drawn case, `system-test.svg`'s C5: the gliss's note is a tied pair, so the lead-in holds
72.00 for 61% of the note, and the curve then climbs to 82.45 (5.725 steps, between A5 and B5,
deliberately off-grid) — **overshooting to ~87 on the way**, because the drawn handle sits 15.6 steps
above an endpoint at 5.7. That is what the drawing says.

### 2.4 Two ways to drive a param: baked on the server, or from Lua

A resolved time function can reach the synth two ways, and **the choice is per param, made in
the instrument**, not a rule of the library:

| | **server** — bake the envelope into the spawn | **Lua** — read the function each tick and set the node |
| --- | --- | --- |
| how | `on` puts `r.expr` / `r.curves.x` in the phrase's `params`; `sc_lib.phrase` sends the slice as an `xBuf`/`yBuf` pair | `hold` reads `r.score:expression(…, tick.scoreTime)` / `r.score:curve(…)` (or live input) and calls `sc_lib.set` |
| runs on | the server's clock, audio rate, one message | the timer tick, frame rate, one message per tick |
| needs | a phrase param in the def (`yBuf` …) | a persistent node (a `hold` on the entry), and only a plain control in the def |
| use when | **the score runs on the server's clock**: the transport is steady, so the note's whole shape is known at its onset | the transport is the cue's — scrubbed, warped, held — so nothing after the onset is known at the onset; or the def has no phrase param for that arg; or the score value is to be **combined with live input** |

Baking is the natural default when the transport is steady, because the score is static data and
`Voices.phaseAt(v, t)` reads any live voice at an *arbitrary* time — at a note's `1` everything the
score says about its whole future is already available, so the player samples it there and the
crescendo runs at audio rate instead of being nudged at the frame rate. **Whether the material is
notated does not decide this; whose clock it runs on does.** A baked phrase fixes `dur` in seconds
at the onset; the moment the cue can change the playhead's rate after the onset, every voice has
to be held and read at the time the transport is actually at. The transport is the cue's
(`scoreTime`, §1.3), so this is the cue's decision, expressed through which instruments carry a
`hold`. The Lua path is equally what `hold` is *for* in the other sense — **realtime mapping from
what the score cannot know ahead**: sensors, analysis, a performer.

**The two compose on one node, through the existing API.** `sc_lib.phrase(x)` for a number is
`{ offset = x, scale = 0 }` and expands to `_offset`/`_scale` alone, no buffer (`sc.lua`,
`M.param` / `Phrase:expand`). So on a note spawned with a baked `amp` envelope:

- `set(output, key, { amp = sc_lib.phrase(x) })` — scale 0 kills the buffer term: **pins** `amp` at
  `x`, the baked envelope is overridden from here on;
- `set(output, key, { amp = sc_lib.phrase{ offset = x, scale = 1 } })` — **shifts** the running envelope
  by `x`; `{ scale = s }` alone **rescales** it. The score keeps playing the shape, Lua modulates it.

That is the "combine with live input" row without a mixer stage: bake the notated crescendo,
let a sensor push against it. Nothing here is new machinery; it is what `_offset`/`_scale` were
for (`docs/phrase-param-design.md`).

Consequences:

- a event whose params are all baked is a one-shot spawn, and its `0` ticks are dispatched only
  if the instrument has a `hold`;
- a event on an instrument with a `hold` is spawned persistent, its baked params still bake, and
  `hold` pins, shifts or rescales whichever of them it touches;
- **a held voice spawns with `loop = 1`**, or nothing is there to hold. The phrase's `dur` still
  bakes, and a phrase that reaches its end frees the node (`doneAction` 2): scsynth sends
  `/n_end`, the engine reclaims `r.key`, and every later `hold` warns "unknown key". With
  `loop = 1` the node lives exactly until `off`. The instrument never handles a node id — `r.key`
  is the handle for `spawn_persistent`, `set` and `kill` alike, and `off` checks
  `sc:persistentID(r.key, false) >= 0` before freeing, so a node that ended early is left alone.
  `proj/svg-score-player/instr/held.lua` is the worked example (`mod` in the cue), beside
  `instr/foo.lua` baking the same stave type;
- an l.v. states no release by design, so its tail is the instrument's `off` to decide.

The server-side answer to a warped transport — one score phasor every phrase reads — is §4.5.

### 2.5 Beats inside, seconds at every boundary

`time`/`duration` in the export are **beats**; everything an instrument sees is **seconds**.
`r.dur` is `v.dur * 60 / bpm`, the BPM coming from the page's `-info.lua` sidecar, read by
`SvgScore.load`. The public readers — `expression`, `curve`, `sliceExpression`, `curveWindow` —
take score seconds and convert to beats internally, and `player:tick` turns `scoreTime` into the
beat it asks `Voices` for. So `sc_lib.phrase{ dur = r.dur }` and `r.score:curve(…, tick.scoreTime)`
agree without the instrument doing arithmetic. Whether the stream itself should become seconds is
still open — `svg-parse-to-data/PLAN.md` P1.

### 2.6 The player

`score:player{ orch, trace, curveSamples, catchUp, loop }` wraps a
`Sequence.times(SvgModules.toTimes(score))` and its `:tracker{}`. `orch` is the instrument table (§1.1);
`:player{}` validates it, then calls `score:resolve(orch)` — public, so the level functions can be
read with no player (`SvgScore.new(stream, { bpm = })` for a stream that is not a file, as
the test does). `player:tick(event, analysis, output, state, scoreTime, pieceTime, source)` mirrors
`cue.update` argument for argument, so the cue forwards its own; it builds the `tick` table (§1.3),
converts `scoreTime` to a beat, asks `voices:at(beat)`, resolves each `1` into an `r`, and
dispatches `on`/`hold`/`off` on the event's instrument. `player:stop(output)` runs
`voices:allOff()` through the same `off` handlers so nothing leaks on a cue change.

**The player has no transport of its own.** No `start`, `rate` or `seek`: the cue hands it a
`scoreTime` and is free to offset, warp, scrub or hold it. `catchUp`/`loop` stay — they are
`Voices`' answers to "the time jumped", which a warping cue makes more relevant, not less.

---

## 3. Decided against

| rejected | why |
| --- | --- |
| a `persistent = true` flag | already implied by a `hold` on the instrument; a second flag can disagree with it |
| one delivery rule for every param — always bake, or always drive from Lua | the two are per-param and compose on one node (§2.4); a rule would take away exactly the mixing the `_offset`/`_scale` design provides |
| keeping the *resolution* in the cue "so it stays visible" | it was the visibility problem: 651 lines to find 30 decisions. Resolution (slicing a time function over a span) stays in the library; the *mapping* is what moved to the instrument, and §1.5 is the visibility answer |
| a heuristic mapping curve → param (by shape, by position) | the instrument names the curve it reads, by its drawn name; explicit at draw time and at the spawn, zero cost |
| ramping a hairpin to `toTime` | the drawn tip is where the level arrives (§2.2) |
| a default `on` that spawns `def`/`args`/`send` declared on the entry | two descriptions of one spawn, and the one that runs is the hidden one. The instrument writes its spawn; a library default would need `def` on the entry, which is the duplication |
| the library putting every drawn curve into the spawn under the curve's name (identity mapping), with an alias table for older pages | which synth arg a curve drives — and at what range — *is* the notation→synth mapping. It sat in the library, with a range fix in the cue, and nobody could see it. Now `r.curves.<drawn name>` and the instrument's line |
| a transport in the player (`start`, `rate`, `seek`) | the cue owns the clock and passes `scoreTime`; a second knob for the same thing. `start` existed and was dropped |
| `beat` in the handler context | derivable from `scoreTime`; instruments never meet beats (§2.5) |
| building an instrument as several nodes spawned from Lua (`noiseSynth` + `sinewave` as "the flute") | a sketching tool only (§1.6): two independent envelopes cannot be shaped between, and it doubles positions, gain slots and IDs. The model is one body; Lua decides its control values |
| the body carrying the "nothing drawn" default shape (an internal EnvGen) | a scalar `offset` is all an unset phrase def has; the default *curve* is an interpretation and sits with `dyn` on the instrument definition (§1.6) |
| a per-type handler layer on the player (`:player{ handlers = { note = …, curve = … } }`) over the instrument's own | two override points for one thing — and the type axis was the wrong one: persistence and levels turned out to be per-instrument facts. An "every instrument does X" is a shared local function |

### Reversed

Rows that stood in the 2026-09-19 version and were reversed on 2026-09-20, kept because the next
reader will re-propose one of them:

| then | why it was reversed |
| --- | --- |
| "the library hands the cue a resolved note and the cue spawns — makes every cue carry the spawn boilerplate" | the boilerplate turned out to be the instrument definition. With one file per instrument, the spawn is the thing worth reading, not the thing to hide |
| "a per-instrument `hold` on the ORCH entry — two override points for one thing; ORCH stays pure mapping" | right about two layers, wrong about which to keep. A `hold` on the *type* made every instrument's notes persistent at once, and §4.4's `legato` was already a behaviour on the entry. The type layer went, not the instrument one |
| "handlers that *wrap* the default automatically" | moot: there is no default `on` to wrap |
| "a notated voice is a one-shot; a realtime-mapped one is held" (§2.4's former wording) | wrong axis. A one-shot bakes `dur` at the onset, which is only valid while the transport is steady; scrubbing needs every voice held regardless of how notated it is. Whose clock, not what material |

---

## 4. Open items

### 4.1 Written hairpin — `endTime or toTime`

Stated in §2.2. One expression; lands with the library. Needs a fixture page with a textual
`cresc.` to be more than a reading of the parser docs.

### 4.2 A bezier form for `sc_lib.phrase`

**Under discussion as a different route (2026-10-23):** `score-curve-buffers-plan.md`. A score's
curves are loaded whole when the score loads, and each note reads a window of its curve. That plan
records why the pooled bezier below fails. The text below is the original framing.

Would make a curve slice exact instead of sampled (§2.3), and is what a `gliss~` under §4.4 would
want as well — so it should land **before** §4.4 rather than after, or the phrase work builds on
sampling that then has to be replaced. Both ends exist; the missing piece is `sc_lib.phrase`
accepting a `Lookup` (or its packed table) and `Phrase:expand` emitting a `_bezierBuf` for
`makeLookupParam`. **For a gliss it is not enough on its own**: the curve is exact in staff steps,
but the diatonic ladder (§2.3a) still has to map steps to semitones per sample, so an exact gliss
needs the server to apply the ladder as a second lookup stage after the bezier. Until then
`pitchOf` samples.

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
span. Every fact then arrives the same way — `r.expr` from the level function, a pitch Param over
the phrase beside `r.midi`, timbre from `r.curves` — and the instrument's `on` decides what each
becomes. Stepped by default (`interp = 0`; a slur is legato, not portamento), interpolated where a
`gliss~` is drawn. Precedent: `proj/sc-dev/seq-toxy-test.lua` spawns one node with
`freq = sc_lib.phrase(seq:toXY("midi"), { interp = 0 })`.

Two consequences fall out rather than being handled: only the phrase head takes an attack, and an
articulation *under* a slur (portato) modifies the amp function instead of re-triggering.

**Mechanism: `Voices`' own `span` override.** `opts.span = (event, t0, onset) -> t0, t1` may
return `nil` to drop an event from the index. Return the phrase span for a phrase head and `nil`
for every interior note, and the merge needs no new library machinery. Interior pitches are not
lost — the phrase's pitch BPF is precomputed from the score array at load, like the expression BPF.

**It is a per-instrument choice, not a rule** — `ORCH.<inst>.legato`. A slur is one bow on a
string instrument, but it is also used as a long phrase mark over notes that are separately
articulated, and the parser deliberately does not distinguish the two.

**Known limitation, verified in the data:** the emitted `slur` event carries only `endTime` and
`instrument` — **no id** — and a note's `slur` field is a bare role array (`{"start"}`, `{"stop"}`,
`{"stop","start"}` for a chain). Phrases therefore reconstruct correctly from the role arrays only
while slurs in one voice do not overlap. Two overlapping slurs could not be told apart without an
id on both ends, which would be an export change in `svg-parse-to-data`.

### 4.5 A score phasor on the server — designed direction, not built

The Lua path (§2.4) is how a warped transport reaches the synths today: every voice held, one
`set` per param per voice per tick at frame rate. The server-side form keeps the baked
audio-rate envelopes *and* follows the cue's clock: one control bus carries the score time, and
each phrase reads its position as `(scoreTime − onset) / dur` from that bus instead of running
its own driver. The cue publishes one value per tick (or sets a rate on a server-side `Phasor`),
and every envelope follows at control rate, backwards included.

What it costs, all in the SuperCollider repo: a phrase-driver mode in `~phraseLib.phrase` that
takes external phase (`trig`/`start`/`end`/`loop` are internal-driver concepts today), and an
`onset`/`dur` control pair on every phrase def. Voices are still spawned and released from Lua —
the server cannot know which notes exist at a time. The instrument-facing API does not change:
`on` still bakes `r.expr`/`r.curves` into the phrase; the difference is whether the cue's
`scoreTime` reaches N nodes through `hold` or one bus through the driver.

### 4.6 The interpolation shape under a hairpin

A ramp is linear in whatever `dyn`'s numbers are (§2.2). A crescendo in dB, or an equal-power
curve, is arguably an instrument choice like the levels themselves. `r.dynamics` (§1.2) already
gives an instrument what it would need to build the Param its own way; whether `dyn` should grow a
shape key instead is undecided. Nothing built.

### 4.7 A gate stage for held voices

`~phraseLib.phrase` knows `dur`, `loop`, `trig`, `start`, `end` — a phrase with a known length —
and no gate, so a held voice ends by `kill` (instant) or `release` (a fade). An instrument model
whose release *sounds* (a key click, a breath puff) can only reach a held voice's end through a
one-shot its `off` spawns (§1.6). If held notes become common in the score, the body wants a
`gate` control with a release stage, which is SC-repo work on `PhraseLib`. Undecided until heard.

---

## Build order

1. **DONE** — `lua-lib/lib/SvgScore.lua`: `load` (+ sidecar), the two-pass scan, expression BPF with
   `endTime or toTime`, curve classification, `expression()`/`curve()`/`sliceExpression`/
   `sliceCurve` (since replaced by `curveWindow`), default handlers, `player{}` with `tick`/`stop`/`trace`. Lifted from
   `score-2.lua`, which is the reference implementation of §2 — its comments explain the
   mechanism at length and need not be carried over wholesale.
2. **DONE** — `proj/svg-score-player/score.lua`: the cue, replacing `score-1.lua` and `score-2.lua`
   (nothing left for `score-1` to be compared against). `drive.lua` drives it headless as before,
   now with the engine globals stubbed so the spawn path runs and prints its `/s_new`s.
   `score-1.lua` and `score-2.lua` are deleted; they were never committed.
3. **DONE** — `servers/tests/lua/test_svgscore.lua`: the `cb` `{0.5, 0.7, 0.5, 0.5}`
   case, a written hairpin, a note straddling a wedge and one straddling a step, a context curve
   outside its stave, the persistence switch, per-function handler merge, `stop()`.
4. **DONE (2026-09-19)** — first live listen; `f18d644` fixed `lib.sc`'s PhraseLookup buffers.
5. **DONE (2026-09-20)** — The instrument redesign (this document):
   - `SvgScore.lua`: `resolve(orch)` builds each instrument's level function through its own
     `dyn`; `Player:onset` produces the `r` of §1.3 (`expr`, `dynamics`, `curves`, `midi`,
     `score`, no `params`); dispatch through the entry's `on`/`hold`/`off` with the library's
     `off` as the only default; `:player{}` validates `dyn`/`on` per entry; `tick` mirrors
     `cue.update` and builds the `tick` table; `start` removed; readers take score seconds.
     `mergeHandlers`, `spawnArgs`, `spawnResolved` and the alias/`amp` handling go.
   - `proj/svg-score-player/instr/{fl,cb,foo,held}.lua` + `score.lua` as in §1 (`held` is the
     `hold`/persistent example of §2.4; `mod` plays it, `foo` the baked form of the same stave).
   - `test_svgscore.lua` follows the API; `CHANGELOG.md` records the break.
6. **DONE (2026-09-20)** — the gliss as `r.pitch` (§2.3a): `svg-parse-to-data` exports the
   trajectory on the note (`lua_export.js`/`lookup_export.js` `glissToLookup`, the ladder from
   `NotationSystem.js`); `SvgScore.pitchOf` and `r.pitch`; `instr/{fl,cb}.lua` write `freq = r.pitch`.
   `niente` and `sfz` added to every instrument's `dyn` the same day — a hairpin end the table
   cannot name resolves to the held level, and every `niente` wedge on the page had been flat.
7. Then §4.2, then §4.4, each as its own pass.
