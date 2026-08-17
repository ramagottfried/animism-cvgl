# Generic (spawn-time-selectable) input-side effect defs

> **SUPERSEDED, and NOT what was built.** `docs/generic-input-defs-plan-v2.md`
> replaced this before any of it was implemented: v2 removes the compile-time
> named read entirely rather than adding a `\dynamic` sibling to it, so there is
> no `\dynamic` offer key, no `from: [\name]` case left to sit beside, and the
> `mark_dynamic_read`/`report_unused_sends` scope is narrower than section 3
> describes. Kept for the reasoning that led there. Read v2 instead.

Lets ONE compiled SynthDef service any `~sends` destination, chosen per spawn,
instead of one hand-written def per destination name. Solves the "only one
concurrent instance" limit that a compile-time `from: [\reverb]`-style def has
-- see the conversation this plan comes from for the full reasoning. Scoped to
the READ (`~synthInputWrapper`) side only; the write (`~synthOutputWrapper`)
side keeps its compile-time `~renders` resolution as-is, deliberately (see
"Why not the output side" below).

## What changes, and why it's small

`routeInput` currently resolves TWO things per named `from:` entry, only one
of which is actually spawn-time already:

- **which bus** -- already a spawn-time control (`\in.kr(dest[\bus])`, an
  `In.ar` bus argument, not a literal -- see the existing "THE BUS IS A
  CONTROL, THE WIDTH IS BAKED" comment in `ServerFramework.scd`).
- **which gain slot** -- currently baked at COMPILE time:
  `Index.kr(\inAmpBuf.kr(0), (sends ? []).detectIndex { |d| d[\name] == dest[\name] })`.
  This is the one thing that makes a `from: [\reverb]`-authored def
  permanently, structurally "the reverb def" -- redirecting its `in` control
  to a different bus at spawn time still multiplies by `\reverb`'s gain slot,
  which is silently wrong rather than an error.

Making the def generic is: make the second resolution a control too.

```supercollider
sig = In.ar(\in.kr(-1), width)
    * Index.kr(\inAmpBuf.kr(0), \gainSlot.kr(0));
```

## 1. SC side -- `ServerFramework.scd`

### 1a. New `from:` shape in `routeInput`: `\dynamic`

Alongside the existing two cases (a Symbol resolved against `~sends`, a
number treated as a private chain bus), add a third: `from: [\dynamic]`
(or however this reads best against the existing docstring's list -- name
it clearly as "resolved per spawn, not per compile") skips both the
`sends.detect`/width lookup AND the `Index.kr(...detectIndex...)` — it
builds `\in.kr(-1)` and `\gainSlot.kr(0)` and nothing else. `chans:` is
still required from the offer, same reason as the private-bus case: there's
no compile-time destination to read a width from.

- Do NOT add this to `self.pulled`/`self.pulledBy` -- there is nothing to
  record; see section 3 for why, and for the Lua-side replacement.
- Extend the big doc comment above `routeInput` with this third case,
  including the explicit warning that a def written this way is invisible
  to `validateReaders` (link to section 3).

### 1b. No changes needed to `packSends`/`validateSends`/`gainSlots`

The gain-slot list itself is unaffected -- `\gainSlot.kr(0)` is just an
index into the same `inAmpBuf` buffer that already exists; nothing about
how slots are assigned or exported changes. `sc_send_map.lua`'s existing
`slot_map` (for output gain slots) is a different index space from input's
`inAmpBuf` slots -- confirm during implementation which export (if any)
currently carries the INPUT gain-slot order (`~sends` order, per the
existing `startNodes`/`makeLevelBuffer(... busNames ...)` code path using
plain `~sends` order for `in:` levels, NOT `gainSlots()`) and make sure
Lua resolves `gainSlot` against that same order, not the output one.

## 2. SC side -- one real generic def to validate the path

Write one throwaway generic effect def (in `synths/`, or a scratch test
file first) using the `\dynamic` shape, and confirm: spawning it twice
concurrently, pointed at two different `~sends` destinations via `in`/
`gainSlot`, produces independently-gained, independently-routed audio with
no compile-time def duplication. This is the actual claim being tested --
build it before writing the Lua convenience in section 4.

## 3. Lua side -- the compensating coverage tool

`validateReaders` cannot see a `\dynamic` def's actual destination, because
nothing compiled ever names it -- see the design conversation for why this
is a structural, not incidental, limitation. Do not try to work around this
in SC; build the replacement where the information actually lives: Lua,
which already has to resolve a destination name to `(bus, gainSlot)` for
every generic spawn.

```lua
--- Tracks which ~sends destinations a generic (\dynamic-shaped) effect spawn
--- has actually pointed at, THIS SESSION -- the Lua-side mirror of what
--- validateReaders checks at boot for a compile-time-named def, and the
--- necessary replacement for a def where that check cannot see the name at
--- all (nothing compiled ever mentions it -- see docs/generic-input-defs.md).
---
--- NOT equivalent to validateReaders: this reports what was OBSERVED to
--- run, not what is structurally guaranteed to work. A destination only
--- read by a rarely-triggered cue branch will show as unused until that
--- branch actually fires -- a false positive in the "unused" direction,
--- never in the other. Treat a report from this as "double check", not
--- "definitely broken".
function M.mark_dynamic_read(dest_name) ... end

function M.report_unused_sends() ... end
```

Where `mark_dynamic_read` gets called: wherever Lua resolves a `\dynamic`
spawn's `in`/`gainSlot` from a destination name (likely a small helper --
`sc_lib.dynamic_input("delayA")` returning `{ ["in"] = bus, gainSlot = idx }`
for splicing into a spawn's `args` array part, per the existing array-part
splicing convention) -- call `mark_dynamic_read` inside that same helper, so
every call site gets tracked for free rather than needing to remember to
report it separately.

