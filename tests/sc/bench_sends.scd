/*
============================================================================
CPU comparison of four shapes for the per-voice "send" stage, on plain
standalone SynthDefs defined in this file (no ServerFramework, no body files).

This is a MEASUREMENT, not a pass/fail check -- no ~ok/~report, and its name
is deliberately not test_*.scd so tests/sc/run.sh skips it (same convention
as bench_phrase_chain.scd).

Question: replacing ONE send node per voice (bus numbers baked in as
constants, gains from Index.kr on a shared buffer) with ONE SMALL NODE PER
DESTINATION (bus number is a control) -- is that cheap enough on the server?

Per voice: a source node writing SinOsc*0.1 to the voice's own private link
bus (width n). Destinations: K shared audio buses (same K for every voice),
width n, read by nothing. Sources live in one group, sends in a group after
it, so the sends read the current block.

Cases, for K in [1,2,4], N voices in [100,400,800] (n=1), plus n=2 at K=2:
  S0. source only (baseline, no send).
  A.  CURRENT: 1 send node/voice, K x Out.ar(constBus_i, sig * Index.kr(buf,i)),
      one shared gain buffer (Buffer.sendCollection), one def per K.
  B.  PROPOSED: K plain send nodes/voice, Out.ar(\out, In.ar(\in, n) * \amp).
  C.  MIDDLE: 1 node/voice with K out_i/amp_i controls, no buffer, one def per K.
  D.  MONO: per voice and destination, n mono nodes from one def
      Out.ar(\out, In.ar(\in, 1) * \amp); node i has in = voiceBus + i,
      out = destBus + i, amp 0.5, in the same sends group as B. Asks whether
      one node per CHANNEL is affordable next to B's one node per destination.

Default run: all five (S0,A,B,C,D) on [K, width] = [1,2], [2,2], [4,2], [1,16],
[2,16]; N in [100,400] for width 2 (K=4 only N=100, to fit the time budget),
[50,200] for width 16. A and C are width-generic (In.ar(\link, w), buses
indexed per destination), one def per (K,w). Set onlyBD = true for the shorter
S0,B,D run on [1,2],[2,2],[1,16],[2,16] with N [100,400] / [50,100,200].
The original sweep was [1,1], [2,1], [4,1], [2,2], N in [100,400,800].

Method is bench_phrase_chain.scd's: constant background load (100 sources)
pins the CPU clock; idle is measured with it running; 3 interleaved rounds
(S0,A,B,C,D, S0,A,B,C,D, ...; S0,B,D when onlyBD) per (K,n,N), reported as mean +/- stdev. The send
cost is the per-round difference (case minus S0), in % of avgCPU.

Run: perl -e 'alarm 900; exec @ARGV' sclang -l config.yaml bench_sends.scd
============================================================================
*/

s.options.numAudioBusChannels = 8192;
s.options.maxNodes = 16384;
s.options.memSize = 524288; // 512 MB

