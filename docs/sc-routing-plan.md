# Routing: abstract synths, push/pull buses, and hardware IO

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

Working document for the SC routing layer — `~/Documents/SuperCollider/lib/ServerFramework.scd`
(outside this repo), the config blocks in `proj/sc-dev/start_sc_server.scd`, and the SynthDefs
that currently name buses. **Stages 0–6 have landed, and every deferred fix. Stage 7 (metering) has not, and is optional.**

## Why

Two problems, one fix.

**SynthDefs are not reusable.** A def names its speaker array (`~speakerArray.(\main)`) and its
ambisonic bus (`~ambiFormat.(\ambi)`) — both piece-specific names living in shared library files.
The same `granubuf` cannot be VBAP'd across a house rig in one piece and panned across a pair in
another without editing it. This reverses `CLAUDE.md`'s *"A SynthDef names its own speaker array"*,
which was an inference that accumulated authority rather than a decision.

**There is no input side.** One hand-written def reads a bus (`reverb.scd`), with a hardcoded
`In.ar(in, 2)` and the bus passed in from the boot script. Nothing is checked, nothing is live.

The motivating goal is bigger than either: **wrap hardware IO in SynthDefs**, so every stream in
and out has one place it can be metered, recorded or limited. Today voices write straight to bus 0
and nothing can see them.

## Order of work

| | | |
|---|---|---|
| 0 | **Prep** — extract `adaptWidth` from `routeOutput`, add `target` to `startPersistentSynth` | **landed**, no behaviour change |
| 1 | **`~renders`** — spatialisation leaves the synths | **landed**, the core |
| 2 | **Pull side** — `routeInput`, `reverb.scd` converted | **landed** |
| 3 | **`~groups`** — execution order as config | **landed**, with `~nodes` |
| 4 | **Hardware output wrappers** | **landed**, everything audible moved |
| 5 | **Hardware input** | **landed**; it IS testable headless |
| 6 | **C++ boundary** — `deepFree`, clear a list, drop the repair, topology over OSC | **landed** |
| 7 | **Metering** | optional, off by default |

### Stage 0, as built

`~serverFramework.adaptWidth(sig, dest, label, who)` holds the whole width rule — mono fill,
B-format truncation, exact match otherwise — and returns `( sig:, truncated: )` rather than a bare
array, so the caller can print that a truncation happened without re-deriving it from the widths.
`who` defaults to `"~synthOutputWrapper"`; `~renders` passes its own, because "offered 3 channels
for `\mainRound`" and "offered 3 channels for `\mono`" are different mistakes.

Two things stayed where they were. The `chans`-is-nil guard is still in `routeOutput`: it fires for
destinations that got *no* offer, which `adaptWidth` never sees, and its message points at
`packSends`. And `startPersistentSynth`'s new `target` defaults to `1`, which is what it always
sent — the decoders and the reverb are untouched until `~groups` exists to name something else.

### Conformed to this document, 2026-08-13

The stage notes below were written while each stage landed, and several record
**departures from this document that have since been undone, plus a few things that no longer
exist at all**. Read them for the reasoning and the measurements, not as a description of the
system. Specifically:

| a note may mention | what is actually true |
|---|---|
| `~onesBuffer`, "input gains default to ONE" | gone. `inAmpBuf` defaults to bufnum 0 like `outAmpBuf`; a node declares `in:` levels in `~nodes` |
| `~spawnGroups` | gone. The boot script sends `~groupIDs[\source]` with `/sc/reset` |
| `auxAmpBuf` | renamed `outAmpBuf` |
| `~sends` with `speakers:` / `hoaOrder:` / `accepts:` | a bus is a width: `chans:`, a number or a function |
| `~renders` without `speakers:` / `order:` | the render carries both; the bus has no geometry |
| `~ambiFormat`, `~sendForSpeakers`, `~id_bus_defs`, `routeOutput`, `~bAuxBusMap` | all gone |
| azimuth "positive counter-clockwise" | positive CLOCKWISE; 90 is RIGHT |
| a def naming the bus it reads — `from: [\reverb]`, `chans:`/`order:` as a prefix of it | gone. A def says `reads: N, chans:` and names nothing; the destination is the `~nodes` entry's `reads:` (or `sc_lib.dynamic_input`), and `order:` on a read went with the name it needed. See `docs/generic-input-defs-plan-v2.md` |
| `self.pulled` / `pulledBy`, `validateReaders` observing compiled defs | gone. `validateReaders` reads `~nodes` `reads:` instead — config, like its other two routes |
 The boot scripts, the library and
