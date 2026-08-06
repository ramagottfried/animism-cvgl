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
defect(s) still confirmed present` — not "all passed". The suite goes fully green
only once the defects in the plan doc are actually fixed and their assertions are
flipped from `~hazard` to `~ok`.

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

## What is currently measured

`test_buffer_semantics.scd` — `/b_setn` scopes the write, not the buffer: after
writing 2 values into a 128-frame buffer, `numFrames` is still 128 and the
untouched frames keep the previous occupant's data (2 hazards).

`test_index_in_between.scd` — `IndexInBetween.ar` sizes its scan from
`BufFrames`, so a partially-written pool slot is scanned across its leftover
tail. On a fresh slot the parameter collapses to 0; on a recycled slot it follows
the *previous* occupant's breakpoints, giving a different but entirely plausible
envelope (3 hazards). Terminating the x table at 1.0 or 1.001 fixes both.

Both correspond to item 1 of `docs/sc-sequencing-plan.md`, which is written
against these numbers.
