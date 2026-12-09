**Status: LANDED 2026-08-23.** Drafted and built the same day. Every section below is implemented;

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.
the plan is kept as written and the departures are listed in "As built" at the end. Read that
alongside the plan, not instead of it.

Verified with no server: every one of the 11 pre-existing defs compiles to a `SynthDesc` whose
controls (name, rate, channels, default) are **byte-for-byte identical** to the pre-migration
baseline — the check this plan called the one that matters most, given it touches every file in the
library. Plus 15 defs built clean from the real project config, `validateRenders`/`validateReaders`/
`packNodes` green against it, `test/BodyWatcher_test.scd` 18/18, `audit_globals.py` green,
`test_cue_args.lua` / `test_sc_lib.lua` / `test_sequence.lua` green. **Not yet run: the
`tests/sc/` suite and a real `~bootServer.()`** — both need a server, and a live sclang session held
port 57110 at the time.

# `~synths`: every synth is a registered, width-parameterized body

## Context

This started from a bug check on a new `compressor.scd` and grew into a real architecture
question, worked through in stages:

- `~synthInputWrapper`'s offer keys were unclear: `reads: N` collided in meaning with the
  unrelated `~nodes`-config key of the same name (a count vs. a list of destination names), and
  `from: [-1]` looked like "assign real chain bus numbers" but every actual usage is a
  single-element placeholder array whose only real content is its length.
- `chans:` (and tap count) can never be a true runtime setting — `In.ar`'s channel count must be
  a compile-time literal, a hard scsynth constraint. A shared global inside a def (`~eqChans`) and
  a destination-name lookup (`~sendNamed.(\eqSend)`) were both rejected — the former directly, the
  latter because it ties a def to one bus, defeating the reuse of one filter design at several
  widths via several `~nodes` entries.
- Width should be a **compile-time parameter set by the boot script**, the same way
  `buildDecoders`/`buildHardware` already generate one `SynthDef` per config entry — just not yet
  applied to ordinary effects.
- `synths/` is a **shared library reused across projects**; a project's def list is that project's
  *selection*, not the library's full inventory. Files absent from one project's selection are not
  dead code.
- Persistent-instance wiring — **which bus a running instance reads, via `~nodes`' `reads:`/`in:`**
  — is genuinely a separate step from "which defs exist," and is **not changed by anything in this
  plan**. This is the one piece that was never in question: it already works, today, exactly the
  way it needs to keep working.
- Output placement (`~renders`) is **not** a persistence concern — several defs are spawn-only and
  have a `~renders` entry with no `~nodes` entry at all. It belongs with the def itself, the same
  list that says how the def compiles.
- The compile-time side went through several shapes — a "template" concept, a composable
  multi-fragment `stages:` list, a two-path split between hand-written files and generated
  "bodies" — before landing on the actual right shape: **there is no split.** Every synth in the
  library, without exception, is a registered, width-taking body function
  (`~synthBodies[\name] = { |inChans| ... }`), whether or not it is ever actually instantiated at
  more than one width, and whether or not it reads any input at all. The reason: a hand-written
  `SynthDef(...).add` file and a width-parameterized body are two different *shapes of code* for
  what is conceptually the same thing, and any effect might turn out to need a second width
  someday — a two-shape split means that day requires a structural rewrite. One shape, always,
  means it never does; adding a second instance at a second width is purely a `~synths`-level
  config change.
- This raised a real, separate problem: a bare `~synthBodies[\name] = {...}` registration isn't
  directly testable in the editor the way `SynthDef(...).add` is today — selecting and running it
  only registers a function, produces nothing playable. Resolved with a tiny, reusable dev helper,
  **`~serverFramework.tryBody`**, that compiles any registered body into a testable, named
  `SynthDef` in one call — restoring the "select, run, `Synth(...)`, listen" loop for the one phase
  (sketching something brand new, before it has a `~synths` entry) where it would otherwise be
  lost. Once a body *does* have a `~synths` entry, editing-and-saving its file gets live-reload
  back automatically via `~bodyWatcher`, same as `SynthWatcher` already gives hand-written files
  today — `tryBody` only matters before that point.
- Confirmed the width-parameterization fields belong on `~synths`, not `~nodes`: both a `~nodes`
  entry and a spawn call always reference an *already-compiled*, named def, so `~synths` is the
  one place that serves both consumers — a width-specific effect that should also be spawnable ad
  hoc needs its def to exist and be named before anything points at it.