the tests now follow the config above: `~sends` is widths only (`chans:`, a number or a function),
a render carries its own `speakers:`/`order:`, `~speakers` uses `chans:`, `~decoders` uses
`from:`/`to:`/`method:`, destinations are named `\mainOut`/`\monOut`, and the blocks appear in the
order this document lists them. Where a stage note and the config disagree, **the config is right**.

What the notes are still good for is the reasoning and the measurements — why the reverb was silent,
why input gains default to one, what `/g_deepFree` does that `/g_freeAll` does not.

### Stage 1, as built — where it diverged from the sketch

The config above was a sketch. Five things came out simpler, and one harder.

**A render names a method and a destination; the destination supplies the geometry.** The sketch
had `( name: \mainRound, method: \vbap, speakers: \main, to: \mainOut )`. `speakers:` and `order:`
are both redundant — the destination already declares `speakers: \main` or `hoaOrder: 3` — so they
are gone, and with them two ways for a render to contradict its own destination. Wanting the same
array on a different bus is a second `~sends` destination naming that array, which also brings back
"the name is the type" for free.

**`accepts:` did not collapse entirely into `chans:`.** Open question 6 settled as *the destination
declares what it carries*: `speakers: \main`, `hoaOrder: 3`, or a plain `chans:`. Both of the first
two derive the width, so there is still one place a width is stated — but a bus is not merely a
number, because `validateReaders`, `~ambiFormat`, `buildDecoders` and `writeVenue` all need to know
which kind it is.

**The `auxBus` opt-out needed no mechanism.** The worry was that `reverb`, being in `~renders`,
would feed the reverb bus it reads. It does not, because a def opts out simply by **not offering a
`dry` tap** — already in the contract. No `matrix: false`.

**Gain slots are the matrix destinations plus the render names — not all of `~sends`.** A
destination that only ever receives placed signals has no slot of its own. Renders were named
`\main` rather than `\encoded` so the ~20 existing `mix{ main = ..., reverb = ... }` call sites in
`proj/sc-dev/` kept working unchanged.

**Positions had to become degrees**, which the sketch never addressed. Once the config picks the
method, a channel-index position changes meaning when a piece re-routes an instrument — and the
old per-def conversion (`* 360 / chansOf(main)`) needed the def to know its speaker array, which is
exactly what stage 1 removes. Degrees is also what `~speakers` is written in.

**`granubuf` needed more than `~panGainsFor.(pos)`.** It asks `~renderSlot.()` for three things:
the width to produce, the gains for a position, and `auxTap` — *which* channel of what it produced
is the unplaced tap, since that is W for an encode and the channel sum for speaker gains, and the
def no longer knows which it did. A def that places its own signal may have exactly **one** render
entry, since it produces a single array at a single width; that is asserted, not discovered.

> **Superseded 2026-08-15** (`docs/bformat-reverb-plan.md`). The one-entry limit was a *lookup*
> limitation rather than a physical one: `~renderSlot` took no rendering name, so with several
> entries it could not say which it was answering for. It now takes one, `placedBy` holds a list,
> and a def whose renderings need different signals keys `render:` by rendering name. The reasoning
> above still holds for why `auxTap` exists — only the "exactly one" clause is gone.

Measured on the way, and not previously written down: **`Array:includes` is identity-based**, so two
equal-but-distinct Strings compare false. Symbol comparisons are safe because Symbols are interned,
which is why it only bit in a test comparing returned names. Use `indexOfEqual`.

Two loose ends stage 1 left, both filed under "Deferred fixes" below: `~bAuxBusMap` is now dead,
and `def_slots` in the Lua mirror is permissive.

### Stage 2, as built

Built to the plan's shape -- `~synthInputWrapper.value(( from: [\reverb] ))`, bus a control, width
baked, `chans:`/`order:` for the prefix read. Two things the plan left open, resolved:

