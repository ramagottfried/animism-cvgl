/*
============================================================================
Does /b_setn change a buffer's length?

Background: lib/sc.lua's get_pool_buffer() writes into a pre-allocated
128-frame pool slot with /b_setn bufnum 0 #data ... (M.set_buffer,
lib/sc/core.lua:150). The open question is whether the `count` argument scopes only
the write, or whether the reading UGens somehow see the shorter length.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var buf, tail, head;
        var longTable, shortTable;

        // ------------------------------------------------------------------
        // 1. /b_setn does not resize
        // ------------------------------------------------------------------
        buf = Buffer.alloc(s, 128, 1);
        s.sync;

        buf.setn(0, [0.0, 0.05]);
        s.sync;

        buf.updateInfo({ });
        s.sync;
        0.2.wait;

        ~eq.("buffer keeps its allocated length after a 2-value setn",
            buf.numFrames, 128);

        // ------------------------------------------------------------------
        // 2. Frames past the write are untouched (fresh buffer -> zeros)
        // ------------------------------------------------------------------
        tail = nil;
        buf.getn(0, 8, { |a| tail = a });
        while { tail.isNil } { 0.05.wait };

        ~eq.("frame 0 written", tail[0], 0.0);
        ~eq.("frame 1 written", tail[1], 0.05);
        ~eq.("frame 2 is untouched (fresh alloc -> zero)", tail[2], 0.0);
        ~note.("first 8 frames after writing 2 values: " ++ tail);

        buf.free;

        // ------------------------------------------------------------------
        // 3. Reusing a slot leaves the previous occupant's data in the tail.
        //    This is exactly what the ring pool does when it recycles a slot.
        // ------------------------------------------------------------------
        longTable  = [0.0, 0.05, 0.0639, 0.158, 0.232, 0.289, 0.336, 0.41, 1.0];
        shortTable = [0.0, 0.5];

        buf = Buffer.alloc(s, 128, 1);
        s.sync;

        buf.setn(0, longTable);       // previous occupant
        s.sync;
        buf.setn(0, shortTable);      // new, shorter occupant
        s.sync;

        head = nil;
        buf.getn(0, 9, { |a| head = a });
        while { head.isNil } { 0.05.wait };

        ~note.("slot contents after long-then-short write: " ++ head);
        ~eq.("new data landed in frames 0-1", head[1], 0.5);
        // Both of these are scsynth working as specified -- /b_setn scopes the
        // write, and nothing zeroes what it did not touch. They are asserted
        // because they are the constraint sc_lib.env is built around, not
        // because anything is expected to change.
        ~eq.("frame 2 still holds the PREVIOUS table's value",
            head[2], longTable[2], 1e-4);
        ~ok.("leftover tail is still ascending, so it reads as a valid table",
            head[2] < head[3] and: { head[3] < head[4] },
            "frames 2-4: " ++ head[2..4]);

        ~note.("this is what makes the defect invisible: the leftover is not "
            ++ "garbage, it is a plausible envelope");

        buf.free;
        s.sync;

        ~report.("buffer semantics");
    };
});
