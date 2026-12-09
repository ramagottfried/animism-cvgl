# The library/project contract: required globals, and processor I/O

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

Working document for the seam between `~/Documents/SuperCollider/lib/` (outside this repo) and
the project that boots it (`proj/sc-dev/start_sc_server.scd`). Two halves of one question —
*what must a project provide, and what must a SynthDef declare* — because they fail the same
way: something is missing, nothing says so, and the symptom appears somewhere else.

**Items 1–4a landed on 2026-08-12.** They came out of the audit tool and inventory doc that
precede this plan (`~/Documents/SuperCollider/tools/audit_globals.py`,
`~/Documents/SuperCollider/docs/globals-inventory.md`), which found *what* the contract is;
this plan was about making it checkable. Item 5 — the reverb — is deliberately still open.

## Context: the seam is already thin

The important structural fact, and the reason this is a small job rather than a refactor:
**the core library is already parameterized.** Every method takes its config as an argument —
`routeOutput(sends, offers)`, `validateSends(server, sends, speakers, ambi)`,
`buildDecoders(server, decoders, speakers, ambi)`, `~panLib.linear(sig, pan, cfg)`.
The SuperCollider repo's `test/test_sends.scd` proves it by exercising `routeOutput` against a scratch destination
map with no boot script in sight.

Globals are read in exactly two places:

| | |
|---|---|
| **13 closures** at the bottom of `ServerFramework.scd` | `~reloadSynths` `~writeControls` `~synthOutputWrapper` `~sendNamed` `~sendFor` `~speakerArray` `~ambiFormat` `~venuePath` `~writeVenue` `~writeSendMap` `~switchDecoder` `~watchSynths` `~help` — each resolving settings **at call time**, deliberately: resolving at load time would evaluate against a nil `~libPath` in any context that loads the framework directly, such as a test |
| **4 names in `synths/`** | `~panLib` `~seqLib` `~synthOutputWrapper` `~speakerArray` — all four from `lib/` since item 3; no def reads `~speakers` directly any more |

So this is not 42 loose globals. It is a **14-item contract with a known adapter layer**. That
reframes the fix: the problem is not containment, it is that the contract is written down in
prose and checked by nothing at runtime.

## Order of work

| | item | status |
|---|---|---|
| 1 | **`~serverFramework.requirements`** — the contract as data, checked at boot | **DONE** |
| 2 | **`audit_globals.py` cross-checks the declaration** instead of being the only record | **DONE** — fails in both directions, and on a renamed table |
| 3 | **`~speakerArray.(\name)` guard**, matching `~sendNamed`/`~sendFor` | **DONE** — plus `~ambiFormat`; adopted in all four panning defs |
| 4a | **`reader:` in `~sends` + `validateReaders`** — the unread-destination warning | **DONE** — warns on `\delay`, `\aux1`, `\aux2` |
| 4b | ~~`~synthInputWrapper`~~ | **Deferred, deliberately** — one hand-written caller, and baking the bus in removes a runtime knob for no current gain. See below |
| 6 | **Merge `~ambi` into `~sends`** — a destination declares `hoaOrder:`, and `chans` is derived | **DONE** — see Part 3 |
| 5 | **Multichannel reverb** — the architecture, and the output width with it | Not started. **Deliberately last** — the width is a symptom of a stereo algorithm on an 8-speaker ring, and widening it is the wrong axis |
| — | ~~Wrap required globals in a `~lib.()` container~~ | **Rejected** — reasoning at the end, so it is not re-proposed |

The reverb defect (Part 2, finding 1) is real and stays live until item 5 lands. It goes last
anyway: the honest fix is choosing a reverb architecture for a multichannel room, and that
decision is a DSP one. Item 5A below is available as a cheap interim if the two-speaker return
becomes audible first. Note the feedback guard listed under item 4b did *not* land with 4a — it
becomes a two-line addition to `validateReaders` the first time a def declares an input.

---

# Part 1 — the globals contract

## What the audit found

`python3 tools/audit_globals.py` (needs no SuperCollider, ~0.1s) currently exits 0. Fourteen
globals are required by `lib/`, all set by both boot scripts:

| | |
|---|---|
| paths | `~libPath` `~synthPath` `~projDir` `~venueDir` |
| the venue | `~speakers` `~ambi` `~decoders` `~sends` |
| synths & ids | `~synthList` `~id_bus_defs` |
| written *by* the boot, then read back | `~decoderNodes` `~generatedDefs` |
| optional, help banner | `~helpExtraRows` `~helpFooters` |

The tool exists because the obvious version of the scan is wrong: a `~name` inside a **string**
is not a reference, and `ServerFramework`'s help banner contains the literal text
`"does the device have ~nOuts outs?"` — which reported `~nOuts` as a library dependency when
nothing outside the boot script reads it.

## The actual defect is error quality, not naming

From `docs/globals-inventory.md` §B, measured:

| missing / wrong | what you get |
|---|---|
| `~speakers` nil | `Message 'at' not understood` — says nothing about where to look |
| `~speakers[\mian]` | `~panLib: no speaker config passed…`, which then suggests `~speakers[\main]` — the thing you meant. Misleading: the real fault is an unknown array name |
| `~panLib` nil | `Message 'linear' not understood` |

All three throw, so a def never compiles into something quietly broken. But two of the three
messages send you to the wrong file, and all three surface one missing setting at a time.

## Item 1 — the contract as data — **DONE**

`ServerFramework.scd` section 0 now declares the table, and `checkRequirements` walks it at the
top of `~bootServer` — **before `waitForBoot`**, so a missing setting costs no server start:

```supercollider
requirements: (
    libPath:      ( need: \required, why: "where lib/*.scd live" ),
    speakers:     ( need: \required, why: "named speaker arrays -- the venue" ),
    sends:        ( need: \required, why: "output destinations; auxAmpBuf index order" ),
    venueDir:     ( need: \default,  why: "decoder matrices + venue.json export" ),
    helpFooters:  ( need: \optional, why: "extra lines under the help banner" ),
    decoderNodes: ( need: \written,  why: "filled in by ~bootServer, read by ~switchDecoder" ),
    // ...
)
```

Four `need:` values, which is the answer to open question 4 in the inventory doc — the
must-set / optional-with-default / written-by-boot split becomes a column in a real table
rather than an argument about prose.

What `checkRequirements` buys:

- **Every missing setting at once, each with its purpose**, instead of dying on the first
  `nil.at` somewhere in `PanLib`.
- **The list lives where the requirement lives.** A doc drifts; a table three lines above the
  code that reads the global does not.
- **It runs before anything allocates.** Same placement rationale as `packSends`/`validateSends`
  in `~bootServer` — a bad config should cost a boot, not a rehearsal.

Read the table with `[\key]`, not dot access. `need` is a plausible-looking key and this is data,
not dispatch. (Measured before writing it: `requirements`, `checkRequirements`, `need`, `why`
and `reader` are all free of `Object`/`Event` methods. Of every name considered across this
plan, only `source` was shadowed.)

Measured against an empty environment — all six at once, not one per cycle:

```
ERROR: The boot script has not set 6 required setting(s):
    ~synthList       which SynthDefs to load, in order; also what SynthWatcher watches
    ~synthPath       directory holding synths/*.scd, for ~reloadSynths
    ~libPath         directory holding lib/*.scd -- ~bootServer loads SeqLib/PanLib from it
    ~sends           output destinations -- the auxAmpBuf index order every voice writes through
    ~projDir         where synth_controls.lua and sc_send_map.lua are written
    ~speakers        named speaker arrays: the venue
```

`checkRequirements` takes an optional environment argument so a test can check a scratch one
rather than the interpreter's.

## Item 2 — the audit changes job — **DONE**

`audit_globals.py` is no longer the only record. It scans `lib/` as before, then compares against
`~serverFramework.requirements`, failing in either direction —

- a global `lib/` reads that the table does not declare (the current check, kept), and
- a global the table declares that nothing reads (a setting that outlived its use).

Two mechanisms, neither able to drift silently. Open question 1 is settled in favour of
**parsing the literal out of the `.scd`** — the same trick `design_decoder.py --from-scd`
already uses on `~speakers`, comment-stripping included — rather than having the boot emit it
into `venue.json`. Parsing needs no SC run, which keeps the whole audit at ~0.1 s and usable
from a hook or a pre-commit; an emitted table would only be as fresh as the last boot.

