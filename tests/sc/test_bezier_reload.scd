/*
============================================================================
BezierEnv rebuilds its segment table when its buffer is re-read in place.

What docs/score-curve-buffers-plan.md §4 piece 4 needs: a curve file rewritten
on disk and re-read into its OWN buffer (SampleManager.reload -> /b_allocRead)
reaches a RUNNING node, with no t_reload. The UGen notices through
mSndBufUpdates[bufnum].writes, which the async buffer commands bump.

What the segment table caches is the DURATIONS (segEdges); y values are read
from the buffer every sample regardless. So every case here changes durations:
two flat segments, y = 0 then y = 1, read at phase 0.4. Durations [1, 1] put
the edge at 0.5 (reads 0); [1, 3] put it at 0.25 (reads 1). A stale table
keeps reading 0.

/b_setn writes samples synchronously and bumps nothing, so it is still
invisible to the table -- the case t_reload stays for.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

SynthDef(\bezReloadProbe, { |bus, buf, phase = 0.4, t_reload = 0|
    Out.kr(bus, BezierEnv.kr(phase, buf, t_reload));
}).add;

s.waitForBoot({
    fork {
        var dir = PathName.tmp +/+ "bez_reload_" ++ 1000000.rand;
        var write, seg, reading, m, buf, bus, node, numBefore;

        // Mono float32, temp + rename, as svg-parse-to-data's exporter writes.
        write = { |path, values|
            var sf = SoundFile.new.headerFormat_("WAV").sampleFormat_("float")
                .numChannels_(1).sampleRate_(48000);
            sf.openWrite(path ++ ".tmp");
            sf.writeData(FloatArray.newFrom(values));
            sf.close;
            "mv % %".format((path ++ ".tmp").shellQuote, path.shellQuote).systemCmd;
        };
        // One segment: [duration, x0 y0 x1 y1 x2 y2 x3 y3], flat at y.
        seg = { |dur, y| [dur, 0, y, 1/3, y, 2/3, y, 1, y] };
        reading = {
            var c = Condition.new, r;
            0.05.wait;
            bus.get({ |v| r = v; c.unhang });
            c.hang;
            r
        };

        "mkdir -p %".format(dir.shellQuote).systemCmd;
        s.sync;
        bus = Bus.control(s, 1);

        // ------------------------------------------------------------------
        // 0. Known answer: a straight line y = x reads 0.4 at phase 0.4.
        // ------------------------------------------------------------------
        write.(dir +/+ "line.wav", [1, 0, 0, 1/3, 1/3, 2/3, 2/3, 1, 1]);
        write.(dir +/+ "two.wav", seg.(1, 0) ++ seg.(1, 1));
        m = SampleManager(dir, s, checkRates: false);
        s.sync;
        node = Synth(\bezReloadProbe, [\bus, bus, \buf, m.at(\line)]);
        s.sync;
        ~ok.("server running (0)", s.serverRunning);
        ~eq.("line reads phase", reading.(), 0.4, 1e-5);
        node.free;

        // ------------------------------------------------------------------
        // 1. A running node, durations [1, 1]: phase 0.4 is in segment 0.
        // ------------------------------------------------------------------
        buf = m.at(\two);
        numBefore = buf.bufnum;
        node = Synth(\bezReloadProbe, [\bus, bus, \buf, buf]);
        s.sync;
        ~ok.("server running (1)", s.serverRunning);
        ~eq.("[1,1] reads segment 0", reading.(), 0, 1e-6);

        // ------------------------------------------------------------------
        // 2. Same-size re-read, durations [1, 3], NO t_reload: segment 1.
        // ------------------------------------------------------------------
        write.(dir +/+ "two.wav", seg.(1, 0) ++ seg.(3, 1));
        m.reload(\two);
        s.sync;
        ~ok.("server running (2)", s.serverRunning);
        ~ok.("reload keeps the bufnum", m.at(\two).bufnum == numBefore);
        ~eq.("re-read reaches the running node", reading.(), 1, 1e-6);

        // ------------------------------------------------------------------
        // 3. Different-size re-read (three segments): still the same node.
        //    Durations [1, 1, 2]: edges 0.25, 0.5 -> phase 0.4 in segment 1.
        // ------------------------------------------------------------------
        write.(dir +/+ "two.wav", seg.(1, 0) ++ seg.(1, 0.5) ++ seg.(2, 1));
        m.reload(\two);
        s.sync;
        ~ok.("server running (3)", s.serverRunning);
        ~eq.("resized re-read reaches it", reading.(), 0.5, 1e-6);

        // ------------------------------------------------------------------
        // 4. /b_setn bumps no counter: durations change, the table does not
        //    until t_reload. Segment 0's duration to 6, [6, 1, 2]: the first
        //    edge moves to 2/3, so phase 0.4 reads 0 once rebuilt.
        // ------------------------------------------------------------------
        s.sendMsg(\b_setn, buf.bufnum, 0, 1, 6);
        s.sync;
        ~ok.("server running (4)", s.serverRunning);
        ~eq.("b_setn alone leaves the table stale", reading.(), 0.5, 1e-6);
        node.set(\t_reload, 1);
        s.sync;
        ~eq.("t_reload rebuilds it", reading.(), 0, 1e-6);

        node.free;
        bus.free;
        m.freeAll;
        "rm -rf %".format(dir.shellQuote).systemCmd;
        ~report.("BezierEnv reload", 12);
    };
});
