/*
============================================================================
How far does IndexInBetween.ar scan?  (characterization test)

PhraseLib's makeXYParam reads breakpoints as
    index = IndexInBetween.ar(xBuf, driver.phase);
    sig   = IndexL.ar(yBuf, index);

lib/sc.lua's get_pool_buffer() writes into a pre-allocated 128-frame pool slot
without resizing it, so a table of 2 values lives in a buffer of 128 frames.
This test pins down what the UGen does with the other 126.

Assertions come in two kinds. PASS lines assert correct behavior. HAZARD lines
assert that a known defect is STILL PRESENT -- read those as red. A HAZARD that
stops holding turns into a FAIL, because it means the defect was fixed or
SuperCollider changed under us. See docs/sc-sequencing-plan.md item 1.

Numbers are taken from proj/sc-dev/sc-1.lua:54's live sineSlider spawn.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var xShort, yShort, xTerm, yTerm, xRecycled, yRecycled, xTerm10, yTerm10;
        var idx, val, dur = 0.2;
        var oldX, oldY;

        // ------------------------------------------------------------------
        // Setup
        // ------------------------------------------------------------------

        // (a) Fresh pool slot written with 2 values, as get_pool_buffer does.
        xShort = Buffer.alloc(s, 128, 1);
        yShort = Buffer.alloc(s, 128, 1);
        s.sync;
        xShort.setn(0, [0.0, 0.5]);
        yShort.setn(0, [12500, 100]);
        s.sync;

        // (b) The proposed fix: an x value past the maximum phase.
        xTerm = Buffer.alloc(s, 128, 1);
        yTerm = Buffer.alloc(s, 128, 1);
        s.sync;
        xTerm.setn(0, [0.0, 0.5, 1.001]);
        yTerm.setn(0, [12500, 100, 100]);
        s.sync;

        // (c) A recycled slot: a longer table partly overwritten by a shorter
        //     one, which is what the blind ring pool produces.
        oldX = [0.0, 0.05, 0.0639, 0.158, 0.232, 0.289, 0.336, 0.41, 1.0];
        oldY = [10, 20, 30, 40, 50, 60, 70, 80, 90];
        xRecycled = Buffer.alloc(s, 128, 1);
        yRecycled = Buffer.alloc(s, 128, 1);
        s.sync;
        xRecycled.setn(0, oldX);
        yRecycled.setn(0, oldY);
        s.sync;
        xRecycled.setn(0, [0.0, 0.5]);
        yRecycled.setn(0, [12500, 100]);
        s.sync;

        // ------------------------------------------------------------------
        // 1. Lookups inside the written data are correct.
        // ------------------------------------------------------------------
        idx = ~render.(dur, { IndexInBetween.ar(xShort.bufnum, Line.ar(0, 1, dur)) });

        ~near.("in range: phase 0.25 is halfway between x[0]=0 and x[1]=0.5 -> index 0.5",
            ~at.(idx, 0.25), 0.5, 0.05);

        // ------------------------------------------------------------------
        // 2. The scan is sized by BufFrames, not by how much was written.
        // ------------------------------------------------------------------
        // Asserted as correct-per-spec, not as a defect: IndexInBetween sizes
        // its scan from BufFrames and has no way to know how much was written.
        // Sections 2-4 measure what an UNTERMINATED table therefore does --
        // input lib/sc.lua does not produce, since sc_lib.env terminates on
        // expansion. They are why it has to.
        ~eq.("out of range: index runs to the END OF THE BUFFER (127), not to "
             "the end of the 2 written values",
            ~at.(idx, 0.75), 127, 0.5);

        ~note.("index at phase 0.60 / 0.75 / 0.99 = "
            ++ ~at.(idx, 0.60) ++ " / " ++ ~at.(idx, 0.75) ++ " / " ++ ~at.(idx, 0.99));

        // ------------------------------------------------------------------
        // 3. What the synth hears on a FRESH slot: the parameter collapses,
        //    because it ends up reading yBuf[127], which /b_alloc zeroed.
        // ------------------------------------------------------------------
        val = ~render.(dur, {
            IndexL.ar(yShort.bufnum,
                IndexInBetween.ar(xShort.bufnum, Line.ar(0, 1, dur)))
        });

        ~near.("fresh slot: phase 0.0 is correct (12500 Hz)", ~at.(val, 0.0), 12500, 50);
        ~eq.("unterminated on a fresh slot: past the last x, freq collapses to 0 "
             "(reads the zeroed tail)",
            ~at.(val, 0.75), 0, 1);

        // ------------------------------------------------------------------
        // 4. What the synth hears on a RECYCLED slot: the lookup follows the
        //    PREVIOUS occupant's breakpoints into the previous occupant's
        //    values. No error, no silence -- a different, plausible envelope.
        //
        //    Worked example for phase 0.75: after the short write, xBuf reads
        //    [0, 0.5, 0.0639, 0.158, ...] -- no longer ascending. The scan
        //    finds no value >= 0.75 until oldX[8] = 1.0, so the index lands
        //    between 7 and 8: (0.75-0.41)/(1.0-0.41) = 0.576 -> index 7.576,
        //    and IndexL interpolates oldY[7]=80 to oldY[8]=90 -> 85.76.
        // ------------------------------------------------------------------
        val = ~render.(dur, {
            IndexL.ar(yRecycled.bufnum,
                IndexInBetween.ar(xRecycled.bufnum, Line.ar(0, 1, dur)))
        });

        ~eq.("unterminated on a recycled slot: freq follows the PREVIOUS table "
             "(predicted 85.76)",
            ~at.(val, 0.75), 85.76, 0.5);

        ~note.("recycled slot, freq at phase 0.60 / 0.99 = "
            ++ ~at.(val, 0.60) ++ " / " ++ ~at.(val, 0.99));

        // ------------------------------------------------------------------
        // 5. The fix: one extra breakpoint past max phase (phase is clipped
        //    to 0..1 in PhraseLib.scd:75) makes the scan terminate inside the
        //    written data, giving hold-last-value semantics.
        // ------------------------------------------------------------------
        val = ~render.(dur, {
            IndexL.ar(yTerm.bufnum,
                IndexInBetween.ar(xTerm.bufnum, Line.ar(0, 1, dur)))
        });

        ~near.("terminated: phase 0.0 -> 12500 Hz", ~at.(val, 0.0), 12500, 50);
        ~near.("terminated: phase 0.75 holds 100 Hz", ~at.(val, 0.75), 100, 5);
        ~near.("terminated: phase 0.99 holds 100 Hz", ~at.(val, 0.99), 100, 5);

        // ------------------------------------------------------------------
        // 6. Is a terminator of exactly 1.0 enough? This matters because
        //    sc-1.lua:58 sends ampTimeBuf = {0.0, 0.5, 1.0}, and whether that
        //    envelope is correct is the difference between the current show
        //    sounding right and sounding wrong.
        //    Phase is clipped to 0..1 (PhraseLib.scd:75), so phase CAN reach
        //    exactly 1.0 -- the interesting case is the very last sample.
        // ------------------------------------------------------------------
        xTerm10 = Buffer.alloc(s, 128, 1);
        yTerm10 = Buffer.alloc(s, 128, 1);
        s.sync;
        xTerm10.setn(0, [0.0, 0.5, 1.0]);
        yTerm10.setn(0, [0.7, 0.5, 0.0]);       // sc-1.lua's ampValBuf
        s.sync;

        val = ~render.(dur, {
            IndexL.ar(yTerm10.bufnum,
                IndexInBetween.ar(xTerm10.bufnum, Line.ar(0, 1, dur)))
        });

        ~near.("terminator 1.0: phase 0.25 -> 0.6 (halfway 0.7 to 0.5)",
            ~at.(val, 0.25), 0.6, 0.02);
        ~near.("terminator 1.0: phase 0.75 -> 0.25 (halfway 0.5 to 0.0)",
            ~at.(val, 0.75), 0.25, 0.02);
        ~near.("terminator 1.0: phase 0.99 stays on the table (near 0.0)",
            ~at.(val, 0.99), 0.0, 0.02);

        ~note.("value at the very last sample (phase 1.0) = " ++ val[val.size - 1]);

        [xShort, yShort, xTerm, yTerm, xRecycled, yRecycled, xTerm10, yTerm10].do(_.free);
        s.sync;

        ~report.("IndexInBetween scan range");
    };
});
