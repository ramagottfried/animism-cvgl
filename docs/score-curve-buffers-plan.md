# score-curve-buffers-plan.md — drawn curves reach the server as vectors, loaded once

**Status (2026-10-30):** discussion, not cleared to implement. Replaces the approach sketched in
`score-to-sound.md` §4.2 ("a bezier form for `sc_lib.phrase`"): instead of `sc_lib.phrase` carrying a
sliced bezier through the pool, a score's curves are loaded onto the server **whole, from disk**,
and each note **reads a window** of the curve it needs. 2026-10-30 settled the file format and the
loader: **one float32 WAV per curve, loaded and kept current by a `SampleManager`, with names reaching
Lua over the existing `/sampleMap`.** No C++ change. Decisions are §7; the window is provisional (§7.4)
and how the exporter recognises one curve line across system breaks is open (§7.1 amendment, §4).

Cross-repo: the exporter is `~/Documents/dev/svg-parse-to-data`; `SampleManager`, the `phrase` body
and the `PhraseLookup`/`BezierCore` UGen code are `~/Documents/SuperCollider`; the reader is this
repo's `lib/sc` and `lib/SvgScore.lua`.

First consumer: `~/Documents/tzara-spaces-falling/seq-cue.lua`, which plays whole envelopes from
`env-library.lua` (no window). Score notes reading a window come second.

---

## 1. Why — what the pool route ran into

Today a drawn curve reaching a note is **sampled** (`SvgScore:sliceCurve`, `curveSamples` = 16) into
an x/y `sc_lib.phrase`, because `Phrase:expand` has no bezier form. The obvious fix — emit
`<prefix>_bezierBuf` through the pool — fails on facts read from source, not guessed:

- **A pool slot cannot hold a bezier table at all.** `BezierCore.hpp` refuses a buffer whose frame
  count is not a multiple of 9; a pool slot is 128 frames (128 % 9 = 2). `PhraseLookup` then falls
  back to all-zero outputs, warned once in the sclang post window — nowhere a cue author looks.
- **The bezier format has no end mark.** It reads `buf->samples / 9` segments, so a recycled slot
  would play the previous occupant's segments too.
- **An oversized table truncates silently.** `write_pool_arg` sends one `/b_setn`; scsynth clips
  it at the buffer end with no report (`SC_MiscCmds.cpp`, `meth_b_setn`). This hole exists for x/y
  tables over 127 points today.
- **Any slot size is arbitrary.** Measured on the exports in hand: `env` curves 2–11 segments,
  `xy` trajectories 16 and 128. A pool needs a ceiling and drawn curves have none.
- **Lua cannot fill a buffer it allocates.** `/b_alloc` is asynchronous: the bundle runs in order,
  but the alloc only *starts* there, and the new buffer is swapped in when its NRT stage returns. The
  `/b_setn` behind it is synchronous and lands on the old buffer, so the new one reads zeros
  (`sc/core.lua:216` already flags this). MapOSC cannot send blobs, so no completion message.
