/*
============================================================================
synths/lookupTable.scd: maps an index onto a value read from a table
buffer. Each case feeds an index into the body's inlet (DC on a bus) and reads
its audio output back through A2K onto a control bus.

Sections:
  0. known answer: the reader returns a constant 0.25 sent to it.
  1. normalized 1: 0.0 -> 101, 0.3 -> 102, 0.99 -> 104, 1.0 wrap -> 101, clamp -> 104.
  2. entry number (normalized 0, the default): 2 -> 103, 2.6 -> 104, 5 wrap -> 102, 5 clamp -> 104, -1 wrap -> 104.
  3. count 0 -> 0.
  4. nothing on the inlet: index 0, the first entry.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.waitForBoot({
    fork {
        var vals, tableBuf, cb, ab, ib, g, read, check;

        ~ppInit.(( main: ( chans: 2, azim: [30, -30] ) ));
        ~ppBuild.([ ( name: \lookupTable, body: \lookupTable, inChans: 1 ) ]);

        SynthDef(\t_rd, { |bus = 0, c = 0| Out.kr(c, A2K.kr(In.ar(bus, 1))) }).add;
        SynthDef(\t_dc, { |out = 0, val = 0| Out.ar(out, DC.ar(val)) }).add;
        // Buffer.sendCollection: alloc-then-fill can leave zeros
        vals = [101, 102, 103, 104];
        tableBuf = Buffer.sendCollection(s, vals);
        cb = Bus.control(s, 1);
        ab = Bus.audio(s, 1);
        ib = Bus.audio(s, 1);
        s.sync;
        g = Group(1700, \addToTail);
        s.sync;

        // spawns `def` with args, returns the value read off ab (via cb). A
        // non-nil `feed` is written as DC onto ib, which `def` reads as its `in`
        // (the feeder is added to the head after it, so it runs first).
        read = { |def, args, feed|
            var v = nil, src, m, dc;
            src = Synth(def, [\out, ab.index] ++ args, g, \addToHead);
            if (feed.notNil) { dc = Synth(\t_dc, [\out, ib.index, \val, feed], g, \addToHead) };
            m = Synth(\t_rd, [\bus, ab.index, \c, cb.index], g, \addToTail);
            0.15.wait;
            cb.getn(1, { |r| v = r[0] });
            while { v.isNil } { 0.02.wait };
            src.free; m.free; if (dc.notNil) { dc.free };
            v
        };
        // `index` is lookupTable's INLET, not a control: it is fed through ib
        check = { |name, args, want|
            var a = args.asEvent, index = a.removeAt(\index), got;
            got = read.(\lookupTable, [\tableBuf, tableBuf.bufnum, \in, ib.index] ++ a.asKeyValuePairs, index);
            ~ok.(name ++ " (got " ++ got ++ ")", (got - want).abs < 1e-4);
        };

        ~eq.("known answer: reader returns a constant 0.25", read.(\t_dc, [\val, 0.25]), 0.25, 1e-6);

        check.("normalized 0.0 -> 101", [\count, 4, \normalized, 1, \index, 0.0], 101);
        check.("normalized 0.3 -> 102", [\count, 4, \normalized, 1, \index, 0.3], 102);
        check.("normalized 0.99 -> 104", [\count, 4, \normalized, 1, \index, 0.99], 104);
        check.("normalized 1.0 wrap -> 101", [\count, 4, \normalized, 1, \index, 1.0, \wrap, 1], 101);
        check.("normalized 1.0 clamp -> 104", [\count, 4, \normalized, 1, \index, 1.0, \wrap, 0], 104);

        check.("entry 2 -> 103", [\count, 4, \index, 2], 103);
        check.("entry 2.6 -> 104", [\count, 4, \index, 2.6], 104);
        check.("entry 5 wrap -> 102", [\count, 4, \index, 5, \wrap, 1], 102);
        check.("entry 5 clamp -> 104", [\count, 4, \index, 5, \wrap, 0], 104);
        check.("entry -1 wrap -> 104", [\count, 4, \index, -1, \wrap, 1], 104);

        check.("count 0 -> 0", [\count, 0, \index, 0.5], 0);

        ~eq.("unconnected inlet reads 0 -> first entry",
            read.(\lookupTable, [\tableBuf, tableBuf.bufnum, \count, 4]), 101, 1e-4);

        ~ok.("scsynth survived", s.serverRunning);
        ~report.("lookup_table", 14);
    };
});
