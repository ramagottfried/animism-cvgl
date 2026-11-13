# `Param` / `phrase()` — design spec

## Status: landed 2026-08-14; `lib/PhraseLib.scd` archived 2026-10-31

Implemented as specified. See `CHANGELOG.md`, 2026-08-14, for what landed and where.

The SC side has since moved: `~phraseLib` was archived on 2026-10-31 and the curve is now the
`phrase` SynthDef that `sc_lib.phrase{}` stages drive (`CHANGELOG.md`, 2026-10-31). The
`PhraseLib` names below are the record of this rename, not the current code.

Builds on `docs/macroParams-design.md` (the SC-side `macroParams` factory).
This spec supersedes it in three ways — a naming correction, a rename, and a
new Lua-side layer — and should be read as the current state of that design,
not a diff against it.

## Naming correction (supersedes macroParams-design.md)

The original spec proposed fully snake_case control names
(`freq_time_buf`). What's actually in use across the codebase today (cue
files, `Env:expand`) is `<base>_offset`, `<base>_scale`, `<base>_timeBuf`,
`<base>_valBuf`, `<base>_interp` — underscore separating the param name from
the suffix, but the suffix itself stays camelCase. **Use this form.** Update
any not-yet-migrated code that assumed full snake_case.

> **2026-09-19:** the buffer pair is now `<base>_xBuf` / `<base>_yBuf`, the names
> `~phraseLib.phrase` gives them since it moved onto the `PhraseLookup` UGen (SC repo
> `aa2c338`), and the def carries `_cBuf`, `_bezierBuf`, `_stepQueue` per param plus one
> shared `t_reload`. `Phrase:expand` sends the first five. The shape below is otherwise as
> built; see `CHANGELOG.md` 2026-09-19.

> **2026-10-31:** the `<base>_` prefix is gone. The `phrase` def is the only def with
> curve controls and its key is always `val`, so the prefix carried nothing: the controls
> are now `offset`/`scale`/`interp`/`xBuf`/`yBuf`/`cBuf`/`bezierBuf`/`stepQueue`/`winOffset`/
> `winScale` (and `offsetLag`/`scaleLag`), and `Phrase:expand(base)` uses `base` only to name
> the phrase in error messages. Two Phrase values in one args table throw. A cue still writes
> `val = sc_lib.phrase{...}`. The `[base.."_..."]` snippet below is the design as first built.
> See `CHANGELOG.md` 2026-10-31.

## Three renames

The current single flat namespace (`SeqLib`/`sc_lib`) does three
conceptually different jobs with no boundary between them: providing a
shared clock, describing what one value does against that clock, and
arranging things over time. Split into three names:

| Layer | Job | SC side | Lua side |
|---|---|---|---|
| clock + values | `dur`/`loop`/`trig`/`phraseStart`/`phraseEnd` plus named params read against that phase | `~phraseLib.phrase(cfg)` (rename of `~seqLib.macroParams`) | `sc_lib.phrase(cfg)` (new) |
| a value | offset + scale × envelope | the 5 controls per param, unchanged | `Param` (merged from `Env`) |
| arrangement over time | when a phrase starts/stops, what follows what | — | `lib.Sequence` / `lib.Tracker` (not this spec) |

Concretely:
- `lib/SeqLib.scd` → `lib/PhraseLib.scd`; every `~seqLib` reference →
  `~phraseLib`.
- `~seqLib.macroParams` → `~phraseLib.phrase`. Same signature and behavior as
  specified in macroParams-design.md (driver args, per-param spec table,
  Event-method-collision guard, build-time posted log of generated control
  names) — only the name changes on both sides.
- `~seqLib.makePhasorDriverAndParams` / `makePhasorDriver` / `makeXYParam`
  move to `PhraseLib.scd` unchanged, still callable directly for an edge
  case `phrase()` doesn't cover.

This is a rename, not a rewrite — do it as a mechanical pass (defs, boot
script, any doc referencing `SeqLib`/`macroParams`) rather than
reimplementing.

## `Param` (Lua): merges `Env` into one class

`Env` (in `sc.lua`) predates the offset/scale system and only describes an
x/y breakpoint pair. Retire it — fold its array and its `resample`/`reverse`
methods into `Param.env`, so there is one class, not two, and one dispatch
branch in `resolve_args`, not two. `M.env(...)` and `M.is_env(...)` are
removed; every call site becomes `M.param(...)` / `M.is_phrase(...)`.

### Constructor: `M.param(spec)`

Accepts, in order of shape-matching:

1. **`M.param(spec)` where `spec` is already a `Param`** — passthrough.
2. **A number** — `{ offset = spec, scale = 0 }`. Pure constant, no buffer.
3. **A table with `offset`/`scale`/`interp` and no x/y shape** — those
   fields directly, `scale` defaulting to `0` if omitted, `interp` omitted
   from output unless given.
4. **A table with `x`/`y` (parallel arrays), OR `time`/`val` (aliases for
   the same), OR a list of `{phase, value}` pairs** — builds `self.env`
   from it (same construction and validation `Env` used to do: length
   mismatch between x/y warns; phase-terminator handling below).
   `offset` defaults to `0` and `scale` defaults to `1` when an envelope is
   present (matches the existing hand-written `offset=0, scale=1` +
   `xxxEnv` pattern seen in the cue files today), unless explicitly
   overridden by fields alongside the x/y in the same spec table
   (`{ offset = 500, scale = 50, x = ..., y = ... }` — modulation depth
   around a base, not full-range replacement).
5. **An existing `Param`'s `.env` value handed in raw**, or a bare env-like
   table wrapped via `M.param(existingParamInstance.env)` — treat as case 4.

### `Phrase:expand(base)`

Same role `Env:expand` played: returns the flat map of real control names.

```lua
{
  [base.."_offset"] = self.offset,
  [base.."_scale"]  = self.scale,
  [base.."_interp"] = self.interp,      -- omitted if nil
  [base.."_xBuf"] = self.env.x,         -- only if self.env present
  [base.."_yBuf"] = self.env.y,         -- only if self.env present
}
```

Termination behavior (append a point past `PHASE_TERMINATOR = 1.001` holding
the last value, done at `:expand()` time not at construction, so that
manipulating `.env.x` afterward can't silently reintroduce an out-of-range
scan) carries over from `Env:expand` unchanged.

> **As built, 2026-09-19:** the appended point is an *end mark*, `X_END = -1`, not a
> hold point — `PhraseLookup` reads the first strict decrease in x as the end of the
> table and clamps-and-holds `y[last]` itself, so y gets no counterpart. The
> expand-time placement is unchanged and now also carries the ordering check: an x that
> decreases anywhere, or starts below 0, is an `error`. With `loop = 1` a table therefore
> wraps at its last real x rather than at 1.001.

`resample`/`reverse` move to `Param`, operate on `self.env`, and **must
error clearly** (not silently no-op) if called on a `Param` with no `.env`
— that's a real misuse (resampling a constant) worth catching immediately
rather than producing a confusing downstream symptom.

## `sc_lib.phrase(cfg)`: the driver, made structural

Problem this solves: today `dur` is one more sibling key in a flat `args`
table alongside every param's controls — nothing distinguishes "the shared
clock" from "a value read against it" except convention. `phrase()` makes
that fact structural by requiring `dur` and separating `params` into their
own sub-table, mirroring `~phraseLib.phrase(cfg)`'s shape on the SC side on
purpose:

```lua
function M.phrase(cfg)
    if cfg.dur == nil then
        printc("red", "[sc.lua] phrase: needs `dur`")
    end
    local out = { [cfg.durName or "dur"] = cfg.dur }  -- durName: e.g. granubuf's "macroDur"
    if cfg.loop  ~= nil then out.loop = cfg.loop end
    if cfg.trig  ~= nil then out.t_trig = cfg.trig end
    if cfg.start ~= nil then out.phraseStart = cfg.start end
    if cfg["end"] ~= nil then out.phraseEnd = cfg["end"] end

    for name, p in pairs(cfg.params or {}) do
        for k, v in pairs(M.param(p):expand(name)) do out[k] = v end
    end
    return out
end
```

`phrase()` does ONLY the driver + params. It does not take a bucket for
plain scalar controls or non-phrase buffer args (`outAmpBuf`, `bufNum`,
a mode switch like `henonFreq_mode`) — see next section for how those
combine with it.

## Combining a phrase with plain args: array-part splicing in `resolve_args`