**Input gains default to ONE.** `inAmpBuf` keeps `auxAmpBuf`'s shape, but its default bufnum is a
new all-ones buffer rather than bufnum 0. Zero is right for a sender and wrong for a reader: gating
a send is the sender's job, and an fx should hear what it is pointed at. Without this the reverb --
a persistent node the boot script starts, not something a cue spawns, so nothing ever sets its
`inAmpBuf` -- was silent with no error, which is the hazard the plan flags for hardware wrappers
arriving a stage early.

**`reader:` is gone with nothing replacing it.** The plan's target `~sends` has no such key, and the
answer is smaller than a config block: `routeInput` records which destinations it read as each def
compiles, so `validateReaders` moved after `~reloadSynths` and observes rather than trusts.
`~reloadSynths` clears that record on a full reload only.

`fixed:` -- the plan's gains-buffer-free form for hardware wrappers -- is deliberately NOT built:
no caller until stage 4.

Measured on the way: **`Buffer.alloc` is asynchronous**, so a `/b_fill` sent straight after it can
land on a buffer that does not exist yet and leave the contents zero. `allocOnesBuffer` uses
`Buffer.sendCollection` instead. `test_receives.scd` caught this, which is the whole argument for
asserting on the instrument in the same run.

### Stage 3, as built

`~groups` is the plan's ordered list, `\name -> id` pinning where the app has to agree. It pulled in
**block 6, `~nodes`**, which the stage list does not name — because a persistent node has to say
which group it runs in, and "per-block group assignment" is decided against, so there was nowhere
else for that to live. `~nodes` replaces `~id_bus_defs`; `id:` is still accepted and assigned in
name order when absent.

**It also fixed a live defect stage 1 introduced.** Going through `routeRenders` meant every write
was scaled by `auxAmpBuf`, and a persistent node is not spawned by a cue, so nothing ever set it —
bufnum 0 is the zeroed null buffer, so **the reverb's return was silent**. Measured at 0.0 against a
known-good meter reading 0.6, and 3.46 once `~nodes` gave it `out: ( verbOut: 1.0 )`. The plan
called this exactly (*"without them the node reads the null buffer and is silent"*), which is the
argument for building block 6 with block 4 rather than after it. `packNodes` now warns for any node
with renderings and no `out`, so the class cannot come back quietly.

Groups are created as children of **group 1**, not at the root, because `ensureVoiceGroup` still
sends `/g_new 1500 0 1` when it repairs a missing voice group — a flat root layout would disagree
with the app after any repair. That moves in stage 6. `~voiceGroupID` survives as `\source`'s pinned
ID, stated once.

`~reverb` stays the running **Synth** (`~nodeSynths[\reverb]`), not its config entry, so
`~reverb.set(\roomSize, 0.5)` still works at the prompt — caught by a probe that hung when it did
not.

### Stage 4, as built

`~hardware.out` is the plan's block 1, output half. `\main` moved off bus 0 to a private bus and a
generated `hwOut_main` wrapper carries it to channels 0..7 — so **nothing but a wrapper writes to a
hardware channel any more**, and every stream out has one place to be gained, muted, metered or
recorded. `\hwOut` is last in `~groups`.

Fixed form as specified: literal bus, literal width, **no gains buffer**. Plus a lagged `gain` and
an instant `mute`, and the checks that make the patch safe — a wrapper may not read a bus inside the
hardware range (it would read what it writes), two wrappers may not overlap (they would sum into the
same outputs), and a wrapper may not run past `numOutputBusChannels`.

`~soloDecoder` no longer means "outs 0.." — it means the destination the first wrapper reads, via
the new `~hardwareOutBus`. Pointing a decoder at bus 0 would now write *underneath* the wrapper
rather than through it.

Measured end to end rather than read (`probe_hardware.scd`, scratch), at two points because a
silent rig and a broken decoder look identical from one:

| | |
|---|---|
| known DC on channel 0 (instrument check) | 0.6 |
| `\main`'s private bus 64 | 3.46 |
| hardware channels 0..7 | 6.17 — the wrapper carried it |
| ...with the wrapper muted | 0.0 |