**One guard was added because the obvious version silently passed.** Rows are matched by their
`need:` key, so renaming the enclosing block from `requirements:` to anything else leaves every
row parseable while `self.requirements` returns nil at boot — the audit went on agreeing with a
table nothing read. `declared_requirements()` now also requires the literal `requirements: (`
and `self.requirements` to be present. All four failure modes were tested by mutating the file
and running the tool:

| mutation | result |
|---|---|
| a required row deleted | FAIL — *reads globals the table does not declare: ~speakers* |
| a row nothing reads added | FAIL — *declares globals nothing in lib/ reads: ~neverReadAnywhere* |
| the table renamed | FAIL — *missing, renamed, or no longer read by checkRequirements* |
| `checkRequirements` pointed elsewhere | FAIL — same |

## Item 3 — `~speakerArray.(\name)` — **DONE**

`~sendNamed`/`~sendFor` already solve exactly this shape for `~sends`: both throw with
`Known: [...]` rather than returning nil, precisely because `nil[\bus]` surfaces elsewhere as
`Primitive '_BasicAt' failed`. An equivalent accessor gives `~speakers` (and `~ambi`,
`~decoders`) the same guard and fixes both bad messages in the table above.

`~speakerArray.(\name)` and `~ambiFormat.(\name)` sit beside `~sendNamed`/`~sendFor` and throw
the same way:

```
ERROR: ~speakers has no array called \mian. Known: [house, main].
```

**Adopted in all four panning defs**, which is what makes the guard do anything —
`~speakers[\main]` becomes `~speakerArray.(\main)` in `bufPlayer`, `noiseSynth`, `granubuf` and
`sineSlider`, and no direct `~speakers[...]` read remains in `synths/`. Open question 2 was
whether that churn is worth it; at four one-line edits it plainly is, and the earlier framing
of "every file forever after" overstated a five-def project. The array choice stays
per-instrument and per-file either way — only the lookup changed. `~speakers` is still ordinary
data and still readable directly; this is the lookup, not a new home for the venue.

---

# Part 2 — processor input/output

## The asymmetry, and what it is costing

The output side is a real contract. A def declares what it produced and what it produced it
*for*; `routeOutput` bakes one `Out.ar` per destination at SynthDef build time, checks every
width against `~sends`, applies the per-destination `auxAmpBuf` gain, and prints the routing
at boot. Every mismatch throws while the def compiles.

The input side has nothing. `reverb.scd` is the only hand-written def that reads a bus, and it
bypasses the wrapper on **both** ends:

```supercollider
sig = In.ar(in, 2);                     // width hardcoded, bus is a plain arg
sig = FreeVerb2.ar(sig[0], sig[1], mix, roomSize, damping);
Out.ar(out, sig * gain);                // 2 channels, wherever `out` points
```

with both buses wired by hand in `~bootServer`:

```supercollider
\out, ~sendNamed.(\main)[\bus],         // bus 0 -- but \main is 8 channels wide
\in,  ~sendNamed.(\reverb)[\bus],
```

### Finding 1 — the reverb return feeds 2 of 8 speakers

`~nOuts` is 8 and `~sends[\main]` is `( bus: 0, chans: ~nOuts )`. `FreeVerb2.ar` returns two
channels, written at bus 0. **So the reverb return lands on speakers 0 and 45° only** — two
adjacent speakers of the eight-speaker ring — while every voice's dry signal is panned across
all eight.

This was correct on the old stereo rig. Going to 8 channels made it wrong, and nothing said so,
because the one mechanism that would have caught it is the mechanism fx defs skip. It is exactly
the error `routeOutput` throws on for voices:

> `~synthOutputWrapper: offered % channels for %, but destination % is % wide.`

**Read from source, not measured** — worth confirming by ear or with a meter before and after,
but the arithmetic is not ambiguous.

### Finding 2 — three destinations have no reader

`\delay`, `\aux1` and `\aux2` are declared in `~sends` and no synth reads them: there is no
`delay.scd`, `~synthList` does not name one, and while `~id_bus_defs` carries `delay: (id: 2001)`
nothing starts it. A cue can `mix{ delay = 0.8 }` and the signal is dropped. Harmless today,
indistinguishable from a broken send when it matters.

