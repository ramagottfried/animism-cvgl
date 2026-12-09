/*
============================================================================
synths/biquadRBJ.scd (BiquadCoefs + ClippingBiquad, a LIVE `type` control) and
lua-lib/lib/sc/rbj.lua, which must produce the same coefficients as the UGen.

Sections:
  1. Lua vs UGen: for nine (type, hz, q, gain) cases covering every type, the
     five coefficients rbj.lua prints (run through luajit, at the server's
     sample rate) equal BiquadCoefs.kr's first five outputs read off a
     control bus, to 1e-6.
  1b. BiquadCoefs.kr and .ar give the same coefficients (hz 200), 1e-5.
  2. the body: biquadRBJ at type 0 (lowpass 200 Hz) on a 4 kHz sine loses
     > 20 dB and passes a 50 Hz sine within 1 dB; then `type` set live to 1
     (highpass) on the SAME node flips both.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;
(~scRoot +/+ "test/lib/panprobe.scd").load;

s.waitForBoot({
    fork {
        var root = (thisProcess.nowExecutingPath.dirname +/+ "../..").standardizePath;
        var sr, cases, out, lua, cb, g, rmsOf, measure, x;
        var names = [\b0, \b1, \b2, \a1, \a2];

        ~ppInit.(( main: ( chans: 2, azim: [30, -30] ) ));
        ~ppBuild.([
            ( name: \sine, body: \sine, inChans: 1 ),
            ( name: \rbj,  body: \biquadRBJ, inChans: 1 ) ]);
        sr = s.sampleRate;

        // ---------------- 1. Lua vs UGen ----------------
        // [type, hz, q, gainDb, luaCall]
        cases = [
            [0, 200, 0.707, 0], [1, 90, 0.5, 0], [2, 500, 3, 0], [3, 500, 3, 0],
            [4, 800, 1, 0], [5, 300, 1, 0], [6, 1000, 2, 6], [7, 120, 0.8, 5],
            [8, 4000, 0.707, -3] ];
        out = (("LUAJIT".getenv ? "/opt/homebrew/bin/luajit") + (thisProcess.nowExecutingPath.dirname +/+ "lib/rbj_probe.lua")
            + root + sr + cases.collect { |c| c.join(",") }.join(" ")).unixCmdGetStdOut;
        lua = out.split($\n).reject { |l| l.isEmpty }.collect { |l| l.split($ ).collect(_.asFloat) };
        ~ok.("luajit printed one coefficient row per case", lua.size == cases.size, out);

        SynthDef(\t_bq, { |hz = 1000, q = 1, gain = 0, type = 0, bus = 0|
            Out.kr(bus, A2K.kr(BiquadCoefs.ar(hz, q, gain, type))) }).add;
        cb = Bus.control(s, 6);
        s.sync;
        cases.do { |c, i|
            var got = nil, syn, worst = 0;
            syn = Synth(\t_bq, [\hz, c[1], \q, c[2], \gain, c[3], \type, c[0], \bus, cb.index], 1);
            0.1.wait;
            cb.getn(6, { |v| got = v });
            while { got.isNil } { 0.02.wait };
            syn.free;
            5.do { |k| worst = max(worst, (got[k] - lua[i][k]).abs) };
            ~eq.("rbj.lua == BiquadCoefs, type " ++ c[0] ++ " (max |diff| " ++ worst ++ ")", worst, 0, 1e-6);
        };

        // .kr and .ar must give the same design (the .kr build once used the
        // control rate as the sample rate).
        SynthDef(\t_bqk, { |hz = 1000, q = 1, gain = 0, type = 0, bus = 0|
            Out.kr(bus, BiquadCoefs.kr(hz, q, gain, type)) }).add;
        s.sync;
        {
            var ga = nil, gk = nil, syn, worst = 0;
            syn = Synth(\t_bq, [\hz, 200, \q, 0.707, \bus, cb.index], 1);
            0.1.wait;
            cb.getn(6, { |v| ga = v });
            while { ga.isNil } { 0.02.wait };
            syn.free;
            syn = Synth(\t_bqk, [\hz, 200, \q, 0.707, \bus, cb.index], 1);
            0.1.wait;
            cb.getn(6, { |v| gk = v });
            while { gk.isNil } { 0.02.wait };
            syn.free;
            6.do { |k| worst = max(worst, (ga[k] - gk[k]).abs) };
            ~eq.("BiquadCoefs.kr == .ar at hz 200 (max |diff| " ++ worst ++ ")", worst, 0, 1e-5);
        }.value;

        // ---------------- 2. the body, live type ----------------
        SynthDef(\t_rms, { |bus = 0, c = 0|
            Out.kr(c, A2K.kr(RunningSum.rms(In.ar(bus, 1), 4800))) }).add;
        s.sync;
        g = Group(1700, \addToTail);
        s.sync;
        x = Bus.audio(s, 1);
        rmsOf = Bus.audio(s, 1);   // filter output
        measure = { |freq|
            var v = nil, src, m;
            src = Synth(\sine, [\out, x.index, \freq, freq, \amp, 1], g, \addToHead);
            m = Synth(\t_rms, [\bus, rmsOf.index, \c, cb.index], g, \addToTail);
            0.4.wait;
            cb.getn(1, { |r| v = r[0] });
            while { v.isNil } { 0.02.wait };
            src.free; m.free;
            // sine amplitude 1 -> RMS 0.7071 when unattenuated
            (v / 0.70710678).max(1e-9).ampdb
        };
        {
            var f = Synth(\rbj, [\in, x.index, \out, rmsOf.index, \freq, 200, \q, 0.707, \type, 0],
                g, \addToTail);
            var hi, lo;
            s.sync;
            hi = measure.(4000); lo = measure.(50);
            ~ok.("lowpass 200 Hz: 4 kHz sine attenuated > 20 dB (" ++ hi.round(0.1) ++ " dB)", hi < -20);
            ~ok.("lowpass 200 Hz: 50 Hz sine within 1 dB (" ++ lo.round(0.1) ++ " dB)", lo.abs < 1);
            f.set(\type, 1);
            0.2.wait;
            hi = measure.(4000); lo = measure.(50);
            ~ok.("type set live to highpass: 4 kHz within 1 dB (" ++ hi.round(0.1) ++ " dB)", hi.abs < 1);
            ~ok.("type set live to highpass: 50 Hz attenuated > 20 dB (" ++ lo.round(0.1) ++ " dB)", lo < -20);
        }.value;

        ~ok.("scsynth survived", s.serverRunning);
        ~report.("biquad_rbj", 16);
    };
});
