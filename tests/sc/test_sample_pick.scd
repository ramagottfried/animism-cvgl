/*
============================================================================
synths/samplePick.scd: maps an index onto a buffer NUMBER read from a list
buffer. Each case spawns the body with an `index` and reads its audio output
back through A2K onto a control bus.

Sections:
  0. known answer: the reader returns a constant 0.25 sent to it.
  1. normalized: 0.0 -> 101, 0.3 -> 102, 0.99 -> 104, 1.0 wrap -> 101, clamp -> 104.
  2. entry number: 2 -> 103, 2.6 -> 104, 5 wrap -> 102, 5 clamp -> 104, -1 wrap -> 104.
  3. count 0 -> 0.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.waitForBoot({
    fork {
        var ids, idsBuf, cb, ab, g, read, check;

        ~ppInit.(( main: ( chans: 2, azim: [30, -30] ) ));
        ~ppBuild.([ ( name: \samplePick, body: \samplePick, inChans: 1 ) ]);

        SynthDef(\t_rd, { |bus = 0, c = 0| Out.kr(c, A2K.kr(In.ar(bus, 1))) }).add;
        SynthDef(\t_dc, { |out = 0, val = 0| Out.ar(out, DC.ar(val)) }).add;
        // Buffer.sendCollection: alloc-then-fill can leave zeros
        ids = [101, 102, 103, 104];
        idsBuf = Buffer.sendCollection(s, ids);
        cb = Bus.control(s, 1);
        ab = Bus.audio(s, 1);
        s.sync;
        g = Group(1700, \addToTail);
        s.sync;

        // spawns `def` with args, returns the value read off ab (via cb)
        read = { |def, args|
            var v = nil, src, m;
            src = Synth(def, [\out, ab.index] ++ args, g, \addToHead);
            m = Synth(\t_rd, [\bus, ab.index, \c, cb.index], g, \addToTail);
            0.15.wait;
            cb.getn(1, { |r| v = r[0] });
            while { v.isNil } { 0.02.wait };
            src.free; m.free;
            v
        };
        check = { |name, args, want|
            var got = read.(\samplePick, [\idsBuf, idsBuf.bufnum] ++ args);
            ~ok.(name ++ " (got " ++ got ++ ")", (got - want).abs < 1e-4);
        };

        ~eq.("known answer: reader returns a constant 0.25", read.(\t_dc, [\val, 0.25]), 0.25, 1e-6);

        check.("normalized 0.0 -> 101", [\count, 4, \index, 0.0], 101);
        check.("normalized 0.3 -> 102", [\count, 4, \index, 0.3], 102);
        check.("normalized 0.99 -> 104", [\count, 4, \index, 0.99], 104);
        check.("normalized 1.0 wrap -> 101", [\count, 4, \index, 1.0, \wrap, 1], 101);
        check.("normalized 1.0 clamp -> 104", [\count, 4, \index, 1.0, \wrap, 0], 104);

        check.("entry 2 -> 103", [\count, 4, \normalized, 0, \index, 2], 103);
        check.("entry 2.6 -> 104", [\count, 4, \normalized, 0, \index, 2.6], 104);
        check.("entry 5 wrap -> 102", [\count, 4, \normalized, 0, \index, 5, \wrap, 1], 102);
        check.("entry 5 clamp -> 104", [\count, 4, \normalized, 0, \index, 5, \wrap, 0], 104);
        check.("entry -1 wrap -> 104", [\count, 4, \normalized, 0, \index, -1, \wrap, 1], 104);

        check.("count 0 -> 0", [\count, 0, \index, 0.5], 0);

        ~ok.("scsynth survived", s.serverRunning);
        ~report.("sample_pick", 13);
    };
});