(The two signal readings differ because a `roomSize: 0.9` reverb tail was still rising between them,
not because the wrapper has gain — it is unity.)

### Stage 5, as built

`~hardware.in` is the other half of the converter patch: a wrapper reads hardware input channels and
writes them to a private destination, in the `\hwIn` group, which is now first in `~groups`.

**Hardware inputs are not buses 0..** — they sit above the outputs, at `NumOutputBuses.ir + channel`.
`In.ar(0, 2)` to get the first two inputs gets the first two OUTPUTS, which on a working rig is a
feedback path rather than silence. `SoundIn.ar` exists to hide that; the wrapper writes it out so the
arithmetic is visible beside the channel number.

The plan called this "not testable headless" and that turned out to be wrong — the built-in
input is enough. Measured (`probe_hw_in.scd`, scratch), structural first because what a microphone
happens to be picking up is not deterministic:

| | |
|---|---|
| known DC on `\liveIn` (instrument check) | 0.476 |
| injected at bus 8 = `NumOutputBuses + 0`, read at `\liveIn` | 0.841 — so the wrapper reads the INPUT buses |
| the built-in microphone, nothing injected | 0.0176 — live audio |

That middle row is the assertion worth keeping: a wrapper reading `In.ar(0, ...)` would not see an
injection at `NumOutputBuses + 0` at all. It only survives being written because `\hwIn` runs after
the server has copied the device in at the top of the block.

`\liveIn` is warned about by `validateReaders` — correctly, since nothing reads it yet.

### Stage 6, as built

All four changes, and each one *reduces* what C++ knows:

**`/g_deepFree` replaces `/g_freeAll`.** `freeAll` on a parent deletes its sub-groups; `deepFree`
frees synths recursively and leaves every group standing. Now asserted in both directions by
`test_group_clear.scd`, promoted from `probe_group_clear.scd` — which had asked the question and
guessed the wrong answer.

*Reversed 2026-10-31:* the clear is `/g_freeAll` again. Chains (2026-08-15) put app-made groups under
the voice group, and `deepFree` left one standing empty per chain at every clear; the boot-script
nesting it protected was decided against (table below), so nothing under a clearable group is the
boot script's. An app crash still sends no clear, so the server keeps sounding either way.

**A LIST of clearable groups, not one.** `m_clearGroupIDs`, defaulting to just the voice group.

**`ensureVoiceGroup` is gone.** It sent `/g_new 1500 0 1` — the only place C++ asserted anything
about the node tree, and it asserted something `~groups` now decides. A missing group is reported
loudly and never repaired: a repair that puts the group somewhere the config did not ask for is
worse than the failure it hides.

**`osc.voice_group` left `config.json`.** The boot script sends the clearable IDs with `/sc/reset`;
`ConfigLoader` still reads the key as a starting value and an override for a server booted without a
script, but nothing ships it. Which groups are spawnable is declared by `~spawnGroups`, named rather
than derived — "the group with nothing persistent in it" would be a rule living in code and
invisible from config.

**Groups stayed under group 1.** The constraint that kept them there is now lifted, but moving them
to the root buys nothing functional today and would change ordering for anything using group 1
(including every probe that meters at its tail). Worth doing deliberately, not as a side effect.

`probe_in_bus.scd` also became `test_in_bus.scd` — `routeInput` depends on its result, so it is no
longer a question but a constraint.

---

## The config

Read top to bottom. Names are Symbols resolved at boot, so forward references are fine.

**This is still the sketch, and blocks 3 and 7 are now out of date** — see "Stage 1, as built"
above for what `~sends` and `~renders` actually look like. Blocks 1, 4 and 6 (`~hardware`,
`~groups`, `~nodes`) are unbuilt and remain the plan for stages 3–5.

