# Panning: PanLib, speaker arrays, and ambisonics

Working document for the spatialization layer — `~/Documents/SuperCollider/lib/PanLib.scd`
(outside this repo), the `~speakers` venue config in `proj/sc-dev/start_sc_server.scd`, and the
SynthDefs that call them. Items 0–4 have landed; **item 5, the ATK/ambisonics wrapper, is the
open work** and most of this document exists to brief it.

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
| 5 | **ATK / ambisonics wrapper** | **NOT STARTED** — the brief is below |
| 6 | Retire `~nOuts` as a pan input entirely | Not started. It survives only as the main array's width and for bus math. |

### What landed (items 0–4)

`PanLib.scd` — an Event of functions, same shape as `~seqLib`:

| | |
|---|---|
| `linear(sig, pan, cfg)` / `linearGains(pan, cfg)` | a **line** of channels, no wraparound, amplitude-preserving. Needs only `nChans`. Pure sclang. |
| `ring(sig, pan, cfg, width=2)` / `ringGains(…)` | a **ring** of **equidistant** speakers, equal-power. Wraps `PanAz` (SC core). `width` below 2 leaves **dead zones** — measured. |
| `vbap(sig, azi, cfg, ele=0, spread=0)` / `vbapGains(…)` | explicit, possibly **uneven** speaker angles in degrees. The real Pulkki VBAP UGen from sc3-plugins. |
| `widen(sigs, poss, panFn)` | a source made of several sub-signals, placed and summed (`sineSlider`'s two detuned oscillators). |
| `makeVbapBuffer(server, directions, dim)` | builds VBAP's speaker-set buffer — see the hazard below. |
| `buildSpeakerBuffers(server, speakers)` | fills in `buffer` for every `~speakers` config declaring `directions`. Called by `~bootServer` before `~reloadSynths`. |
| `chansOf(cfg)` | config validation with errors that name the fix. |
| `hoa.encode` / `hoa.decode` | **stubs that throw.** Item 5. |

`~speakers` (boot script SETTINGS) is an Event of named arrays:

```supercollider
~speakers = (
    main:  ( nChans: ~nOuts ),
    house: ( nChans: 4, dim: 2, directions: [-135, -45, 45, 135] ),
    subs:  ( nChans: 2, dim: 2, directions: [-90, 90] )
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
| `tests/sc/test_pan_methods.scd` | 32 assertions. `PanAz` is a **pure per-channel gain** (which is what makes the `*Gains` variants exact rather than a model), orientation 0 vs PanAz's 0.5, the `width < 2` dead zone, and `linear`/`widen` checked against the real file. |
| `tests/sc/test_vbap.scd` | 19 assertions, end to end: `~speakers` → `buildSpeakerBuffers` → `vbap`/`vbapGains` → `widen`. **Its own file** so a VBAP crash costs one suite; `run.sh` gives each file its own process. |
| `tests/sc/probe_audio_chain.scd` | Not a `test_`. Boots the **real** project on 9999 and meters actual output buses for every def. Needs port 9999 free. |
| `tests/sc/probe_vbap.scd` | Not a `test_`. By-ear/scope check; deliberately exercises the **unsafe** buffer path. |

---

## Item 5: the ATK / ambisonics wrapper

### Decision 0 — which library

**Two unrelated codebases are installed.** Picking one is the first decision, and they are not
interchangeable:

- **`atk-sc3`** — a *quark* (`downloaded-quarks/atk-sc3`), on the class path with its companions
  `SphericalDesign`, `MatrixArray`, `PointView`, `SignalBox`, `Hilbert`. The full Ambisonic
  Toolkit: FOA/HOA encoders, transforms and decoders driven by matrix and kernel data files.
- **`HOAUGens`** — a separate sc3-plugins folder (`Extensions/SC3plugins/HOAUGens`), plain UGens.

**ATK's prerequisites are not met on this machine.** It warns twice at every sclang start, and
both are required before its encoders/decoders work:

```
WARNING: Atk: kernels don't appear to be installed   -> Atk.downloadKernels
WARNING: Atk: matrices don't appear to be installed  -> Atk.downloadMatrices
```

Given the VBAP experience, budget time to verify whatever is chosen actually *works* here before
building on it — and verify it interactively as well as headlessly.

### The real work: the output contract

Ambisonics does not decompose the way the rest of PanLib does, and the per-instrument rule only
covers half of it:

- **ENCODE is per-source** and fits the existing shape. At first order it is literally a gain
  array (`W, X, Y, Z = sig * [0.707, cos·cos, sin·cos, sin]`), so an `encodeGains` would fit the
  naming convention *and* would let `granubuf` encode per grain through `amps:`, exactly as it
  does for `linearGains`/`vbapGains` today.
- **DECODE is venue infrastructure**: one node, reading one shared B-format bus, rendering to
  speakers. It belongs with `~speakers` and the persistent `\reverb` — a fixed-ID node in group 1,
  started by `~bootServer` — not to any SynthDef.

**That means `~synthOutputWrapper` has to change, and that is the substance of item 5.** Today it
is built at boot inside `~bootServer` and unrolls `~sendIDs` at SynthDef-build time:

```supercollider
~synthOutputWrapper = { |sig|
    ~sendIDs.do { |bus, i|
        var amp = Index.kr(\auxAmpBuf.kr(0), i);
        Out.ar(bus, sig * amp);
    };
};
```

with `~sendIDs = [0, 100, 102, 104, 106]` — main out plus reverb/delay/two spares. Every
assumption in that line is stereo-shaped and breaks for an encoded voice:

- **Bus spacing is 2.** `Out.ar(bus, sig)` with an N-wide `sig` writes `bus … bus+N-1`, so sends
  spaced by 2 collide the moment a voice is wider than stereo. Already true for a 4-channel
  speaker array; a 3rd-order ambisonic voice is 16 wide.
- **The fx returns are stereo.** `\reverb` does `In.ar(in, 2)` and `~id_bus_defs` says
  `inChans: 2`. An encoded voice cannot feed them as-is — decide whether aux sends are taken
  **pre-encode** (mono/stereo, the simple answer) or whether the fx chain becomes ambisonic too.
- **`auxAmpBuf` is per-send, not per-channel**, and `sc_id_bus_defs.lua` mirrors `~sendIDs` by
  hand with `total_sends = 5`. Any change to the send layout has to be mirrored there or Lua and
  SC drift silently — nothing checks it.

So the design question to settle **before writing any encoder**: does an encoded voice get its own
ambisonic bus and its own send discipline, with the decoder as a persistent node writing to the
speaker buses — and can encoded and speaker-panned voices coexist in one show? (They probably
must: `bufPlayer` has no reason to become ambisonic.) An encoder written against the current
output contract will be built against the wrong one.

### Constraints any design must respect

1. **Per-instrument choice survives.** A def picks `~panLib.hoa.encode(...)` the way it picks
   `~panLib.vbap(...)`. No global switch, no wrapper. If ambisonics needs a project-wide decoder,
   that is venue infrastructure — it does not license a project-wide *encoder* choice.
2. **`~speakers` is the venue vocabulary.** A decoder needs its own config entry (speaker layout,
   plus HOA order and decoder type). Extend the config shape rather than adding parallel globals.
3. **Build-time is build-time.** Channel counts, bus numbers and HOA order bake in when a def
   compiles. A venue change is `~reloadSynths.()` at minimum, a reboot in practice.
4. **`granubuf` needs a gains form** if it is ever to be encoded, because it pans per grain.
   First-order encode can supply one; higher orders still can, since encoding stays a per-channel
   gain on a mono source.
5. **Don't break the two defaults.** `linear` must keep needing no configuration at all, and the
   shipped project must keep booting with `~speakers` holding only `main`.
6. **Check every new name against Event's method table before using it.** A dispatch library can
   only have methods whose names are not already methods, and a config key read as `cfg.name`
   has the same problem — method lookup wins and the stored value is never reached. Test with
   `().respondsTo(\yourName)`; true means unusable via dot access. Measured taken: `order`,
   `pair`, `size`, `sum`, `value`, `play`, `stop`, `next`, `free`, `keys`, `at`. Measured free:
   `encode`, `decode`, `encodeGains`, `decodeGains`, `matrix`, `kernel`, `format`.
   **`order` is taken**, so HOA order must be `cfg[\order]` — never `cfg.order`.

### How to verify it

The measurement traps here are worse than the code. Read the "measuring the server without
fooling yourself" and "sclang traps" sections of `CLAUDE.md` first — they exist because a faulty
instrument produced a confident, committed, and completely wrong "this UGen is broken" twice in
the VBAP work. In particular:

- Validate the meter against a known signal **in the same run**, before trusting any reading.
- A dead scsynth does not stop the readings — an `OSCFunc` holds its last value. Assert
  `s.serverRunning` beside each reading, or give each variant its own sclang process.
- Node order decides what a meter sees: this server is `clientID` 1, so its default group precedes
  group 1 and `Synth.tail(nil, …)` runs *before* the voices. Meters go at the tail of group **1**.
- A voice with no real `auxAmpBuf` is routed nowhere **by design** and looks exactly like broken
  panning.

`probe_audio_chain.scd` already does all of this for the existing defs and is the natural place to
extend. Anything that can crash the server belongs in its own `test_*.scd` file, as VBAP does.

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