## Item 4a — `reader:` and `validateReaders` — **DONE**

The half of the input contract that pays for itself immediately: **validation, with no wrapper.**

A destination is a bus voices write into, and something has to read it back out or the signal
is dropped. `validateReaders` checks that, by three routes in order:

| | |
|---|---|
| it accepts a `~speakers` array | the **hardware** reads it |
| a `~decoders` entry names its `~ambi` format | a **decoder node** reads it |
| it declares `reader: \someDef` | that SynthDef does `In.ar` on the bus — and `reader:` must name something in `~synthList`, or the map claims a consumer that was never loaded |

Anything matching none of the three is reported. On this project's actual `~sends`, that is
finding 2, now said out loud on every boot:

```
WARNING: ~sends: nothing reads \delay, \aux1, \aux2. A voice can send there and the signal
is dropped. Give each a `reader: \someDef` naming the SynthDef that does In.ar on that bus,
or remove the destination.
```

**Warns, never throws** — declaring a send before writing the fx that reads it is a normal
state while a piece is being built, and this runs on every boot. `~sends[\reverb]` now carries
`reader: \reverb`; the three unread destinations are commented `NO READER YET` so the warning
matches the file.

This settles open question 3 for the validation half: the declaration lives in **`~sends`**,
because that is the only place a boot-time check can see it without loading every def. Whether
a def *also* declares its input in its own file stays open, and is only worth it alongside 4b.

## Item 4b — `~synthInputWrapper` — **deferred**

Make the input half explicit in the def too. It would be **not** a mirror of the output wrapper,
for three reasons:

- Output is **one-to-many** — a voice feeds every destination it can offer for, at per-index
  `auxAmpBuf` levels. Input is **one-from-one**: a processor reads one destination. No gain
  array, no index order, much less machinery.
- Both are **compile-time**, which is the good news. `In.ar` needs a literal channel count
  exactly as the pan renders bake in, so `~synthInputWrapper.value(\reverb)` returning a
  correctly-sized signal is symmetric with what already happens, and fails the same way: while
  the def compiles.
- The **harder half is the processor's output** — item 5, and the reason that is a separate
  item rather than the same one.

```supercollider
var sig = ~synthInputWrapper.value(\reverb);   // 2 ch, width and bus from ~sends
sig = FreeVerb2.ar(sig[0], sig[1], mix, roomSize, damping);
~synthOutputWrapper.value(( /* what this offers is item 5's question */ ));
```

The bus stops being a hand-wired argument in `~bootServer` and comes from `~sends`, the way
the output side already works — deleting the last place a bus number is stated twice.

Three things fall out for free once a def declares what it reads:

| | |
|---|---|
| the feedback guard | a def declaring it reads `\reverb` must not write `\reverb` — checkable at compile time, which nothing does today |
| finding 2 | `validateSends` can report `destination \delay has no reader` at boot |
| the decoder stops being special | `PanLib.scd:728` already *is* this shape done inline — `In.ar(\in.kr(0), nCh)` with `nCh` from `~ambi`, buses from `~sendFor`. It would be the third caller |

### Why it is deferred

Two of those three payoffs already landed as 4a, without the wrapper — the unread-destination
warning is a `~sends` check, and the feedback guard is a two-line addition to the same function
whenever a def first declares an input. What the wrapper itself adds is the `In.ar` width and
bus, and against that:

- **One hand-written caller.** `reverb.scd` is the only def in `synths/` that reads a bus. The
  would-be second caller, the generated decoder at `PanLib.scd:728`, is *generated* — it already
  reads `~ambi` and `~sendFor` directly, and routing it through a REPL-facing wrapper would make
  it read a global it currently receives as config, which is backwards.
- **It removes a runtime knob for no current gain.** `in` is a plain `\in.kr` today, settable
  with `/n_set`. Baking the bus in at build time is right for outputs — the pan renders bake in
  regardless — but for a single `In.ar` it buys the same number it already gets from `~sends`
  via `~sendNamed` in `~bootServer`, one line away.
- **The width it would enforce is the one thing item 5 may change**, since the reverb's input
  width is a live question under an ambisonic design.

So: build it when a **second hand-written processor** exists, and let that def's needs shape it,
rather than generalising from one. The `reader:` key is already the hook it would look up.