- Confirmed the registry (`~synthBodies`, Symbol-addressed) over a bare Function-value reference:
  it matches the one idiom this whole library already uses everywhere (`~panLib`/`~phraseLib`/
  `~serverFramework` are all Events of functions, addressed by Symbol), it makes a body testable
  in complete isolation, and it's what makes body-file hot-reload possible at all (`loadOrBuildSynths`
  does a fresh lookup by Symbol every time it runs, so editing a body file and reloading it — no
  `~synths` rebuild needed — picks up the change). Confirmed the framework, not the developer,
  always does the actual compiling — `~synths` stays fully declarative, nothing is hand-called.
- Two worked examples confirmed the shape: the compressor+EQ output stage (one body, no `pos:`,
  `method: \direct`), and a single-channel delay rendered via `\vbap`. The delay example surfaced
  two more real gaps, folded in: a spawned voice's input bus is filled by `sc_lib.dynamic_input`,
  not stated anywhere in the def or `~synths`; and a phrase-driven def can run as a **persistent**
  node too, by exposing `doneAction` as a control (`\doneAction.kr(2)`, `distortStage.scd`'s
  existing pattern) and overriding it to `0` via a `~nodes` entry's `args:` — same def, both a
  spawn (dies with its phrase) and a persistent instance (survives it), no duplication needed.

## Decisions already made (do not re-litigate)

- Offer-key rename: `reads:` → **`streams:`**, `from: [-1]` → **`linkIn: 1`** (plain count,
  dropping the fake bus-number array). The **`~nodes`-config `reads: [ \destName ]` key is
  untouched** — unrelated to this rename.
- **Every synth in the library becomes a body**, no exceptions — including sources with no input
  (`sineSlider`, `bufPlayer`, `granubuf`, `noiseSynth`, `granScrub`, `\testTone`-style things), and
  including `autoTune.scd`, which today bypasses `~synthInputWrapper`/`~synthOutputWrapper`
  entirely — it adopts that contract and the body shape in the same pass, rather than being
  deferred again.
- `compressor.scd` **stays standalone** in the library (becomes its own body, keeps its own
  distinct chain-stage DSP) — not retired or folded into the new combined effect, which is
  additional.
- `downsampFilter.scd`'s own pre-existing, unrelated compile bugs (undefined `src`, duplicated
  `var sig`/duplicated block) get fixed as part of converting it to a body — the conversion alone
  wouldn't make a non-compiling file work.
- The combined compressor+EQ effect: compressor detector summed to mono (`sig.sum`) with the
  resulting gain broadcast back over the array — linked/uniform compression, width-agnostic by
  construction — then an ordinary multichannel EQ stage (UGen auto-expansion handles the width).
  No `pos:` on output: `render: ( sig: sig )`, marked `method: \direct`.
- Field names on a `~synths` entry: **`inChans:`** (not `chans:`) and **`def:`** (not `body:`,
  not `template:`) — `def:` only needs stating when it differs from `name:` (sharing one body
  across several instances), same convention `~nodes`' own `def:` already has. Reusing the word
  `def:` across `~synths` and `~nodes` is deliberate and doesn't reproduce the earlier `reads:`
  collision: in both places it names a Symbol identifying a SynthDef-related thing, close enough
  in shape and purpose.

## Design

### 1. Every body — one registered, width-taking function, uniformly

