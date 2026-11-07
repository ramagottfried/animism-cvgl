# `~seqLib.macroParams` — design spec

## Status: landed 2026-08-14, then superseded by `docs/phrase-param-design.md` (same day); `~phraseLib` itself archived 2026-10-31 (`CHANGELOG.md`)

`~seqLib.macroParams` was subsequently renamed `~phraseLib.phrase` (`lib/SeqLib.scd` →
`lib/PhraseLib.scd`), and its Lua-side follow-up section below was implemented as `Param`/
`sc_lib.phrase` rather than the placeholder wrapper it sketches. Kept as a historical record of
the original design and migration; read `docs/phrase-param-design.md` for the current shape and
naming.

Implemented as specified, and taken one step further than the doc scopes: rather than leave
`sineSlider` on the old convention indefinitely, it was migrated to `macroParams` too, so every
phrase-param def in `synths/` (`lpMoog`, `noiseSynth`, `granubuf`, `sineSlider`) now shares one
naming convention with nothing left on the old one. `bufPlayer`, `reverb` and `autoTune` use no
phrase params and were never affected either way.

This doc's Lua-side-follow-up section, about a *future* convenience wrapper, warns against
building a second string-building routine that re-derives the suffix convention instead of reading
it from `synth_controls.lua`. An earlier pass of this migration read that warning as applying to
`lua-lib/lib/sc.lua`'s *existing* `FAMILY_SUFFIXES`/`phrase_params`/`Env:expand` too, and built a
per-def, manifest-driven dual-convention lookup so migrated and unmigrated defs could coexist. Once
`sineSlider` was migrated as well, nothing needed the old convention any more, and that machinery
was reverted in favor of just hardcoding the new suffixes in place of the old ones — the same
shape `sc.lua` already had, unchanged in structure. `servers/tests/lua/test_cue_args.lua` (the
static cue-args checker, which duplicates this logic because it runs without the engine globals
`lib.sc` needs) got the identical treatment. See CHANGELOG.md, 2026-08-14.

## Problem

`synths/*.scd` files each hand-write a call to `~seqLib.makePhasorDriverAndParams`
with one 5-tuple `[Offset, Scale, TimeBuf, ValBuf, Interp]` per modulated param
(see `synths/lpMoog.scd`, `synths/noiseSynth.scd`, `synths/granubuf.scd`). This
is verbose and, worse, duplicated: `TimeBuf`/`ValBuf`/`Interp` are `.kr(0)`,
`.kr(0)`, `.kr(1)` in literally every existing def — never configured
differently — so restating them per param per file is pure boilerplate with a
maintenance cost (a convention change means editing N files by hand) and no
signal.

## What stays exactly the same (do not change)

- The five real, OSC-addressable synth controls per param. Every `/n_set` and
  `/n_setn` call from Lua, and every entry `writeSynthControls` exports to
  `synth_controls.lua`, must be **unaffected** by this refactor except for the
  naming change below (snake_case instead of the current lowerCamel suffixes).
- `~synthOutputWrapper` / `~synthInputWrapper` / `~renderSlot` — untouched,
  orthogonal.
- `writeSynthControls` — needs **zero code changes**. It reads
  `SynthDescLib.global[name].controls`, which is filled by the actual compiled
  graph regardless of whether the `.kr()` calls were typed by hand or built by
  this factory.

## New naming convention (this is the one behavior change on the wire)

Old (current files, lowerCamel, ambiguous where the param name ends):
`freqOffset`, `freqScale`, `freqTimeBuf`, `freqValBuf`, `freqInterp`

New (snake_case, underscore separates the param name from the fixed suffix):
`freq_offset`, `freq_scale`, `freq_timeBuf`, `freq_valBuf`, `freq_interp`

Rationale: the underscore makes the split between "param name" and "which of
the five fixed slots this is" visually unambiguous at the OSC call site and in
`synth_controls.lua`, without needing to know the param name's own spelling
rules. This is the **only** thing that changes for existing defs when they're
migrated to the factory — everything else about the OSC surface is identical
in shape (still 5 controls per param, same defaults, same rates).

Existing hand-written defs (`lpMoog`, `noiseSynth`, `granubuf`) are migrated to
the factory as part of this change, which means their Lua-side call sites need
the same rename. Do this in one pass, not incrementally — a def half-migrated
would present a mix of both naming styles with no way to tell which from the
call site.

## The factory: `~seqLib.macroParams`

