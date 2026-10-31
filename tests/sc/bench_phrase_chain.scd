/*
============================================================================
CPU comparison: the phrase-chain (phraseDriver + phrase stages + sine,
wired at runtime) against an in-def ~phraseLib.phrase() voice (the deleted
synths/sinewave.scd's graph, inlined below), at scale.

This is a MEASUREMENT, not a pass/fail check -- no ~ok/~report, and its name
is deliberately not test_*.scd so tests/sc/run.sh skips it (same convention
as probe_*.scd -- see that file's header in the SC repo's CLAUDE.md).

Rev 2, after audit: rev 1's numbers were not usable -- per-voice cost halved
from N=50 to N=200, which is not a property of the graphs. Two fixes:

  1. MEASURE THE PHRASE MACHINERY ONLY. Rev 1 routed every voice through
     ~synthOutputWrapper (a `render` with a gain-slot Index.kr lookup),
     identical overhead in every case, swamping the thing being compared.
     Every def here is a PLAIN SynthDef ending in a bare `Out.ar(dummyBus,
     sig)` -- no ~sends, no ~renders, no outAmpBuf. The OLD def replicates
     the graph of the old synths/sinewave.scd, since deleted (calls ~phraseLib.phrase directly, for
     the same 2 params, freq+amp); the NEW case uses the real
     phraseDriver/phrase bodies unchanged (their `\link` offer is already a
     plain Out.ar) plus a bench-local sine def with the same
     SinOsc(freq)*amp*env graph as synths/sine.scd. No body file is touched.

  2. PIN THE CLOCK. A constant background load (100 copies of the OLD def)
     runs for the whole script, so macOS's CPU frequency scaling has
     something to stay ramped-up for throughout -- idle and every
     measurement below are taken WITH it running, so it cancels out. Each
     case is also measured 3 times, interleaved (A,B,C, A,B,C, A,B,C) rather
     than back to back, and reported as mean +/- stdev across the 3 rounds.

Cases, per N:
  A. N copies of bench_old (own phrase driver + 2 lookups + SinOsc, 1 node).
  B. N independent chains: own phraseDriver (loop 1) + 2 phrase stages +
     bench_sine, mapped via /n_mapa, each voice's own private buses -- 4
     nodes/voice, N phasors.
  C. ONE phraseDriver (loop 1) feeding all N voices' phrase stages (2 per
     voice) + N bench_sines -- 3 nodes/voice plus 1 shared driver total.

D (phrases-per-voice scaling) is skipped: the old sinewave had no in-def analogue
with 8 phrase params to compare against, per the brief.

N = 100, 400, 800, stopping early (and saying so) if the server drops out.

Run: perl -e 'alarm 300; exec @ARGV' sclang -l config.yaml bench_phrase_chain.scd
============================================================================
*/

s.options.numAudioBusChannels = 8192;
s.options.maxNodes = 16384;
// Default (8192 KB) ran out under ~3000+ concurrent synths (case B/C at
// N=800 is up to 3201 nodes) -- measured: /s_new "out of real time memory"
// and AudioControl_Ctor alloc failures corrupting the readings from N=400 on.
s.options.memSize = 524288; // 512 MB