```supercollider
// synths/reverb.scd
~synthBodies[\reverb] = { |inChans|
    var sig = ~synthInputWrapper.value(( streams: 1, chans: inChans ));
    sig = FreeVerb2.ar(sig[0], sig[1], \mix.kr(1.0), \roomSize.kr(0.85), \damping.kr(0.2))
        * \gain.kr(2.0);
    ~synthOutputWrapper.value(( render: [ ( sig: sig[0], pos: \posL.kr(0) ),
                                            ( sig: sig[1], pos: \posR.kr(90) ) ] ));
};

// synths/sineSlider.scd -- a source, no input at all; inChans simply unused
~synthBodies[\sineSlider] = { |inChans|
    var freq = \freq.kr(220), width = \width.kr(10);
    var p = ~phraseLib.phrase(( dur: \dur, params: ( pan: (offset: 0, scale: 1) ) ));
    var sigL = SinOsc.ar(freq), sigR = SinOsc.ar(freq + 1);
    ~synthOutputWrapper.value((
        aux: [ sigL, sigR ],
        render: [ ( sig: sigL, pos: p.pan - (width/2) ), ( sig: sigR, pos: p.pan + (width/2) ) ]
    ));
};

// synths/bodies/outputStage.scd (or synths/outputStage.scd -- see file layout below)
~synthBodies[\outputStage] = { |inChans|
    var src = ~synthInputWrapper.value(( streams: 1, chans: inChans ));
    var gain = Compressor.ar(src.sum, thresh: \thresh.kr(-20), knee: \knee.kr(6),
        ratioParam: \ratioParam.kr(4), slideUpMs: \slideUpMs.kr(5),
        slideDownMs: \slideDownMs.kr(50), rmsTimeMs: \rmsTimeMs.kr(100),
        pregain: \pregain.kr(1), makeup: \makeup.kr(1));
    var sig = src * gain;                                              // broadcasts over N
    sig = BPeakEQ.ar(sig, \eqFreq.kr(1000), \eqRq.kr(1), \eqGain.kr(0)); // elementwise over N
    ~synthOutputWrapper.value(( render: ( sig: sig ) ));
};
```

No file does `SynthDef(...).add` directly anymore. `~synthBodies` is initialized once
(`~synthBodies = ();`) alongside the library's other globals in `ServerFramework.scd`.

### 2. `~synths` — one array, one Event per instance, output placement included

```supercollider
~synths = [
    ( name: \reverb,     inChans: 2, renders: [ ( name: \verbOut, method: \ring,
        speakers: \main, to: \mainOut ) ] ),

    ( name: \sineSlider,
      renders: [ ( name: \encoded,  method: \hoa, order: 3, to: \ambi ),
                 ( name: \bRevSend, method: \hoa, order: 1, to: \bRev ) ] ),

    ( name: \delay, inChans: 1,
      renders: [ ( name: \delayOut, method: \vbap, speakers: \main, to: \mainOut ) ] ),

    ( name: \monComp,  def: \outputStage, inChans: 2,
      renders: [ ( name: \monCompOut,  to: \mainOut, method: \direct ) ] ),
    ( name: \bRevComp, def: \outputStage, inChans: ~hoaChans.(1),
      renders: [ ( name: \bRevCompOut, to: \ambi,    method: \direct ) ] )
];

~renders = ~serverFramework.extractRenders(~synths);
```

`name:` is always what the compiled `SynthDef` is called. `def:` names the registered body
(defaults to `name:` when a def and its body share one name — the common case). `inChans:` is
supplied whenever the body actually reads an input; absent for a pure source. `renders:` is
exactly what `~renders[name]` is today, just co-located.

### 3. The generator — one path, no branching

```supercollider
loadOrBuildSynths: { |self, synths, bodies|
    var made = [];
    (synths ? []).do { |entry|
        var name = entry[\name];
        var key = entry[\def] ? name;
        var bodyFn = bodies[key] ?? { Error(
            "~synths[%]: no registered body called %. Known: %."
            .format(name, key, bodies.keys.asArray)).throw };
        SynthDef(name, { bodyFn.value(entry[\inChans]) }).add;
        made = made.add(name);
    };
    made
}
```

Replaces today's `~reloadSynths.()` entirely — every `~synths` entry, always, goes through the
same single path.

```supercollider
loadBodies: { |self, dir, synths|
    var keys = (synths ? []).collect { |e| e[\def] ? e[\name] }.asSet.asArray.sort;
    keys.do { |key| self.loadIfExists(dir +/+ key.asString ++ ".scd") };
}
```

Loads exactly the body files `~synths` actually references, deduped (`monComp`/`bRevComp` share
one file, loaded once).

### 4. `tryBody` — the editor/REPL dev helper this design needs to not lose the direct-testability the old `SynthDef(...).add` files had

```supercollider
tryBody: { |self, key, chans = 2, name|
    var defName = name ? key;
    var bodyFn = ~synthBodies[key] ?? { Error("no body called %.".format(key)).throw };
    SynthDef(defName, { bodyFn.value(chans) }).add;
    defName
}
```

`~serverFramework.tryBody(\myFilter, 2)` compiles a registered body into an immediately testable,
named `SynthDef` — one call, restoring "select, run, `Synth(...)`, listen" for a body that has no
`~synths` entry yet. `name:` lets a second call (a different width) coexist without clobbering the
first, useful for confirming a body is genuinely width-agnostic before committing it to `~synths`.