s.waitForBoot({
    var onlyBD = false; // true: S0,B,D only, on the shorter B-vs-D combos
    var combos = if(onlyBD) { [[1, 2], [2, 2], [1, 16], [2, 16]] }
        { [[1, 2], [2, 2], [4, 2], [1, 16], [2, 16]] }; // [K, width]
    var bgN = 100;
    var bgGroup, bgBus, destBuses = Dictionary.new, gainBufs = Dictionary.new;
    var sampleOnce, buildS0, buildA, buildB, buildC, buildD, measureCase, meanSD;
    var results = List.new, stopped = false;

    bgBus = Bus.audio(s, 1);
    [1, 2, 16].do { |w| destBuses[w] = Array.fill(4, { Bus.audio(s, w) }) };

    // ------------------------------------------------------------------
    // Defs
    // ------------------------------------------------------------------
    [1, 2, 16].do { |w|
        SynthDef(("bench_src_" ++ w).asSymbol, {
            Out.ar(\link.kr(-1), SinOsc.ar(ExpRand(200, 800)).dup(w) * 0.1);
        }).add;
        SynthDef(("bench_send_" ++ w).asSymbol, {
            Out.ar(\out.kr(-1), In.ar(\in.kr(-1), w) * \amp.kr(0));
        }).add;
    };
    SynthDef(\bench_send_mono, {
        Out.ar(\out.kr(-1), In.ar(\in.kr(-1), 1) * \amp.kr(0));
    }).add;
    combos.do { |c|
        var k = c[0], w = c[1];
        var dests = destBuses[w];
        SynthDef(("bench_A_" ++ k ++ "_" ++ w).asSymbol, {
            var sig = In.ar(\link.kr(-1), w);
            var buf = \sendAmpBuf.kr(0);
            k.do { |i| Out.ar(dests[i].index, sig * Index.kr(buf, i)) };
        }).add;
        SynthDef(("bench_C_" ++ k ++ "_" ++ w).asSymbol, {
            var sig = In.ar(\link.kr(-1), w);
            k.do { |i|
                Out.ar(NamedControl.kr(("out" ++ i).asSymbol, -1),
                    sig * NamedControl.kr(("amp" ++ i).asSymbol, 0));
            };
        }).add;
        gainBufs[k] = Buffer.sendCollection(s, Array.fill(k, 0.5), 1);
    };
    s.sync;

    // ------------------------------------------------------------------
    // Background load
    // ------------------------------------------------------------------
    bgGroup = Group.new(s, \addToTail);
    bgN.do { Synth.new(\bench_src_1, [\link, bgBus.index], bgGroup, \addToTail) };
    2.0.wait;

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

    meanSD = { |xs|
        var m = xs.sum / xs.size;
        var sd = if(xs.size > 1) { (xs.collect { |x| (x - m).squared }.sum / xs.size).sqrt } { 0 };
        [m, sd]
    };

    // ------------------------------------------------------------------
    // Builders. Each returns (nodes:, buses:) so the caller frees both.
    // A case group holds srcG then sendG, so sends run after sources.
    // ------------------------------------------------------------------
    buildS0 = { |k, w, n|
        var g = Group.new(s, \addToTail);
        var buses = List.new;
        n.do {
            var link = Bus.audio(s, w);
            buses.add(link);
            Synth.new(("bench_src_" ++ w).asSymbol, [\link, link.index], g, \addToTail);
        };
        (nodes: [g], buses: buses.asArray)
    };

    buildA = { |k, w, n|
        var g = Group.new(s, \addToTail);
        var srcG = Group.new(g, \addToTail);
        var sendG = Group.new(g, \addToTail);
        var buses = List.new;
        n.do {
            var link = Bus.audio(s, w);
            buses.add(link);
            Synth.new(("bench_src_" ++ w).asSymbol, [\link, link.index], srcG, \addToTail);
            Synth.new(("bench_A_" ++ k ++ "_" ++ w).asSymbol,
                [\link, link.index, \sendAmpBuf, gainBufs[k].bufnum], sendG, \addToTail);
        };
        (nodes: [g], buses: buses.asArray)
    };

    buildB = { |k, w, n|
        var g = Group.new(s, \addToTail);
        var srcG = Group.new(g, \addToTail);
        var sendG = Group.new(g, \addToTail);
        var buses = List.new;
        n.do {
            var link = Bus.audio(s, w);
            buses.add(link);
            Synth.new(("bench_src_" ++ w).asSymbol, [\link, link.index], srcG, \addToTail);
            k.do { |i|
                Synth.new(("bench_send_" ++ w).asSymbol,
                    [\in, link.index, \out, destBuses[w][i].index, \amp, 0.5],
                    sendG, \addToTail);
            };
        };
        (nodes: [g], buses: buses.asArray)
    };

    buildC = { |k, w, n|
        var g = Group.new(s, \addToTail);
        var srcG = Group.new(g, \addToTail);
        var sendG = Group.new(g, \addToTail);
        var buses = List.new;
        n.do {
            var link = Bus.audio(s, w);
            var args = [\link, link.index];
            buses.add(link);
            k.do { |i|
                args = args ++ [("out" ++ i).asSymbol, destBuses[w][i].index,
                    ("amp" ++ i).asSymbol, 0.5];
            };
            Synth.new(("bench_src_" ++ w).asSymbol, [\link, link.index], srcG, \addToTail);
            Synth.new(("bench_C_" ++ k ++ "_" ++ w).asSymbol, args, sendG, \addToTail);
        };
        (nodes: [g], buses: buses.asArray)
    };

    buildD = { |k, w, n|
        var g = Group.new(s, \addToTail);
        var srcG = Group.new(g, \addToTail);
        var sendG = Group.new(g, \addToTail);
        var buses = List.new;
        n.do {
            var link = Bus.audio(s, w);
            buses.add(link);
            Synth.new(("bench_src_" ++ w).asSymbol, [\link, link.index], srcG, \addToTail);
            k.do { |i|
                w.do { |ch|
                    Synth.new(\bench_send_mono,
                        [\in, link.index + ch, \out, destBuses[w][i].index + ch, \amp, 0.5],
                        sendG, \addToTail);
                };
            };
        };
        (nodes: [g], buses: buses.asArray)
    };

    measureCase = { |buildFn, k, w, n|
        var built = buildFn.(k, w, n);
        var reading;
        1.2.wait;
        reading = sampleOnce.();
        built[\nodes].do { |x| x.free };
        built[\buses].do { |b| b.free };
        0.3.wait;
        reading
    };

    // ------------------------------------------------------------------
    // Sweep
    // ------------------------------------------------------------------
    combos.do { |c|
        var k = c[0], w = c[1];
        var ns = if(onlyBD) { if(w == 2) { [100, 400] } { [50, 100, 200] } }
                { if(w == 2) { if(k == 4) { [100] } { [100, 400] } } { [50, 200] } };
        ns.do { |n|
            var baseline, rounds = (S0: List.new, A: List.new, B: List.new, C: List.new, D: List.new);
            var fns = if(onlyBD.not)
                { [\S0 -> buildS0, \A -> buildA, \B -> buildB, \C -> buildC, \D -> buildD] }
                { [\S0 -> buildS0, \B -> buildB, \D -> buildD] };
            var cases = if(onlyBD.not) { [\A, \B, \C, \D] } { [\B, \D] };

            if(stopped.not and: { s.serverRunning.not }) { stopped = true };
            if(stopped.not) {
                1.0.wait;
                baseline = sampleOnce.();
                ("K=" ++ k ++ " w=" ++ w ++ " N=" ++ n ++ " idle+bg: avgCPU="
                    ++ baseline[\avg].round(0.01)).postln;
                3.do {
                    fns.do { |assoc|
                        if(stopped.not) {
                            var r = measureCase.(assoc.value, k, w, n);
                            if(s.serverRunning.not) { stopped = true };
                            rounds[assoc.key].add(r[\avg]);
                        };
                    };
                };
                if(stopped) { ("K=" ++ k ++ " N=" ++ n ++ ": server dropped out").postln };
                if(rounds[\S0].size == 3 and: { rounds[\D].size == 3 }) {
                    var s0 = meanSD.(rounds[\S0]);
                    results.add((case: \S0, k: k, w: w, n: n, total: s0, delta: [0, 0]));
                    cases.do { |cs|
                        var deltas = rounds[cs].collect { |v, i| v - rounds[\S0][i] };
                        results.add((case: cs, k: k, w: w, n: n,
                            total: meanSD.(rounds[cs]), delta: meanSD.(deltas)));
                    };
                };
            };
        };
    };

    bgGroup.free;
    0.3.wait;

    "".postln;
    ("block size " ++ s.options.blockSize ++ ", sr " ++ s.sampleRate
        ++ ", background " ++ bgN ++ " sources").postln;
    if(stopped) { "STOPPED EARLY -- server dropped out".postln };
    "case, K, w, N, total avgCPU% (mean +/- sd), delta vs S0 (mean +/- sd), delta/voice, delta/send-node".postln;
    results.do { |r|
        var nodesPer = switch(r[\case], \B, { r[\k] }, \D, { r[\k] * r[\w] }, { 1 });
        ("%, %, %, %, % +/- %, % +/- %, %, %".format(r[\case], r[\k], r[\w], r[\n],
            r[\total][0].round(0.01), r[\total][1].round(0.01),
            r[\delta][0].round(0.01), r[\delta][1].round(0.01),
            (r[\delta][0] / r[\n]).round(0.00001),
            (r[\delta][0] / (r[\n] * nodesPer)).round(0.00001))).postln;
    };

    0.exit;
});