Decided against a standalone `M.merge()` — same job, more API surface,
another convention to remember. Instead, `resolve_args` treats the ARRAY
part of `args` (Lua's `ipairs`-visible numeric keys) as a list of arg-maps
to splice in, so a spawn call can write:

```lua
sc_lib.spawn(outputBundle, {
    def = "noiseSynth",
    args = {
        sc_lib.phrase({
            dur = 1,
            params = {
                henonFreq = sc_lib.phrase({ x = {0.0, 0.1, 0.5}, y = {200.0, 30.0, 127.0} }),
                lpFreq    = sc_lib.phrase({ x = {0.0, 1.0}, y = {127.0, 50.0} }),
                downSamp  = sc_lib.phrase(10000),
                amp       = sc_lib.phrase({ x = {0.0, 1.0}, y = {1.0, 0.0} }),
            }
        }),
        henonFreq_mode = 1,
        outAmpBuf = sc_lib.mix({ encoded = 1.0, reverb = 0.2 }),
    },
})
```

Implementation: `resolve_args` does one flatten pass before its existing
loop — walk the array part (`ipairs`), splice each sub-table's keys in;
walk the string-keyed part (`pairs`, skipping numeric keys), splice those
in too. **Warn, don't silently overwrite,** if two sources set the same
key (mirrors `check_args`'s existing warn-don't-fail posture) — this is the
one behavior a hypothetical `merge()` would have had, and it must not be
lost by inlining.

This is purely additive to `resolve_args`'s existing per-arg loop (which
still does the real work: `M.is_phrase` dispatch, pooling, `target_map`
construction) — it runs once, first, producing the flat `args` table that
loop already expects. Cost is one extra pass over a small table (single
digits to ~20 keys for a realistic spawn) — not worth optimizing away, but
worth a sanity check against real per-frame `set` arg-table
sizes once implemented, since that path runs at frame rate.

No public `merge()` function. If a caller ever needs to combine two arg-maps
built programmatically (not as a literal), they can just build
`{ tableA, tableB }` and hand it to `args` — the splicing covers it, no
separate API needed.

## Explicitly NOT in this pass — driver override / synced voices

Flagged for later, not implemented now, but the `phrase()`/`phrase.scd`
factory's driver-construction step should be written from the start as
**"build or accept a phase+gate signal"** rather than "always build," so
this doesn't require retrofitting a monolithic function later:

- **Owner**: builds its driver as normal, additionally writes phase+gate to
  a `driverOut` bus (`cfg[\driverOut]`, 2 channels).
- **Follower**: given `cfg[\driverIn]` instead of `dur`/`loop`/`trig`/
  `start`/`end`, skips `makePhasorDriver` entirely and reads phase+gate via
  `In.kr(bus, 2)`. Should reject `dur`/etc. being given alongside
  `driverIn` rather than silently ignoring them.
- Node order becomes load-bearing (a follower's control block only sees
  what the owner wrote *earlier in the same block* — same discipline as
  the effect-chain `addAfter`/group-ordering question already solved
  elsewhere in this project).
- Bus allocation policy (fixed rig-wide bus per synced cluster, vs. a
  dynamic allocator for N independent synced clusters at once) is an open
  question, not decided here.

Do not implement any of this now. The only actionable requirement for THIS
pass is: don't structure `phrase()`'s driver-building as inseparable from
the rest of the function, so this slot exists to extend later.

## Migration checklist

1. Rename `lib/SeqLib.scd` → `lib/PhraseLib.scd`, `~seqLib` → `~phraseLib`,
   `macroParams` → `phrase` (both scd and any doc references).
2. Implement `Param` in `sc.lua`, replacing `Env` entirely (delete `Env`,
   `M.env`, `M.is_env`; move `resample`/`reverse` onto `Param`).
3. Implement `M.phrase(cfg)` in `sc.lua`.
4. Update `resolve_args` for array-part splicing (with the collision
   warning) and `Param`-vs-plain-value dispatch inside the flatten +
   existing pooling loop.
5. Update `phrase_params`/`buffer_args`/`check_silent_defaults`/`describe`
   in `sc.lua` if any of them reference `Env`-specific internals directly
   (they should mostly be unaffected — they key off the *expanded* control
   names, which don't change).
6. Rewrite the four cue files (`sc-1.lua`, `sc-2.lua`, `sc-3.lua`,
   `noise-test.lua`) to use `sc_lib.phrase(...)` / `sc_lib.phrase(...)` /
   array-part splicing instead of hand-written `_offset`/`_scale` pairs and
   `sc_lib.env(...)`.
7. Migrate `synths/lpMoog.scd`, `synths/noiseSynth.scd`,
   `synths/granubuf.scd` to `~phraseLib.phrase` per macroParams-design.md's
   original migration section (unchanged by this spec except the rename).
8. Update/rename `test/SeqLib_macroParams_test.scd` →
   `test/PhraseLib_phrase_test.scd`; add Lua-side coverage for `Param`'s
   four constructor shapes and `resolve_args`'s array-part splicing +
   collision warning.
