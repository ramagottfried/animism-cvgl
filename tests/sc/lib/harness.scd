/*
============================================================================
Minimal test harness for headless sclang tests.

Loaded by every test file via:
    (thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

Provides plain interpreter functions (no class file, no recompile needed):

    ~ok(name, cond, detail)        assert truthy
    ~eq(name, got, want, tol)      assert numeric equality within tol
    ~near(name, got, want, tol)    alias of ~eq with a louder default tol
    ~hazard(name, cond, detail)    assert that KNOWN-BROKEN behavior is present
    ~hazardEq(name, got, want, tol)  numeric form of ~hazard
    ~note(text)                    informational line, not an assertion
    ~render(dur, func)             run an .ar graph for dur seconds and return
                                   its output as a FloatArray (sample rate)
    ~at(arr, phase)                sample a rendered array at 0..1 phase
    ~report(suiteName)             post summary and exit 0 (pass) / 1 (fail)

THREE OUTCOMES, not two:

    PASS      an assertion of CORRECT behavior held.
    HAZARD    an assertion of KNOWN-BROKEN behavior held -- the defect is still
              there. Does NOT fail the run; it is a measurement backing up
              docs/sc-sequencing-plan.md. Read these as red, not green.
    FAIL      a PASS assertion broke, OR a HAZARD assertion no longer holds.
              The latter means the defect was fixed or SuperCollider changed:
              real news either way, so update the test and the plan doc.

Tests are written as `fork { ... ~report.("name") }` because ~render waits.
============================================================================
*/

// The SuperCollider repo the tests load the framework and synth bodies from.
// SC_ROOT points a run at another checkout.
~scRoot = "SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath;

~pass = 0;
~fail = 0;
~hazards = 0;

~note = { |text|
    ("         . " ++ text).postln;
};

~ok = { |name, cond, detail|
    if(cond) {
        ~pass = ~pass + 1;
        ("  PASS     " ++ name).postln;
    } {
        ~fail = ~fail + 1;
        ("  FAIL     " ++ name ++ if(detail.notNil, { "   -- " ++ detail }, { "" })).postln;
    };
    cond
};

~eq = { |name, got, want, tol = 1e-6|
    ~ok.(name, (got - want).abs <= tol, "got" + got + "expected" + want + "+/-" + tol)
};

~near = { |name, got, want, tol = 0.01|
    ~eq.(name, got, want, tol)
};

/*
 * Asserts that a defect is STILL PRESENT. Prints HAZARD and does not fail the
 * run. If the broken behavior is gone, that is a FAIL -- it means someone fixed
 * it (update the test) or SuperCollider changed under us (investigate).
 */
~hazard = { |name, cond, detail|
    if(cond) {
        ~hazards = ~hazards + 1;
        ("  HAZARD   " ++ name).postln;
    } {
        ~fail = ~fail + 1;
        ("  FAIL     " ++ name ++ " -- the known defect is GONE; update this test"
            ++ if(detail.notNil, { "   -- " ++ detail }, { "" })).postln;
    };
    cond
};

~hazardEq = { |name, got, want, tol = 0.01|
    ~hazard.(name, (got - want).abs <= tol, "got" + got + "expected" + want + "+/-" + tol)
};

/*
 * Renders an audio-rate graph to a buffer and returns the samples.
 * `func` takes no arguments and returns a single-channel .ar signal.
 * Must be called from inside a Routine (fork).
 */
~render = { |dur, func|
    var frames = (dur * s.sampleRate).ceil.asInteger;
    var buf = Buffer.alloc(s, frames, 1);
    var arr = nil;
    var synth;

    s.sync;

    synth = {
        var sig = func.value;
        RecordBuf.ar(sig, buf, loop: 0, doneAction: 2);
        Silent.ar(1)          // keep the graph silent; we only want the buffer
    }.play;

    (dur + 0.3).wait;

    buf.loadToFloatArray(action: { |a| arr = a });
    while { arr.isNil } { 0.05.wait };

    buf.free;
    arr
};

/* Samples a rendered array at a normalized 0..1 position. */
~at = { |arr, phase|
    arr[(phase * (arr.size - 1)).round.asInteger.clip(0, arr.size - 1)]
};

/*
 * `expected` is optional but strongly worth passing: it guards against an
 * assertion that never RAN, which otherwise reads as a clean pass.
 *
 * That is not hypothetical. sclang discards a pending call frame when an
 * exception is thrown and caught deep inside one of its arguments -- so
 *
 *     ~ok.("name", tryHelper.({ thing.that.throws }).contains("x"));
 *
 * can evaluate the condition correctly, catch the error correctly, and then
 * never call ~ok at all, printing nothing and failing nothing. Measured: it
 * happens once the throw is two Event-dispatch frames deep, and not at one.
 * The fix at the call site is to sequence rather than nest --
 *
 *     msg = tryHelper.({ thing.that.throws });
 *     ~ok.("name", msg.contains("x"));
 *
 * -- and the fix here is to notice when a suite quietly shrinks.
 */
~report = { |suiteName, expected|
    var total = ~pass + ~hazards + ~fail;
    "".postln;
    if(expected.notNil and: { total != expected }) {
        ~fail = ~fail + 1;
        ("  FAIL     " ++ total ++ " assertions ran but " ++ expected
            ++ " were expected -- one did not execute at all. See the note above"
            ++ " ~report in lib/harness.scd.").postln;
    };
    ("---- " ++ suiteName ++ ": "
        ++ ~pass ++ " passed, "
        ++ ~hazards ++ " hazards confirmed, "
        ++ ~fail ++ " failed ----").postln;
    if(~hazards > 0) {
        ("     " ++ ~hazards ++ " known defect(s) still present -- see "
            ++ "docs/sc-sequencing-plan.md").postln;
    };
    "".postln;
    if(~fail > 0) { 1.exit } { 0.exit };
};
