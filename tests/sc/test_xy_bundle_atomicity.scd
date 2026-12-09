/*
============================================================================
Are two /b_setn messages in one bundle seen together by a reading UGen?

This is the last prerequisite for rewriting envelope buffers IN PLACE
(docs/sc-sequencing-plan.md item 2, fix 1). PhraseLib's makeXYParam reads a
breakpoint pair:

    index = IndexInBetween.ar(xBuf, phase);
    sig   = IndexL.ar(yBuf, index);

x and y live in SEPARATE buffers written by SEPARATE /b_setn messages. Even
though each write is individually atomic (test_bsetn_atomicity.scd), the PAIR
is only safe if both land before the next control block -- otherwise a swap
can be read as new-x-against-old-y, which is a wrong lookup, not a blend.

Method: pick two states whose four possible pairings are all distinct.

    phase is held at 0.5.

    state A:  x = [0, 0.25, 1.0]   y = [10, 20, 30]
              index = 1 + (0.5-0.25)/(1.0-0.25) = 1.333  ->  23.33
    state B:  x = [0, 0.75, 1.0]   y = [1000, 2000, 3000]
              index = (0.5-0)/(0.75-0)          = 0.667  ->  1666.67

    mismatch xA+yB: index 1.333 -> between 2000 and 3000  ->  2333.33
    mismatch xB+yA: index 0.667 -> between 10 and 20      ->  16.67

Both tables are length 3 and both terminate at 1.0, so the stale-tail effect
of item 1 cannot contaminate this measurement. Phase avoids sitting exactly on
a breakpoint, so no result depends on a boundary tie.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var xBuf, yBuf, recBuf;
        var xA, yA, xB, yB, expectA = 23.3333, expectB = 1666.6667;
        var writes = 400, dur = 1.0, ctlFrames;
        var runOnce, bundled, separate;

        xA = [0.0, 0.25, 1.0];  yA = [10, 20, 30];
        xB = [0.0, 0.75, 1.0];  yB = [1000, 2000, 3000];

        ctlFrames = (dur * s.sampleRate / s.options.blockSize).ceil.asInteger;

        xBuf = Buffer.alloc(s, 128, 1);
        yBuf = Buffer.alloc(s, 128, 1);
        s.sync;

        /*
         * Hammers the pair while recording the resolved value at control rate.
         * `send` receives the two /b_setn messages and decides how to deliver
         * them. Returns the recorded FloatArray with leading silence trimmed.
         */
        runOnce = { |send|
            var arr = nil;

            xBuf.setn(0, xA); yBuf.setn(0, yA);
            s.sync;

            recBuf = Buffer.alloc(s, ctlFrames, 1);
            s.sync;

            {
                var sig = IndexL.kr(yBuf.bufnum,
                    IndexInBetween.kr(xBuf.bufnum, DC.kr(0.5)));
                RecordBuf.kr(sig, recBuf, loop: 0, doneAction: 2);
                Silent.ar(1)
            }.play;

            0.05.wait;

            writes.do { |i|
                if(i.even) {
                    send.value(xBuf.setnMsg(0, xB), yBuf.setnMsg(0, yB));
                } {
                    send.value(xBuf.setnMsg(0, xA), yBuf.setnMsg(0, yA));
                };
                0.002.wait;
            };

            0.3.wait;
            recBuf.loadToFloatArray(action: { |a| arr = a });
            while { arr.isNil } { 0.05.wait };
            recBuf.free;

            arr.select({ |v| v > 0.001 })
        };

        // ------------------------------------------------------------------
        // 1. Both writes in ONE bundle -- what lib/sc.lua actually does, since
        //    every /b_setn for a tick goes into the same MapOSC bundle.
        // ------------------------------------------------------------------
        bundled = runOnce.({ |mx, my| s.sendBundle(nil, mx, my) });

        bundled = bundled.select({ |v|
            ((v - expectA).abs > 0.5) and: { (v - expectB).abs > 5 }
        });

        ~note.("bundled: " ++ bundled.size ++ " mismatched samples"
            ++ if(bundled.size > 0, { ", e.g. " ++ bundled[0..4].asString }, { "" }));

        ~ok.("bundled x/y writes are never read as a mismatched pair",
            bundled.size == 0,
            bundled.size.asString ++ " samples were neither 23.33 nor 1666.67");

        // ------------------------------------------------------------------
        // 2. Control: the same writes as two SEPARATE messages. Informational
        //    only -- whether a mismatch is observed depends on timing, so
        //    asserting on it would be flaky. The number is what matters: if it
        //    is non-zero, bundling is load-bearing and not merely tidy.
        // ------------------------------------------------------------------
        separate = runOnce.({ |mx, my| s.sendMsg(*mx); s.sendMsg(*my) });

        separate = separate.select({ |v|
            ((v - expectA).abs > 0.5) and: { (v - expectB).abs > 5 }
        });

        ~note.("separate messages: " ++ separate.size ++ " mismatched samples"
            ++ if(separate.size > 0, { ", e.g. " ++ separate[0..4].asString }, { "" }));

        ~note.("if that count is > 0, bundling is what makes in-place envelope "
               "swaps safe; if it is 0, separate sends happen to be safe too");

        [xBuf, yBuf].do(_.free);
        s.sync;

        ~report.("x/y bundle atomicity");
    };
});