### 5. Example file — how to develop a body in the editor, step by step

New: `~/Documents/SuperCollider/synths/_exampleBody.scd` — a sequence of independently
selectable-and-runnable `( ... )` blocks (SC's usual editor workflow, not a REPL transcript),
heavily commented tutorial-style (same register as `start_sc_server_example.scd`):

```supercollider
// synths/_exampleBody.scd
//
// HOW TO DEVELOP A SYNTH BODY IN THE EDITOR, step by step. Nothing here is a
// real effect or meant to end up in any project's ~synths -- select each
// ( ... ) block in order and run it; come back and re-run block 3 as many
// times as you like while iterating on the DSP itself.
//
// Assumes your project's boot script has already run once (ServerFramework.scd
// loaded, ~synthBodies initialized, a server booted).

// -- 1. a fixed scratch source, defined once -------------------------------
(
SynthDef(\testTone_ex, { |out = 0|
    Out.ar(out, SinOsc.ar(220) * SinOsc.kr(0.5).range(0.05, 0.9) ! 2);
}).add;
)

// -- 2. a scratch bus to run your body against -------------------------------
(
~scratchBus = Bus.audio(s, 2);
~scratchSrc = Synth(\testTone_ex, [ \out, ~scratchBus ]);
)

// -- 3. write the body. THIS is what you iterate on -- edit the DSP below and
//       re-run just this block as many times as you like. ------------------
(
~synthBodies[\myFilter] = { |inChans|
    var src = ~synthInputWrapper.value(( streams: 1, chans: inChans ));
    var sig = RLPF.ar(src, \freq.kr(800), \rq.kr(0.3));
    ~synthOutputWrapper.value(( render: ( sig: sig ) ));
};
)

// -- 4. compile it into something you can actually hear ---------------------
~serverFramework.tryBody(\myFilter, 2);   // -> SynthDef(\myFilter, ...).add

// -- 5. play it against the scratch source and listen ------------------------
x = Synth(\myFilter, [ \in, ~scratchBus, \out, 0 ]);
x.set(\freq, 400, \rq, 0.1);              // tweak live while it runs
x.free;
// ...or: edit block 3, re-run 3, re-run 4, re-spawn from 5. Note re-running 4
// only changes what NEW Synths get -- x, already running, keeps its old graph
// until you free and respawn it.

// -- 6. confirm it's genuinely width-agnostic at a second width -------------
~serverFramework.tryBody(\myFilter, 4, \myFilter4);   // separate name, doesn't
                                                        // touch the 2-ch version
y = Synth(\myFilter4, [ \in, someWiderTestBus, \out, 0 ]);
y.free;

// -- 7. a source with no input -- same pattern, chans just goes unused ------
(
~synthBodies[\myTone] = { |inChans|
    var sig = SinOsc.ar(\freq.kr(440)) * 0.2;
    ~synthOutputWrapper.value(( render: ( sig: sig, pos: \pan.kr(0) ) ));
};
~serverFramework.tryBody(\myTone, nil);
)
z = Synth(\myTone);
z.free;

// -- 8. once you're happy: promote it -----------------------------------------
// Nothing here graduates automatically. Move block 3's body into its own
// synths/<name>.scd file in the shared library, then add a ~synths entry in
// the PROJECT's boot script:
//
//     ~synths = [
//         ...
//         ( name: \myFilter, inChans: 2, renders: [ ( name: \myFilterOut, ... ) ] ),
//     ];
//
// From there ~bodyWatcher takes over live-reload automatically -- editing
// synths/myFilter.scd and saving is enough, no more tryBody needed.

// -- cleanup ------------------------------------------------------------------
(
~scratchSrc.free;
~scratchBus.free;
)
```

### 6. `~renders` is *derived* from `~synths`, immediately, no server needed

```supercollider
extractRenders: { |self, synths|
    var renders = ();
    (synths ? []).do { |entry| if(entry[\renders].notNil) { renders[entry[\name]] = entry[\renders] } };
    renders
}
```

Called right where `~synths` is declared. Pure function, no boot needed.

**This removes a fix earlier drafts of this plan needed.** `validateRenders`'s "orphan" check (does
every `~renders` key correspond to a known, compiled def) previously needed reordering because
`~renders` and the def list were two separate blocks that could drift. Now `~renders`' keys are
*extracted from* the same `~synths` entries that also say how each def compiles — an orphan is
structurally impossible, by construction, **no boot-sequence reordering required**. Passing
`~synths.collect(_[\name])` instead of the old `~synthList` as `validateRenders`' known-defs
argument is the only change, at its current call site (start_sc_server.scd:238), before
`~generatedDefs` even exists.

