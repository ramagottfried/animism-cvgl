# Panning: PanLib, speaker arrays, and ambisonics

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

Working document for the spatialization layer — `~/Documents/SuperCollider/lib/PanLib.scd`
(outside this repo), the `~speakers` venue config in `proj/sc-dev/start_sc_server.scd`, and the
SynthDefs that call them. **Items 0–5 have landed**, including the ATK/ambisonics wrapper and the
typed output contract it needed. Item 6 is what remains.

## Context: what varies, and where it is decided

Every decision below follows from one rule, arrived at the hard way (see *Superseded* at the end,
twice):

- **The panning METHOD is per instrument.** A SynthDef names it, in its own file, the same way it
  names its UGens. Which panner suits a voice is a musical decision — one piece can be VBAP'd
  across the house ring while another plays a stereo pair. There is no dispatcher and no
  project-wide wrapper.
- **The SPEAKER ARRAY is also per instrument**, chosen from named arrays the venue defines. Arrays
  differ in channel count, layout and channel order — subs are not the mains — so there is no
  single "the" output width.
- **The boot script owns the VENUE, not the artistic choice.** `~speakers` describes the room;
  which array and which method a piece uses lives with the piece.

Position units: `linear` and `ring` take **channel-index** units (0 = channel 0), so they are
interchangeable in a def without rewriting its pan values. `vbap` takes **degrees**.

Naming: `xGains` returns the per-channel gain array, bare `x` applies it and returns the signal.
Every method has both. Prefer the signal form — for `linear` they are identical arithmetic, and
for the UGen-backed panners the gains form costs an extra `DC` UGen plus n multiplies. `xGains`
exists for consumers that need the numbers: `GranuBuf` applies `amps:` per grain *inside* the
granulator, where a panner on the output cannot reach.

## Order of work

| | item | status |
|---|---|---|
| 0 | **PanLib as independent named methods**, no dispatcher | **DONE** |
| 1 | **Every SynthDef pans**, each naming its own method | **DONE** — `granubuf`, `bufPlayer`, `noiseSynth`, `sineSlider` |
| 2 | **`ring`/`ringGains` over `PanAz`** (equidistant, equal-power) | **DONE** |
| 3 | **`vbap`/`vbapGains`** + the speaker-buffer fix | **DONE** — see below, this one had a real bug |
| 4 | **Per-instrument speaker arrays** (`~speakers`, replacing a single `~nOuts`) | **DONE** |
| 5 | **ATK / ambisonics wrapper** + the typed output contract | **DONE** — see below |
| 6 | Retire `~nOuts` as a pan input entirely | Not started. Closer: destinations now carry their own bus, so `~nOuts` survives only as `~speakers[\main]`'s width and for bus math. |

### What landed (items 0–4)

`PanLib.scd` — an Event of functions, same shape as `~seqLib`:

| | |
|---|---|
| `linear(sig, pan, cfg)` / `linearGains(pan, cfg)` | a **line** of channels, no wraparound, amplitude-preserving. Needs only `channels`. Pure sclang. |
| `ring(sig, pan, cfg, width=2)` / `ringGains(…)` | a **ring** of **equidistant** speakers, equal-power. Wraps `PanAz` (SC core). `width` below 2 leaves **dead zones** — measured. |
| `vbap(sig, azi, cfg, ele=0, spread=0)` / `vbapGains(…)` | explicit, possibly **uneven** speaker angles in degrees. The real Pulkki VBAP UGen from sc3-plugins. |
| `widen(sigs, poss, panFn)` | a source made of several sub-signals, placed and summed (`sineSlider`'s two detuned oscillators). |
| `makeVbapBuffer(server, directions, dim)` | builds VBAP's speaker-set buffer — see the hazard below. `dim` is derived by `dimOf`, not declared. |
| `buildSpeakerBuffers(server, speakers)` | fills in `buffer` for every `~speakers` config declaring positions. Called by `~bootServer` before `~reloadSynths`. |
| `chansOf(cfg)` | config validation with errors that name the fix. |
| `hoa.encode` / `encodeGains` / `decode` / `decodeMatrix` / `buildDecoders` / `nHarm` | ambisonics over atk-sc3 — item 5, below. |

`~speakers` (boot script SETTINGS) is an Event of named arrays:

```supercollider
~speakers = (
    main:  ( channels: ~nOuts, azim: [0, 45, 90, 135, 180, 225, 270, 315] ),
    house: ( channels: 4, azim: [-135, -45, 45, 135] ),
    subs:  ( channels: 2, ad: [-90, 3.5, 90, 3.5] )
);
```

**Read these as `~speakers[\name]`, never `~speakers.name`** — on an Event, `.name` runs a real
method if one exists and only falls back to the key otherwise. `~speakers.pair` returns
`[~speakers, nil]` because `Object:pair` exists, surfacing later as `Primitive '_BasicAt' failed`.

Everything resolves at SynthDef **build** time, so channel counts and speaker bufnums are fixed
when a def compiles: changing either needs `~reloadSynths.()`, not an `/n_set`.

### The VBAP hazard, and why `makeVbapBuffer` exists

**Never use `VBAPSpeakerArray`'s own `loadToBuffer`.** For 2D it writes 10 floats per speaker set
(`list_length = amount * 10 + 2`) while `VBAP.cpp` both reads and strides **6**
(`counter = (numvals - 2) / ((dim*dim) + dim)`). The plugin therefore believes there are more sets
than exist and parses later "sets" out of the middle of earlier ones; those garbage floats become
speaker *indices*, and an index past the output count writes outside the output array. The 3D path
is self-consistent at 21 and is passed through untouched.

It is **undefined behaviour, not a clean failure**. scsynth draws unit output buffers and
`RTAlloc` data from the same real-time pool, so the overrun corrupts allocator metadata and
nothing notices until something is freed — a crash log from the field lands in `AllocPool::Free`
← `VBAP_Dtor` ← `Group_DeleteAll` ← `meth_g_freeAll`, i.e. on Cmd-., long after and far from the
write. It plays fine, then dies on cleanup, and whether it dies at all depends on heap layout. An
as-shipped buffer that appears to work is **not** evidence it is safe.

Present identically in sc3-plugins `main`, the 3.14.0 release, 3.13.0 and the 2018 tree — not a
regression, and no plugin version avoids it. Full write-up sits next to the method in `PanLib.scd`.

### Tests

| file | what it covers |
|---|---|
| The SuperCollider repo's `test/test_pan_methods.scd` | 33 assertions. `PanAz` is a **pure per-channel gain** (which is what makes the `*Gains` variants exact rather than a model), orientation 0 vs PanAz's 0.5, the `width < 2` dead zone, and `linear`/`widen` checked against the real file. |
| The SuperCollider repo's `test/test_vbap.scd` | 19 assertions, end to end: `~speakers` → `buildSpeakerBuffers` → `vbap`/`vbapGains` → `widen`. **Its own file** so a VBAP crash costs one suite; `run.sh` gives each file its own process. |
| `tests/sc/probe_audio_chain.scd` | Not a `test_`. Boots the **real** project on 9999 and meters actual output buses for every def. Needs port 9999 free. |
| The SuperCollider repo's `test/probe_vbap.scd` | Not a `test_`. By-ear/scope check; deliberately exercises the **unsafe** buffer path. |

---

## Item 5: ambisonics, and the typed output contract — WHAT LANDED

### The library chosen, and what it actually needed

**`atk-sc3`** (the quark), not `HOAUGens` — the latter's decoders are fixed Lebedev grids and
cannot render an arbitrary speaker ring.

Two things the earlier brief got wrong, both measured:

- **ATK's kernel/matrix warnings are irrelevant to this.** They back the FOA file-based decoders
  and `*newFromFile`; every HOA matrix used here is computed in the language. `Atk.downloadKernels`
  is *not* a prerequisite, and the SuperCollider repo's `test/test_hoa.scd` passes with both warnings on screen.
- **The quark class path is a prerequisite**, and `tests/sc/run.sh` did not have it. A bare
  `sclang` gets Extensions only, so VBAP resolved and every ATK class was "not defined". `run.sh`
  now passes `-l ~/Documents/SuperCollider/config.yaml`; the whole existing suite was re-run under
  the changed class library to confirm it broke nothing.

`HoaEncodeDirection` is the encoder: its coefficients are language-side constants and the
placement is `HoaRotate`/`HoaTumble`, which are plain sin/cos arithmetic — so azimuth is fully
modulatable at no plugin cost. `radius` branches in the language and stays a build-time choice.

### The output contract — the substance of the item

The old `~synthOutputWrapper` wrote one speaker-width signal to every bus in `~sendIDs` at a fixed
spacing of 2. That is now a list of **typed destinations**, each declaring the one thing it
accepts, with a voice offering an Event of what it made:

```supercollider
~sends = [
    ( name: \main,   bus: 0,   accepts: \main,   chans: ~nOuts ), // hardware out
    ( name: \reverb, bus: 100, accepts: \stereo, chans: 2 ),      // anchors the private block
    ...
    // , ( name: \ambi, accepts: \hoa, hoaOrder: 1 )              // -> 108..111
];

// every SynthDef ends with this shape
~synthOutputWrapper.value((
    mono: sig,                                            // -> the fx sends
    main: ~panLib.linear(sig, panSig, ~speakers[\main])   // -> the main array
));
```

`accepts` is `\mono`/`\stereo` (unrendered source taps) or the **name of a `~speakers` array /
`~ambi` bus**. The
array name is the type, which is the point: `\main` and `\front` can both be 2 wide and still not
be interchangeable. An offer nothing accepts, and a width that disagrees with its destination,
both throw while the def compiles.

**Fx sends are now taken pre-pan.** A reverb has no use for a signal already placed in a room,
and taking the source means every voice can feed it whatever array — or `~ambi` bus — it renders
to. Audible change, recorded in `CHANGELOG.md`: a hard-panned voice used to reverb hard-panned and
no longer does.

`\stereo` is the same *kind* as `\mono` at a second width: it prefers a def's real L/R pair and
falls back to duplicating its mono tap, so `sineSlider`'s two detuned oscillators reach
`FreeVerb2` decorrelated while a genuinely mono def needs no special case. The boot line prints
`reverb(mono)` when the fallback is what happened. `\mono` takes only `\mono` — summing a pair
down would be a decision made silently, in the wrong place.

**`bus:` is optional**, and one rule fills it in: a destination without one starts where the
previous one ended, at `previous bus + previous chans`. So the list reads downward as the bus map,
and widening an array or inserting a send shifts everything after it rather than being arithmetic
to redo by hand. Deterministic — a pure function of the list — so a bus number is identical on
every boot and still means something in a node tree or a `dumpOSC` trace.

An explicit `bus:` is an **anchor**, not an exception: it sets that destination *and* re-bases
everything after it, which is how a group gets its own region. The first entry needs one, since
there is nothing before it to continue from. Anchor anything whose number matters outside the boot
script, since reordering renumbers what follows.

Two bugs died with the old shape. `Out.ar(bus, sig)` writes `bus … bus+N-1`, so a voice on a
4-channel array wrote its reverb send over 100–103 while the delay read 102–103; and nothing
noticed that a voice rendered for `~speakers[\house]` still landed on bus 0. Destinations now
carry their own bus, and `~serverFramework.validateSends` rejects overlaps, widths that disagree
with the array they claim to serve, and anything private sitting in the hardware range — at boot,
before a note sounds.

`chans` is **declared** rather than derived on purpose: a derived number cannot be wrong, but it
also cannot catch anything.

### Encode per source, decode per venue

```supercollider
~ambi     = ( ambiMain: ( order: 1 ) );          // a B-format FORMAT: (order+1)^2 wide
~decoders = ( mainDec: ( ambi: \ambiMain, speakers: \main, kind: \panto, id: 2010 ) );
```

`~panLib.hoa.encode(sig, azi, cfg)` / `encodeGains` are per-instrument like any other method, in
**degrees**, same sense as `vbap`, so a def moves between the two without rewriting cue values.
`buildDecoders` is the exact counterpart of `buildSpeakerBuffers` — called from the same place for
the same reason (the matrix and the harmonic count bake in at build time) — and generates one
SynthDef per `~decoders` entry, started as a persistent fixed-ID node at the tail of group 1,
after the voice group. `kind: \panto` needs no geometry; the others reuse the same positions
key VBAP already reads. `~decoders[\x][\def]` names a hand-written def instead, for a decoder
that needs a limiter.

Both configs **ship empty**, so the stereo boot is unchanged.

### ATK has no 2D format, and its own guide says so

Checked against ATK's `HOA-2D-Decoding` guide and both installed libraries:

- **ATK**: `newPanto` builds a horizontal *ring of directions*, but the matrix input stays full
  3D — measured, `newPanto(6, …, order 2)` is 6 outputs and **9** inputs. Pantophonic decoder,
  periphonic format. The guide's "2D array decoding" is exactly that: 3D HOA rendered to a
  horizontal array via `newPanto`/`newModeMatch`/`newDiametric`, which is what `~decoders` does.
- **HOAUGens** (sc3-plugins, Faust-generated): also 3D — `HOAAzimuthRotator10` is 121-in/121-out,
  121 = 11². Its decoders are fixed Lebedev grids, so it cannot render an arbitrary ring.

So a `dim: 2` on an `~ambi` entry could only be **declarative** unless the `|m| = l` ACN
selection is hand-rolled. The cost of carrying the full set on a ring is idle channels, not
wrong sound:

| order | 3D carried | 2D needed | idle |
|---|---|---|---|
| 1 | 4 | 3 | 1 |
| 2 | 9 | 5 | 4 |
| 3 | 16 | 7 | 9 |

Accepted for now: bus width and CPU, no correctness impact. Porting the ICST toolkit is the
other option and belongs with a real rig, not here.

#### Correction: *which* harmonics are idle, and why

An earlier version of this section said the non-sectoral harmonics "encode to exactly zero" at
elevation 0, on the strength of the first-order measurement `[W 0.061, Y 0.0, Z 0.0, X 0.105]`.
That generalised from a case where it happens to be true. Measured properly against ATK's own
order-3 encoder (`python/fixtures/atk_encoder_ring8_o3.json`, and pinned in
`python/tests/test_conventions.py`), the harmonics that vanish on the horizontal plane are those
with **`l − |m|` odd** — 6 of 16 at order 3, not 9. ACN 6, 11 and 13 are non-sectoral *and
non-zero*: they carry real signal from a horizontal source.

At order 1 the only non-sectoral harmonic is Z (`l=1, m=0`, so `l − |m|` odd), which is why the
first-order reading looked like a general rule.

What actually makes a 2D format lossless for horizontal work is weaker but sufficient: the
azimuthal dependence of those three duplicates a sectoral harmonic's, so for sources *and*
speakers on the plane they add no directional information. **ATK proves this by construction** —
`initMMD`/`initSAD` discard the non-sectoral harmonics whenever `dim == 2`, which is visible as
nine all-zero columns in any `newModeMatch` matrix built from flat directions. So ATK's
horizontal decoders are genuinely 2D internally; only the *bus* stays 3D. The idle-channel table
above still holds — it just describes a decoder's deliberate choice rather than an arithmetic
accident.

Practical consequence, since it is a real difference and not a rounding one: an ATK `dim: 2`
decoder ignores elevated content on the bus entirely, while a mode-matching decoder designed in
`python/` (which keeps those columns) will fold an elevated source down onto the ring. Both
decode horizontal sources to *identical* speaker gains — verified in
`python/tests/test_design.py::test_mode_matching_decodes_identically_to_atk` — so this only
matters if something ever encodes above the horizon.

### The radial half of the panning law

The guide applies `HoaNFCtrl` before the decode matrix; we were doing only the angular half.
`~decoders` now takes `radius:` — the physical speaker distance — and `~panLib.hoa.decode`
inserts `HoaNFCtrl(refRadius -> radius)` when it is present. Omitted, no filters are added at
all. At `radius: AtkHoa.refRadius` it is exactly unity: degree 1 gives `g = 1.0` and
`FOS(1.0, -0.995247, 0.995247)`, whose pole and zero cancel.

The guide uses `beamShape: \energy, match: \energy` for horizontal arrays. The defaults here
stay ATK's own `\basic`/`\amp`; set them per decoder.

**A measurement trap this turned up**, now recorded in `CLAUDE.md`: the first version of the
radius test compared two `PinkNoise` renders and "showed" a 1.7 dB change across a filter that
is provably unity. `recRMS` gives each render its own synth, so a noise source is a different
realisation every call. Comparative measurements need a deterministic source.

### Fewer than three speakers cannot do ambisonics

Measured on the stereo rig, end to end through the real boot script: an encoded voice swept
0/+90/−90 degrees comes out of a 2-speaker `\panto` decode at an **identical level either side**,
while the B-format bus behind it moves correctly (energy shifts from X to Y). First order in the
horizontal plane carries W, X and Y, so two speakers cannot resolve azimuth. That is the array,
not a broken encoder — and it is why `~ambi`/`~decoders` ship empty rather than pointing at
`~speakers[\main]`. Use `linear` or `vbap` on a stereo pair.

### A test harness that was hiding a skipped assertion

Found while writing these tests, and worth more than the feature: **sclang discards a pending call
frame when an exception is thrown and caught deep inside one of its arguments.** Written as

```supercollider
~ok.("name", tryHelper.({ thing.that.throws }).contains("x"));
```

the condition evaluates correctly, `try` catches correctly, and `~ok` is **never called** — nothing
prints, nothing fails, the suite just gets shorter. It bites once the throw is two Event-dispatch
frames deep, not at one, so it appears when a library grows a level. `test_pan_methods.scd` had
been reporting 32 assertions with 33 written.

Fixes: sequence rather than nest (assign the try's result to a variable, then assert on it), and
`~report` now takes an expected assertion count. Any file asserting on thrown errors should pass
one. Also recorded in `CLAUDE.md` under the sclang traps, next to the `\%`-in-a-format-string trap
that ate one substitution and shifted every argument after it.

### Tests added

| file | what it covers |
|---|---|
| The SuperCollider repo's `test/test_sends.scd` | 21 assertions. Typed destinations: `\mono` vs a rendered array, two equal-width arrays that are still not interchangeable, a misspelled offer key, a width mismatch — plus every `validateSends` rejection and the generated Lua mirror. |
| The SuperCollider repo's `test/test_hoa.scd` | 25 assertions, end to end: `~ambi` → `buildDecoders` → `encode` → `decode`, azimuth landing on the right speaker at 0/90/180/−90°, the first-order opposite-speaker leak, two decoders off one B-format, and order 3 measured against order 1 on the same array. Its own file, as VBAP is. |
| The SuperCollider repo's `test/test_hoa_matrix.scd` | 27 assertions: a matrix designed in Python loading through `matrixFile:`, placement on all 8 speakers of a ring, an even split between neighbours, an imported and an ATK-built decoder side by side, and five error cases. |

---

## Item 7: designing decoders outside SuperCollider — WHAT LANDED

ATK can only build the decoders it ships constructors for, and gives no way to see what one does
before committing. The `python/` toolkit in the SuperCollider repo (`spaudiopy`) designs them
instead, plots them, and exports the chosen matrix; `~decoders` takes `matrixFile:` in place of
`kind:`. Setup and workflow: `~/Documents/SuperCollider/python/README.md`.

**What it adds that ATK cannot do.** AllRAD (Zotter & Frank) is the standard decoder for
irregular and horizontal-only arrays and ATK has no equivalent. Measured on the 8-channel ring
fixture at order 3, `rE` (energy concentration, higher is tighter localisation):

| method | rE | in ATK? |
|---|---|---|
| `allrad` | 0.9152 | no |
| `allrad2` | 0.8868 | no |
| `mad` (mode matching) | 0.8571 | yes — `newModeMatch` |
| `epad` (energy preserving) | 0.8547 | no |
| `sad` (sampling) | 0.8378 | yes — `newProjection`/`newPanto` |

Plus `plot.decoder_performance` and a per-matrix ring-response plot, so the choice is made by
looking rather than by reading a manual.

**The conventions agree, measured not assumed.** Both libraries claim ACN/N3D real spherical
harmonics, and they differ by exactly one scalar: spaudiopy returns the orthonormal mathematical
SH (`Y_00 = 1/(2√π)`), ATK normalises so a unit plane wave gives `W = 1`. Factor `2√π`, applied
in `spatial/conventions.py`; **no sign flips and no permutation**, verified elementwise against
matrices ATK wrote itself (`compare_atk.py`, agreement to 1.8e-15 through order 3). Angles map as
`zen = π/2 − phi` — ATK takes elevation, spaudiopy colatitude — with azimuth identical.

`match:` was measured the same way rather than reasoned about. `HoaOrder.matchWeight` returns
`1.0` for `\amp` and `sqrt(n / meanE)` otherwise, which a foreign decoder cannot inherit; what
transfers is the effect, and on the ring it is exactly *gains sum to 1* (`amp`), *sum of squares
= 1* (`energy`), and — because `meanE` is exactly `2·order+1` for a basic 2D beam — `rms`
coinciding with `amp`.

**Direction of data.** Geometry goes out as JSON (`~writeVenue` → `venue/venue.json`), matrices
come back as `.scd`. Deliberately asymmetric: sclang has no JSON *writer* but Python has a
stdlib reader, while a `.scd` Event literal is evaluated natively by `.load` so importing a
matrix depends on no parser at all and yields real Floats rather than Strings.

**Two traps worth recording.**
- `np.format_float_positional(0.0)` renders `0.`, a legal float in Python and **illegal in
  sclang**, which rejects the entire file with `syntax error, unexpected ','`. A symmetric array
  is full of exact zeros, so this is the common case, not an edge case. `trim='0'` fixes it;
  pinned in `test_export.py::test_every_number_is_valid_supercollider`.
- AllRAD is not exactly rotationally uniform — it VBAP-pans virtual sources over a finite
  t-design kernel, leaving ~6e-6 residual ripple where the algebraic decoders hit machine
  precision. Real, expected, and worth knowing before treating a tiny ripple as a bug.

Still open: HOA → 5.1 needs no new code (an ITU `~speakers` array plus a decoder entry; only the
LFE, which is not a decode output, needs thought). Binaural (`magls_bin`/`sh2bin`) produces FIR
kernels rather than a matrix, so it needs `PartConv` and an HRIR dataset — a distinctly larger
job, not started.

### Two flows: analysing, and choosing in the room

The plots narrow the field; the room decides. So the toolkit has two entry points, and the
second one is what a venue actually needs.

**No SuperCollider at all.** `--from-scd` reads the `~speakers` block straight out of the boot
script, removing the last ordering dependency — `venue.json` still gets written on every boot,
but nothing has to wait for it. It is a tokenizer rather than a pattern match for one measured
reason: the real block ships with `house`, `subs` and `front` commented out in leading-comma
style, and a regular expression returns all three as live arrays. Silently designing for a rig
that does not exist is worse than not parsing at all, so `//` comments are stripped before
anything else looks at the text. An array with no positions is skipped with a printed reason and
costs nothing, and a computed `channels: ~nOuts` beside literal positions still reads, since one
position per channel settles the count.

**A bank, auditioned by ear.** `--bank` writes every candidate into one `.scd` as a named Event
of matrices, with the comparison table in the header. `~decoders` names the file plus a
`matrixKey:`, and `~switchDecoder.(\houseDec, \epad)` swaps it live.

The swap costs a **~50ms gain dip** and nothing else. The matrix bakes into the SynthDef when it
compiles — same as the VBAP buffer, same reason — so a different matrix is a different def, and
`.add` replaces a def by name but a node already playing keeps the graph it started with. Hence
rebuild plus respawn. `~switchDecoder` re-reads the file each time, so a bank regenerated in
Python is picked up without a reboot.

#### The gapless version, measured but not built

If decoder choice ever needs to be *continuous* rather than a decision — a performance
parameter — the mechanism is to put the coefficients in a **buffer** and make the bank index an
offset, hand-rolling the matrix multiply with `Index.kr` instead of calling
`HoaDecodeMatrix.ar`. This was probed rather than assumed, and it works:

```
azimuth     0: max |diff| = 0.0   MATCH      (vs HoaDecodeMatrix.ar)
azimuth  22.5: max |diff| = 0.0   MATCH
azimuth    90: max |diff| = 0.0   MATCH
bank 1 vs ATK modeMatch: max |diff| = 0.0   MATCH
```

Bit-exact, and the offset selects banks correctly. Costs: 429 UGens against 126 for one decode
(scaling as roughly `nSpk × nHarm × 3`), and it replaces an ATK UGen with our own arithmetic —
justified only because ATK cannot switch at runtime, which is a capability gap rather than a
suspected bug. Two things it would need: lag the *coefficient values*, never the bank index
(`Index.kr` truncates, so a lagged index reads wrong rows rather than blending), and an actual
CPU measurement rather than the UGen count.

Not built, because "switch, listen for ten seconds, switch back" does not notice a 50ms dip.
Recorded here so the probe does not have to be rediscovered.

---

## Superseded — do not re-propose

Both of these were built, shipped, and torn out. They are recorded because they look like good
factoring and are not; the general rule is in `CLAUDE.md` under *"Do not collapse per-instrument
choices into one global"*.

- **`~panWrapper` / `~panGains`** — a project-wide pair in the boot script that every SynthDef
  called, fixing one panning *method* for the whole show. Removes exactly the axis the design
  exists to provide.
- **`~nOuts` as the channel count for panning** — one global standing in for what is really
  several speaker arrays with different widths, layouts and channel orders. Replaced by
  `~speakers`. `~nOuts` survives only as the main array's width and for bus arithmetic; item 6 is
  to remove even that from the pan path.

Also rejected: a **hand-rolled azimuth panner** in `PanLib` (written and tested before the real
VBAP was found). Use the official implementation; if it misbehaves, suspect the measurement first
and the plugin second.
