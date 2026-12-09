# SuperCollider tests

Headless sclang tests for the server-side assumptions this project relies on —
buffer semantics, UGen behavior in the `phrase`/`phraseDriver` defs, and anything else that is easier to
measure than to reason about.

```bash
./tests/sc/run.sh                        # everything
./tests/sc/run.sh test_index_in_between  # one file (.scd optional)
./tests/sc/parse.sh path/to/file.scd ... # parse check only: no server, a few seconds
```

Call both bare, from the repo root (no `cd`, pipe or redirect): sclang cannot start inside
Claude Code's Bash sandbox, and the sandbox exclusions match only the bare call.

Each test boots a real scsynth (a few seconds each), so they run serially. The
runner filters sclang's boot noise down to result lines and exits non-zero if any
file fails.
Every test leaves its scsynth behind (`~report` calls `0.exit`), so `run.sh` kills any scsynth
that appeared since it started, before and after each test, and leaves servers already running
(a live piece in the IDE) alone — which also means two `run.sh` at once kill each other's servers.

## Three outcomes, not two

| | meaning |
|---|---|
| `PASS` | an assertion of **correct** behavior held. |
| `HAZARD` | an assertion of **known-broken** behavior held — the defect is still there. Does not fail the run. **Read these as red.** |
| `FAIL` | a `PASS` assertion broke, **or** a `HAZARD` assertion stopped holding. |

That third case matters: a hazard that no longer reproduces means either someone
fixed it or SuperCollider changed under us. Both are news, so both turn the suite
red and want the test and `docs/sc-sequencing-plan.md` updated together.

A clean run with hazards present ends with `no test failures, but N known
defect(s) still confirmed present` — not "all passed".

**`HAZARD` is for a defect live in *our* code**, not for SuperCollider behavior
we have to work around. Once a fix lands, its assertions move to `~ok` and get
reworded as the constraint the fix exists for — `/b_setn` not clearing the rest
of the buffer is scsynth working as specified, and will still be true forever.
Leaving those as hazards would mean the suite could never go green and the
outcome would stop carrying information. **The suite is green today**; a `HAZARD`
appearing again means something real is outstanding.

Override the interpreter if SuperCollider lives elsewhere:

```bash
SCLANG=/path/to/sclang ./tests/sc/run.sh
SC_TEST_TIMEOUT=240 ./tests/sc/run.sh      # default 120s per file
SCLANG_CONF=/path/to/other.yaml ./tests/sc/run.sh   # or SCLANG_CONF= for none
```

The tests load the framework and synth bodies from the SuperCollider repo at
`~/Documents/SuperCollider` (`~scRoot`, set in `lib/harness.scd`). `SC_ROOT=/path/to/checkout`
points a run at another one.

**The runner passes a class-path config**, defaulting to
`~/Documents/SuperCollider/config.yaml` when it exists — the same one the IDE and
`sclang-run.sh` use. Without it a bare `sclang` gets the default paths plus `Extensions`
only: enough for VBAP, which is an Extensions plugin, but **not** for ATK, which is a
quark, so every `Atk`/`Hoa` class would be "not defined" with an error pointing at the
test rather than at the missing path. It also puts `lib/` on the path.

## Writing a test

`lib/harness.scd` provides plain interpreter functions — no class file, so no
recompile:

| | |
|---|---|
| `~ok.(name, cond, detail)` | assert truthy |
| `~eq.(name, got, want, tol)` | numeric equality (default tol `1e-6`) |
| `~near.(name, got, want, tol)` | same, default tol `0.01` |
| `~hazard.(name, cond, detail)` | assert a known defect is still present |
| `~hazardEq.(name, got, want, tol)` | numeric form of `~hazard` |
| `~note.(text)` | informational line, not an assertion |
| `~render.(dur, func)` | run an `.ar` graph for `dur` seconds, return its output as a `FloatArray` |
| `~at.(arr, phase)` | sample a rendered array at a normalized 0–1 position |
| `~report.(suiteName, expected)` | post the summary and exit 0 / 1; `expected` fails the run if that many assertions did not execute |

Skeleton — the `fork` is required because `~render` waits:

```supercollider
(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var out = ~render.(0.2, { SinOsc.ar(440) });
        ~near.("starts at zero phase", out[0], 0.0, 0.01);
        ~report.("my suite");
    };
});
```

`~render` writes the graph into a `RecordBuf` and reads it back, so tests measure
actual sample values and don't depend on anything being audible.

Three things that will waste an afternoon otherwise:

- **Asserting on a thrown error? Sequence it, never nest it — and pass `~report` an
  expected count.** sclang discards a pending call frame when an exception is thrown and
  caught deep inside one of its arguments, so

  ```supercollider
  ~ok.("names the fix", tryHelper.({ thing.that.throws }).contains("panto"));  // WRONG
  ```

  evaluates the condition correctly, catches correctly, and then **never calls `~ok`**.
  Nothing prints and nothing fails; the suite silently gets shorter. Measured: it bites
  once the throw is two Event-dispatch frames deep and not at one, so it stays hidden
  until the library under test grows a level — `test_pan_methods.scd` reported 32
  assertions for a while with 33 written. Instead:

  ```supercollider
  msg = tryHelper.({ thing.that.throws });
  ~ok.("names the fix", msg.contains("panto"), msg);
  ```


- **`var` declarations must come before every other statement in the file** —
  including before the `harness.scd` load. A file is compiled as one function
  body and `( ... )` is grouping, not scoping, so wrapping them in parens does
  not help. Break the rule and sclang discards the whole file *silently*: no
  error, no boot, just the welcome banner and exit 0. Since the harness load has
  to come first, use environment variables (`~m`, `~queryInfo`) rather than
  `var`. See `ARCHITECTURE.md` §9 dev notes.
- **`~render` waits, so everything must be inside a `fork`.**

## What is currently measured

`test_buffer_semantics.scd` — `/b_setn` scopes the write, not the buffer: after
writing 2 values into a 128-frame buffer, `numFrames` is still 128 and the
untouched frames keep the previous occupant's data — and that leftover is still
ascending, so it reads as a perfectly plausible table rather than as garbage.

`test_index_in_between.scd` — `IndexInBetween.ar` sizes its scan from
`BufFrames`, so a partially-written pool slot is scanned across its leftover
tail. With an unterminated x table, a fresh slot collapses the parameter to 0 and
a recycled slot follows the *previous* occupant's breakpoints, giving a different
but entirely plausible envelope. Terminating the x table at 1.0 or 1.001 fixes
both, which is what `sc_lib.env` does on expansion — these assertions are why it
has to, not an outstanding bug. **Historical since 2026-09-19:** `~phraseLib.phrase` reads
through the `PhraseLookup` UGen now, which ends the table at the first decrease in x, and
`Phrase:expand` appends a `-1` end mark instead of a terminator; the equivalent measurement is
`PhraseLookup_verify.scd` case 9b in the SC repo.

`test_bsetn_atomicity.scd` — a `/b_setn` does not tear against a UGen reading the
same buffer, so a pooled slot can be rewritten in place instead of
double-buffered.

`test_bezier_reload.scd` — `BezierEnv` rebuilds its segment-duration table when its
buffer is re-read by `/b_allocRead` (`SampleManager.reload`), at the same size or a new one,
with no `t_reload`; a `/b_setn` duration edit still needs `t_reload`. Durations are what the
table caches, so each case moves a segment edge across the read phase.

`test_sample_watch.scd` — `SampleManager.watch` follows a folder: a file rewritten
on disk (temp + rename, as the score exporter writes) lands in its own buffer at
the same bufnum, resized if need be; a new file loads under its bare name and its
shared map is re-sent; a removed file stays loaded and, written back, reloads under
its old name. `shareSamples` throws on a name another manager shared under the same
address.

`test_xy_bundle_atomicity.scd` — two `/b_setn` in one bundle are read as a pair
(0 mismatched samples); the same writes as separate messages are not (8–120
mismatches, all new-x-against-old-y). Bundling is what makes an in-place envelope
swap safe.

The four above correspond to items 1 and 2 of `docs/sc-sequencing-plan.md`, which
is written against these numbers.

`test_group_topology.scd` — which groups a `clientID`-1 boot actually creates,
that both the boot script's persistent synths and every Lua voice land in
group 1, and that `/g_freeAll 1` therefore deletes the fx chain. Also the
properties the voice-group fix depends on: a duplicate `/g_new` is harmless, and
both `/g_freeAll` and `/s_new` on a missing group reply `/fail` naming the
command and the group (item 6). The app repairs the first and only reports the
second — a group that vanished mid-session wants attention, not self-healing.

Reproducing that one needs `maxLogins = 2` set **before** the server is created,
for the reason in `ARCHITECTURE.md` §9 dev notes.

`test_pan_methods.scd` — `panLinear` and `panRing` as BODIES (`synths/`, built from a `~synthDefs`
entry like `( name: \lin8, body: \panLinear, inChans: 1, speakers: \main )`), measured on a real
server: a constant source through each body, per-channel levels read off the output bus and compared
with values derived from the maths (linear's triangular window, which does not wrap; ring's `PanAz`
equal-power law with orientation 0 so position 0 is *on* channel 0, which wraps). Also that a 2-wide pan
build throws (mono in, `fixedInChans`), `pos` following an audio-rate `/n_mapa`, and that every
removed form of the old render design throws naming its replacement. The shared helper is
`lib/panprobe.scd`.