## Item 5 — multichannel reverb

Finding 1 is a two-channel return on an eight-channel ring, and the obvious repair — pan the
`FreeVerb2` pair across the array — is the wrong axis. **Panning a stereo return puts the tail
at two points on the ring.** A reverb tail should be *diffuse*; two correlated point sources is
what you get from a bad PA, not a room. Fixing the channel count without fixing the diffusion
trades a visible wrong answer for an invisible one, which is why this goes last rather than
first: it is a DSP decision, not a routing change.

`FreeVerb2` is a stereo algorithm. The real question is what replaces or wraps it.

| | approach | cost / result |
|---|---|---|
| **A** | **Decorrelate the stereo return to N channels** — per-channel short `DelayN` at mutually prime times (~7–23 ms), or per-channel allpass chains | Cheapest, an evening. Fixes width and buys real diffusion. Still one stereo algorithm underneath: the tail's modal structure is identical on every speaker, so it can read as one reverb smeared rather than a room. A legitimate interim if the two-speaker return becomes audible before this item lands |
| **B** | **A true multichannel FDN** — N delay lines with a Householder or Hadamard feedback matrix, N outputs tapped directly | The standard technique, and the only one that produces genuinely independent-sounding tails per channel. Hand-built in SC (`DelayC` + a matrix mix); check sc3-plugins first. Most work, best result, a real DSP job |
| **C** | **Encode instead of pan** — the reverb offers `ambiMain:` and never learns what a speaker is | Most likely the right fit *here*, because the infrastructure already exists: `~ambi[\ambiMain]` at order 3, `~sends[\ambi]`, and `~decoders.mainDec` rendering to whatever the venue is. The reverb survives a change of room, which is the whole reason the decoder layer exists |

**C composes with A and B rather than competing** — decorrelated or FDN outputs are what you
encode. The two ends of C:

- *Simplest:* the tail as **W only** — omnidirectional, fully diffuse. Note this is **not**
  `~panLib.hoa.encode`, which places a point source at an azimuth; W-only is the signal in
  harmonic 0 and zeros in the other 15. Whether that earns a `hoa.omni` in `PanLib` or stays a
  literal in the def is worth deciding rather than defaulting.
- *Better:* several decorrelated tails encoded at spread azimuths — diffuse but with structure,
  and it uses the order-3 bus for something instead of paying for 16 channels to carry one.

### What applies whichever is chosen

Both hazards from the earlier draft of this item survive the change of approach, and both
produce silence that looks like a broken reverb:

1. **`auxAmpBuf` unset is an active value.** `routeOutput` multiplies by
   `Index.kr(\auxAmpBuf.kr(0), i)`, and buffer 0 is the zeroed null buffer — so a persistent
   synth started by `startPersistentSynth`, which never sets `auxAmpBuf`, is routed **nowhere**.
   This is the documented "an argument you never sent is an active value" trap landing squarely
   on the obvious implementation. Either give `startPersistentSynth` a small buffer holding 1.0
   at the right index, or give `routeOutput` a mode using a plain `\gain.kr`. **Preferred: the
   plain-gain mode** — a return level is a mix decision made once at boot, not a per-voice
   envelope, and the reverb already has a `gain` arg doing that job.
2. **Do not let an fx def offer a tap.** `\reverb` accepts `\stereo`; a reverb offering
   `stereo:` would feed its own input. It works out today only because a def offering one
   rendered signal matches nothing else — an accident, not a guard. Item 4's feedback check is
   what turns it into one.

The **input** stays a 2-channel send under all three, and that is defensible: you are feeding a
diffuser, not preserving an image. Item 4 comes first for the declarative bus wiring and the
feedback guard, not because the input has to widen.

---

## Rejected: a `~lib.()` container for the required globals

Written up rather than dropped, because it is a reasonable-looking idea that will otherwise be
proposed again.

The proposal: wrap the required globals in one object, `~lib[\speakers]` and so on, instead of
14 names at top level.

**Measured first, since it is the objection everyone expects to be fatal and it is not.**
`().respondsTo(k)` over the candidate names, no server needed:

```
free: lib cfg venue settings env speakers sends ambi decoders panLib room
      project require requires needs input inputs output outputs sink reader
      accepts offers bus chans
SHADOWED: source
```