```supercollider
// 1. THE CONVERTER PATCH -- the only place hardware channel numbers appear,
// and the only synths that touch them. One generated wrapper per entry, each
// with its own gain, meter and mute.
~hardware = (
    out: [ ( from: \mainOut, startCh: 0 ),        // -> outs 0..7
           ( from: \monOut,  startCh: 8 ) ],      // -> outs 8..9
    in:  [ ( to:   \liveIn,  startCh: 0 ) ]       // ins 0..1 ->
);

// 2. THE ROOM -- independent of the patch above: the same array moves to
// different channels at a different venue without its geometry changing.
~speakers = (
    main:    ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ),
    monitor: ( chans: 2, azim: [30, -30] )
);

// 3. INTERNAL BUSES -- no bus numbers, all assigned above the hardware range.
// `chans:` is a number or a function resolved at pack time (helpers do not
// exist yet when this block runs). `auxBus:` marks a bus every synth feeds.
~sends = [
    ( name: \mainOut, chans: { ~chansOf.(\main) } ),
    ( name: \monOut,  chans: { ~chansOf.(\monitor) } ),
    ( name: \ambi,    chans: { ~hoaChans.(3) } ),
    ( name: \reverb,  chans: 2, auxBus: true ),
    ( name: \delay,   chans: 2, auxBus: true ),
    ( name: \liveIn,  chans: 2 ),
];

// 4. EXECUTION ORDER -- ORDER ONLY, this routes nothing. IDs assigned and
// exported; \source pinned so the app's fallback agrees with it.
~groups = [ \hwIn, \source -> 1500, \fx, \decode, \master, \hwOut ];

// 5. SYNTHS TO LOAD -- load order, and what SynthWatcher watches.
~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];

// 6. PERSISTENT INSTANCES -- IDs assigned and exported, addressed by name.
// `in`/`out` are level tables; without them the node reads the null buffer
// and is silent.
~nodes = (
    reverb: ( group: \fx, in: ( reverb: 1.0 ), out: ( verbOut: 1.0 ) )
);

// 7. HOW EACH SYNTH REACHES A BUS -- every entry names itself and its
// destination, no defaults. The name is the mix{} slot name. Synth files know
// none of this. No `method:` means write through unchanged.
~renders = (
    noiseSynth: [
        ( name: \mainFlat,  method: \linear, speakers: \main, to: \mainOut ),
        ( name: \mainRound, method: \vbap,   speakers: \main, to: \mainOut ),
        ( name: \encoded,   method: \hoa,    order: 3,        to: \ambi    ),
    ],
    granubuf:  [ ( name: \mainRound, method: \vbap,   speakers: \main, to: \mainOut ) ],
    bufPlayer: [ ( name: \encoded,   method: \hoa,    order: 3,        to: \ambi    ) ],
    reverb:    [ ( name: \verbOut,   method: \linear, speakers: \main, to: \mainOut ) ],
);

// 8. AMBISONIC DECODING -- several decoders may read one bus. Order derives
// from the source bus width. `method:` or `matrixFile:`, never both.
~decoders = (
    mainDec: ( from: \ambi, speakers: \main,    to: \mainOut,
               method: \modeMatch,  group: \decode ),
    monDec:  ( from: \ambi, speakers: \monitor, to: \monOut,
               method: \projection, group: \decode )
);
```

## What a SynthDef looks like after

It offers a signal and a position, and names nothing:

```supercollider
~synthOutputWrapper.value(( aux: sig, render: ( sig: sig, pos: panSig ) ));
```

`granubuf` is the exception — it applies gains per grain inside the granulator, so it asks for the
numbers (`~panGainsFor.(pos)`) rather than being handed a placed signal. `PanLib` already has a
`*Gains` form of every method.

**Gains fold in before the panner**, which the old shape could not do: the def used to hand over an
already-panned array, so the gain could only multiply afterwards. One multiply per rendering
instead of one per channel — 1 rather than 8, or 1 rather than 16 for order-3.

## Gain slots

`~sends` names plus every distinct `~renders` name, in one global list. `mix{}` stays name-based,
which is the whole point of it. Two renderings to one bus get two names, so they crossfade rather
than sum; a name used by two synths is the same slot *number*, but each instance has its own buffer
(`sc.lua` pools per `(node, arg)`), so nothing is shared at runtime.

`sc.lua` already warns per `(def, arg)` against `synth_controls.lua`. The same machinery, given the
per-def render list, warns when a `mix{}` sets a level the def has no rendering for.

## Pull side

`~synthInputWrapper.value(( from: [\reverb] ))` — explicit bus names only. No kind-based selection:
every real case (the reverb, a one-shot filter, the hardware wrappers) names one bus, so the
matching machinery has no caller yet.