- **Slicing has a risk of its own.** Splitting a segment whose handle leans past its anchor (an x
  fold, svg-parse-to-data Row 2') could move part of it out from under the clamp.

## 2. The shape

**A score curve is compose-time data, so it never needs per-note transport.** Loaded from a file it
sidesteps every item in §1: no size limit, exact-size buffers so the %9 check passes unchanged and no
end mark is needed, one buffer per curve rather than one per spawn.

**One mono float32 WAV per curve**, its samples the 9-float table as is (vector data in a float
container, not resampled; float32 is bit-exact for what the server holds anyway). Frame count = 9 ×
segments, which is exactly what `BezierCore` reads. One file per curve, because the UGen reads a whole
buffer as the curve.

**A `SampleManager` already does the loading and the naming.** It reads every audio file in a folder
into an exact-size buffer (`Buffer.read`), names it after the file, and `shareSamples` sends
name → bufnum as `/sampleMap` now and on every `/getBuffers`, into `SuperColliderManager`'s
`bufferNameMap`, read by `sc:getSampleBufferIdByName`. A curves folder is one more instance of it in
the boot script. What it lacks is §3.

**Names resolve at spawn, not at `init`.** `getSampleBufferIdByName` is a C++ map lookup, so
resolving per spawn is free, and it means a curve whose buffer arrives after the cue reloaded (§3) is
picked up by the next spawn. An unknown name refuses that spawn loudly (it returns 0, the null
buffer; never sent as a curve).

**The split is by origin, not by size:**

| | where it lives | why |
|---|---|---|
| curves on an exported score | `SampleManager`-loaded buffer, one per curve | fixed at export, any size |
| curves built at runtime (`Sequence:toXY`, a hand-written `sc_lib.phrase`, `r.expr`) | the pool, as today | made per note, small, x/y |

**Notes read a window; nothing is sliced.** A note spanning stave phase 0.42–0.61 plays exactly that
stretch of the whole-curve buffer, in the same normalized-duration space as `segEdges[]`, so
`Lookup:slice`, the fold risk and per-note buffer traffic all go away. An overhang reads past 0 or 1
and `PhraseLookup`'s loop-0 clamp holds the edge value, as `sliceCurve` does today. A whole envelope
(the first consumer) is the window 0–1, i.e. no window.

## 3. Live editing

**The watchers that exist (inventoried 2026-10-30):**

| watcher | watches | does |
|---|---|---|
| svg-parse-to-data `watch.js` (chokidar, `awaitWriteFinish` 300 ms) | `.svg` add/change, recursive | re-exports; `animism-dev --svg` runs it with `--notation=lua`: `<base>.json`, `<base>.lua`, `<base>-sequence.lua`, in that order (`export_all.js`) |
| `CueRunner` (efsw, recursive on `cue_directory`) | `.lua` **modified** only | whole cue reload; `.wav` and new files trigger nothing |
| `~bodyWatcher` (SkipJack 0.1 s, content hash, `lib/BodyWatcher.scd`) | `synths/<body>.scd` named by `~synthDefs` only | rebuilds the def, rewrites `synth_controls.lua` |

Nothing watches a folder of audio files, and `SampleManager` has no reload: re-adding a known name is
a collision (prefixed or skipped), not a replace.

**The loop:** edit the SVG → `watch.js` exports, **WAVs first** (temp file + rename each), then the
`.lua` → efsw reloads the cue (as any export does today) and, independently, **a curves-folder
watcher in sclang** sees the WAV change:

- **changed file** → `buf.allocRead(path)` into the **same** `Buffer`: the bufnum, and so every name
  lookup and every running reference, stays valid. `/b_allocRead` creates and fills in one async
  command, so there is no moment of zeros.
- **new file** → `add` it and re-send the map (`sendOSCMap`); the next spawn resolves it.
- **removed file** → leave the buffer; a curve no longer exported is simply never named. Not freed.

The watcher is `~bodyWatcher`'s mechanism generalized, not a new one: SkipJack polling at 0.1 s and
a **content hash** (mtime's 1 s resolution is why BodyWatcher hashes, `BodyWatcher.scd:39-46`), over
a folder's audio files instead of the `~synthDefs` body list.

**The buffers are not the slow part.** An 11-segment curve is 396 bytes plus a 44-byte header, and a
`/b_allocRead` of that is a small NRT read (not measured). The loop's latency is `watch.js`'s 300 ms
`awaitWriteFinish` plus the export, which exist today.

**Running voices.** A size change rebuilds `segEdges[]` on its own. A **same-size** edit with new
segment durations does not, so a running loop=1 voice would keep stale edges with new control points.
Fix in the UGen (§4.4): `/b_allocRead`'s Stage3 bumps `mWorld->mSndBufUpdates[bufnum].writes`
(`SC_SequencedCommand.cpp`, checked in the pinned 3.14.1 tree), so `BezierStep` rebuilds on a change
of that counter. `BezierCore.hpp` dismisses the counter only because `/b_setn` does not bump it, and
this path never uses `/b_setn`. Then no `t_reload` and no node tracking: an edit reaches running
voices within a block of the read landing.

## 4. Pieces, in build order

**Status (2026-10-30):** 1–6 landed (3 parse-checked and booted by hand in tzara, curves printed;
the app's receipt not yet checked by a name lookup; 5 tested in `test_sc_lib.lua` against a stubbed
name map, not yet against a booted server; 6 measured in `tests/sc/test_phrase_chain.scd` §8 on an
x/y curve, not yet heard). 7 next.

As built, piece 5: "refused loudly" is, for a plain spawn, a red line plus a refused spawn
(`resolve_args` reports `buffers_ok = false`, so the node ID and any claimed slots go back), not a
thrown error — a throw from inside `resolve_args` would skip that release. In a chain an unloaded
curve is a dangling connection under the chain's existing rule: warned yellow once, that curve
dropped (the stage holds at its offset), the rest built. `Phrase:expand` called directly still
throws. `describe` lists a curve by name and bufnum, and counts an unloaded one.

As built, piece 6: the controls are `winOffset`/`winScale` as §7.4 names them. (First built as
`val_winOffset`/`val_winScale`; 2026-10-31 dropped the `val_` prefix from every curve control of the
`phrase` body instead, §7.6.) `window` is accepted on a bezier phrase only; on an x/y phrase it
throws. `reverse` on a bezier swaps the window's ends (§7.5). Values past 0..1 are passed as given.

As built, piece 7 (2026-10-31, uncommitted, tested on synthetic input only — no score has a curve
crossing a system yet): 7a in svg-parse-to-data `lua_export.js` `curveLines` + `lookup_export.js`
`joinCurveLine`; a stave holding two same-named curves is never chained (ambiguous pairing). 7b
`SvgScore:curveWindow`, `sliceCurve` deleted. A joined line's segment count is the sum of its
staves', against the `phrase` body's hardcoded `maxSegments`: raised 256 -> 4096 (2026-10-31). The cap sizes a
per-node RT table (segment edges + step ring, ~32 KB per node at 4096), not the WAV; past it the UGen
clamps with a post-window print. Making the UGen size its table from the buffer (no cap) is deferred
until a curve needs it.

**Was open before piece 7 (2026-10-31), now settled:** a note does not overhang its stave — it continues on the next
system. Decided: **one buffer per curve line, not per stave** (§7.1 amended), so a note's window is
one window of one buffer whatever the system breaks. Still open: how the exporter knows that two
staves carry the same line (same curve name on the same instrument on consecutive systems, or
something drawn explicitly), and the buffer name that follows from it.

1. **Exporter (svg-parse-to-data):** in `exportAll`, before the `.lua`, write
   `<base>-curves/<buffer name>.wav` per curve (name: §7.1 — not the curve `id`, which is not unique) with the existing `writeMonoFloatWav`
   (`export_sc_buffers.js:27`), via temp + rename. The `lookup` keeps its `bezier` table (Lua-side
   readout, `trace`, §5's checks; same run, cannot drift) and gains the curve's buffer **name**
   (§7.1). Document in `REFERENCE.md`.
2. **Curves-folder watcher (SC repo):** `SampleManager` gains in-place reload by name
   (`allocRead` into the existing buffer) and a folder watch built on BodyWatcher's SkipJack + hash,
   handling changed and new files as §3. Where the code lives is §7.2.
3. **Boot script (project):** `~curves = SampleManager(~curvePath, server)` + `shareSamples` + start
   its watch, beside `~samps`. tzara first; the example script documents it.
4. **UGen (SC repo, `BezierCore.hpp`):** rebuild on a change of `mSndBufUpdates[bufnum].writes`, in
   addition to the existing conditions; keep `t_reload` (the `/b_setn` path still needs it). Rebuild
   against the pinned 3.14.1 tree.
5. **`Phrase:expand` (`lib/sc/phrase.lua`):** `sc_lib.phrase{ bezier = <name> }` (key renamed from
   `curve`, §7.6) resolves the name via
   `sc:getSampleBufferIdByName` at spawn and emits `<prefix>_bezierBuf`. `CURVE_CONTROLS` already lists
   `val_bezierBuf`. An unknown name is refused loudly, never sampled as a fallback.
6. **Reader window (SC repo, `phrase` body):** §7.4. Not needed for the first consumer.
7. **Lua (`SvgScore`):** hands an instrument a curve name + window instead of a sampled Phrase.
   Two halves (proposed 2026-10-31):
   - **7a, exporter — curve lines.** After the stave members are built, group stave curves into
     lines by §7.1's rule (same instrument, same curve name, consecutive systems, one stave's end
     beat equal to the next one's start). Every member of a line carries the line's buffer name,
     `<page>~<first stave id>~<name>`; a one-stave line is named exactly as today. The line's WAV
     concatenates its staves' segments, scaling each stave's segment durations (field 0 of the 9)
     by `stave beats / sum of that stave's durations`, so `BS_RebuildTable`'s normalised
     `segEdges` lands each stave on its share of the line. x is only read within its own segment
     (`BezierSolveY`) and y is already in range units (`makeNormalizer`), so neither is touched.
     `writeCurveWavs` writes one file per line.
   - **7b, `SvgScore`.** At load, a curve's line is every entry of that `(inst, name)` sharing its
     `lookup.buffer`: `t0` the first stave's, `duration` the sum. `curveWindow(inst, name, t0, t1)`
     picks the line the note overlaps and returns `sc_lib.phrase{ bezier = <buffer>, window =
     { p0, p1 } }` with `p = (beat - line.t0) / line.duration`, plus a trace; nil when the note
     misses every line. A note running past a line that stops mid-system gets a `p` past 1, passed
     as is: the loop-0 clamp holds the end value, as `sliceCurve` does. It replaces `sliceCurve`
     in the player and `sliceCurve` is deleted; `curve()` (the Lua-side readout) is unchanged. A
     curve entry with no `buffer` is a stale export and throws, naming the re-export.
8. **Docs:** `score-to-sound.md` §2.3/§4.2, `CHANGELOG.md` (both repos), `ARCHITECTURE.md` §9, the
   boot-script example, svg-parse-to-data `REFERENCE.md`/`WORKFLOW.md`.

Independent and worth doing either way: **`Phrase:expand` refuses a table longer than a pool slot**,
naming the param and both sizes, instead of letting `/b_setn` truncate it silently.

## 5. Verification

- **No-server (node + Lua):** each exported WAV read back equals its `bezier` table exactly; reading
  a window `[p0, p1]` at phase `u` equals the whole curve's `Lookup:at(p0 + u·(p1−p0))`.
- **Server (`tests/sc/`):** known-answer section first (a straight-line bezier), then a WAV-loaded
  curve read through `phrase`, recorded with `RecordBuf`, compared against Lua `Lookup` values at
  1e-4. Then the live cases: overwrite a same-size WAV under a running loop=1 node and let the
  watcher re-read it (new shape, no `t_reload`); add a new WAV (map re-sent, bufnum new). Assert
  `s.serverRunning` beside each reading.
- **By ear:** `seq-cue.lua`'s env against the current x/y version, while editing the SVG.

## 6. Assumed, not yet checked

- ~~The `writes`-counter rebuild (§3) is read from source~~ — measured 2026-10-30,
  the SuperCollider repo's `test/test_bezier_reload.scd`: a same-size re-read reaches a running node with no `t_reload`,
  and the same case fails with the check removed. The node survived both re-reads (same and new
  size), which is weak evidence for the next point, not a test of it.
- `Buffer:allocRead` on a live buffer frees the old memory only after the swap, so a playing node
  never reads freed memory. Standard scsynth behaviour; not tested here.
- `#bezier == 9 * numSegments` in every export (seen on the 3 tzara envs and the fixture page).
- **The name map after a server reboot with the app already running.** `shareSamples` sends
  `/sampleMap` in `beforeNodes`, *before* `/sc/reset` (FrameworkBoot.scd:189), and `reset()` →
  `clearAllNodes` clears `bufferNameMap`. It should heal: reset also clears `envBufIdMap`, which makes
  `requestBufferMapIfUnmapped` re-send `/getBuffers` every 2 s, and that answer re-sends every shared
  map. This affects samples today too; observe it once before relying on it.
- **Curves join the index list, not just the name map** (found 2026-10-30 at piece 3). The
  `/sampleMap` handler (`SuperColliderManager.cpp:957`) also appends every bufnum to
  `bufferIndexMap`, so `getSampleBufferIdByIndex` / `sc_lib.sampleIds()` would hand a curve to code
  picking "any sample" and play its coordinates as audio. Harmless while no project both loads
  `~curves` and picks by index (tzara does not; sc-2/sc-3 load no curves). **Agreed shape, deferred
  until a project needs both:** the type is a name prefix declared per manager,
  `shareSamples(~curves, "/sampleMap", prefix: "curve")` sending `curve:<name>` (not `/`, which
  `SampleManager` uses for clashes; not the folder name, which differs per score). C++ stays a plain
  name store and gains only an FFI call listing names; `lib.sc` sorts by prefix — `sampleIds()`
  unprefixed only, `phrase{ curve = }` adds `curve:` itself, so files and the exporter's `buffer`
  field stay unprefixed. Direct `getSampleBufferIdByIndex` callers move to the `lib.sc` helper.
  Rejected for it: a separate `/curveMap` address (a handler per buffer type).

## 7. Decisions (settled 2026-10-30 unless marked open)

1. **Buffer name = `<page>~<stave id>~<curve name>`**, e.g. `env-library~env-frame-2~env`, written by
   the exporter as the WAV's file name and into the `lookup` as `buffer = "<name>"`, so Lua never
   builds it. Why each part: the curve `id` is not unique (all three tzara envs are `id = "env~"`); the
   same curve name recurs across a module's instances (`modules.env[1..3]`); the **stave id** already
   carries the number that separates them (`env-frame`, `env-frame-2`, `env-frame-3` — Illustrator's
   dedup suffix, `svg_names.js:106`), and SVG ids are unique per document; the page prefix separates
   two scores, and two pages of one score, with the same stave id. `<page>` is the SVG's base name, so
   for a one-page score it is the score name. (Amended 2026-10-30 during piece 1, approved: the rule
   was `<score>~…`, but a multi-page score is several SVGs and its pages reuse stave ids —
   `system-test_dynamics-01`/`-02` share seven.) Caveat: Illustrator assigns that suffix, so duplicating or
   renaming frames can move a number to a different frame; the name then follows the frame, and a
   running voice on that name hears the other frame's curve after the re-read.
   **Amended 2026-10-31, open in part:** a curve line that continues across a system break is **one**
   buffer, not one per stave — a note continues onto the next system rather than overhanging its
   stave, and one window of one buffer is what lets it read straight across the break. A curve's
   continuity is musical; the system break is layout. The per-stave name above therefore names a
   line's first stave, or changes shape; which is still open (§4).
   **The line rule (settled 2026-10-31), the tie's condition stated in beats:** curves with the same
   name, on the same instrument's stave, on consecutive systems, where one ends at the exact beat the
   next starts, are one line. A curve that stops mid-system and a later curve of the same name are
   two lines. A line crossing a page boundary (two SVGs) is out of scope for now.
   **A separate `SampleManager` instance for curves** (`~curves`, beside `~samps`, as `~irManager` is
   beside it) — but a separate instance is not a separate name space in the app: every shared
   manager writes into the one `bufferNameMap`. The prefix is what keeps them apart, and
   **`shareSamples` refuses a name another shared manager already sent**, so a clash is loud (it is
   silent today, samples included). No C++.
2. **The watcher is `SampleManager.watch` / `.unwatch`, off by default**, started explicitly per
   instance in the boot script. When on, it handles changed files (re-read in place) **and new
   files** (add + re-send the map); a removed file is left loaded. The curves folder is written only
   by the exporter, so adding new files is what that instance is for; a samples instance opts in or
   not separately. Its poll/hash loop is written so it can later be shared with BodyWatcher, which is
   not refactored now (it works and has tests).
3. **`SampleManager(path, server, checkRates: false)`** for the curves instance; default `true`.
4. **The window lives on the `phrase` body** (`winOffset`/`winScale` ahead of `PhraseLookup`;
   defaults 0/1 change nothing). Provisional: to be tried by ear once built.
5. **`sc_lib.phrase{ bezier = <name>, window = { p0, p1 } }`**, resolved by `Phrase:expand` at
   spawn. **Nobody computes `p0`/`p1` by hand**: `SvgScore:curveWindow(inst, name, t0, t1)` returns
   that phrase for a note span, a drop-in for `SvgScore:sliceCurve` (same arguments, same nil when the
   note misses the curve). The arithmetic is the one `sliceCurve` already does, over the curve
   LINE's extent rather than one stave's (§7.1 amendment): `p = (beat - t0) / duration` at the
   note's two ends (`SvgScore.lua:464`). A whole envelope (`seq-cue.lua`) passes no window.
   (Settled 2026-10-31: a note continues on the next system rather than overhanging its stave, and
   a line buffer spans both. The one remaining way past 0..1 is a note outlasting a line that stops
   mid-system; that is passed as is, §4 item 7b.)
   **`Phrase:reverse` on a bezier flips its window** (`{ p0, p1 }` → `{ p1, p0 }`, so offset p1, scale
   p0 − p1), per param; the buffer is not touched. Playing a whole phrase backwards is a different
   thing, a `phraseDriver` question (`phraseStart > phraseEnd`), not settled here.
6. **The reader stays in the `phrase` body, and its controls are unprefixed** (2026-10-31). The key
   is `bezier =`, not `curve =`. The `phrase` def's curve controls are `offset`, `scale`, `xBuf`,
   `yBuf`, `cBuf`, `bezierBuf`, `interp`, `stepQueue`, `winOffset`, `winScale` (and the two lags):
   the `val_` prefix came from `Phrase:expand` deriving a prefix from the args key, left over from
   when one synth carried several curves (`ampEnv` → `amp_…`). `phrase` is now the only def with
   curve controls and holds one curve, so the prefix distinguished nothing. A cue still writes
   `args = { val = sc_lib.phrase{...} }`; two phrases in one args table throw.

## 8. What exists already (checked 2026-10-23 and 2026-10-30)

- **`synths/phrase.scd`** has `val_bezierBuf`, which takes over from x/y when valid, and `t_reload`.
  `maxSegments` is hardcoded in the body (256 when checked; 4096 since 2026-10-31, §7 as built).
- **`synths/phraseDriver.scd`** keeps its ramp separate from its window and ends at r = 1.
- **`writeMonoFloatWav`** (`export_sc_buffers.js:27`): 44-byte header, IEEE float, mono. Its current
  caller writes *resampled* curves; the writer is reusable, that data is not.
- **`SampleManager` + `shareSamples` + `/sampleMap` + `getSampleBufferIdByName`**: §2.
- **`~bodyWatcher`**: SkipJack + content hash, §3.

## 9. Out of scope

- **Glisses stay sampled.** The diatonic ladder (`score-to-sound.md` §2.3a) is nonlinear in the
  values, so a loaded bezier would not make the pitch exact; that needs a second lookup stage.
- **`xy` trajectories** (`score-to-sound.md` §4.3). Loadable the same way, but `phrase` runs
  `PhraseLookup`, the `env` reading; a 2D reader is its own item.

## 10. Decided against

- **Bezier tables through the pool** (the original §4.2): §1. Still the right home for runtime
  curves, which are x/y.
- **Fixing the pool for beziers** — an end mark in the UGen, 144-frame slots, or slots sized for the
  largest curve seen. Proposed again 2026-10-30 and rejected: any ceiling is arbitrary.
- **MapOSC blob support** for `/b_alloc` + completion `/b_setn`: C++ transport work for data that
  already exists as a file.
- **Lua two-step** (`/b_alloc` in `init`, `/b_setn` on a later tick): correct only if the alloc wins.
- **Lua loading the WAVs** (`/b_allocRead` from cue `init`, a path → bufnum cache in
  `SuperColliderManager`, app-owned bufnums): proposed 2026-10-30, then dropped once `SampleManager`
  and `/sampleMap` turned out to do the loading and naming already. It needed new C++ (an owner that
  is not a node, a cache cleared on reset) for nothing the existing route lacks.
- **A `.scd` or JSON sidecar**: `.scd` executes whatever it holds; both need a parser on the SC side.
  WAV is pure data that `SampleManager` already reads.
- **A fresh bufnum per edit**: needs a later `/b_free` of the old buffer, and nothing tracks its last
  reader. Same `Buffer`, `allocRead`, plus the `writes` check (§3).
- **Resolving curve names at `init`**: a curve new since the last reload arrives after `init`
  (§3); resolving per spawn costs a map lookup and has no such gap.
- **`allocBuffer` per spawn for long curves** — the `/b_alloc`-then-`/b_setn` race again.
- **Sampling down to x/y when a curve does not fit**: silently changes exact playback to sampled.
- **A size threshold choosing pool or disk**: two paths for one kind of data. Split by origin (§2).
- **Slicing (`Lookup:slice`, de Casteljau)** for score curves: the window does the same exactly.
- **Resampled WAV (`export_sc_buffers.js`'s current data)**: rasterizes the curve. (The vector WAV
  above is the same container with exact data.)
- **A PhraseLib driver-gate fix**: found unnecessary; `phraseDriver` already ends on its window.
- **A separate `bezier` body / `sc_lib.bezier{}`** (2026-10-31): score curves out of `phrase` into a
  def of their own on `BezierEnv`. Not a CPU question — in Bezier mode `PhraseLookup` runs the same
  `BezierStep` + `BezierSolveY` as `BezierEnv`, plus a few float copies — and a second stage kind
  bought only clearer constructors. Kept in `phrase` under the key `bezier =` (§7.6).
- **Clamping a window to 0..1 in Lua**: would stretch a partial overlap across the whole note. Moot
  once a line is one buffer (§7.1 amendment).
- **Splitting a note at a system break into two phrase stages, or one phrase reading two buffers**
  (2026-10-31): a seam, or a second curve slot and crossover on the body. One buffer per line instead.
