# Generic input reads (v2) -- supersedes `generic-input-defs-plan.md`

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

**LANDED 2026-08-17.** Every checklist item below is done; SC suite green (294 assertions),
`test_sc_lib.lua` green. What the build decided where this document left a choice open -- and the
one check that had to move rather than disappear -- is in "As built" at the end. Read that alongside
the plan, not instead of it.

**FOLLOW-UP, 2026-08-23: BOTH OFFER KEYS WERE RENAMED** by `docs/synth-templates-plan.md`. The
mechanism below is unchanged -- only the spelling. Wherever this doc says:

| this doc | now |
|---|---|
| `reads: N` (the OFFER key) | **`streams: N`** |
| `from: [-1]`, `from: [-1, -1]` | **`linkIn: 1`**, **`linkIn: 2`** -- a plain COUNT, not an array of bus numbers |

`reads:` was renamed because it collided outright with the `~nodes`-config key of the same name,
where it means a LIST OF DESTINATION NAMES rather than a count -- the two halves of one wiring,
spelled identically. **The `~nodes` `reads:` key is untouched.** `from:` became a count because
every real usage was a single-element placeholder array whose only content was its length: the bus
numbers in it were never read, since `sc_lib.chain` sets the real bus at spawn time. The authority
for the current shape is the SuperCollider repo's `test/test_receives.scd`.

That doc proposed a `dynamic:` offer key living ALONGSIDE the existing
compile-time-named `from: [\name]` case. This version goes further, per the
follow-up conversation: **the compile-time-named case is removed entirely.**
Which `~sends` destination a def reads is ALWAYS a config/spawn-time
decision now, for every input-reading def, not just ones deliberately
authored "generic". If any code was already written against the prior
doc's `dynamic:`-as-sibling-offer shape, replace it with this.

The private chain-bus case (`\link`, a raw bus number with no gain slot) is
UNCHANGED by this doc -- it was never the compile-time-named case to begin
with, and stays exactly as already implemented.

## What `routeInput` looks like after this

Two offer shapes, mutually exclusive, replacing the old `from:` entirely:

```supercollider
-- Private chain-link bus. Unchanged from the existing implementation --
-- no gain slot, raw bus set at spawn time via the `in`/`in2`... control's
-- default, silence when disconnected (-1).
~synthInputWrapper.value(( from: [-1], chans: 2 ))

-- Generic named-destination read(s). NEW -- replaces every previous
-- from: [\someDestinationName] def. `reads:` is how many sources this def
-- takes, KEPT SEPARATE -- almost always 1. Defaults to 1 when omitted.
~synthInputWrapper.value(( reads: 1, chans: 2 ))   -- one dynamic source
~synthInputWrapper.value(( reads: 2, chans: 1 ))   -- two, held apart
```

**NOTHING IS SUMMED, and there is no flag to ask for it.** One source returns
the bare signal (so every existing single-source def is unaffected); N sources
return an array of N -- `taps[0]`, `taps[1]`, ... Summing here would have no
caller: two sources meant to blend into one signal already summed *before any
reader saw them*, at the point they were written to a shared `~sends`
destination, which is what a bus does. Every remaining reason to read more than
one source at once is ASYMMETRIC -- ducking, an envelope follower, a modulator,
a sidechain -- and all of them need the sources apart. A def that wants them
mixed can write `.sum` itself, in the one place it means something.

`reads:` and `from:` are exclusive -- offering both throws (same
contradiction-check reasoning as the `dynamic:`/`from:` exclusivity in the
superseded doc).

For `reads: N`, `routeInput` builds N slot pairs -- `in`/`gainSlot` for the
first, `in2`/`gainSlot2` for the second, etc., matching the existing
`in`/`in2`/`in3` naming convention already used for named-source summing:

```supercollider
taps = (1..N).collect { |i|
    var inCtl = if(i == 1) { \in } { ("in" ++ i).asSymbol };
    var slotCtl = if(i == 1) { \gainSlot } { ("gainSlot" ++ i).asSymbol };
    In.ar(inCtl.kr(-1), width) * Index.kr(\inAmpBuf.kr(0), slotCtl.kr(0))
};
^if(N == 1) { taps[0] } { taps }     // no sum, ever
```