Gains via `inAmpBuf`, same shape as `auxAmpBuf`, live. Bus stays a control (`\in.kr(default)`) so a
spawned filter is pointed at spawn time and can be moved while running; width is baked, because it
must be.

Hardware wrappers use a **fixed** form — literal bus, literal width, no gains buffer. An unset
buffer reads bufnum 0, the zeroed null buffer, so a matrix-fed wrapper would take the whole rig
silent with no error.

## Signal flow vs. execution order

Groups guarantee producers run before consumers. They route nothing — a voice panned straight to
`\mainOut` never touches a decoder.

For post-processing, add a bus rather than reading backwards: voices and decoders write
`\mainSum`, a processor in `\master` reads it and writes `\mainOut`, the wrapper reads `\mainOut`.
Reading a later group's bus with `In.ar` gets **silence**, not last block's signal; `InFeedback.ar`
gets the previous block and is the deliberate exception.

Spawned fx run **after** `\source`, never in it — inside it they are ordered by creation time, so
one spawned before a voice reads a cleared bus. They need no config entry and no ID.

## Measured

Established while designing this; do not re-derive by reasoning.

| | |
|---|---|
| `In.ar` numChannels must be a build-time literal | `In.ar(bus, \n.kr(16))` throws |
| `In.ar`'s **bus** can be a UGen | follows `/n_set`, and follows a buffer index via `Index.kr` — `probe_in_bus.scd` |
| `In.ar` reading a later group's bus | **0.0, a cleared bus.** `InFeedback.ar` gets the previous block — `probe_read_ahead.scd` |
| `/g_freeAll` on a parent | **deletes its sub-groups** (`Group 801 not found`) — `probe_group_clear.scd` |
| ACN is order-nested | first 4 channels of order 3 *are* order 1, difference exactly 0.0 |
| Harmonic 0 (W) | gain 1.0 at every direction; the harmonic sum is direction-dependent — `probe_hoa_w.scd` |
| `UGen.buildSynthDef.name` | returns the def's own name at build time |
| `auxAmpBuf` | pooled per `(node, arg)`, so per instance; `resolve_args` pools **any** table arg |
| `sc.lua:950` | already honours `params.group_id` |
| `ensureVoiceGroup()` | hardcodes `/g_new 1500 0 1` — the only place C++ asserts topology |

## The C++ boundary

Three changes, all of which *reduce* what C++ knows about the node tree:

1. **`/g_deepFree` instead of `/g_freeAll`** — frees synths recursively, leaves groups. Stops the
   app deleting a group it only meant to empty.
2. **Clear a list of IDs, not one.** Needed for a second spawnable region (post-master fx); a
   group's children are contiguous, so two spawnable regions cannot share a parent without
   enclosing the persistent nodes between them.
3. **Drop `ensureVoiceGroup`'s repair.** Owning the *ID* is right; owning the *placement* is not.

After these, C++'s entire knowledge of topology is "a list of IDs to empty on reset".

