# B-format reverb — plan brief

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

## Four fixes to the sketch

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
   other effect sends is a choice, not a given. Probably drop it.

## IR preparation, the open part

`PartConv` needs frequency-domain IRs prepared in advance, not the raw files —
the sketch has the preparation code commented out. Open questions, none of them
answered yet:

- **Where the prepared buffers live.** `~irManager` currently loads the raw
  WXYZ files with `SampleManager`; the prepared spectral buffers are a second
  set, and something has to own them across a reboot the way `~envBufs` and
  `~levelBufs` do.
- **Which IR channel maps to which harmonic.** The file set is named
  `greatHall-WXYZ`, i.e. FuMa-ish WXYZ ordering, while everything here is
  **ACN/N3D** — W,Y,Z,X, not W,X,Y,Z. Getting this wrong rotates and mirrors
  the reverb rather than failing, so it needs measuring, not reasoning.
  `python/` already compares conventions against ATK elementwise; the same
  approach applies.
- **Whether `\irW`/`\irX`/`\irY`/`\irZ` stay four separate controls.** They
  default to -1 and are set per node. A single buffer-of-bufnums, as the routing
  levels do, would scale to order 3 without four more control names.

## Decided against

| considered | why not |
|---|---|
| `\bRev` as an `auxBus: true` destination | the aux tap is the UNPLACED source, so the reverb would lose the direction that is the whole point |
| feeding it at order 3 | 16 convolutions for a tail the room smears anyway; ACN nesting means order 1 costs nothing extra to send |
| a `method: \hoa` entry on the return | the return is already B-format — encoding it again is what `\direct` exists to avoid |