s.waitForBoot({
    fork {
        var sclib = "/Users/rgottfri/Documents/SuperCollider/";
        var sr, dummyBus, bgBus, freqCurve, ampCurve;
        var defOld, defDriver, defPhrase, defSine;
        var bgGroup, bgN = 100;
        var sampleOnce, buildA, buildB, buildC, measureCase;
        var results = List.new, stopped = false;

        (sclib ++ "z_backup/PhraseLib.scd").load; // archived 2026-10-31; only this comparison uses it
        (sclib ++ "lib/ServerFramework.scd").load;
        1.0.wait;
        (sclib ++ "synths/phraseDriver.scd").load;
        (sclib ++ "synths/phrase.scd").load;

        sr = s.sampleRate;
        dummyBus = Bus.audio(s, 1);
        bgBus = Bus.audio(s, 1);

        // ------------------------------------------------------------------
        // Bench-local defs -- plain SynthDefs, no framework routing.
        // ------------------------------------------------------------------
        // OLD: exactly the old (deleted) synths/sinewave.scd's DSP for freq+amp (the pan
        // param is dropped -- it feeds no audio-rate signal in that def
        // either, and the chain side has no pan stage to match it against).
        defOld = SynthDef(\bench_old, { |dummyOut = 0|
            var p = ~phraseLib.phrase((
                dur: \dur,
                params: (
                    freq: ( offset: 0, scale: 1, offsetLag: 0.1 ),
                    amp:  ( offsetLag: 0.01, scaleLag: 0.01 )
                )
            ));
            var hz = Select.kr(\freq_mode.kr(0), [p.freq, p.freq.midicps]);
            var sig = SinOsc.ar(hz) * p.amp * p.gate;
            Out.ar(dummyOut, sig);
        });
        defOld.add;

        // NEW: the real bodies for the driver/phrase stages (their `link`
        // offer is already a bare Out.ar -- see routeRenders' `\link` branch
        // in ServerFramework.scd), plus a bench-local sine matching
        // synths/sine.scd's own graph (freq_mode/pan dropped, same reason).
        defDriver = SynthDef(\bench_driver, { ~synthBodies[\phraseDriver].value(1) });
        defDriver.add;
        defPhrase = SynthDef(\bench_phrase, { ~synthBodies[\phrase].value(1) });
        defPhrase.add;
        defSine = SynthDef(\bench_sine, { |dummyOut = 0, gate = 1|
            var freq = \freq.ar(440);
            var amp = \amp.ar(0.1);
            var env = EnvGen.ar(Env.asr(0.001, 1, 0.01), gate, doneAction: 2);
            var sig = SinOsc.ar(freq) * amp * env;
            Out.ar(dummyOut, sig);
        });
        defSine.add;
        s.sync;

        freqCurve = (x: Buffer.sendCollection(s, [0, 1, -1], 1),
            y: Buffer.sendCollection(s, [300, 600], 1));
        ampCurve = (x: Buffer.sendCollection(s, [0, 0.2, 1, -1], 1),
            y: Buffer.sendCollection(s, [0, 0.5, 0.2], 1));
        s.sync;

        ("bench_old: 1 node/voice, " ++ defOld.children.size ++ " UGens/voice").postln;
        ("bench_driver: " ++ defDriver.children.size ++ " UGens").postln;
        ("bench_phrase: " ++ defPhrase.children.size ++ " UGens (x2 per voice, freq+amp)").postln;
        ("bench_sine: " ++ defSine.children.size ++ " UGens").postln;
        ("chain B: 4 nodes/voice, "
            ++ (defDriver.children.size + (2 * defPhrase.children.size) + defSine.children.size)
            ++ " UGens/voice").postln;
        ("chain C: 3 nodes/voice + 1 shared driver, "
            ++ ((2 * defPhrase.children.size) + defSine.children.size)
            ++ " UGens/voice + " ++ defDriver.children.size ++ " UGens shared").postln;
        "".postln;

        // ------------------------------------------------------------------
        // Background load -- pins the CPU governor for the whole run.
        // ------------------------------------------------------------------
        bgGroup = Group.new(s, \addToTail);
        bgN.do {
            Synth.new(\bench_old,
                [\dummyOut, bgBus.index, \dur, 1, \loop, 1,
                    \freq_xBuf, freqCurve[\x].bufnum, \freq_yBuf, freqCurve[\y].bufnum,
                    \amp_xBuf, ampCurve[\x].bufnum, \amp_yBuf, ampCurve[\y].bufnum],
                bgGroup, \addToTail);
        };
        2.0.wait;

        // ------------------------------------------------------------------
        // One CPU sample: 4 readings ~0.4s apart, over whatever is running.
        // ------------------------------------------------------------------
        sampleOnce = {
            var avgs = List.new, peaks = List.new;
            4.do {
                s.status;
                0.05.wait;
                avgs.add(s.avgCPU);
                peaks.add(s.peakCPU);
                0.35.wait;
            };
            (avg: avgs.asArray.sum / avgs.size, peak: peaks.asArray.sum / peaks.size)
        };

        // ------------------------------------------------------------------
        // Case builders. Each returns (nodes: [...], buses: [...]) so the
        // caller can free both -- bus1-style allocation leaks otherwise:
        // Bus.audio() only hands out a fresh index, it never returns one
        // unless .free is called, so 3 rounds x 3 cases x 800 voices x 3
        // buses/voice (case B) would exhaust numAudioBusChannels by the
        // second N if nothing freed them between rounds.
        // ------------------------------------------------------------------
        buildA = { |n|
            var g = Group.new(s, \addToTail);
            n.do {
                Synth.new(\bench_old,
                    [\dummyOut, dummyBus.index, \dur, 1, \loop, 1,
                        \freq_xBuf, freqCurve[\x].bufnum, \freq_yBuf, freqCurve[\y].bufnum,
                        \amp_xBuf, ampCurve[\x].bufnum, \amp_yBuf, ampCurve[\y].bufnum],
                    g, \addToTail);
            };
            (nodes: [g], buses: [])
        };

        buildB = { |n|
            var g = Group.new(s, \addToTail);
            var buses = List.new;
            n.do {
                var driverBus = Bus.audio(s, 1), freqBus = Bus.audio(s, 1),
                    ampBus = Bus.audio(s, 1);
                var sineSynth;
                buses.addAll([driverBus, freqBus, ampBus]);
                Synth.new(\bench_driver,
                    [\dur, 1, \loop, 1, \offset, 0, \scale, 1, \linkOut, driverBus.index],
                    g, \addToTail);
                Synth.new(\bench_phrase,
                    [\in, driverBus.index, \loop, 1,
                        \xBuf, freqCurve[\x].bufnum, \yBuf, freqCurve[\y].bufnum,
                        \linkOut, freqBus.index],
                    g, \addToTail);
                Synth.new(\bench_phrase,
                    [\in, driverBus.index, \loop, 1,
                        \xBuf, ampCurve[\x].bufnum, \yBuf, ampCurve[\y].bufnum,
                        \linkOut, ampBus.index],
                    g, \addToTail);
                sineSynth = Synth.new(\bench_sine,
                    [\dummyOut, dummyBus.index, \gate, 1], g, \addToTail);
                sineSynth.map(\freq, Bus.new(\audio, freqBus.index, 1, s),
                    \amp, Bus.new(\audio, ampBus.index, 1, s));
            };
            (nodes: [g], buses: buses.asArray)
        };

        buildC = { |n|
            var g = Group.new(s, \addToTail);
            var driverBus = Bus.audio(s, 1);
            var buses = List.new;
            buses.add(driverBus);
            Synth.new(\bench_driver,
                [\dur, 1, \loop, 1, \offset, 0, \scale, 1, \linkOut, driverBus.index],
                g, \addToTail);
            n.do {
                var freqBus = Bus.audio(s, 1), ampBus = Bus.audio(s, 1), sineSynth;
                buses.addAll([freqBus, ampBus]);
                Synth.new(\bench_phrase,
                    [\in, driverBus.index, \loop, 1,
                        \xBuf, freqCurve[\x].bufnum, \yBuf, freqCurve[\y].bufnum,
                        \linkOut, freqBus.index],
                    g, \addToTail);
                Synth.new(\bench_phrase,
                    [\in, driverBus.index, \loop, 1,
                        \xBuf, ampCurve[\x].bufnum, \yBuf, ampCurve[\y].bufnum,
                        \linkOut, ampBus.index],
                    g, \addToTail);
                sineSynth = Synth.new(\bench_sine,
                    [\dummyOut, dummyBus.index, \gate, 1], g, \addToTail);
                sineSynth.map(\freq, Bus.new(\audio, freqBus.index, 1, s),
                    \amp, Bus.new(\audio, ampBus.index, 1, s));
            };
            (nodes: [g], buses: buses.asArray)
        };

        // Builds, settles, samples once, tears down (frees nodes AND buses).
        measureCase = { |buildFn, n|
            var built = buildFn.(n);
            var reading;
            1.2.wait;
            reading = sampleOnce.();
            built[\nodes].do { |x| x.free };
            built[\buses].do { |b| b.free };
            0.3.wait;
            reading
        };

        // ------------------------------------------------------------------
        // Main sweep: for each N, a fresh baseline (background load only),
        // then 3 interleaved rounds of A, B, C.
        // ------------------------------------------------------------------
        [100, 400, 800].do { |n|
            var baseline, roundsA = List.new, roundsB = List.new, roundsC = List.new;

            if(stopped.not and: { s.serverRunning.not }) { stopped = true };

            if(stopped.not) {
                1.0.wait;
                baseline = sampleOnce.();
                ("N=" ++ n ++ " baseline (background only): avgCPU="
                    ++ baseline[\avg].round(0.01) ++ " peakCPU="
                    ++ baseline[\peak].round(0.01)).postln;

                3.do { |round|
                    if(stopped.not) {
                        var ra = measureCase.(buildA, n);
                        if(s.serverRunning.not) { stopped = true };
                        roundsA.add(ra);
                    };
                    if(stopped.not) {
                        var rb = measureCase.(buildB, n);
                        if(s.serverRunning.not) { stopped = true };
                        roundsB.add(rb);
                    };
                    if(stopped.not) {
                        var rc = measureCase.(buildC, n);
                        if(s.serverRunning.not) { stopped = true };
                        roundsC.add(rc);
                    };
                };

                if(stopped) {
                    ("N=" ++ n ++ ": server stopped responding mid-sweep -- "
                        ++ "reporting only whatever rounds completed, then halting.").postln;
                };

                [\A -> roundsA, \B -> roundsB, \C -> roundsC].do { |assoc|
                    var label = assoc.key, rounds = assoc.value;
                    if(rounds.size > 0) {
                        var avgs = rounds.collect { |r| r[\avg] - baseline[\avg] };
                        var peaks = rounds.collect { |r| r[\peak] - baseline[\peak] };
                        var avgMean = avgs.sum / avgs.size;
                        var peakMean = peaks.sum / peaks.size;
                        var avgSD = if(avgs.size > 1) {
                            (avgs.collect { |x| (x - avgMean).squared }.sum / avgs.size).sqrt
                        } { 0 };
                        results.add((case: label, n: n, rounds: rounds.size,
                            avgMean: avgMean, avgSD: avgSD, peakMean: peakMean,
                            perVoice: avgMean / n));
                    };
                };
            };
        };

        bgGroup.free;
        0.3.wait;

        "".postln;
        ("block size " ++ s.options.blockSize ++ ", sample rate " ++ sr
            ++ ", background load " ++ bgN ++ " x bench_old").postln;
        if(stopped) { "stopped early -- server dropped out at the N logged above".postln };
        "case, N, rounds, avgCPU% (mean +/- sd), peakCPU% (mean), avgCPU%/voice".postln;
        results.do { |r|
            ("% , %, %, % +/- %, %, %".format(r[\case], r[\n], r[\rounds],
                r[\avgMean].round(0.001), r[\avgSD].round(0.001),
                r[\peakMean].round(0.001), r[\perVoice].round(0.0001))).postln;
        };

        0.exit;
    };
});
