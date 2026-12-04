/*
============================================================================
envADSR `t_retrig`: restart a HELD envelope's attack from where it is.

The body's gate is (gateIn + gate) * (T2A.ar(t_retrig) <= 0). Setting t_retrig
makes the gate read 0 for one sample; EnvGen checks an audio-rate gate on every
sample (check_gate, LFUGens.cpp), so a held envelope restarts its attack from
the CURRENT level -- no drop toward 0, a rise back to the peak, a decay to the
sustain. Released or finished, the same gate dip changes nothing.

Measured by RecordBuf of the envelope inside the same graph. The def wraps the
body's REAL core (~synthCores[\envADSR], loaded from synths/envADSR.scd). The
sample a /n_set lands on is not assumed: the event is FOUND in the recording.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.waitForBoot({
    fork {
        var sclib = "/Users/rgottfri/Documents/SuperCollider/";
        var sr, run, maxStep, minOf, maxOf, firstAbove;
        var arr, pre, idx, win, lo, hi, peak, later, step, lvlBefore, tail;

        (sclib ++ "lib/PhraseLib.scd").load;
        (sclib ++ "lib/ServerFramework.scd").load;
        1.0.wait;
        ~serverFramework.loadBody(sclib ++ "synths/envADSR.scd");

        // The def: the real core, its gate input unconnected (silence), recorded.
        SynthDef(\t_envRec, { |bufnum = 0|
            var sig = ~synthCores[\envADSR].(DC.ar(0));
            RecordBuf.ar(sig, bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        s.sync;
        sr = s.sampleRate;

        // run: spawn with `args`, then `events` = [[waitSeconds, [ctl, val, ...]], ...];
        // record `dur` seconds from spawn, return the samples.
        run = { |dur, args, events|
            var frames = (dur * sr).ceil.asInteger;
            var buf = Buffer.alloc(s, frames, 1);
            var syn, a = nil, t = 0;
            s.sync;
            syn = Synth(\t_envRec, [\bufnum, buf.bufnum] ++ args);
            events.do { |e|
                (e[0] - t).wait;
                t = e[0];
                syn.set(*e[1]);
            };
            (dur - t + 0.3).wait;
            buf.loadToFloatArray(action: { |x| a = x });
            while { a.isNil } { 0.05.wait };
            syn.free;
            buf.free;
            a
        };
        // Largest |x[i+1]-x[i]| over [from, to).
        maxStep = { |a, from, to|
            var m = 0;
            (from.asInteger .. (to.asInteger - 1)).do { |i|
                m = max(m, (a[i + 1] - a[i]).abs) };
            m
        };
        minOf = { |a, from, to| a[from.asInteger .. to.asInteger].minItem };
        maxOf = { |a, from, to| a[from.asInteger .. to.asInteger].maxItem };
        firstAbove = { |a, from, thresh|
            var r = nil, i = from.asInteger;
            while { r.isNil and: { i < a.size } } {
                if(a[i] > thresh) { r = i };
                i = i + 1;
            };
            r
        };

        // 0. KNOWN ANSWER: gate 1, attack .01, decay .05, sustain .5 -> ~0.5 at 0.3 s.
        arr = run.(0.5, [\gate, 1, \attack, 0.01, \decay, 0.05, \sustain, 0.5], []);
        ~ok.("0 server still running", s.serverRunning);
        ~eq.("0 measurement: level at 0.3 s reads the sustain", arr[(0.3 * sr).asInteger], 0.5, 0.01);
        ~ok.("0 measurement: the envelope did peak near 1 first", maxOf.(arr, 0, 0.1 * sr) > 0.95,
            "peak" + maxOf.(arr, 0, 0.1 * sr));

        // 1+2. HELD, in sustain at 0.5: t_retrig 1 at 0.5 s.
        arr = run.(1.0, [\gate, 1, \attack, 0.01, \decay, 0.05, \sustain, 0.5],
            [[0.5, [\t_retrig, 1]]]);
        ~ok.("1 server still running", s.serverRunning);
        idx = firstAbove.(arr, 0.3 * sr, 0.52);     // first sample the level leaves the sustain
        ~ok.("1 a retrigger rise was found in the recording", idx.notNil);
        lvlBefore = arr[idx - 100];   // firstAbove trips ~20 samples into the rise
        lo = idx - (0.005 * sr).asInteger;           // window: 5 ms before ...
        hi = idx + (0.15 * sr).asInteger;            // ... to 150 ms after
        win = arr[lo .. hi];
        peak = maxOf.(arr, idx, idx + (0.05 * sr));
        later = arr[idx + (0.3 * sr).asInteger];
        step = maxStep.(arr, lo, hi);
        ("         . level just before: " ++ lvlBefore ++ "  window min: " ++ win.minItem
            ++ "  peak after: " ++ peak ++ "  level 0.3 s later: " ++ later
            ++ "  max step: " ++ step ++ "  (event at " ++ (idx / sr) ++ " s)").postln;
        ~eq.("1 level before the retrigger is the sustain", lvlBefore, 0.5, 0.01);
        ~ok.("1 rises above 0.95 within 50 ms of the retrigger", peak > 0.95, "peak" + peak);
        ~eq.("1 returns to the sustain 0.3 s later", later, 0.5, 0.01);
        ~ok.("2 level never drops in the window (min >= 0.45)", win.minItem >= 0.45,
            "min" + win.minItem);
        ~ok.("2 largest sample-to-sample step is small (< 0.1)", step < 0.1, "step" + step);

        // 3. RELEASED AND FINISHED: gate 0 at 0.1 s, release 0.05; t_retrig at 0.5 s.
        arr = run.(1.0, [\gate, 1, \attack, 0.01, \decay, 0.05, \sustain, 0.5, \release, 0.05],
            [[0.1, [\gate, 0]], [0.5, [\t_retrig, 1]]]);
        ~ok.("3 server still running", s.serverRunning);
        ~ok.("3 envelope was finished before the retrigger", maxOf.(arr, 0.4 * sr, 0.48 * sr) < 0.001,
            "level" + maxOf.(arr, 0.4 * sr, 0.48 * sr));
        tail = maxOf.(arr, 0.5 * sr, arr.size - 1);
        ("         . released+finished: max level after retrigger: " ++ tail).postln;
        ~ok.("3 t_retrig on a finished envelope leaves it ~0", tail < 0.001, "max" + tail);

        // 4. MID-RELEASE: gate 0 at 0.4 s (release 0.5 s), t_retrig at 0.45 s.
        arr = run.(1.5, [\gate, 1, \attack, 0.01, \decay, 0.05, \sustain, 0.5, \release, 0.5],
            [[0.4, [\gate, 0]], [0.45, [\t_retrig, 1]]]);
        ~ok.("4 server still running", s.serverRunning);
        lvlBefore = arr[(0.39 * sr).asInteger];
        ~eq.("4 sustained at 0.5 before the release", lvlBefore, 0.5, 0.01);
        peak = maxOf.(arr, 0.42 * sr, arr.size - 1);
        step = 0;
        (((0.42 * sr).asInteger) .. (arr.size - 2)).do { |i| step = max(step, arr[i + 1] - arr[i]) };
        ("         . mid-release: level at 0.44 s " ++ arr[(0.44 * sr).asInteger]
            ++ "  max level after 0.42 s: " ++ peak ++ "  largest RISE per sample: " ++ step).postln;
        ~ok.("4 no rise after the release began (max <= level at 0.42 s)",
            peak <= (arr[(0.42 * sr).asInteger] + 1e-4), "peak" + peak);
        ~ok.("4 never a rising sample after the release began", step < 1e-5, "rise" + step);

        ~report.("test_env_retrig", 17);
    }
});