**And `osc.voice_group` leaves `config.json`.** Hand-mirroring a number that must match is the
problem; `ConfigLoader.cpp:31` already defaults to 1500 when the key is absent. SC sends the group
map on boot alongside `/sc/reset`, and answers a request for it — the same pattern `/getBuffers`
already uses for exactly this start-order problem (`SuperColliderManager.cpp:715`: *"/getBuffers
makes it re-send if the app started second"*). The number becomes a fallback that gets corrected
rather than a contract that must match.

## Verification

```bash
cd ~/Documents/SuperCollider && python3 tools/audit_globals.py     # every new global declared
./tests/sc/run.sh                                                   # from the repo root
```

Plus `.compile` pre-flight on every edited `.scd`. New tests: `test_renders.scd` (build-time
rendering selection, width errors, gain-before-pan), `test_receives.scd` (pull selection and live
gain change), extend `test_group_topology.scd` with a writer in group A and reader in group B
asserting signal one way and **silence** the other. Promote `probe_in_bus.scd` and
`probe_group_clear.scd` to tests. Stages 4–5 need a real boot at the desk — converter behaviour is
not reachable headless.

## Deferred fixes

**All five landed on 2026-08-13.** Kept here for the reasoning; the detail below the table is the
azimuth one, which was the only one with a subtlety worth writing down.

| | |
|---|---|
| **1. Azimuth sign** | done. Positive is CLOCKWISE now — 90 is RIGHT — as in Spat, ICST and IEM. Almost nothing needed flipping; see below |
| **2. `~bAuxBusMap` is dead** | done. `makeSendBusMap` and the global are gone; nothing read either |
| **3. `def_slots` is permissive** | done. `routeRenders` records what each def actually FED as it compiled, and `writeSendMap` exports that. `reverb` now lists only `verbOut`, where it used to claim the matrix slots it never feeds |
| **4. `auxAmpBuf` → `outAmpBuf`** | done, as a clean rename rather than the deprecation pass this table used to call for — every consumer is in these two repos, and `test_cue_args.lua` catches a miss. It did: the first run failed on a stale `synth_controls.lua`, which a re-boot regenerated |
| **5. `~soloDecoder`** | done, three of four concerns. It takes the target bus by name (`~soloDecoder.(\monDec, \mainOut)`) instead of assuming the first wrapper; it warns when a narrow decode lands on a wide bus, which is a front pair rather than a stereo image; `startDecoders` now checks a decoder's array width against the bus it writes. Promoted to `test_solo_decoder.scd`. **Not** done: decoders still write through a plain `out` control rather than through `~renders` — that is a design change, not a fix |

### 1. Azimuth sign, in detail

**Almost nothing had to flip, and that is the interesting part.** Speaker positions and source
positions both pass through the same library, so the sense cancels: a source at azimuth A lands on
the speaker declared at azimuth A whichever convention both are written in. `test_vbap` and
`test_hoa` already asserted that invariant, which is why they kept passing untouched.

The same cancellation covers the Python toolkit: it designs a decoder that routes a spaudiopy
azimuth `a` to the speaker whose exported number is `a`, and ATK encodes a venue azimuth `a` as
spaudiopy `a`. Negating on import there would have broken it. `compare_atk.py` is untouched. The
visible cost is that **plots are mirrored** with respect to the room — read them for shape, not
handedness.

**One place genuinely did not cancel**, and it was a real defect: `positionsOf` converts `xy`/`xyz`
with `atan2(y, x)`, which is counter-clockwise-positive with y to the left. Under a clockwise
`azim` the same physical array declared both ways came back mirrored, with nothing to say so. It
negates now, axes unchanged (x front, y left) — a speaker at +90 has y = -1, and `atan2(-1, 0).neg`
is +90. Pinned by four assertions in `test_pan_methods.scd`.

**One caveat worth knowing:** a `\panto` decoder derives its own even ring in ATK's sense and never
reads your positions, so on a clockwise-ordered rig it mirrors. Use `\modeMatch` or `\projection`,
which read the positions. Nothing in this project uses `\panto`.

## Decided against

Each of these was worked through and dropped. Recorded so they are not re-proposed.

Two rows that used to sit here were **wrong** and have been removed: one claimed typed buses
"blocked nothing wanted", the other framed collapsing `array:`/`hoaOrder:` into `chans:` as a
rejection rather than as the spec. `chans:` — a number or a function — IS the spec: a bus states a
width and nothing else, and what it carries is decided by whoever writes and reads it. Both rows
were written into this doc during implementation rather than during the design, which is how they
came to contradict it.

| | why |
|---|---|

| **Optional `as:` names** in `~renders` | two syntaxes for one thing; the reader has to know the defaulting rule to know a slot's name |
| **Per-synth gain slot numbering** | `mix{}` exists so bus numbers never have to be remembered; per-synth numbering forces `mix("def", …)` and two index spaces |
| **Per-block group assignment** | the rule lives in code, invisible from config, and blocks placing one decoder unusually |
| **A fixed set of stage groups** | `~groups` is a user-written ordered list; add a stage where one is needed |
| **Speaker-array fold-down** (8 ch into a 2-ch effect) | no single right normalisation — ÷n suits coherent content, ÷√n incoherent, and real material moves between them. Route the dry signal, or put the processor after the decoder |

| **Merging `~hardware` into `~speakers`** | geometry and patching change independently; the same array moves channels at a new venue without its geometry changing |
| **Nesting spawnable groups under `\source`** | `/g_freeAll` deletes sub-groups (measured), so the app's reset would destroy them. Viable only after the `/g_deepFree` change |
| **Kind-based pull selection** (`wants: \stereo`) | no caller — the reverb, one-shot filters and the hardware wrappers each name one bus |
| **Hardware wrappers on the gains matrix** | an unset buffer reads bufnum 0 and every gain is 0; on a voice that is one silent voice, on a wrapper it is the whole rig |
| **Renaming `~sends`** | churns the boot script, five tests, the Lua map generator and every doc for a naming win |

## Open

1. **`~nodes` references `\verbOut` before `~renders` defines it.** Harmless — names are Symbols
   resolved at boot — but top-to-bottom reading no longer introduces a name before use.
2. **The reverb's render entry is a placeholder.** `ring` over 8 speakers wraps where `linear` would
   have dropped the -90 return on nothing, so it is at least correct — but a stereo reverb spread to
   two points of a ring is not a multichannel reverb. That question stays in
   `sc-library-contract-plan.md` item 5.
3. **A MEASUREMENT THE SUITE DOES NOT HAVE, and the prefix design rests on it.** ACN nesting is
   proved exact for a *single* encode (against spaudiopy, difference 0.0) — but not across a
   SUMMING bus. Reading channels 0..3 of the order-3 bus is only the scene at first order if
   truncation commutes with summation, which is true by linearity and has never been measured here.
   Two voices encoded at order 3 onto one bus, read 4 channels, compared against the same two
   encoded at order 1. Cheap, and exactly the shape of thing this project has been bitten by.
4. **Decoders bypass `~renders` entirely.** They write through a plain `out` control, so a decoder's
   output is neither width-checked by `adaptWidth` nor gain-slotted like every other signal —
   `startDecoders` checks the width against its `to:` destination, which closes the immediate hole
   but not the inconsistency. Routing them through `~renders` is a design change, not a fix.
5. **`/sc/reset` carrying the clearable groups is untested end to end.** The SC side sends it and
   the C++ side compiles and parses it, but nothing has exercised the app receiving it and
   re-pointing its clear list — that needs `lua_core` running against a live server. The path is
   small; it is the one part of stage 6 resting on reading rather than measurement.
6. **`gainSlots`/`routeRenders` know nothing about `~groups`.** A def offering `dry` feeds every
   `auxBus` destination regardless of which group it ends up spawned into, and `validateReaders`
   only checks that *something* reads a destination — never that the reader's group runs after the
   writer's. Today that's harmless (nothing spawns an fx def ahead of `\source`), but it means a
   misordered aux send fails silently: the reader gets deterministic silence, not an error. If
   `~synthList` named each def's group, the Lua send-map wrapper could filter which `~sends` are
   actually *reachable* per def — turning that silent failure into a boot-time check. Not designed;
   just noted so it isn't rediscovered from scratch later.

## Settled during stage 1

| | |
|---|---|
| **`auxBus:` — on the bus, or per synth?** | **On the bus.** Per-synth costs a naming convention to keep `mix{}` uniform across defs, and the visibility it buys is available from the boot print instead. The feared cost — an fx def feeding the bus it reads — turned out to need no mechanism: a def opts out by not offering a `dry` tap |
| **`~synthList` and `~renders` name overlapping sets** | `validateRenders` warns at boot, naming the defs `~synthList` does not load. Throws instead for a broken reference or a duplicate render name, which have no valid reading |
| **Who truncates a B-format stream?** | **The reader.** A lower-order consumer reads the first 4 channels of the order-3 bus; encoding is linear and buses sum, so those channels already are the scene at first order. `adaptWidth` lost the rule entirely. The cost is per-voice wetness, making such an effect an insert rather than a send — one that needs per-voice wetness gets its own destination and its own `~renders` entry at that order |
| **What marks a bus as ambisonic, once `accepts:` is gone** | The destination keeps `hoaOrder:`. Four other things read it (`~ambiFormat`'s guard, `buildDecoders`, `writeVenue`'s ambi block, and the legality check on a reader's `order:`), so it was never only about truncation |