So `~lib.speakers` would work *today*. The shadowing objection survives only in weaker form:
`~lib[\speakers]` is safe permanently, dot access is safe until some future SC version adds an
`Object:sends` — at which point it fails as `Primitive '_BasicAt' failed` somewhere else
entirely, the same trap as `~speakers.pair` and `Event:stop` shadowing `~synthWatcher.stop`.
**If a container is ever built, index it, do not dot it.**

The reasons it is rejected are the other three:

1. **It does not reduce what you track.** The boot script still sets the same 14 things; they
   gain a prefix. The count is a property of what the library needs, not of how it is spelled.
2. **It weakens the audit.** `audit_globals.py` works because each setting is a distinct token.
   `~lib[\speakers]` stays greppable; `~lib[key]` inside a loop does not. The tool's value is
   that it is mechanical.
3. **It does not fix the defect.** The measured failures are bad error messages. `~lib[\speakers]`
   returning nil produces `Message 'at' not understood` — character for character what
   `~speakers` nil produces now. A namespace is not a guard; items 1 and 3 are.

There is one genuine benefit it would have delivered — binding the venue explicitly so a def
cannot read a global it was not given (open question 3 in the inventory doc, `Environment.use`
around each def in `loadSynths`). That is worth revisiting on its own terms if load-order
accidents ever actually happen. They have not; `~bootServer` orders the loads correctly and
nothing else compiles defs.

## Open questions

1. ~~How Python reads the requirements table~~ — **settled**: parse the `.scd` literal. Keeps
   the audit at ~0.1 s with no SC run; an emitted table would only be as fresh as the last boot.
2. ~~Whether item 3 is worth touching every SynthDef for~~ — **settled**: yes, four one-line
   edits.
3. **Where the input declaration lives** — *partly settled*. `~sends` carries `reader:`, because
   a boot-time check cannot see a per-def declaration without loading every def. Whether the def
   *also* declares it is open, and only worth deciding alongside item 4b.
4. **Which reverb architecture** (item 5) — A, B, C, or C over B. Decide by ear, not on paper:
   the ambisonic route is architecturally the cleanest and may still sound worse than an FDN
   tapped straight to the ring, because a diffuse tail is one of the things a decoder is worst
   at. Build A first as the reference to compare against — it is an evening's work and it makes
   the comparison possible.
5. **Whether `validateReaders` should ever throw.** It warns today, deliberately. If a show has
   ever gone out with a silently-dropped send, that is the argument for a strict mode at
   performance time — the same shape as `~autoWatchSynths` being false for a show.
6. **`~nOuts`.** Still project-local and read by nothing outside the boot script, where it keeps
   `~speakers[\main][\channels]`, `~sends[\main][\chans]` and `numOutputBusChannels` in step.
   `panning-plan.md` item 6 wants it retired; that is already true of the library, and what
   remains is only the boot-script convenience. Item 5 does not depend on it either way.


---

# Part 3 — merging `~ambi` into `~sends`

## Why the separate container did not earn its keep

`~ambi` was a container whose entries held exactly one integer. The argument for keeping it —
an ambisonic bus has no geometry, its width is derived, and nothing plays out of it — explains
why ambisonics **differs from speakers**. It does not explain why it needs **its own namespace**.

The property that justifies `~speakers` having names is that **the name carries information the
width does not**. `\house` (4ch, uneven ring) and `\subs` (4ch, a pair with distance) are the
same width and utterly different things; a signal panned for one must never reach the other's
buses, and the name is the only thing preventing it.

Ambisonics has no such distinction. **Order fully determines the type** — any order-3 ACN/N3D
signal is mathematically interchangeable with any other. So a separate name-space added ceremony
and discriminated nothing.

`~speakers` stays separate, and now for a reason rather than by symmetry: geometry has five
consumers with nothing to do with routing (VBAP buffers, decoder design, `venue.json`, the
Python toolkit, the panning methods), and an array describes the room whether or not anything
routes to it.

## The shape

A destination is ambisonic when it declares `hoaOrder:`. `packSends` derives `chans` from it,
in the same pass that fills in an omitted `bus`:

```supercollider
( name: \ambi,     accepts: \hoa, hoaOrder: 3 ),   // -> chans 16
( name: \ambiVerb, accepts: \hoa, hoaOrder: 1 )    // -> chans 4
```

