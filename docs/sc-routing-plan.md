# Routing: abstract synths, push/pull buses, and hardware IO

Working document for the SC routing layer — `~/Documents/SuperCollider/lib/ServerFramework.scd`
(outside this repo), the config blocks in `proj/sc-dev/start_sc_server.scd`, and the SynthDefs
that currently name buses. **Nothing here has landed.**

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
| 0 | **Prep** — extract `adaptWidth` from `routeOutput`, add `target` to `startPersistentSynth` | no behaviour change |
| 1 | **`~renders`** — spatialisation leaves the synths | the core |
| 2 | **Pull side** — `routeInput`, `reverb.scd` converted | independent of 1 |
| 3 | **`~groups`** — execution order as config | before 4 |
| 4 | **Hardware output wrappers** | everything audible moves |
| 5 | **Hardware input** | not testable headless |
| 6 | **C++ boundary** — `deepFree`, clear a list, drop the repair, topology over OSC | gates flat groups |
| 7 | **Metering** | optional, off by default |

---

## The config

Read top to bottom. Names are Symbols resolved at boot, so forward references are fine.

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
// exist yet when this block runs). `inputMatrix:` marks a bus every synth feeds.
~sends = [
    ( name: \mainOut, chans: { ~chansOf.(\main) } ),
    ( name: \monOut,  chans: { ~chansOf.(\monitor) } ),
    ( name: \ambi,    chans: { ~hoaChans.(3) } ),
    ( name: \reverb,  chans: 2, inputMatrix: true ),
    ( name: \delay,   chans: 2, inputMatrix: true ),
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
~synthOutputWrapper.value(( dry: sig, src: ( sig: sig, pos: panSig ) ));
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
cd /Users/rgottfri/Documents/dev/animism-cvgl && ./tests/sc/run.sh
```

Plus `.compile` pre-flight on every edited `.scd`. New tests: `test_renders.scd` (build-time
rendering selection, width errors, gain-before-pan), `test_receives.scd` (pull selection and live
gain change), extend `test_group_topology.scd` with a writer in group A and reader in group B
asserting signal one way and **silence** the other. Promote `probe_in_bus.scd` and
`probe_group_clear.scd` to tests. Stages 4–5 need a real boot at the desk — converter behaviour is
not reachable headless.

## Decided against

Each of these was worked through and dropped. Recorded so they are not re-proposed.

| | why |
|---|---|
| **Typed buses** (`accepts:` matched against the offer key) | blocked nothing wanted — a def could already offer a panned *or* a raw array — and the only error it caught was a signal for one 4-channel array reaching a different one. The fan-out it enabled is kept as `inputMatrix:` |
| **Optional `as:` names** in `~renders` | two syntaxes for one thing; the reader has to know the defaulting rule to know a slot's name |
| **Per-synth gain slot numbering** | `mix{}` exists so bus numbers never have to be remembered; per-synth numbering forces `mix("def", …)` and two index spaces |
| **Per-block group assignment** | the rule lives in code, invisible from config, and blocks placing one decoder unusually |
| **A fixed set of stage groups** | `~groups` is a user-written ordered list; add a stage where one is needed |
| **Speaker-array fold-down** (8 ch into a 2-ch effect) | no single right normalisation — ÷n suits coherent content, ÷√n incoherent, and real material moves between them. Route the dry signal, or put the processor after the decoder |
| **`array:` / `hoaOrder:` as width declarations** | collapsed into `chans:`, a number or a function — one way to say how wide a bus is |
| **Merging `~hardware` into `~speakers`** | geometry and patching change independently; the same array moves channels at a new venue without its geometry changing |
| **Nesting spawnable groups under `\source`** | `/g_freeAll` deletes sub-groups (measured), so the app's reset would destroy them. Viable only after the `/g_deepFree` change |
| **Kind-based pull selection** (`wants: \stereo`) | no caller — the reverb, one-shot filters and the hardware wrappers each name one bus |
| **Hardware wrappers on the gains matrix** | an unset buffer reads bufnum 0 and every gain is 0; on a voice that is one silent voice, on a wrapper it is the whole rig |
| **Renaming `~sends`** | churns the boot script, five tests, the Lua map generator and every doc for a naming win |

## Open

1. **`inputMatrix:`** — declare once on the bus, or list dry sends per synth in `~renders`. Both
   explicit; one is terser, the other makes a synth's full output visible in one place.
2. **`~nodes` references `\verbOut` before `~renders` defines it.** Harmless, but top-to-bottom
   reading no longer introduces a name before use.
3. **`~synthList` and `~renders` name overlapping sets.** A def in `~renders` but not `~synthList`
   never loads and its renderings silently do nothing — warn at boot, naming both.
4. **The reverb's render entry is a placeholder.** `linear` across 8 speakers fits the config and is
   still wrong musically; the multichannel reverb question is untouched here and stays in
   `sc-library-contract-plan.md` item 5.
5. **Where the clearable-group list lives** once IDs are assigned — pinned like `\source`, or
   carried in the `/sc/reset` message.
