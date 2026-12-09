# Chain `to` plan: the writer declares every connection

Status: **agreed with the user 2026-10-04, not started.** Replaces the reader-side `inputs`/`map`
keys in `lua-lib/lib/sc/chain.lua` (`sc_lib.chain`). A later, separate step mirrors this in the SC
framework's `~nodes` (section 8).

## 1. Why

Two rounds of naming slop, both found while building the autotune chord chain:

- `to = "harm"` used to mean "add onto the output bus of the stage named harm". That stage was
  one of the sources, not a receiver. It was fixed on 2026-10-04 with implicit chain buses and
  `from` renamed to `inputs` (uncommitted, see section 9).
- That left the reader naming the writer (`quant` says `inputs = "track"`), and every source
  needing `inputs = false` to opt out of an implicit "read the previous stage" default. The
  user's rule: **the name a thing sends to is the receiver's name, declared by the sender.**
  `track` says `to = "quant"`.

## 2. The API

A stage is `{ name=, def=, args=, to= }`. **`inputs`, `from` and `map` are gone.** Each one is an
error that names `to` on the writer, in the same style as the current `from` error (chain.lua,
top of `resolve_stage_links`). `inputs = false` is refused the same way.

`to` is a string or a list of strings. **A list is always fan-out**: every entry gets the whole
output. Nothing is positional.

| target | meaning | how it's wired |
|---|---|---|
| `"quant"` | that stage's `in` | the receiver's `in` = the writer's bus |
| `"xsynth.in2"` | a specific input, `in` or `in<k>` | the receiver's `in<k>` = the writer's bus |
| `"saw1.freq"` | any other control name: a map | `/n_mapa saw1 freq <bus>`. This replaces `map`. |
| `"harm"` | a named chain bus, declared with a `{ bus = }` entry | the writer's `out` = that bus |
| `"ambi"` | a `~sends` bus | the existing `resolve_to` path, unchanged |

- **Resolving a name.** `.` splits stage from slot. Stage names may not contain `.`; refuse one
  that does. A bare stage name means `.in`. A name resolves as a stage, then a `{ bus = }` entry,
  then a `~sends` bus. A name that is both a stage and a bus, or a stage/bus that shares a
  `~sends` name, is an error, not a priority.
- **A slot is an input if it matches `^in%d*$`**, and a control map otherwise.
- **No `to`** means the output is not connected: the framework default `out = -1`, silence. A
  stage nothing writes to reads silence: every bus control defaults to -1. There is no implicit
  default, and no "previous stage" rule.

### Named buses: `{ bus = "harm", to = { "xsynth.in2", "vocoder.in2" } }`

- **Every connection is a bus.** A stage-to-stage `to` uses an unnamed bus that belongs to the
  writer. A `{ bus = }` entry is the same kind of bus with a name, so several writers can share
  it. It is optional: identical `to` lists already share one bus (section 3, rule 2). The
  chain.lua docs must say this up front, so a named bus doesn't read as a special mechanism.
- A list entry with `bus =` instead of `def =`. It is not a node: it allocates one pooled bus
  (`sc:poolChainBusFor(group_id, "bus:" .. name)`, as now) and has its own `to`.
- **Why it exists:** a def has one `out`. Three saws feeding the same two receivers would
  otherwise have to repeat identical `to` lists, and if those lists drifted, a saw would leak
  into a receiver the others don't feed.
- Its `to` targets are stage inputs or controls only. A `~sends` target is refused; route a mix
  to a send through a `send<W>` stage instead. A bus targeting a bus is refused.
- A bus nobody writes to is an error, and so is a bus with no `to`.
- The entry's position in the list does not affect ordering; only the writers' and readers'
  positions do.

### The autotune chain, target shape (`proj/svg-score-player/chains.lua`)