`test_vbap.scd` — the VBAP body end to end: `~vbapLib.buildSpeakerBuffers` → `synths/panVbap.scd`
→ levels on a bus, checked against the tangent law. Its own file because VBAP can
take scsynth down and `run.sh` gives each file its own process. What it guards: the
speaker buffer **must** come from `~vbapLib.makeBuffer`, not `VBAPSpeakerArray`'s
`loadToBuffer`. For 2D the latter writes 10 floats per speaker set where the UGen reads
and strides 6, so the plugin counts more sets than exist and reads speaker *indices* out
of neighbouring sets' unread data — an index past the output count writes outside the
array and the server dies. Swap the repack back out and this file stops passing by
crashing, which `run.sh` reports as a timeout.

`probe_vbap.scd` is the by-ear/scope version, deliberately not a `test_` so the glob
skips it.

`test_sends.scd` — the bus map. A `~sends` entry says how wide it is and nothing else:
`chans:`, a number or a **function** resolved at pack time, because the helpers a width derives
from (`~chansOf`, `~hoaChans`) do not exist while the block is read. What a bus carries is decided
by whoever writes and reads it, so nothing here can disagree with anything elsewhere. Covers every
`packSends` rejection, every `validateSends` rejection (overlaps, a destination inside the hardware
range — every bus is private now that `~hardware` owns the converter channels — duplicate names, a
zero width, and the removed `auxBus:` flag, which throws pointing at `send<W>`),
and the generated Lua mirror, which exports no `auxBus`, `send_defs`, `slot_map` or `def_slots`.

`test_receives.scd` — the pull side. A def says how many inputs it reads and how wide
(`~synthInputWrapper.value(( in: 1, chans: 2 ))`) and names **no** destination: the bus is a
control (`in`, `in2`, …), filled by the `~nodes` entry's `reads:` that starts the node (or by
`sc_lib.chain` for a chain link). So one compiled def runs as two independent effects on two buses —
asserted end to end by starting two nodes off one def and reading the controls back. Every bus
defaults to −1, "not connected", which reads as silence. There is no input gain: `streams:`/`linkIn:`
and a `~nodes` `in:` key all throw. `validateReaders` reads `~nodes` as its third route, alongside
`~hardware` (a decoder is a `~nodes` entry).
Also the checks that can only stand in `startNodes`, where a def's recorded read widths (`inWidths`)
and a destination's config width are both in the room at last: a destination narrower than the def
reads, a `reads:` list of the wrong length.

`test_hoa_matrix.scd` — a decoder matrix designed in `python/` on spaudiopy, loaded by
`~hoaLib.loadMatrix`, decodes the same as one ATK built: the two libraries' ACN/N3D
conventions agree to 1.8e-15 up to one scalar of `2*sqrt(pi)`. Also the `--bank` form and
`~switchDecoder`.

`test_group_clear.scd` — `/g_freeAll` on a parent **deletes** its sub-groups; `/g_deepFree`
frees synths recursively and leaves every group standing. Both directions, each measured by
placing a synth in the sub-group *afterwards* and listening — the difference is invisible until
something tries to use it again. This is what `SuperColliderManager::reset()` rests on.

`test_in_bus.scd` — `In.ar`'s BUS may be a UGen and follows an `/n_set`; its numChannels may not.
That asymmetry is what the pull side is built on: the width bakes in, the bus stays a control.

`test_env_retrig.scd` — `envADSR`'s `t_retrig` restarts a HELD envelope's attack from the level it
is at: no dip, no jump, and no effect once released. It rests on EnvGen checking an audio-rate gate
on every sample, so one sample of gate 0 is enough.

`test_solo_decoder.scd` — `~soloDecoder` moves one decoder onto the main bus and MUTES the rest.
Only the second half is easy to get wrong: repointing without muting sums two decodes into the
same outs, which sounds like a broken decode rather than like two decoders.

`test_chain.scd` — runtime synth chains. `\link` is the fourth offer key and it is *plumbing*:
one direct write to a private bus, no gain slot, and a width the def has to
declare because there is no `~sends` entry behind a chain bus. `from:` accepting a NUMBER is the
mirror image on the read side. Both ends default to bus **−1**, which is not a bus: they clamp and
mute, because bus 0 is hardware output 0 and an unwired stage must be silent rather than arriving
at a speaker. Section 4 is the one that needed a server: freeing a group reports `/n_end` for every
child **and for the group node itself**, both when freed explicitly and when a stage's
`doneAction: 14` frees it — the client side owns a chain's buses against the group, so a quiet
cascade would leak a slot per chain with nothing to say why.

