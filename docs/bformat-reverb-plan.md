# B-format reverb — plan brief

> **Note 2026-10-01:** the routing described here (PanLib / `~panLib`, `~renders` / `renders:`, `~stages`,
> the `render:`/`aux:` offers, `auxBus:`, gain slots / `outAmpBuf`, `~renderSlot`) was removed. Panning,
> encoding and decoding are now body files in the SuperCollider repo's `synths/` (`panLinear`, `panRing`,
> `panVbap`, `hoaEncode`, `hoaDecode`) built as `~synths` entries; geometry and decoder-matrix code is
> `lib/Speakers.scd` (`~speakerLib`). Kept below as history; current behaviour is in `CLAUDE.md` and
> `ARCHITECTURE.md`, design in SuperCollider `docs/panlib-removal-plan.md`.

> **Status: built, and it makes sound.** Implemented, SC suite green (289
> assertions), and a first pass through `proj/sc-dev/breverb-test.lua` on
> 2026-08-15 confirmed the reverb is audible and behaving. What that first
> listen did *not* settle: whether the tail genuinely tracks the source's
> direction across all four azimuths and the sweep, what the levels should be,
> and whether the tail length suits anything. Section [Measured](#measured) says
> which claims rest on measurement and which do not — the ACN order in
> particular is measured from the IR files, not confirmed by ear, and a wrong
> one rotates and mirrors rather than failing.

A convolution reverb that works **in B-format**: voices send their *encoded*
signal to it, it convolves each harmonic with the matching IR channel, and its
return goes back onto the ambisonic bus. The point is that the reverb preserves
direction — a source at 90° reverberates as a source at 90° — which a normal
send cannot do, because the aux tap is deliberately the *unplaced* source.

`synths/bformatReverb.scd` exists as a sketch. This brief is what it needs to
become, and the four things in the sketch that will not build as written.

## The shape

**A rendered send, not an aux send.** This is the deciding constraint and it
follows from what the two things carry:

- **`aux`** is the dry, unplaced source. One tap per def, reaching every
  `auxBus: true` destination. It has no direction, so a B-format reverb fed
  from it would reverberate everything as if it were straight ahead.
- **a `~renders` entry** is a *placed* write. It carries the encode, at the
  order the entry names, at that rendering's own gain slot.

So `\bRev` is a plain destination — no `auxBus: true` — written by a per-def
`~renders` entry, and the wetness per voice is that entry's gain slot like any
other level. This is the case `CLAUDE.md` already describes: *"a send that
genuinely needs per-voice wetness gets its own destination and its own
`~renders` entry encoding at that order."*

```supercollider
~sends = [ ...
    ( name: \bRev, chans: { ~hoaChans.(1) } ),      // FOA: 4 channels
];

~renders = (
    noiseSynth: [ ...
        ( name: \bRevSend, method: \hoa, order: 1, to: \bRev ) ],

    // The return is ALREADY B-format, so there is nothing to place.
    bformatReverb: [ ( name: \bRevOut, method: \direct, to: \ambi ) ]
);

~nodes = (
    bformatReverb: ( group: \fx, in: ( bRev: 1.0 ), out: ( bRevOut: 1.0 ) )
);
```

A cue then sets wetness per voice with `mix{ encoded = 1.0, bRevSend = 0.4 }`.

**Order first, not order three.** First order is four channels and four
convolutions; order 3 is sixteen of each, for a tail whose directionality is
mostly smeared by the room anyway. Start at 1. Because ACN is order-nested, a
voice encoding at order 3 to `\ambi` can send at order 1 to `\bRev` with no
second encoder — and `~synthInputWrapper`'s `order: 1` reads a prefix if the
send is ever widened.

**It runs in `\fx`.** Voices in `\source` write `\bRev`, `\fx` reads it and
writes `\ambi`, `\decode` reads `\ambi` — so the return is decoded along with
everything else, by whichever decoder the venue uses. Buses sum, so the direct
voices and the reverb return share `\ambi` with nothing to reconcile.

## Five fixes to the sketch

The plan found four; building it found a fifth, listed last.


1. **Drop `chans: 4` from the input.** The sketch hardcodes it and its own
   comment asks why — the answer is: don't. Width bakes from the destination.
   State something only to read a **prefix** deliberately: `order: 1` off a
   wider bus is channels 0..3, and says so by name.
2. **`chain:` is not an offer key** — it is `link:`. Almost certainly not wanted
   here at all; a reverb is not a chain stage.
3. **`render: ( sig: sig, pos: p.pan )` will not build.** `p.pan` is not among
   the declared params, and a 4-channel signal cannot go through a panning
   method — it fails at build time with `[HoaUGen] In number of channels (4)
   does not match expected numInputs (1)`, exactly as `lpMoog` did. The return
   is already placed: offer `render: ( sig: sig )` with no `pos`, and let the
   `~renders` entry say `method: \direct`.
4. **`aux: sig` is 4 channels and will throw** against the 2-channel aux
   destinations. Separately, decide it on purpose rather than by default:
   `reverb` offers no aux tap deliberately, and a reverb return feeding the
   other effect sends is a choice, not a given. Probably drop it. *(Dropped.)*
5. **`PartConv.ar(in, fftsize, irbufnum)` — the sketch omits `fftsize`.**
   `PartConv.ar(sig[0] * p.pregain, \irW.kr(-1))` puts the bufnum control in the
   fftsize slot and leaves the buffer nil. Found while building, not by the plan.

## Measured

Everything in this section was measured rather than reasoned, and the numbers
are here so the next session does not re-derive them.

**The IR set is literally W/X/Y/Z, so the ACN reorder is `[W, Y, Z, X]`.** The
direct sound's intensity vector puts the source at **azimuth ≈ 0°** — energy
almost entirely in the file named `X`, next to none in `Y` — and it stays there
at every window length from 2 ms to 20 ms. That is what identifies the labels as
honest. *Elevation is not usable*: it reads anywhere from −10° to +6° depending
on the window, in the 44.1k and 48k files alike, so treat it as "near zero, poorly
determined" and do not quote a number.

**Normalisation is N3D-compatible; no renormalisation needed.** Directional/omni
energy ratio is ≈2.0 at the direct sound and 1.64 in the late field, against
√3 = 1.73 for N3D and √2 = 1.41 for FuMa. That rules out FuMa's −3 dB W. The
residual against ideal N3D is under 2 dB and is a reverb-balance taste knob, not
a convention error.

**`PartConv` reads its IR bufnum once, in its constructor.** `PartConv_Ctor`
caches `buf->data` as `m_irspectra` (plus `m_fullsize`, `m_partitions`, and an
`RTAlloc`'d accumulator sized from them); `PartConv_next` reads `m_irspectra` and
never re-reads `ZIN0(2)`. So:

- an `/n_set` on `\ir0` after the synth starts changes the control and nothing else
- the IRs must be **creation arguments**, which is why `~nodes` gained `args:`
- the buffer **cannot be resized** under a running node: `/b_alloc` is a fresh
  allocation plus `zfree` of the old block (`BufAllocCmd::Stage2`/`Stage4`), so a
  resize hands PartConv freed memory. Most UGens survive this by re-reading
  `buf->data` every block through `GET_BUF`; this one does not.
- the buffer's *contents* can be overwritten live, which is what `swapPartConv` does

**`PreparePartConv` has no bounds check and does not zero.** It writes
`numPartitions * fftsize` floats derived from the *source* buffer, so a longer IR
runs off the end of the destination, and a shorter one leaves the previous room's
tail partitions live. `swapPartConv` refuses the first and zeroes for the second.
Fresh buffers are safe to under-fill because `bufAlloc` uses `zalloc`.

**48k.** The 808 sample library is already 48k and `bufPlayer` applies
`BufRateScale`; the four IRs were the only 44.1k files. `Buffer.read` does not
resample, and for an IR nothing corrects it — a 44.1k IR at 48k is a room ~8%
smaller with every feature shifted ~8% up, with no error anywhere. Resampled
offline to `greatHall-WXYZ_48k` (`afconvert -f WAVE -d LEF32@48000
--src-complexity bats -r 127`); duration and directional/omni ratio survive
exactly (2.0000 s, 1.99 → 2.02). `SampleManager` now warns per file on any
mismatch and still loads.

## Not yet done

- **Directionality is not yet confirmed by ear.** `\bRevSend` gain slots all
  start at 0, so the reverb is silent until a cue raises one, and no level has
  been chosen. `proj/sc-dev/breverb-test.lua` is the cue for this: `a s d f`
  fire the same burst at 0/90/180/270° **wet only**, `q w e r` fire it dry as a
  positional reference, `v` is dry+wet, `z` sweeps one voice right round, `g`
  is granubuf, `0` toggles the reverb's amp. (Letters, not digits — `1`-`9` are
  claimed by `keyboard_map.lua` for cue selection and never reach a cue.) If all
  four wet bursts sound the same the convolution works but the *direction* does
  not, which is exactly what a wrong ACN order looks like.
- **granubuf's `\bRevSend` needs one more SC boot** than the commit it landed
  in: the checked-in `sc_send_map.lua` was generated before that rendering
  existed, and `mix{}` warns rather than throws on a slot a def does not feed.
- **All four voices feed it, `granubuf` included.** The "exactly one `~renders`
  entry" limit turned out to be a *lookup* limitation, not a physical one:
  `~renderSlot` took no rendering name, so with several entries it could not say
  which one it was answering for. It now takes one, `placedBy` holds a list, and
  a def whose renderings need different signals keys `render:` by rendering
  name. granubuf's `\bRevSend` costs nothing extra — harmonics 0..3 of its
  order-3 per-grain encode *are* that source at order 1, so it is
  `method: \direct, order: 1` on a slice of the array it already produced.
- **Separate convolvers for separate rooms** — the intended shape per the
  session — is untried. It should fall out of a second `~nodes` entry with
  `def: \bformatReverb` and its own `args:`; two nodes of one def get their own
  `outAmpBuf`, so they can crossfade on the same slot names. Pointing them at
  different send buses needs `\in` in `args:` too, since `~synthInputWrapper`
  makes the bus a control but bakes the width.

## IR preparation, the open part

`PartConv` needs frequency-domain IRs prepared in advance, not the raw files.
All three questions are now settled:

- **Where the prepared buffers live: `SampleManager`.** It already owns the
  buffers, so `preparePartConv(fftsize, reserveFrames)` builds a parallel set of
  spectral buffers (`specAt`, `specArray`) and `freeAll` frees them with the
  rest. `reserveFrames` sizes them for an IR longer than the file, which is the
  only way `swapPartConv` can work at all — see [Measured](#measured). The boot
  script leaves it unset: the swap is for auditioning rooms while building, and
  reserving CPU permanently for a prototyping convenience is the wrong trade.
- **The mapping is `[W, Y, Z, X]`, and it lives in the boot script.** `~irACN`
  names the four files in ACN order beside `~irPath`; `~nodes[\bformatReverb]`'s
  `args:` turns that into `\ir0..\ir3`. It is IR-set-specific — the file names
  carry the room and the sample rate — so it belongs with the venue, not in the
  def and not in `SampleManager`.
- **Four separate controls, and there is no choice.** A buffer-of-bufnums read
  with `Index.kr` cannot work: PartConv reads its bufnum in its *constructor*,
  before any control-rate UGen has computed a first sample. The def generates
  `\ir0..\irN` from the bus width, so a wider `\bRev` needs no def edit.

## Decided against

| considered | why not |
|---|---|
| `\bRev` as an `auxBus: true` destination | the aux tap is the UNPLACED source, so the reverb would lose the direction that is the whole point |
| feeding it at order 3 | 16 convolutions for a tail the room smears anyway; ACN nesting means order 1 costs nothing extra to send |
| a `method: \hoa` entry on the return | the return is already B-format — encoding it again is what `\direct` exists to avoid |
| the def zero-padding its 4 channels to 16 | it would make `\bformatReverb` name the order of the bus it writes to, which is the one thing a def names nowhere. The short write is also cheaper — 12 fewer channel writes than padding with silence |
| a `~phraseLib.phrase` in the def, as the sketch had | a phrase driver carries an `EnvGen` with `doneAction: 2`, so a *persistent* fx node would free itself when the phrase ran out; and an unset param valBuf reads the zeroed null buffer, so the reverb would be silent until sequenced. Plain args, as `\reverb` has; `/n_set` reaches them just as well |
| an "order above the destination" check in `adaptWidth` | unreachable. A higher order is more channels than the bus is wide, so it is never a short write and the ordinary width error catches it first. Written, tested, found dead, removed |
| resizing the spectral buffer to fit a longer IR | `/b_alloc` frees the old block, and PartConv is holding a pointer into it. Reserve the length up front instead |
| swapping IRs to change room mid-piece | that is what a second convolver and a gain-slot crossfade are for — it can actually be faded, where an in-place swap is a hard cut. `swapPartConv` is for auditioning while building |