```lua
{ name = "voice", def = "bufPlayer",  to = { "track", "xsynth", "vocoder" }, args = { ... } },
{ name = "track", def = "pitchTrack", to = "quant" },
{ name = "quant", def = "pitchQuantizeBuf", to = { "tap1", "tap2", "tap3" }, args = { ... } },
{ name = "tap1",  def = "bufTap", to = "saw1.freq", args = { index = 0 } },
{ name = "tap2",  def = "bufTap", to = "saw2.freq", args = { index = 1 } },
{ name = "tap3",  def = "bufTap", to = "saw3.freq", args = { index = 2 } },
{ name = "saw1",  def = "sawtooth", to = "harm", args = { amp = 0.33, freqLag = 0.0 } },
{ name = "saw2",  def = "sawtooth", to = "harm", args = { amp = 0.33 } },
{ name = "saw3",  def = "sawtooth", to = "harm", args = { amp = 0.33 } },
{ bus  = "harm",  to = { "xsynth.in2", "vocoder.in2" } },
{ name = "xsynth",  def = "weightedCrossSynth", to = "xpan", args = { amp = 1.5 } },
{ name = "vocoder", def = "moogVocoder",        to = "vpan", args = { amp = 0.5 } },
{ name = "xpan", def = "renderHoa3", to = "ambi", args = { pos = -45 } },
{ name = "vpan", def = "renderHoa3", to = "ambi", args = { pos = 45 } },
```

Copy the real `args` from the current file. Don't retype them from this sketch; `quant`'s are
long.

## 3. Bus assignment: patch cables

**Superseded 2026-10-04 for rules 1 and 2** (the old "one writer, one bus" rules). They are replaced
by patch cables, specified in the SC repo's `docs/nodes-to-plan.md` sections 3a and 3b. In short:
every `to` target is a cable, and a receiver slot (stage input, mapped control, named bus or
`~sends` bus) hears the sum of every cable into it and nothing else. A writer with one target
writes straight onto that target's bus. A writer with several targets gets its own bus; a target
slot that has no other writer reads it directly (plain fan-out, no extra stage), and a slot with
other writers, or a `~sends` target, is fed by a `linkCopy<W>` stage that adds the writer's bus
onto the slot's bus, spawned just before the receiving stage. A slot with several writers gets its
own pooled bus. So `a -> { pan, eq }` with `b -> pan` gives pan a+b and eq only a, with one copy.
Writers with an identical target set whose slots have no other writers share one bus with no copies (a lone fan-out is the one-member case). Mixed lists (`{ "pan", "ambi" }`) are allowed. `{ bus = }` stays as optional sugar for a named
summing point. Rules 3 to 7 below stand unchanged.

3. **A map target (`stage.control`) must come from a 1-wide writer.** `/n_mapa` maps one channel.
4. **Writing to a slot that doesn't exist is refused.** Use the receiver's input count from the
   send map's `in_widths` (`sc_send_map.lua`): `in<k>` with k greater than that count fails, and so
   does `.in` on a def with no `in_widths` entry, i.e. a source like `sawtooth`. With no send map,
   skip this check, as the current width check does.
5. **Width checks.** A receiver slot wider than its writer is allowed inside the pool slot (the rest reads silence; dim note), refused past it or on a `k->` cable (2026-10-10, see CHANGELOG); narrower is fine.
   - For a named bus, all its writers must have equal widths, matching every receiver slot.
   - Skip the check where either width is unknown.
6. **Ordering.** Every writer, and every writer into a named bus, must come before each stage it
   reaches. Keep today's "list order is execution order, so feedback can't be written down"
   message.
7. **Keep these existing rules unchanged:**
   - `to` together with `args.out` is refused.
   - `to` names a `~sends` bus the writer is WIDER than (`resolve_to`); a narrower writer fills its first channels.
   - The bus pool is exhausted (`warn_no_chain_pool`, then `release()`).
   - The caller's stage `args` table is not mutated (it is shallow-copied).

## 4. Where in chain.lua

- `resolve_stage_links(stages)` (from line 85) is rewritten. It returns, per stage: the `out` bus
  key, the list of `in<k>` → bus key, and the list of control → bus key for maps. It also returns
  the set of buses to allocate.