`test_send_stage.scd` — the send bodies (`synths/send.scd`, `synths/sendDup.scd`), on a real server. `send<W>` copies W
channels to a W-wide bus, `sendDup<W>` copies ONE channel across a W-wide bus (its `inChans` is the
*output* width); both are ordinary `~synthDefs` entries, nothing is generated. Checks levels read off
DC recordings, `amp` defaulting to 0, an unset `out` writing nothing to hardware, `out_widths`
recording both families at their output width, and that the removed things throw: a
`stage: \send` `~stages` entry, an `aux:` offer, an `auxBus:` `~sends` entry.

`test_renders.scd` — spatialisation as config. A def offers its raw signal as `out:` and names
no array, format, method or bus; a pan body (`panLinear`/`panRing`/`panVbap`/`hoaEncode`) built from a
`~synthDefs` entry that carries the geometry (`speakers:`/`order:`) places it, and a `~nodes`
`render: ( def:, to:, pos: )` wires a source through it. Section 1 asserts every removed form
throws and names its replacement (the `render:`/`aux:` offers, `~renders`/`renders:`, gain slots,
`~stages`); then that the entry's geometry sets the widths the def announces (one body file, several
geometries), that a bad entry is caught while the def compiles, `startNodes` refusing a width that
does not fit or a def that is not a pan body, and — functionally, with real audio — the level reaching
each channel. Also a rendering declaring `order:` below its destination's writing a **prefix** of an
ambisonic bus (refused against a non-ambisonic one, or a width that is not that order).

`test_render_stage.scd` — the chain with a real signal: a 300 Hz sine body → pan body, both recorded
off their buses and nulled against `gain * source` per channel (static positions on `panLinear`,
`panVbap`, `hoaEncode`; a swept `pos` mapped onto an audio-rate ramp; a 2-input pan equal to the two
mono placements summed). A pan stage with `out` left at -1 writes nothing to hardware.

`test_hoa.scd` — ambisonics end to end: `hoaEncode` → an ambisonic `~sends` destination → a
def built from a `body: \hoaDecode` `~synthDefs` entry → speaker bus, with the encoder
checked against the N3D/ACN maths and the decoder against `matrix · b`; azimuth landing on the right speaker at 0/90/180/−90°, the first-order
opposite-speaker leak that proves the decode is still ambisonic, two decoders rendering
one B-format, and order 3 measured **against order 1 on the same array** rather than
against a threshold someone once read off this machine. Its own file, like `test_vbap`.
Note what it does *not* need: ATK's two "kernels/matrices not installed" warnings are
irrelevant — they back the FOA file-based decoders, and this suite passing with both on
screen is the evidence.

`probe_hoa_w.scd` — is harmonic 0 (W) the source at unity, independent of direction?
`granubuf`'s B-format-reverb tap reads W (`sig[0]`) rather than `sig.sum`, because GranuBuf applies
the encode gains per grain and there is no pre-pan signal to tap. Measures W's gain at six
azimuths (1.0 at every one) and that the sum of all 16 harmonics is direction-dependent, so it
is *not* the source. A probe rather than a test because it backs a comment, not a contract.

`probe_solo_decoder.scd` — does `~soloDecoder` move the render to outs 0.. and **mute** the
other decoder rather than summing with it? Read off the buses, so it catches the failure the
helper exists to prevent: repointing without muting puts two decodes into the same outs, which
sounds like a broken decode rather than like two decoders.

`probe_audio_chain.scd` — also `probe_`, and the only file here that boots the **real**
project (`start_sc_server.scd`, port 9999) and plays every SynthDef through the whole
chain, printing L/R RMS off the actual output buses. It prints numbers rather than
asserting, because the right balance for a def is a musical judgement. Needs port 9999
free. Its header carries the three things that silently produce zeros: the meter must be
at the tail of **group 1** (this server is `clientID` 1, so its default group precedes
group 1 and `Synth.tail(nil, …)` runs *before* the voices), the meter must be validated
against a known signal in the same run, and a chain's `out` must be wired, because a framework-built def's `\out` is -1 (silent)
until something fills it.

**This directory's cautionary tale.** Getting to that one-line fix took a long detour
through a confident, committed, and completely wrong "the VBAP UGen is broken". The
readings behind it came from a faulty measurement, twice. The general lessons are in
`CLAUDE.md` under "measuring the server without fooling yourself"; the two that bite
hardest here:

- **Validate the instrument in the same run, through the same path, before trusting it.**
  Both pan test files now open with a known-answer assertion. An earlier version used
  `RunningMax` and quietly reported `0.0` for a plain `SinOsc`.
- **A dead server does not stop the readings.** An `OSCFunc` holds its last value, so
  after scsynth exits the numbers keep arriving and keep looking plausible. A whole
  "A vs B" comparison was written up from a B block that never ran. Assert
  `s.serverRunning` beside each reading, or give each variant its own process.
