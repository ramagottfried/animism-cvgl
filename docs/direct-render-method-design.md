# `\direct` render method — replaces `\placed`

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

> **Status: LANDED, 2026-08-15.** `\direct` exists, `method:` is required, and
> `\placed` is gone. One mechanism differs from the checklist below — a def that
> places its own signal is recognised by having called `~renderSlot`, not by its
> entry saying `\direct`. See **As built** at the end.

Separate from `docs/synth-chaining-plan.md` — this is a cleanup of the
existing `~synthOutputWrapper` contract in `ServerFramework.scd`, not part
of the chaining work, though it touches the same function (`routeRenders`).
Do this first, independently, since the chaining plan's new `\link` offer
key sits alongside whatever offer keys exist at that point.

## Problem

`routeRenders` currently has two ways to say "this rendering needs no
panning": a `~renders` entry with no `method:` (silently takes the
sum-and-gain path, no error), and the separate `\placed` offer key (for a
def that computed its own per-position gains internally, e.g. granubuf).
Two problems with this:

1. **A missing `method:` is the one place in this file where an absence
   carries behavior instead of being an error.** Every other required field
   in `~renders`/`~sends` (`name`, `to`, `chans`, `speakers`, `order`) throws
   with a specific message when absent. `method:` alone silently means
   "direct passthrough," inconsistent with the rest of the file's posture.
2. **`\placed` and a no-method `\render` are the same underlying case**
   (skip panning, apply gain, write the result) reached through two
   different call shapes, for no reason other than granubuf existing before
   the no-method path did.

## Fix

- Add `\direct` to `renderMethods` (alongside `linear`/`ring`/`vbap`/`hoa`) —
  not a panning method, just a named, explicit entry the dispatch
  recognizes: no `sig`/`gains` function, no `needs`. A `~renders` entry with
  `method: \direct` skips the panning branch entirely (same code path
  currently reached by a nil `method:`), sums whatever `subs` were offered,
  and applies gain — but now via an explicit, named choice, not an absence.