`hoaOrder` rather than `order` on purpose, for two reasons: `Object:order` shadows dot access
(the trap `CLAUDE.md` singles out for exactly this work), and the key's *presence* is what marks
a destination ambisonic, so it should say so.

## Truncation, which the old design could not express

`routeOutput` matches a `hoa:` offer against any `accepts: \hoa` destination, and **accepts any
order at or above the destination's own, truncating**:

| offered | destination | result |
|---|---|---|
| 16 (order 3) | 16 (order 3) | pass through |
| 16 (order 3) | 4 (order 1) | **truncate to the first 4** |
| 4 (order 1) | 16 (order 3) | throws — harmonics cannot be invented |

This is sound rather than convenient: **ACN is order-nested by construction.** Channel 0 is W,
1–3 are first order, 4–8 second, 9–15 third, so the first 4 channels of an order-3 N3D signal
*are* a complete, correctly-scaled order-1 signal. Measured with spaudiopy, four directions,
`max |Y3[:, :4] - Y1| = 0.0` — exactly zero, not near it. ATK follows the same convention, which
`CLAUDE.md` already records as agreeing with spaudiopy to 1.8e-15.

It is directly analogous to `\stereo` falling back to a duplicated `\mono` tap, and it is what
makes a first-order convolution reverb work off the order-3 encode with no second encoder: the
reverb declares `hoaOrder: 1` and gets FOA. That also costs 16 convolutions rather than 256,
since a full HOA convolution is an N×N matrix of IRs.

**The old design could not say this.** `validateSends` enforced `chans == nHarm(format)`, so two
destinations accepting `\ambiMain` both had to be 16 wide; expressing a first-order send meant
adding a second `~ambi` entry purely to name an integer.

## What it removed

- one container and one namespace — destination names and format names were two sets of names
  for one thing
- **`~sendFor` for the case it existed for.** A `~decoders` entry knew a *type* (`\ambiMain`) and
  not a destination name, so it needed a reverse lookup by `accepts`. It now names the
  destination and uses `~sendNamed` — no `detect` by type, and none of the ambiguity that lookup
  had (`accepts` is legitimately non-unique: `\delay`, `\aux1` and `\aux2` all accept `\mono`)
- the possibility of `chans` disagreeing with the order — it is derived, not cross-checked
- a name appearing in both `~speakers` and `~ambi`, where `validateSends`' `case` would silently
  have preferred the speaker reading

## What it cost

`venue.json` keeps its `"ambi"` block, built from the hoa destinations rather than from `~ambi`,
so the Python toolkit's `Venue.order_for()` and `--ambi <name>` needed no change at all. The
block is now keyed by destination name.

Signatures that lost their `ambi` argument: `validateSends`, `writeVenue`,
`~panLib.hoa.decodeMatrix`, `~panLib.hoa.buildDecoders`. `nHarm` reads `cfg[\hoaOrder]`.
`~ambiFormat.(\name)` survives as a guard — it resolves a destination and asserts it is
ambisonic, so a def encoding into a non-hoa destination is told so by name.


## What implementation found that the design did not

Both were caught by `tests/sc/`, and neither by the no-server probe written alongside the change
— worth recording, because the probe was written from the design and therefore shared its blind
spots.

**1. `encode` read `cfg[\order]` directly.** Converting `nHarm` to `hoaOrder` left
`HoaEncodeDirection.ar(..., cfg[\order])` reading a key that no longer exists, so ATK received
`nil` as the order. It surfaced one graph away as

```
ERROR: [HoaUGen] In number of channels (16) does not match expected numInputs (4).
```

with every encoded reading `0.0` — the classic broken-instrument signature. The fix was not just
the one call site: `~panLib.hoa.orderOf` is now **the** place an order is read out of a config,
with `nHarm` defined in terms of it, so there is one definition and one error message rather than
two call sites that can drift. (`orderOf` measured free of `Object`/`Event` methods first.)

**2. `chans` can now legitimately be nil before `packSends` runs.** It used to be declared on
every destination, so `routeOutput` could assume it. With ambisonic widths derived, a fixture that
skipped `packSends` reached `arr.size > dest[\chans]` and failed as
`ERROR: binary operator '>' failed` — a message naming nothing useful. `routeOutput` now checks
for it by name and says that `packSends` derives the width and has to run first;
`validateSends`' existing missing-field error says the same. The test fixture packs its map, which
is what `~bootServer` does anyway.