Add to `lib/SeqLib.scd`, alongside `makePhasorDriverAndParams` (do not remove
`makePhasorDriverAndParams` itself — it's the mechanism this factory is built
on top of, and may still be worth calling directly for an edge case the
factory doesn't cover).

```supercollider
// var p = ~seqLib.macroParams((
//     dur: \dur,                      // Symbol -> \dur.kr(1) built for you.
//                                      // Pass an already-built UGen instead
//                                      // (e.g. \macroDur.kr(1)) for a def
//                                      // whose macro clock has a non-default
//                                      // control name -- granubuf's case.
//     params: (
//         freq: ( offset: 1000, scale: 0 ),
//         gain: ( offset: 1000, scale: 0 ),
//         amp:  ( offset: 0, scale: 1, offsetLag: 0.01, scaleLag: 0.01 ),
//         pan:  ( offset: 0, scale: 0, offsetLag: 0.01, scaleLag: 0.01 )
//     )
// ));
//
// sig = MoogFF.ar(sig, p.freq.midicps, p.gain);
// sig = sig * p.amp * p.gate;
// ~synthOutputWrapper.value(( aux: sig, render: ( sig: sig, pos: p.pan ) ));
```

Behavior:

- `cfg[\dur]` required; `cfg[\loop]`/`\trig`/`\start`/`\end` default to the
  same controls `makePhasorDriverAndParams` already defaults to
  (`\loop.kr(0)`, `\t_trig.tr(1)`, `\phraseStart.kr(0)`, `\phraseEnd.kr(1)`).
  Each of the five accepts either a bare Symbol (builds the standard control)
  or an already-built UGen (escape hatch for a non-default name/default).
- Builds the driver via `self.makePhasorDriver`, and the standard
  `driverGate = EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate,
  doneAction: 2)` — same envelope every existing def already uses.
- For each key in `cfg[\params]` (iterate `.keys.asArray.sort` — Event key
  order is not guaranteed in sclang, and this needs to be deterministic for
  the printed log below to be stable across boots), build:
  - `(name ++ "_offset").asSymbol.kr(spec[\offset] ? 0).lag(spec[\offsetLag] ? 0)`
  - `(name ++ "_scale").asSymbol.kr(spec[\scale] ? 1).lag(spec[\scaleLag] ? 0.1)`
  - `(name ++ "_timeBuf").asSymbol.kr(0)`
  - `(name ++ "_valBuf").asSymbol.kr(0)`
  - `(name ++ "_interp").asSymbol.kr(spec[\interp] ? 1)`
  - Feed these into `self.makeXYParam(driver, offset, scale, timeBuf, valBuf, interp)`
    and store the result under `out[name]`.
- **Guard**: before building a param, check
  `Event.findRespondingMethodFor(name).notNil` and throw a clear error if so
  (same class of trap as `SynthWatcher`'s `watch`/`unwatch` vs `stop`/`free` —
  see CLAUDE.md's Event-key note). `p.<name>` on a shadowed key would silently
  return the method, not the computed signal.
- **Log what it built**, once per param, at build time — same idiom as
  `buildSpeakerBuffers` / `buildHardware` / `buildDecoders` in
  `ServerFramework.scd`, which all print what they generated because it isn't
  otherwise visible from the call site:
  ```
  ("    " ++ name.asString.padRight(10) ++ "-> " ++ name ++ "_offset, "
      ++ name ++ "_scale, " ++ name ++ "_timeBuf, " ++ name ++ "_valBuf, "
      ++ name ++ "_interp").postln;
  ```
- Returns an Event: `( gate: driverGate, <name>: <signal>, ... )`. **`p.<name>`
  is a language-side convenience only** — it is not, and must never be
  confused with, an OSC-addressable name. Say this explicitly in the doc
  comment above the function: *"`p` is a compile-time-only Event for the def
  body to consume. Nothing under it is settable over OSC. The five controls
  per param name — `<name>_offset/_scale/_timeBuf/_valBuf/_interp` — are the
  only OSC-addressable surface this produces."*

## Migration of existing defs

Rewrite `synths/lpMoog.scd`, `synths/noiseSynth.scd`, `synths/granubuf.scd` to
call `~seqLib.macroParams` instead of `~seqLib.makePhasorDriverAndParams`
directly. `granubuf.scd` keeps its `~renderSlot`/`amps:`/`placed` handling
unchanged — only the param-unpacking block at the top changes. Confirm each
still compiles with the file-parses-without-booting check from CLAUDE.md
(`.compile` over the three files) before booting a server against them.

## Test

Add `test/SeqLib_macroParams_test.scd`, following the existing shape in
`test/` (self-checking, boots no server, `0.exit`/`1.exit`, resolves repo root
via `thisProcess.nowExecutingPath`). It should:

1. Load `lib/SeqLib.scd`.
2. Build a throwaway `SynthDef` whose body calls `~seqLib.macroParams` with a
   small known `params:` spec (e.g. `freq`, `amp`).
3. Inspect `SynthDescLib.global[<name>].controls.collect(_.name)` and assert
   the five expected snake_case names appear per param, exactly.
4. Assert that a param name colliding with a real Event method (e.g. `stop`)
   throws at build time rather than silently succeeding.

## Lua-side follow-up (do not implement yet, just keep the constraint in mind)

Any future Lua convenience wrapper for setting a param group (e.g.
`setParam("lpMoog", "freq", { offset = 1000 })`) must derive the five control
names by reading them out of the generated `synth_controls.lua` (stripping
the five known suffixes), never by re-implementing the naming rule as a
second string-building routine in Lua. `synth_controls.lua` is the single
source of truth for the OSC surface; a second hardcoded copy of the suffix
convention on the Lua side is exactly the kind of drift
`writeSynthControls` exists to prevent.
