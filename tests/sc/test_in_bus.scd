/*
============================================================================
In.ar's BUS may be a UGen; its numChannels may not.

That asymmetry is what the whole pull side is built on: ~synthInputWrapper
bakes the width in and leaves the bus as a control, so a spawned filter is
pointed at spawn time and can be moved while it runs.

Promoted from probe_in_bus.scd once routeInput started depending on it.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;
s.waitForBoot({
    fork {
        var cb, reader, read, busBuf;
        // Two sources on known buses.
        { Out.ar(20, DC.ar(0.25)) }.play; 
        { Out.ar(22, DC.ar(0.75)) }.play;
        s.sync; 0.3.wait;

        cb = Bus.control(s, 1);
        read = { var v = nil; 0.3.wait; cb.get({ |x| v = x });
                 while { v.isNil } { 0.05.wait }; v.round(0.0001) };

        // 1. Can In.ar's BUS be a control? (numChannels cannot -- measured earlier.)
        reader = SynthDef(\rdCtl, { Out.kr(cb, A2K.kr(In.ar(\in.kr(20), 1))) }).add;
        s.sync;
        reader = Synth(\rdCtl, [], 1, \addToTail);
        ~eq.("control bus arg: reads bus 20", read.(), 0.25);
        reader.set(\in, 22);
        ~eq.("...and follows a /n_set to bus 22", read.(), 0.75);
        reader.free;

        // 2. ...and can it come from a BUFFER, the gain-slot way (outAmpBuf)?
        busBuf = Buffer.sendCollection(s, [20, 22]);
        s.sync;
        SynthDef(\rdBuf, {
            Out.kr(cb, A2K.kr(In.ar(Index.kr(\busBuf.kr(0), \idx.kr(0)), 1)))
        }).add;
        s.sync;
        reader = Synth(\rdBuf, [\busBuf, busBuf.bufnum], 1, \addToTail);
        ~eq.("buffer-indexed bus: idx 0 -> bus 20", read.(), 0.25);
        reader.set(\idx, 1);
        ~eq.("...and idx 1 -> bus 22, live", read.(), 0.75);
        reader.free;

        ~report.("In.ar bus modulation", 4);
    };
});