- **`method:` becomes required** on every `~renders` entry. Remove the
  `if(r[\method].isNil) { ... }` implicit-passthrough branch; a missing
  `method:` should throw the same way a missing `to:`/`name:` already does
  ("~renders[%] entry % has no `method`. Use \\direct for a def that places
  its own signal, or one of %.").
- **Drop the `\placed` offer key entirely.** `\render`'s existing shape
  (`( sig:, pos: )`, or an array of those) already covers granubuf's case
  when the entry's method is `\direct`: `pos` simply isn't read on that
  path (the `sub[\pos].isNil` check only runs inside the method-present,
  non-`\direct` panning branch — extend that check's guard to skip when
  `method[\needs].isNil`, i.e. `\direct`, so `pos` stays optional exactly
  when there's nothing to pan). Granubuf offers `( render: ( sig:
  perGrainPlacedSignal ) )` with no `pos:`, same shape as any other def,
  just routed through `\direct`.
- Offer-key validation list becomes `[\aux, \render]` — two keys instead of
  three. (The chaining plan's `\link` is a later, independent addition to
  this same list.)

## What does NOT change

- `~renderSlot` (granubuf's build-time helper for getting its own gains
  function and channel count) is unaffected — it's about what granubuf
  builds, not how it offers the result. Its docstring should still be
  checked for any reference to `\placed` and updated to `\direct` if found.
- The `\aux` tap and everything about `gainSlots`/`outAmpBuf` indexing is
  unaffected — `\direct` is still one gain-slot rendering like any other,
  it just skips the pan step.
- `adaptWidth`'s channel-count enforcement still runs on a `\direct`
  rendering's output, same as every other write to a `~sends` destination.

## Migration checklist

1. `renderMethods`: add `direct: ()` (or however an "explicit no-op" entry
   should be represented — an empty Event is enough, since dispatch only
   needs to recognize the key exists, not call anything on it for this
   method).
2. `routeRenders`: remove the offer-key branch for `\placed`; remove the
   nil-`method:` implicit path; add the required-`method:` error; route
   `method: \direct` through the existing sum-and-gain logic (same code
   that today runs when `r[\method].isNil`); guard the `pos`-required check
   to skip for `\direct`.
3. Update the offer-key validation list and the big doc comment above
   `routeRenders` (currently documents `\aux`/`\render`/`\placed` — update
   to `\aux`/`\render`, method `\direct` explained where `renderMethods` is
   documented).
4. Update `~renderSlot`'s docstring if it references `\placed`.
5. Migrate `synths/granubuf.scd`: offer shape changes from
   `( placed: ( <renderName>: sig ) )` to `( render: ( sig: sig ) )`
   (no `pos:`), and its `~renders` entry gains `method: \direct`.
6. Update the SuperCollider repo's `test/test_renders.scd` (already exercises `routeRenders`
   directly per its existing pattern): replace any `\placed` case with a
   `method: \direct` case; add a case asserting a missing `method:` throws.
7. Grep the repo for `\\placed` / `offers\[\\placed\]` / `\\.placed` to catch
   any reference this checklist missed (docs, other synth files, comments).

## As built

**`\placed` is gone, but a self-placing def is NOT `method: \direct`** — which
is where checklist steps 3 and 5 are wrong. The two are different:

- A **missing `method:`** means there is no panning method at all. That is the
  implicit-passthrough path, and `\direct` is the right explicit name for it.
- **A def that places its own signal** applied a real method itself, per grain.
  Its `~renders` entry must keep naming that method — `method: \hoa, order: 3`
  for granubuf — because **`~renderSlot` reads it**: `method[\gains]` is what
  granubuf applies per grain, and `method[\needs]` decides whether the
  reconstructed aux tap is harmonic 0 (W) or the channel sum. Under `\direct`
  both are nil, so granubuf would get no per-grain gains and take
  `produced.sum` where `probe_hoa_w.scd` measured that W is required.

granubuf's own header states the property: *"Everything method-specific stays
in the config: swap `method: \hoa` for `\vbap` in ~renders and the width, the
gains and the dry tap all follow, with no edit here."*

So the offer key goes and the marker moves: **`~renderSlot` records the def in
`~serverFramework.placedBy`**, and `routeRenders` writes that def's `render`
through at the render's gain instead of placing it again. Asking for the
geometry *is* the declaration — observed rather than restated, like
`fedSlots`/`readWidths`, and cleared by a full `~reloadSynths`. granubuf
offers an ordinary `render: ( sig: )` with no `pos`, and stops having to build
an Event keyed by a name the config had just handed it. Verified that without
the record the same offer still raises the missing-`pos` error, so that guard is
intact and the record is what decides.

Offer keys are now `\aux`, `\render`, `\link`.

**And one refinement to step 1.** `\direct` is a real `renderMethods` entry
with a passthrough `sig` — not the empty marker step 1 proposed. An empty entry
would have needed `if(r[\method] == \direct)` inside `routeRenders`, which
*moves* the special case rather than removing it; with a passthrough function
and no `needs`, `\direct` goes through the same dispatch line as `hoa` and
`vbap`, and the `cfg` resolution and `pos`-required check are simply guarded on
`method[\needs].notNil`. Net effect: one branch removed, not one added.

`method:` is required in two places, deliberately — `validateRenders` catches it
at **boot**, from the config, before any def compiles; `routeRenders` catches it
at build time for a map that never went through validation (every test fixture,
for one). Both name `\direct` in the error.

Migrated: `synths/granubuf.scd`, the SuperCollider repo's `test/test_renders.scd` (+5 assertions),
the SuperCollider repo's `test/test_sends.scd` (+2), `tests/sc/test_chain.scd`'s fixture. No project
config changed — every `~renders` entry in `proj/sc-dev/start_sc_server.scd`
already named a method.

**Process note.** The first pass at this argued at length that `\placed` was
load-bearing and had to stay, and built code, tests and docs around keeping it.
It had never been approved in the first place. See the "ASK whether to break it"
section in `CLAUDE.md` — a one-line question would have replaced all of that.