### 7. `~nodes` stays exactly as it is today, unchanged — this is the important piece

```supercollider
~nodes = (
    reverb: ( group: \fx, reads: [ \reverb ], in: ( reverb: 1.0 ), out: ( verbOut: 1.0 ) ),

    delay1: ( group: \fx, def: \delay, reads: [ \delaySend1 ], in: ( delaySend1: 1.0 ),
        out: ( delayOut: 1.0 ), args: { [ \doneAction, 0 ] } ),
    delay2: ( group: \fx, def: \delay, reads: [ \delaySend2 ], in: ( delaySend2: 1.0 ),
        out: ( delayOut: 1.0 ), args: { [ \doneAction, 0 ] } ),

    monComp:  ( group: \fx, reads: [ \monOut ], in: ( monOut: 1.0 ), out: ( monCompOut: 1.0 ) ),
    bRevComp: ( group: \fx, reads: [ \bRev ],  in: ( bRev: 1.0 ),  out: ( bRevCompOut: 1.0 ) )
);
```

**Nothing here changes.** `reads:`/`in:` are exactly today's mechanism for pointing a persistent
instance's `in`/`gainSlot` controls at a real bus, resolved by `startNodes` from the destination
*name* — the def never sees a bus number, and `~nodes` never states one either. `def:` is only
needed when a node's own name differs from the `~synths` entry it runs (`delay1`/`delay2` sharing
one `\delay` def). `packNodes`/`startNodes`/`gainSlots` need **no changes at all**.

### 8. Worked example — spawning the same delay from a cue

```lua
sc_lib.spawn(output, {
    def = "delay",
    args = {
        sc_lib.dynamic_input("delaySend1", 1.0),   -- fills in/gainSlot; the spawn-side
                                                     -- equivalent of a ~nodes entry's reads:/in:
        sc_lib.phrase{ dur = 4, loop = 1, params = {
            delayTime = sc_lib.phrase{ x = {0,1}, y = {0.3, 0.3} },
            feedback  = sc_lib.phrase{ x = {0,1}, y = {0.3, 0.3} },
            amp       = sc_lib.phrase{ x = {0,1}, y = {0, 1} },
            pan       = sc_lib.phrase{ x = {0,1}, y = {0, 180} },
        }},
        outAmpBuf = sc_lib.phrase{ x = {0,1}, y = {1, 1} },
    }
})
```

`def = "delay"` is exactly `~synths`' `name: \delay` — the same "the entry's name is the spawnable
name" fact holds for every entry now, since every entry is built the same way.

### 9. Use `~synthInputWrapper`/`~synthOutputWrapper` in every body — never read config/buses directly

`buildDecoders`/`buildHardware` read buses directly against config-resolved numbers, bypassing the
wrapper contract — deliberately, because each owns one *permanent* fixed bus mapping. Every
`~synths`-driven body is the opposite case: destination-agnostic, started at multiple `~nodes`
entries or spawned, at multiple widths — exactly the separation `docs/generic-input-defs-plan-v2.md`
("LANDED 2026-08-17") already built for every def. Using the wrapper gets `readWidths`-based width
validation, null-buffer-safety, and the `render:`/`method: \direct` convention (precedented by
`bformatReverb.scd`) for free. `buildDecoders`/`buildHardware` themselves stay outside this system
entirely — different job, different config blocks, unchanged.

### 10. Hot-reload — one watcher, uniformly, for every body