- Bus allocation (around line 470): one `poolChainBusFor` per link group and per named bus.
- The spawn loop (around line 540): set `out`, `in`/`in<k>` and the `/n_mapa` messages from those
  tables. The map messages are sent after spawn, as today (around line 578).
- The `to_out` / `~sends` loop (around line 420): only for writers whose `to` is a send.
- `{ bus = }` entries are skipped by every loop that spawns nodes or assigns node ids.
- Rewrite the header doc comments (the `sc_lib.chain` docs, around lines 260–360) for the new API.
  Include the autotune shape as the multi-input example.

## 5. Call sites: convert reader-side to writer-side

For each chain, every `inputs = X` (and every implicit "previous stage") becomes an entry in X's
`to`, and every `map = { c = X }` becomes `"<stage>.c"` in X's `to`.
- A stage that is now a target needs a `name`. Add short ones.
- The old default chain, where `inputs` was absent so the stage read the previous one, means
  each stage gets `to = "<next>"`.
- **Check each file by hand.** `exported-score.lua` and `SvgScore.lua` have `from =` keys that
  are dynamics hairpins, not chain stages. Leave them alone.

Files to convert: `proj/sc-dev/{chain-test,noise-test,breverb-test,sc-1,sc-2,sc-3,seq-toxy-test}.lua`,
`proj/svg-score-player/chains.lua`, `proj/svg-score-player/instr/{held,foo,fl,mod,cb}.lua`, the
doc comment in `lua-lib/lib/sc.lua`, and the chain docs in `CLAUDE.md` and `ARCHITECTURE.md`.
Leave `CHANGELOG.md` history and `docs/synth-chaining-plan.md` alone.

Grep for anything still using the old keys:
`grep -rnE "inputs *=|map *= *\{|from *=" --exclude-dir=build --exclude-dir=.git`.

## 6. Tests