The general shape: **deriving a value moves the failure from "declared wrong" to "not derived
yet"**, and the second kind needs its own error message. That is the cost side of the merge, and
it is one guard per consumer.


## Part 3b — the defs encode, and a second decoder

With the merge landed, nothing offered `hoa:`, so the `\ambi` bus carried no signal and
`mainDec` decoded silence. All four defs now encode.

**Each keeps its direct-panning version commented out beside the live one**, because the choice
is per instrument and reversible in one line. They are alternatives, never both: `main:` and a
decoded `hoa:` arrive on the same speakers, so a def offering both is heard twice.

**Cue values did not change.** `linear`/`ring` take channel-index positions and `hoa.encode`
takes degrees, so each def converts — `panSig * (360 / chansOf(main))` — rather than
reinterpreting the number. On an even N-speaker ring channel *i* sits at *i*·360/N degrees, so an
existing `pan` of 0.5 still points where it used to. `sineSlider`'s `width` converts with it and
keeps meaning the same angular spread.

Two defs needed more than a swapped offer:

- **`sineSlider`** drops `~panLib.widen` and encodes its two detuned oscillators directly, one
  per azimuth, summed. That is what `widen` did; with two sub-sources the helper hid more than it
  saved, and summing encoded signals is just addition — B-format is linear, so N sources sum as
  they would in air.
- **`granubuf`** moves to `hoa.encodeGains` with `numChannels` = 16 harmonics rather than 8
  speakers; the granulator does not know the difference, which is why per-grain encoding works at
  all. **Its fx tap changes from `sig.sum` to `sig[0]`** — W, the omni component. Measured in
  the SuperCollider repo's `test/probe_hoa_w.scd`: W's gain is exactly 1.0 at 0/45/90/180/270/337.5°, while the sum of
  all 16 harmonics is direction-dependent and so is not the source.

### The stereo decoder

`~decoders.monitorDec` renders the same B-format bus to a new `~speakers.monitor` pair at ±30°,
which is the point of decoding per venue rather than per voice: **one encode, several renders.**
`\projection` over the declared positions rather than `\panto`, which would derive an even ring
from `channels` and place the pair at 0 and 180°.

Be clear what it is for. **Two speakers cannot resolve azimuth from B-format** — measured, and the
reason `~decoders` shipped empty while this was a stereo rig. It is a downmix for checking
balance, level and mono compatibility, not for judging placement. Judge placement on `\main`.

Its buses are **private** (124..125), because `\main` owns the hardware outs. To hear it as an
**alternative** to the 8-channel decode — both decoders stay running — use `~soloDecoder`:

```supercollider
~soloDecoder.(\monitorDec)   // stereo downmix on outs 0..1
~soloDecoder.(\mainDec)      // back to the ring
```

It points the soloed decoder at bus 0 and mutes every other one **in the same call**, which is
why it is a function rather than a note in a comment: repointing without muting puts two decodes
into the same outs, and they sum into something that sounds like a broken decode rather than like
two decoders. Nothing is rebuilt — `out` and `gain` are ordinary controls on the generated def
and `gain` is lagged, so it fades. That is the difference from `~switchDecoder`, which changes the
matrix and therefore costs a def rebuild and a respawn. A decoder that is not soloed keeps its own
`out`, so a feed a recorder is watching stays where it was.

Measured on the buses in the SuperCollider repo's `test/test_solo_decoder.scd`, including the failure it exists to
prevent: after soloing the monitor, out 7 is silent rather than still carrying the ring.

**Known gap this exposes:** `validateReaders` treats any destination accepting a `~speakers`
array as read by the hardware, which is only true inside the hardware bus range. A speaker
destination on private buses — exactly what `\monitor` is — is read by nothing and is not warned
about. Tightening it to "accepts a speakers array **and** sits below `numOutputBusChannels`"
would be correct, and would then warn about `\monitor` until it is routed. Not done: the warning
would fire on the legitimate case that motivated it, and deciding which way that should go is a
judgement about how these feeds get used.
