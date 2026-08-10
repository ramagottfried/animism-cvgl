# SuperCollider tests

Headless sclang tests for the server-side assumptions this project relies on —
buffer semantics, UGen behavior in `SeqLib`, and anything else that is easier to
measure than to reason about.

```bash
./tests/sc/run.sh                        # everything
./tests/sc/run.sh test_index_in_between  # one file (.scd optional)
```

Each test boots a real scsynth (a few seconds each), so they run serially. The
runner filters sclang's boot noise down to result lines and exits non-zero if any
file fails.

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
```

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
| `~report.(suiteName)` | post the summary and exit 0 / 1 |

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

Two things that will waste an afternoon otherwise:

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
has to, not an outstanding bug.

`test_bsetn_atomicity.scd` — a `/b_setn` does not tear against a UGen reading the
same buffer, so a pooled slot can be rewritten in place instead of
double-buffered.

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

`test_pan_methods.scd` — what `lib/PanLib.scd` is allowed to assume. The load-bearing
one is that `PanAz` is a **pure per-channel gain**: `PanAz(sig, p)` equals
`sig * PanAz(1, p)` to the sample, which is what makes `ringGains`/`vbapGains` the real panner
rather than a model of it, and is the only reason `granubuf` can pan per grain
through `amps:`. Also that `orientation` 0 (not `PanAz`'s own default of 0.5) is
what puts position 0 *on* channel 0, so `ring` and `linear` agree on units; that a
full circle is `numChans` in channel-index units; and that `width` below 2 drops a
source between speakers into **silence** — the one way to configure `ring` into no
sound. `linear` and `widen` are pure sclang and are checked against the real file
in the same run.

`test_vbap.scd` — the VBAP chain end to end: `~vbapDirections` → `~vbapBuffer` →
`~panLib.vbap`/`vbapGains`, and `widen` over them. Its own file because VBAP can
take scsynth down and `run.sh` gives each file its own process. What it guards: the
speaker buffer **must** come from `~panLib.makeVbapBuffer`, not `VBAPSpeakerArray`'s
`loadToBuffer`. For 2D the latter writes 10 floats per speaker set where the UGen reads
and strides 6, so the plugin counts more sets than exist and reads speaker *indices* out
of neighbouring sets' unread data — an index past the output count writes outside the
array and the server dies. Swap the repack back out and this file stops passing by
crashing, which `run.sh` reports as a timeout.

`probe_vbap.scd` is the by-ear/scope version, deliberately not a `test_` so the glob
skips it.

`probe_audio_chain.scd` — also `probe_`, and the only file here that boots the **real**
project (`start_sc_server.scd`, port 9999) and plays every SynthDef through the whole
chain, printing L/R RMS off the actual output buses. It prints numbers rather than
asserting, because the right balance for a def is a musical judgement. Needs port 9999
free. Its header carries the three things that silently produce zeros: the meter must be
at the tail of **group 1** (this server is `clientID` 1, so its default group precedes
group 1 and `Synth.tail(nil, …)` runs *before* the voices), the meter must be validated
against a known signal in the same run, and `auxAmpBuf` must be a real buffer or
`~synthOutputWrapper` routes the voice nowhere by design.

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