`chans:` is still required (no compile-time destination to derive a width
from -- unchanged reasoning from the superseded doc). `width` here is a
build-time literal, same as ever; only WHICH bus and WHICH gain-slot index
fill it are now runtime.

## Where the gain-slot index space comes from (resolves the open question
## in the superseded doc's section 1b)

Confirmed by reading `startNodes`: input-side gain slots are **`~sends`
order** (`busNames = (sends ? []).collect { |d| d[\name] }`), not
`gainSlots()` (which is the OUTPUT-side order -- auxBus destinations plus
render names). These are two different index spaces and always have been;
this doc doesn't change that, it just makes the input one a runtime value
(`gainSlot.kr`) instead of baking `busNames.indexOf(name)` in at compile
time. `gainSlot = busNames.indexOf(destName)`, computed wherever a
destination name is resolved (`startNodes` for a persistent node, a Lua
helper for a spawned one -- see below).

## 1. SC side -- `ServerFramework.scd`

### 1a. `routeInput`: replace the named case with `reads:`

- Remove the Symbol-lookup branch (`(sends ? []).detect { |d| d[\name] == nm }`)
  entirely -- there is no longer a compile-time name to resolve.
- Add the `reads:`/`from:` exclusivity check and the `reads: N` slot-building
  loop described above.
