/*
============================================================================
synths/granubuf.scd and synths/granScrub.scd: the per-grain gains come from
the `in` bus; with `in` unconnected (-1) every gain is 1, so a bare voice
plays. Each case spawns the def and reads its audio output back through an
Amplitude meter onto a control bus.

Sections:
  0. known answer: the meter reads a constant 0.25 sent to it.
  1. unconnected `in`: output clearly non-silent (both defs).
  2. `in` pointed at a silent private bus: output silent (both defs).
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.waitForBoot({
    fork {
        var sine, sineBuf, cb, ab, silent, g, read, level;

        ~ppInit.(( main: ( chans: 2, azim: [30, -30] ) ));
        ~ppBuild.([
            ( name: \granubuf, body: \granubuf, inChans: 1 ),
            ( name: \granScrub, body: \granScrub, inChans: 1 )
        ]);

        SynthDef(\t_meter, { |bus = 0, c = 0|
            Out.kr(c, A2K.kr(Amplitude.ar(In.ar(bus, 1), 0.001, 1.0)))
        }).add;
        SynthDef(\t_dc, { |out = 0, val = 0| Out.ar(out, DC.ar(val)) }).add;
        // Buffer.sendCollection: alloc-then-fill can leave zeros
        sine = Array.fill(44100, { |i| (i * 2pi * 440 / 44100).sin * 0.5 });
        sineBuf = Buffer.sendCollection(s, sine);
        cb = Bus.control(s, 1);
        ab = Bus.audio(s, 1);
        silent = Bus.audio(s, 1);   // never written by anything
        s.sync;
        g = Group(1, \addToTail);   // after the default group, so the meter sees the voice
        s.sync;

        // spawns `def` with args, returns the meter's reading of ab
        read = { |def, args|
            var v = nil, src, m;
            src = Synth(def, [\out, ab.index] ++ args, g, \addToHead);
            m = Synth(\t_meter, [\bus, ab.index, \c, cb.index], g, \addToTail);
            0.5.wait;
            cb.getn(1, { |r| v = r[0] });
            while { v.isNil } { 0.02.wait };
            src.free; m.free;
            0.1.wait;
            v
        };
        level = { |def, extra|
            read.(def, [\buf, sineBuf.bufnum, \trigRate, 0.01, \overlap, 2, \amp, 1] ++ extra)
        };

        ~eq.("known answer: meter reads a constant 0.25", read.(\t_dc, [\val, 0.25]), 0.25, 1e-3);

        [\granubuf, \granScrub].do { |def|
            var open, closed;
            open = level.(def, []);
            ~ok.(def ++ " unconnected in is audible (peak " ++ open ++ ")", open > 0.01);
            ~ok.(def ++ " server alive after unconnected", s.serverRunning);
            closed = level.(def, [\in, silent.index]);
            ~ok.(def ++ " in on a silent bus is silent (peak " ++ closed ++ ")", closed < 0.001);
            ~ok.(def ++ " server alive after connected", s.serverRunning);
        };

        ~report.("gran_gains", 9);
    };
});