`report_unused_sends()` diffs the full destination list (`sc_send_map.lua`'s
`sends` table) against what's been marked read (by name-resolved `\dynamic`
reads, OR already-known-safe per the SC-side `validateReaders` output --
this only needs to cover the destinations `\dynamic` defs might plausibly
read, not re-derive the whole picture). Callable from the REPL/a dev
command, not run automatically -- it only means anything after some real
usage has happened in the session.

## 4. Lua side -- the spawn-time convenience

```lua
--- Resolves a ~sends destination name to the two controls a \dynamic-shaped
--- def needs (`in`, `gainSlot`), from sc_send_map.lua -- and marks it read
--- for report_unused_sends(). Splice into a spawn's args the same way as
--- sc_lib.phrase(): args = { sc_lib.dynamic_input("delayA"), ... }.
function M.dynamic_input(dest_name)
    local dest = ... -- look up bus from sc_send_map.lua's `sends`
    local slot = ... -- look up index from wherever section 1b lands
    if not dest or not slot then
        printc("red", "[sc.lua] dynamic_input: '" .. tostring(dest_name)
            .. "' is not a known ~sends destination.")
        return {}
    end
    M.mark_dynamic_read(dest_name)
    return { ["in"] = dest.bus, gainSlot = slot }
end
```

## Why not the output side (context, not an action item)

`~renders`' compile-time resolution isn't just "which bus" -- it also
bakes in the panning METHOD, the geometry (`speakers:`/`order:`), and
`validateRenders` checks all of it against `~speakers`/`~sends` before a
single synth exists. Making the destination a spawn-time choice on this
side would mean either re-deriving geometry/gains per spawn in the
SynthDef body (real per-block DSP cost that is currently free, paid once
at compile time) or giving up that compile-time validation outright.
Neither is worth it: a generic effect def's OUTPUT is almost always one
fixed thing regardless of which named source currently feeds its input --
either a private `\link` bus (already fully generic, no destination
resolution needed) or one `~renders` entry the def always uses. Do not
extend this plan to the output side without a concrete case that actually
needs it.

## Migration checklist

1. Implement 1a in `ServerFramework.scd`; update `routeInput`'s doc
   comment.
2. Confirm which export (if any) carries the INPUT gain-slot order (1b);
   fix or add one if it's missing.
3. Write and manually verify the throwaway generic def (2).
4. Implement `M.mark_dynamic_read`/`M.report_unused_sends` in `sc.lua` (3).
5. Implement `M.dynamic_input` (4).
6. Pick ONE real effect currently authored the named/singular way that
   would benefit from concurrent instances, migrate it to `\dynamic`, and
   confirm two simultaneous spawns behave independently end-to-end.
7. Add a line to `~help`'s banner (`printHelp`'s `rows`) for
   `report_unused_sends`, alongside the existing `validateReaders`-adjacent
   entries, so the compensating check is discoverable the same way the
   check it's replacing is.