`~bodyWatcher` (content-hash, not mtime; per-file try/catch; no `m.sync` — same reasoning
`SynthWatcher.scd`'s header already documents) watches every body file `~synths` references. On a
changed file: reload it (redefines its key in `~synthBodies`), re-run `loadOrBuildSynths`
restricted to `~synths` entries whose `def:` (or `name:`, when `def:` is absent) matches that key,
then `~writeControls.()`. This **replaces `~synthWatcher` entirely** — there is no more
hand-written/generated split for it to distinguish, so one watcher covers everything.

## Files touched

- **`~/Documents/SuperCollider/lib/ServerFramework.scd`** (shared library)
  - `routeInput` (~1146-1230): rename `reads:`→`streams:`, `from:`→`linkIn:`; error messages and
    doc comment updated to match.
  - New `~synthBodies = ()` global initialization, alongside the library's other globals.
  - New `extractRenders`, `loadOrBuildSynths`, `loadBodies`, `tryBody` methods. `loadSynths` is
    removed (fully superseded).
  - `requirements` table: `synthList`'s row replaced by one describing `~synths`' shape.
- **`~/Documents/SuperCollider/synths/_exampleBody.scd`** (new) — the editor-workflow example,
  §5 above.
- **Every existing file in `~/Documents/SuperCollider/synths/`** — `reverb.scd`, `sineSlider.scd`,
  `bufPlayer.scd`, `granubuf.scd`, `noiseSynth.scd`, `distortStage.scd`, `lpMoog.scd`,
  `bformatReverb.scd`, `downsampFilter.scd` (plus its own unrelated compile-bug fixes),
  `compressor.scd`, `granScrub.scd`, `autoTune.scd` (also adopts the wrapper contract, not just the
  body shape) — each converted from `SynthDef(name, {...}).add` to `~synthBodies[\name] = { |inChans| ... }`.
  Mechanical per file (wrap the existing body, no DSP logic changes), but touches the whole
  library, not a subset.
- **`~/Documents/SuperCollider/synths/delay.scd`** (new) — the delay body, phrase-driven with
  `doneAction` exposed as a control, `render:` via `\vbap`.
- **`~/Documents/SuperCollider/synths/outputStage.scd`** (new) — the compressor+EQ body.
- **`~/Documents/SuperCollider/lib/SynthWatcher.scd`** (shared library) — becomes `~bodyWatcher`,
  replacing `~synthWatcher`; one mechanism instead of two.
- **`proj/sc-dev/start_sc_server.scd`** (this project)
  - Replace `~synthList = [...]` / `~renders = (...)` with the unified `~synths = [...]` +
    `~renders = ~serverFramework.extractRenders(~synths)`. `~nodes` stays hand-declared, unchanged
    shape, updated to include `delay1`/`delay2`/`monComp`/`bRevComp`.
  - `~generatedDefs` line: `buildDecoders(...) ++ buildHardware(...)` only.
  - Replace the `~reloadSynths.()` call with `~serverFramework.loadBodies(~synthPath, ~synths)`
    (once, early) followed by `~serverFramework.loadOrBuildSynths(~synths, ~synthBodies)`.
  - `validateRenders`/`writeControls`: pass `~synths.collect(_[\name]) ++ (~generatedDefs ? [])`.
  - New `~sends` entries for `\delaySend1`/`\delaySend2` (mono, `auxBus: true`).
- **`~/Documents/SuperCollider/start_sc_server_example.scd`** — the documentation twin; per
  CLAUDE.md, "carries the same blocks in the same order" as the project script, so it needs the
  same restructuring, tutorial-style comments.
- **`tests/sc/test_chain.scd`, the SuperCollider repo's `test/test_receives.scd`** (animism-cvgl) — update the
  `from:`/`reads:` call sites exercising `routeInput` directly to the new key names.
- **`CHANGELOG.md`** (animism-cvgl) — one entry: the offer-key rename, and the whole-library
  `~synths`/body/`tryBody`/`~bodyWatcher` mechanism.
- **`docs/generic-input-defs-plan-v2.md`** — "as built" follow-up note for the offer-key rename.

## Decided against

| | why |
|---|---|
| Deriving width from a `~sends` destination name | rejected directly — breaks destination-agnosticism and cross-width reuse |
| A hand-referenced global per effect (`~eqChans`) | rejected directly |
| Reading config/buses directly in a body, buildDecoders/buildHardware-style | those two own one *permanent* fixed bus mapping; every body is destination-agnostic and started elsewhere |
| Moving `inChans:`/which-body onto `~nodes`, generating a def per persistent node on demand | rejected — both `~nodes` and a spawn call reference an already-compiled def; `~synths` is the one place that serves both |
| A named `template:`/`body:` wrapper concept with a derived def-name formula | replaced by `inChans:`/`def:` sitting at the same plain, unwrapped footing as `renders:`, and the entry's own `name:` used directly as the `SynthDef` name |
| A composable multi-fragment `stages:` list | de-scoped — one body function per effect is simpler and enough; nothing stops writing several processing steps inline. Revisit only if genuine cross-effect fragment reuse becomes a real, present need |
| A two-shape split — hand-written `SynthDef(...).add` files for "simple" effects, registered bodies only for width-parameterized ones | **the core reversal of this plan.** Any effect might need a second width someday; a two-shape split means that day costs a structural rewrite. One shape always, for every synth in the library, means it never does |
| A bare Function-value reference for `def:` instead of a Symbol-addressed registry | the registry matches the one idiom this library already uses everywhere (Events of functions), makes a body testable in isolation, and is what makes hot-reload possible without rebuilding `~synths` |
| Leaving `autoTune.scd` out of this pass again | superseded — "every synth is a body" doesn't have a carve-out; it adopts the wrapper contract and the body shape in the same pass |
| Losing direct editor-testability for a brand-new body with no `~synths` entry yet | resolved by `tryBody` — one call compiles any registered body into an immediately playable, named `SynthDef` |
| Folding `buildHardware`/`buildDecoders` into the same generator, or `~decoders`/`~hardware` into `~synths` | decoders/hardware are per-venue plumbing, not per-instrument defs; they keep their own config blocks |
| Kind-based implicit body/instance dispatch (`wants: \stereo`) | a lookalike is already rejected at `docs/sc-routing-plan.md:478-502`; every `~synths` entry keeps naming its own explicit `inChans`/`def` |
| Retiring standalone `compressor.scd` into the combined effect | user chose to keep it standalone — the new combined effect is additional |
| Treating library files absent from this project's `~synths` selection as legacy/needing cleanup | `synths/` is a shared, multi-project library; non-selection by one project is normal |
| A separate write-back / naming-formula reconciliation between the generator and a render-orphan check | unnecessary once `~renders` is *extracted from* `~synths` — orphaning is structurally impossible |

## Verification (no full reboot where avoidable)

- **`loadOrBuildSynths`/`extractRenders`/`tryBody` in isolation**: no server — a hand-built
  `~synths` array; confirm every entry (source or bus-reading, single- or multi-instance) produces
  exactly the expected `SynthDef` name and that `extractRenders` reproduces today's `~renders`
  shape byte-for-byte. `SynthDef.add` builds the full `SynthDesc` synchronously in the language
  before touching a server, so this alone validates every migrated body compiles, `routeInput`
  accepts each width, and `SynthDescLib.global[name].controls` has the expected shape — zero boot.
- **Rename correctness**: tiny throwaway defs using `streams:`/`linkIn:` compile identically to
  the old shape; the old keys now throw.
- **Migration regression sweep**: for every converted file, diff the compiled `SynthDesc`'s
  controls (names/rates/defaults/channel counts) against the pre-migration file's, to confirm the
  conversion to body form changed nothing about the def's actual interface — this is the check
  that matters most given the scale of this migration (every file in the library, mechanical but
  not risk-free at that scale).
- **Width-validation guards** (`startNodes`, `validateReaders`, `validateRenders`): pure functions
  over hand-built fake config plus compile-time-populated `readWidths` — probe directly, no boot.
- **`doneAction` override**: build `\delay` standalone, then as a real test confirm a
  `~nodes`-started instance with `args: { [ \doneAction, 0 ] }` survives past its phrase's `dur`
  while a plain-spawned instance frees on schedule — needs a real, short `~bootServer.()`.
- **`_exampleBody.scd` itself**: run it end to end against a real booted server as part of
  verification — it's both documentation and a smoke test for `tryBody`/the body-writing pattern.
- **Rename regression sweep**: grep the full shared library tree for `~synthInputWrapper.value((`
  to confirm zero old-shape offers remain, and for `SynthDef(` outside of `tryBody`/the generator
  itself to confirm no file still compiles a def directly.
- **Final step**: one real `~bootServer.()` in `proj/sc-dev` plus a listening check across the
  whole `~synths` list (every migrated def, not just the new ones), kept as a separate milestone
  from "compiles and config-checks clean," per this project's own established rhythm
  (the SuperCollider repo's `test/README.md` three-outcome discipline).
- Existing suites to re-run once the rename lands: `tests/sc/test_chain.scd`,
  the SuperCollider repo's `test/test_receives.scd`, `luajit servers/tests/lua/test_cue_args.lua`.

## As built (2026-08-23)

Everything in the plan landed. Five things the plan did not settle, or settled in a way the code
could not honour, and what was done instead. Each is a departure from the spec above, recorded here
rather than by editing the spec.

### 1. `inChans:` may be a FUNCTION, not only a number

**The plan's own example could not work as written.** §2 has
`( name: \bRevComp, def: \outputStage, inChans: ~hoaChans.(1), ... )`, but `~synths` is declared at
the top of a boot script and `~hoaChans` is defined by `ServerFramework.scd`, which has not loaded
yet — so that call reads `nil`, and `~chansOf.(\main)` is worse still, needing `~panLib` and a
packed `~speakers` that only exist inside `~bootServer`.

So `inChans:` takes a number **or** a Function, resolved by `loadOrBuildSynths` at build time
(`~serverFramework.widthOf`). This is not a new idea: it is *exactly* the rule a `~sends` entry's
`chans:` already follows, for word-for-word the same reason, and CLAUDE.md already documents that
rule. Both project boot scripts use it (`inChans: { ~chansOf.(\main) }`).

### 2. `~renders = extractRenders(~synths)` sits below the `ServerFramework.scd` load, not beside `~synths`

Same cause, smaller: §6 says "called right where `~synths` is declared", but `~serverFramework`
does not exist that early either. It is one line, immediately after the load, before anything else
in the mechanics block. Still pure, still no server, still ahead of `validateRenders`.

### 3. `monComp`/`mainComp`: the plan's wiring, in sc-dev's venue

§2's `( name: \monComp, ... to: \mainOut, method: \direct )` cannot work here — `\monOut` is 2 wide
and `\mainOut` is 8, and `\direct` refuses that write. Raised, and the answer was that the point of
`monComp` is a mono-summed compressor applied to N channels set by the boot script, with an output
stage sitting **before** the outputs.

So both boot scripts gained two **pre-master** `~sends` destinations, `\mainPre` and `\monPre`:
everything that wrote to `\mainOut`/`\monOut` (renderings and decoders alike) now writes to those,
and an `outputStage` node in the `\master` group reads each and renders `\direct` into the real
destination. A node cannot read and write one bus — that is a loop — so an insert anywhere needs a
bus in front of it, and that is all the two new destinations are. The two instances are `\mainComp`
(8 wide) and `\monComp` (2 wide), which is the plan's one-body-two-widths demonstration intact.

`bRevComp` was **not** built. It is a third instance of the same body and would have shipped a node
compressing the B-format *send* into `\ambi` by default, which is a musical decision nobody made.
One `~synths` entry plus one `~nodes` entry adds it.

### 4. `\delaySend1`/`\delaySend2` are 2 channels wide, not mono

The plan says mono. **Mono would break the boot**, and the boot script already says so in a comment
about `\lpMoog`: an `auxBus` width has to suit every def's aux tap, `\sineSlider` offers a
2-channel one, and `adaptWidth` refuses anything but equal-or-from-mono. So both are 2 wide and
`\delay` reads `inChans: 2`, folding to mono itself (a rendering places one signal at one position)
— which the body does anyway and at any width.

The old unread `\delay` destination was dropped rather than kept alongside them, on the user's call.

### 5. Two things fixed in passing, because the files could not compile otherwise

- `bufPlayer.scd` had an uncommitted edit whose `pow(2, -\transpose.kr(0) / 12)` is a **syntax
  error**: `-\transpose` parses as a negative Symbol, and sclang rejects the whole file. Now
  `\transpose.kr(0).neg / 12`.
- `autoTune.scd` was a copy of `\reverb`'s body wired to `In.ar(in, 1)` and then indexed as two
  channels, so it had never compiled. It is now a pass-through **stub in the right shape** — the
  wrapper contract, `inChans`, an `aux` offer and a render — with the TO DO kept and the reason
  stated. The pitch correction is still unwritten; nothing here invented one.

`downsampFilter.scd`'s bugs were fixed as the plan called for (undefined `src`, `var sig` declared
twice, a duplicated ClippingBiquad/Select block).

### One bug worth recording

`~bodyWatcher`'s "which bodies do I watch" method was first written as `keys:`. **`Event:keys` is a
real method and wins**, so `self.keys` returned the watcher Event's own key set — eleven of them,
none of them a file. The watcher reported "watching 11 bodies", stamped nothing, and never fired;
`BodyWatcher_test.scd` caught it immediately. Renamed `bodyKeys`. This is the trap CLAUDE.md's
Event-key note names `keys` in, and it was walked into anyway.