- `servers/tests/lua/test_sc_lib.lua`: the chain sections start at about line 968 ("chains: one
  group…") and about line 1175 ("chain map…"), plus the `to` / `~sends` section after them.
  Convert them, and add cases for:
  - fan-out to three stages: one bus, three `in`s;
  - `stage.in2`;
  - `stage.freq`: an `/n_mapa` message, and refused from a 2-wide writer;
  - a named bus with three writers and two readers;
  - each error in sections 2–3, including the `inputs`/`map`/`from` removal errors and an
    undeclared name ("hamr"), which must list the stages, buses and `~sends`;
  - `to` a `~sends` bus, still resolved as before;
  - a source with no `to`: no `out` set.
- A stub test from the earlier session is at
  `/private/tmp/claude-900963072/-Users-rgottfri-Documents-SuperCollider/3795aa6e-7a9b-4990-aba1-e362476a786c/scratchpad/chain_test.lua`.
  It may be gone; `test_sc_lib.lua` is the permanent home, so add the cases there.
- Run `luajit servers/tests/lua/test_sc_lib.lua`, `test_sequence.lua` and `test_cue_args.lua`.
  - **`test_cue_args` already fails at HEAD** with 2 errors, "no SynthDef 'gainsHoa3'" in
    `sc-2.lua`/`sc-3.lua`. That is not a regression.
  - Any other failure is. **Check against HEAD with a `git worktree`, never `git stash`**: the
    tree holds uncommitted user work.
- Parse-check every edited file with `luajit -bl <file> > /dev/null`.

## 7. Delegation

- Sections 2–4 (chain.lua) are the design-sensitive part. Do them in the main thread, or give them
  to an `implementer` with this file as the brief.
- Section 5 (call-site conversion) is mechanical; give it to an `implementer` worker once chain.lua
  is done.
- Audit the diffs: check that every converted chain wires the same graph as before.

## 8. Later, separate step: `~nodes` in the SC repo

`~/Documents/SuperCollider/lib/FrameworkNodes.scd` has `from: \src` (one source node, bus allocated
between them) and `reads: [ \ambi ]` (`~sends` buses), on the READER (around lines 398–414, 596, 611,
634). Mirror this plan there: the writer names the receiving node with `to:`, the way it already
names a `~sends` bus. That touches the CVGL boot script, `tests/sc/`, the help text and both
CLAUDE.md files. Write its own plan first. `~hardware`'s `( from: \main, startCh: )` is an output
mapping and is out of scope.

## 9. Not in scope

- **Picking channels**, `to = { "panL:0", "panR:1" }`. Agreed syntax: `name:N` picks one channel per
  entry, and a bare name is the whole width. It's not built until a chain needs it.
- **Defs with several outputs**: `to = { out = "x", out2 = "y" }` would be the extension. Not now.

## 10. Starting state (2026-10-04)

Nothing below is committed. Ask the user whether to commit it first, as a "before" point.

- **CVGL:** the `from` → `inputs` rename plus implicit chain buses (`chain.lua`, call sites, docs,
  tests passing), and the autotune chord work (`chains.lua`, `lib/table.lua` `concat`,
  `start_sc_server.scd`).
- **SC repo:** `synths/sawtooth.scd`, a Nyquist fold plus **silent at 0 Hz**. `Saw.ar(0)` misbehaves:
  `OscUGens.cpp:2396` casts an infinite harmonic count to int32. A `bufTap` past a 2-note chord reads
  0, which made `weightedCrossSynth` noise. Also `synths/pitchQuantize*.{scd,lua}` and
  `synths/bufTap.scd`.
- **The app reads `build/lua-lib/`, a copy made at build time.** Rebuild CVGL before listening.
- **Known nit:** the `quant` stage's `shift = -2` comment says "scale steps". That is `degree`;
  `shift` is in semitones. Flag it to the user rather than changing it.

## 11. Design notes, as kept in `chain.lua`

A copy of the why-prose in `lua-lib/lib/sc/chain.lua`'s `TUTORIAL: sc_lib.chain` section, kept here
as raw material for the docs cleanup. The source keeps its copy; this one may be reworked freely.

**The group is the unit.** A chain is several synths in one freshly created group, each stage writing
the next one's input through a private bus, rather than N tracked voices. Freeing the group frees
every stage. A stage whose phrase ends with `doneAction: 14` (Done.freeGroup) frees it, so a chain's
lifetime is decided by the audio graph rather than by Lua polling. The link buses are pooled against
the GROUP, so they come back through the same `/n_end` path a voice's buffers do, with nothing
group-aware anywhere.

**Order and buses.** Stages are spawned to the tail of the group in list order, so a stage runs after
everything it reads and sees it in the same block. The buses come from the pool packed at boot
(`~chainBusPool`, sent as `/sc/chainBusPool`). Each bus is claimed at exactly its width: the widest
use of its key, writer or reader, from the send map.

**Every `to` is a patch cable, and the writer declares it.** A receiver hears the sum of every cable
into it and nothing else. A named bus is an optional summing point with a name. One writer feeding
several readers costs one bus and no extra stage, because `In.ar` does not consume a bus. A
`linkCopy<W>` stage appears only where one bus cannot serve: a fan-out writer whose target also has
another writer, or a `~sends` target. There is no "previous stage" default.

**The wiring convention is two control names**, which is why nothing in `chain` needs to know
anything about a particular def: the writer's `out` (from `~synthOutputWrapper`) and the reader's `in`
(`in2`, ... for several inputs; from `~synthInputWrapper`). A stage that names its own controls opts
out and wires them by hand.

**Levels belong to the cue.** `chain` never touches a level, and a stage's output goes only where its
`to` says, so a source into an effect is a series insert. Parallel dry/wet is a second `to` from the
source (a pan stage) beside the effect.

**Map targets.** `to = "saw1.freq"` connects the writer's bus to a plain control by `/n_mapa`
(audio rate, channel 0), for a control a def was not written to read through `in`. A wider writer
picks one channel with `"k->"`. A later `/n_set` of that control unmaps it: a cue can always take a
param back with a plain set, and that same set silently disconnects a phrase meant to keep driving it.