- **Remove `self.pulled`/`self.pulledBy` entirely** -- not just stop adding
  to them. Under v2 nothing ever populates them again (a `reads: N` read
  records nothing, same as a private-bus read already didn't), which also
  means `startNodes`' "deaf node" warn-check
  (`if((self.pulledBy[defName] ? []).notEmpty) { deaf.add(...) }`) goes
  silently dead. That check is fully superseded anyway -- 1b's own
  validation (a `reads:` name with no matching `in:` entry throws
  directly) is strictly stronger than the old warn. So: delete `pulled`,
  `pulledBy`, and `startNodes`' now-dead-code `deaf` branch, rather than
  leaving inert tracking in place.

### 1b. `startNodes`: resolve `~nodes[name][\reads]` into slot args

New key on a `~nodes` entry, alongside the existing `group`/`out`/`in`:

- `reads:` -- an ORDERED LIST of destination names (a list, not an Event --
  order is meaningful here the same way `~groods` is a list rather than an
  Event, for the same "Event key order is not stable in sclang" reason
  that shows up throughout this file). Says which destination fills `in`,
  which fills `in2`, etc., in list order.
- `in:` -- UNCHANGED shape and meaning (`( destName: gain, ... )`),
  still builds the same full-width `inAmpBuf` vector over ALL `~sends`
  destinations via `makeLevelBuffer(server, cfg[\in], busNames, "in")`,
  exactly as today. This doc does not touch how levels are declared or
  built -- only how the AUDIO BUS is chosen now needs a second, explicit
  answer (`reads:`), because that used to come from the def's compiled
  `from:` and no longer does.
- Validation: every name in `reads:` must exist in `~sends` (throw,
  "unknown destination" -- same class of error `~renders`/`~hardware`
  already throw for a bad name). A name in `reads:` with no matching
  `in:` entry should throw too, NOT warn -- this is different from the
  existing "declares no `in:` levels at all" warn-case (packNodes/
  startNodes' existing `deaf` check, which covers a node that reads a bus
  and declares NO levels whatsoever). Naming a destination in `reads:`
  and forgetting its gain is closer to a typo than an in-progress build
  state, since the two lists are adjacent and meant to agree entry for
  entry.
- For each name in `reads:`, emit the matching `in`/`gainSlot` (or
  `inN`/`gainSlotN`) creation args: bus from `~sendNamed.(name)[\bus]`,
  slot from `busNames.indexOf(name)`.

## Example: `~nodes` config, before and after

Before (compile-time-named def, one `~sends` destination baked in at
`SynthDef.add` time -- this shape no longer exists after this doc):

```supercollider
// synths/reverb.scd, OLD shape:
SynthDef(\reverb, {
    var sig = ~synthInputWrapper.value(( from: [\ambi] ));   // \ambi baked in
    // ... reverb processing ...
    ~synthOutputWrapper.value(( render: ( sig: sig, pos: ... ) ));
}).add;

// boot script:
~nodes = (
    reverb: (
        group: \fx,
        in:  ( ambi: 1.0 ),          // level only -- bus was implicit
        out: ( reverbReturn: 1.0 )
    )
);
```

After (generic def, same `~sends` destination chosen by config instead of
by the def):

```supercollider
// synths/reverb.scd, NEW shape -- no destination name anywhere in the file:
SynthDef(\reverb, {
    var sig = ~synthInputWrapper.value(( reads: 1, chans: ~chansOf.(...) ));
    // ... reverb processing, unchanged ...
    ~synthOutputWrapper.value(( render: ( sig: sig, pos: ... ) ));
}).add;

// boot script -- the destination now lives ONLY here:
~nodes = (
    reverb: (
        group: \fx,
        reads: [ \ambi ],             // NEW -- which destination fills `in`
        in:    ( ambi: 1.0 ),         // UNCHANGED -- the level for it
        out:   ( reverbReturn: 1.0 )
    )
);
```

Nothing about the def file changed except that it no longer says `\ambi`
anywhere -- so a second reverb-shaped node reading a different bus is now
just a second `~nodes` entry with a different `reads:`, not a second
`.scd` file:

```supercollider
~nodes = (
    reverbA: ( group: \fx, reads: [ \ambi ],  in: ( ambi: 1.0 ),  out: ( reverbReturn: 1.0 ) ),
    reverbB: ( group: \fx, reads: [ \delay ], in: ( delay: 1.0 ), out: ( delayReturn: 1.0 ) )
);
```

Both `reverbA` and `reverbB` are the same compiled SynthDef (`\reverb`),
run as two independent persistent nodes reading two different buses at two
independent levels -- the thing that was structurally impossible before
this doc.

Example for a def that reads two sources (`reads: 2`). The two are HELD APART,
which is the only reason to read two at once -- here one is the audio being
processed and the other is never heard at all, only measured:

```supercollider
// synths/duckedVerb.scd
SynthDef(\duckedVerb, {
    var taps = ~synthInputWrapper.value(( reads: 2, chans: 2 ));
    var sig  = taps[0];                          // the audio path
    // taps[1] is the KEY, and does not enter the audio path anywhere: it is
    // read only as a control. Summing the two would destroy the signal this
    // def exists to make -- the ducker would be ducking itself.
    var key  = Amplitude.kr(taps[1].sum, 0.01, 0.2);
    var duck = (1 - (key * \depth.kr(4)).clip(0, 1)).lag(0.05);

    sig = FreeVerb2.ar(sig[0], sig[1], 1.0, \roomSize.kr(0.85)) * duck;
    ~synthOutputWrapper.value((
        render: [ ( sig: sig[0], pos: \posL.kr(-30) ),
                  ( sig: sig[1], pos: \posR.kr(30) ) ]
    ));
}).add;

// boot script -- which bus is which is entirely the config's to say, and the
// ORDER is the def's: first name fills `in`, second fills `in2`.
~nodes = (
    duckedVerb: (
        group: \fx,
        reads: [ \reverb, \liveIn ],        // in: the tail's source; in2: the key
        in:    ( reverb: 1.0, liveIn: 1.0 ),
        out:   ( reverbReturn: 1.0 )
    )
);
```

Note what the two `in:` levels mean here: the first is a send level like any
other, while the second sets how hard the key drives the ducking, because that
tap is only ever measured. A gain on a signal nothing hears is a sensitivity
control -- which is another way of saying these two sources were never the same
kind of thing, and summing them was never going to be right.

## 2. Lua side -- spawn-time resolution for a NON-persistent generic def

A `~nodes` entry only covers persistent, boot-declared instances.
A generic def spawned per-voice (an effect used as a chain stage, or a
one-off spawned to process something transiently) needs the Lua-side
equivalent: resolve a destination name to `(bus, gainSlot)`, and build the
`inAmpBuf` gain vector, at spawn time.

**Open item to confirm before implementing:** whether Lua already has a
helper building an `inAmpBuf`-shaped gain vector for a spawned (not
persistent) voice. The OLD compile-time-named system still required
`inAmpBuf` to be set correctly for a spawned effect to hear anything
(`Index.kr(\inAmpBuf.kr(0), <baked index>)` reads the zeroed null buffer,
i.e. silence, if nothing set it) -- so some mechanism for this likely
already exists (possibly in `id_bus_defs.lua`, alongside the `mix{}`
helper used for `outAmpBuf`, but against `~sends` order rather than
`gainSlots()` order). Locate it before writing `M.dynamic_input` below;
extend it rather than inventing a parallel one if it exists.

```lua
--- Resolves ~sends destination name(s) to the controls a generic-read def
--- needs: `in`/`gainSlot` for the first, `in2`/`gainSlot2` for the second,
--- etc., IN THE ORDER GIVEN -- matching the def's own `reads: N`, which the
--- caller must already know (same way a caller has to know a def's `chans`).
--- Also builds the inAmpBuf gain vector via <the located/confirmed helper>.
--- Splice into a spawn's args the same way as sc_lib.phrase():
---     args = { sc_lib.dynamic_input({ "delayA" }), drive = 4 }
---     args = { sc_lib.dynamic_input({ "sideChainSrc", "ambi" }) }  -- reads: 2
function M.dynamic_input(dest_names) ... end
```

Marks each resolved name via `M.mark_dynamic_read` (see section 3) so the
coverage tool sees it, exactly as in the superseded doc.

## 3. Coverage: `validateReaders` keeps persistent nodes; Lua covers spawned voices

Re-examining `validateReaders`'s three existing routes: two of them
(`hwRead`, `decoded`) were never "observed from compiled code" at all --
both just read `~hardware`/`~decoders` CONFIG directly. Only the third
route (`self.pulled`, removed in 1a) was ever compiled-code observation,
and it's the only one v2 actually eliminates. So the right fix is a FOURTH
config-reading route, in the same style as the two that already exist --
not a full handoff to Lua.

### 3a. `validateReaders` gains a `nodes` parameter and a fourth route

```supercollider
validateReaders: { |self, sends, decoders, synthList, hardware, nodes|
    var read := IdentitySet.new;
    ...
    (nodes ? ()).do { |cfg| (cfg[\reads] ? []).do { |name| read.add(name) } };
    ...
    // in the case-chain below the existing hwRead/decoded checks:
    { read.includes(dest[\name]) } { }
```

Call site (`~bootServer`, wherever `validateReaders` is currently invoked)
passes `~nodes` alongside the existing arguments. This keeps the boot-time
"nothing reads this bus" warning **structurally true for persistent
nodes** -- exactly as reliable as it was before v2, since `~nodes[name]
[\reads]` is sitting in config at boot, just like `~hardware`/`~decoders`
always were. Nothing here is weaker than before for the persistent case.

### 3b. The genuine gap is scoped to spawned voices only

The ONLY thing v2 actually removes coverage for is a destination read
exclusively by a SPAWNED (non-persistent) generic voice -- because that
destination choice doesn't exist anywhere until a cue runs and calls
`M.dynamic_input`. That's a real, narrower gap than the original framing
of this section suggested ("all input-read coverage moves to Lua") -- most
of what `~sends` destinations actually serve in practice are persistent
`~nodes` fixtures (the reverb, a delay return), which 3a already covers
structurally. Correct the docstring/framing accordingly wherever this was
previously stated as a blanket loss.

Keep `M.mark_dynamic_read`/`M.report_unused_sends` from the superseded
doc, scoped now explicitly to this narrower case: call `mark_dynamic_read`
from `M.dynamic_input` only. Docstring should say plainly: "covers
destinations read by a spawned generic voice; a persistent `~nodes` read
is already covered at boot by `validateReaders` -- see
`ServerFramework.scd`."

## Migration checklist

1. Implement 1a in `ServerFramework.scd` (`reads:`/`from:` exclusivity,
   the `reads: N` slot-building loop, removal of `pulled`/`pulledBy` and
   `startNodes`' dead `deaf` branch).
2. Implement 1b in `startNodes` (`reads:` resolution, validation, slot-arg
   emission).
3. Implement 3a: add the `nodes` parameter and fourth route to
   `validateReaders`; update its call site in `~bootServer` to pass
   `~nodes`; correct its doc comment per 3b's framing.
4. Rewrite every existing named-`from:` def in `synths/` to the `reads:`
   shape (mechanical -- drop the Symbol from the source, nothing else in
   the def body changes). Move each one's former destination name into its
   `~nodes` entry's new `reads:` key.
5. Locate the existing (if any) spawn-time `inAmpBuf`-building helper
   before writing `M.dynamic_input` (2's open item) -- extend it, don't
   duplicate it.
6. Implement `M.dynamic_input` (2) and `M.mark_dynamic_read`/
   `M.report_unused_sends` (3b), scoped to spawned voices only.
7. Pick the concrete multi-instance case from the original conversation
   (e.g. two independently-configured reverb-shaped nodes reading two
   different buses) and verify it end-to-end using the `~nodes` example
   above.
8. Update `~help`'s banner (`printHelp`) with `report_unused_sends`,
   describing it as covering spawned-voice reads specifically --
   persistent-node coverage is `validateReaders`, at boot.
9. Grep for `from: \[\\` (Symbol-array `from:`) across `synths/` and
   `~nodes`/cue files to confirm nothing was missed in step 4.

## As built

Four decisions this document left open, and one cost it did not anticipate.

**`order:` on a read is GONE, not redefined** (asked, decided). It meant "read this many harmonics
off *that* bus" and was checked against that bus's real width; with no named bus there is nothing to
check against, and it collided with the now-required `chans:` in every remaining case. `readWidth`
went with it -- its other two jobs (summed sources must agree in width, a prefix must fit) were both
about named destinations. `bformatReverb` now says `chans: ~hoaChans.(1)`, which still spells the
order rather than the channel count.

**`M.dynamic_input` REQUIRES the level** (asked, decided). `sc_lib.dynamic_input("reverb", 1.0)`,
or a list of `{ name, level }` pairs for a def declaring `reads: 2`. No level, no sound -- the same
rule the server side already enforces, and the reason the all-ones `inAmpBuf` default was removed.
It builds the `inAmpBuf` vector itself: step 5's open item resolved to "nothing exists to extend",
since no cue has ever set `inAmpBuf` -- only `startNodes` had.

**`routeInput` takes no `sends` any more.** Once the name lookup and the baked slot index went,
nothing in the function read the config; the parameter had no reader left. `~synthInputWrapper` is
`{ |offers| ~serverFramework.routeInput(offers) }`, and that is the property worth keeping: the
input contract now reads no config at all.

**A `reads:` read goes through `linkRead`, not `In.ar`.** Both shapes default to bus -1 now, and
`In.ar` on a negative bus is not silence. Costs a `max` and a multiply per read.

**The width check moved rather than disappearing** (asked, then built). `~synthInputWrapper` used
to throw at build time when a def read more channels than the bus was wide ("In.ar would run into
whatever destination sits next"), and a def that names no destination cannot. The check now stands
where both halves first exist: `routeInput` records each def's read widths as it compiles
(`readWidths[def]` -> `[ width of in, width of in2, ... ]`, the observed-at-compile pattern
`placedBy`/`fedSlots` use), and `startNodes` reads them back. Three throws:

- a `reads:` destination narrower than the def reads there,
- a `reads:` list whose length is not the number of sources the def reads (an unnamed source stays
  at bus -1 and is silent; a name past the last reaches no control),
- a `reads:` on a def that reads no `~sends` destination at all.

A SHORT read stays legal, as it always was -- a prefix of a wider bus is how a lower-order effect
works. This is a record section 1a asked to delete along with `pulled`/`pulledBy`, and the
distinction is worth stating: what 1a removed was a record of destination NAMES, which a generic
def genuinely cannot have. A width is not a name -- it is baked into the def body by `In.ar`, so it
is the one thing about a read that is still build-time knowledge, and the only thing left that a def
and a bus have to agree on. `~reloadSynths` clears the entries for the defs it is about to rebuild
(all of them on a full reload, the named ones on a partial), so an edited width leaves no stale
entry.

**Still open: a SPAWNED reader's width.** `M.dynamic_input` is not told which def it is pointing, so
it cannot compare. Closing it means exporting each def's read widths alongside its controls in
`synth_controls.lua` and checking in `spawn` (which does know the def) rather than in
`dynamic_input`.
