/*
============================================================================
Can /b_setn tear against a UGen reading the same buffer?

This decides whether a per-voice routing buffer can be REWRITTEN IN PLACE
(one slot per voice for its lifetime) or whether each update must go to a
fresh slot (which is what lib/sc.lua does today, and what burns the ring).

Method: a buffer holds 5 identical values, read by 5 Index.kr and summed.
The language alternates writing all-1s and all-2s as fast as it can. Every
recorded sample must be exactly 5.0 or 10.0. Anything in between means the
UGen saw a half-written buffer.

See docs/sc-sequencing-plan.md item 2.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var nSends = 5, writes = 400, dur = 1.0;
        var ctlBuf, recBuf, arr = nil;
        var torn, distinct, minV, maxV, ctlFrames;

        // Record at CONTROL rate: one value per block, no interpolation.
        // (An earlier version used K2A.ar and RecordBuf.ar, whose linear
        // interpolation between blocks manufactures blockSize+1 distinct
        // values per transition and looks exactly like tearing.)
        ctlFrames = (dur * s.sampleRate / s.options.blockSize).ceil.asInteger;

        ctlBuf = Buffer.alloc(s, 128, 1);
        recBuf = Buffer.alloc(s, ctlFrames, 1);
        s.sync;
        ctlBuf.setn(0, Array.fill(nSends, 1.0));
        s.sync;

        // Sum of N separate Index.kr reads -- the same shape as
        // ~synthOutputWrapper's per-send lookup.
        {
            var sum = (0 .. nSends - 1).collect({ |i|
                Index.kr(ctlBuf.bufnum, i)
            }).sum;
            RecordBuf.kr(sum, recBuf, loop: 0, doneAction: 2);
            Silent.ar(1)
        }.play;

        0.05.wait;

        // Hammer the buffer while it is being read.
        writes.do { |i|
            ctlBuf.setn(0, Array.fill(nSends, (i % 2) + 1.0));
            0.002.wait;
        };

        (dur - (writes * 0.002) + 0.2).max(0.2).wait;

        recBuf.loadToFloatArray(action: { |a| arr = a });
        while { arr.isNil } { 0.05.wait };

        // Ignore the leading zeros before the synth started writing.
        arr = arr.select({ |v| v > 0.001 });

        minV = arr.minItem;
        maxV = arr.maxItem;
        distinct = arr.collect({ |v| v.round(0.001) }).asSet.size;

        // A torn read means some value strictly between 5 and 10.
        torn = arr.select({ |v| (v > 5.05) and: { v < 9.95 } });

        ~note.("recorded" + arr.size + "samples, min" + minV + "max" + maxV
            + "distinct values" + distinct);

        ~ok.("saw both all-1s (5.0) and all-2s (10.0), so writes really landed "
             "during recording",
            (minV < 5.05) and: { maxV > 9.95 },
            "min" + minV + "max" + maxV);

        ~ok.("no torn reads: every sample is a complete 5-value snapshot",
            torn.size == 0,
            torn.size.asString ++ " samples fell between 5.0 and 10.0, e.g. "
                ++ torn[0..4].asString);

        [ctlBuf, recBuf].do(_.free);
        s.sync;

        ~report.("b_setn atomicity");
    };
});
