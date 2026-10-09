/*
============================================================================
The modular-routing RENDER STAGE, checked against a real server. A body
(synths/sine.scd) offers its raw signal as `out:`, which is one write to its own
`\out` bus; PLACEMENT is a pan body (synths/panLinear.scd, panVbap.scd,
hoaEncode.scd) built per geometry from a ~synthDefs entry and chained after it,
reading the private bus through `in` and writing `out`. There is no generated
stage and no `render:` offer any more (see test_pan_methods.scd for the
removed-form errors). docs/modular-routing-plan.md, docs/panlib-removal-plan.md.

This file runs the CHAIN with a real signal and nulls the output against the
math -- not a structure check. The source is a 300 Hz sine, recorded off its own
bus; the pan output is recorded off the destination bus; both land in one
group in node order, so a sample of one lines up with the same sample of the
other and the expected output is exactly  gain * source  per channel.

Sections:
  1. static: sine -> panLinear / panVbap on an 8-ring and hoaEncode order 3, at
     several positions; every output channel nulls against (gain * source),
     residual <= 1e-4, with the gains from the law, and not silent.
  2. a SWEPT position: panLinear's `pos` mapped (/n_mapa) onto an audio-rate
     ramp 0 -> 45 degrees; channel 0 must be source * (1 - ramp/45) and channel
     1 source * ramp/45 sample by sample -- placement follows a modulation bus.
  3. width 2: a 2-channel source through two mono panLinear nodes (one per
     channel) at their own pos equals the two mono placements summed.
  4. silent by default: a pan stage fed a live `in` but with `out` left at its
     default -1 writes nothing to hardware buses 0..1; and one with `in` unset
     is silent on its (wired) output.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numAudioBusChannels = 1024;
s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;
s.options.maxNodes = 4096;

s.waitForBoot({
    fork {
        var sr, rec, residual, peak, azims = [0, 45, 90, 135, 180, 225, 270, 315];
        var srcBus, outBus, dur = 0.3, frames;
        var linGains, vbapGains;

        ~ppInit.(( main: ( chans: 8, azim: azims ) ));
        ~ppBuild.([
            ( name: \sine,    body: \sine,      inChans: 1 ),
            ( name: \lin8,    body: \panLinear, inChans: 1, speakers: \main ),
            ( name: \vb8,     body: \panVbap,   inChans: 1, speakers: \main ),
            ( name: \hoa3,    body: \hoaEncode, inChans: 1, order: 3 ) ]);
        sr = s.sampleRate;
        frames = (dur * sr).round.asInteger;

        // One recorder per width: records `bus` (width channels) for the buffer's length.
        [1, 2, 8, 16].do { |w|
            SynthDef(("t_rec" ++ w).asSymbol, { |bus = 0, bufnum = 0|
                RecordBuf.ar(In.ar(bus, w), bufnum, loop: 0, doneAction: 2);
            }).add;
        };
        s.sync;

        // Runs `spawn.(group)` (which creates the chain, in order, at the tail of
        // the group) and records each [bus, width] in `specs` after it. Returns,
        // per spec, an array of `width` channel arrays.
        rec = { |specs, spawn|
            var bufs = specs.collect { |sp| Buffer.alloc(s, frames, sp[1]) };
            var g, arrs;
            s.sync;
            g = Group(1700, \addToTail);
            s.sync;
            s.makeBundle(nil, {
                spawn.value(g);
                specs.do { |sp, i|
                    Synth(("t_rec" ++ sp[1]).asSymbol, [\bus, sp[0], \bufnum, bufs[i].bufnum],
                        g, \addToTail) };
            });
            (dur + 0.3).wait;
            arrs = bufs.collect { |b, i|
                var a = nil;
                b.loadToFloatArray(action: { |x| a = x });
                while { a.isNil } { 0.05.wait };
                a.clump(specs[i][1]).flop.collect(_.as(Array))
            };
            g.free; bufs.do(_.free);
            s.sync;
            arrs
        };
        // max |a - b| over every sample of every channel
        residual = { |a, b, from = 0|
            var m = 0;
            a.size.do { |ch| (a[ch].size - from).do { |j|
                var i = j + from; m = max(m, (a[ch][i] - b[ch][i]).abs) } };
            m
        };
        peak = { |a| a.collect { |ch| ch.abs.maxItem }.maxItem };

        linGains = { |deg| var p = deg * (8 / 360); 8.collect { |i| (1 - (p - i).abs).max(0) } };
        // VBAP at a position between two ring speakers: centre of a pair is 1/sqrt(2) each
        vbapGains = { |deg|
            var g = 0 ! 8;
            if(azims.includes(deg)) { g[azims.indexOf(deg)] = 1 } {
                g[(deg / 45).floor.asInteger] = 0.5.sqrt;
                g[((deg / 45).floor.asInteger + 1) % 8] = 0.5.sqrt };
            g
        };

        srcBus = Bus.audio(s, 1);
        outBus = Bus.audio(s, 16);

        // ------------------------------------------------------------------
        // 0. The instrument: the recording of the source alone is a live sine
        // ------------------------------------------------------------------
        {
            var a = rec.([[srcBus.index, 1]], { |g|
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail) });
            ~ok.("the source alone records as a 300 Hz sine of amplitude 0.5 (peak 0.45..0.5)",
                peak.(a[0]) > 0.45 and: { peak.(a[0]) <= 0.5001 }, "peak " ++ peak.(a[0]));
        }.value;

        // ------------------------------------------------------------------
        // 1. Static placement: output == gain * source, channel by channel
        // ------------------------------------------------------------------
        [[\lin8, 45, linGains.(45), 8], [\lin8, 22.5, linGains.(22.5), 8],
         [\lin8, 100, linGains.(100), 8], [\vb8, 90, vbapGains.(90), 8],
         [\vb8, 22.5, vbapGains.(22.5), 8]].do { |c|
            var def = c[0], deg = c[1], gains = c[2], w = c[3], a, want, skip;
            a = rec.([[srcBus.index, 1], [outBus.index, w]], { |g|
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail);
                Synth(def, [\in, srcBus.index, \out, outBus.index, \pos, deg], g, \addToTail) });
            want = gains.collect { |gn| a[0][0] * gn };
            // VBAP.ar ramps its gains in from zero over the first blocks, so the
            // sample-exact null is taken after the first 100 ms there; the
            // placement laws without a smoother null from sample 0.
            skip = if(def == \vb8) { (0.1 * sr).asInteger } { 0 };
            ~ok.(def ++ " pos " ++ deg ++ ": every channel nulls against gain * source"
                ++ " (residual <= 1e-4 from sample " ++ skip ++ ", gains "
                ++ gains.round(1e-3) ++ ")",
                residual.(a[1], want, skip) <= 1e-4, "residual " ++ residual.(a[1], want, skip));
            ~ok.("...and the output is not silent", peak.(a[1]) > 0.1, "peak " ++ peak.(a[1]));
        };
        {
            // hoaEncode order 3 at 90 deg: W = 1, Y = -sqrt(3) (pos is Spat style, ATK is counter-clockwise), Z = 0, X = 0 (ATK, N3D)
            var a = rec.([[srcBus.index, 1], [outBus.index, 16]], { |g|
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail);
                Synth(\hoa3, [\in, srcBus.index, \out, outBus.index, \pos, 90], g, \addToTail) });
            ~ok.("hoaEncode order 3 pos 90: W = source and Y = -sqrt(3) * source (nulls <= 1e-4)",
                residual.([a[1][0], a[1][1]],
                    [a[0][0], a[0][0] * 3.sqrt.neg]) <= 1e-4,
                "residual " ++ residual.([a[1][0], a[1][1]], [a[0][0], a[0][0] * 3.sqrt.neg]));
            ~ok.("...and X (channel 3) and Z (channel 2) are silent",
                peak.([a[1][2], a[1][3]]) <= 1e-4, "peak " ++ peak.([a[1][2], a[1][3]]));
        }.value;

        // ------------------------------------------------------------------
        // 2. A swept position: pos mapped onto an audio-rate ramp 0 -> 45 deg
        // ------------------------------------------------------------------
        {
            var rampBus = Bus.audio(s, 1), a, want0, want1;
            SynthDef(\t_ramp, { |out = 0| Out.ar(out, Line.ar(0, 45, 0.25, doneAction: 0)) }).add;
            s.sync;
            a = rec.([[srcBus.index, 1], [outBus.index, 8], [rampBus.index, 1]], { |g|
                var p;
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail);
                Synth(\t_ramp, [\out, rampBus.index], g, \addToTail);
                p = Synth(\lin8, [\in, srcBus.index, \out, outBus.index], g, \addToTail);
                s.sendMsg("/n_mapa", p.nodeID, "pos", rampBus.index);
            });
            // expected from the RECORDED ramp: ch0 = src (1 - r/45), ch1 = src r/45
            want0 = a[0][0].collect { |x, i| x * (1 - (a[2][0][i] / 45)) };
            want1 = a[0][0].collect { |x, i| x * (a[2][0][i] / 45) };
            ~ok.("the ramp itself sweeps 0 -> ~45 over the recording",
                a[2][0][frames - 1] > 40 and: { a[2][0][10] < 1 },
                "ends at " ++ a[2][0][frames - 1]);
            ~ok.("swept pos: channel 0 follows source * (1 - ramp/45), residual <= 1e-4",
                residual.([a[1][0]], [want0]) <= 1e-4, "residual " ++ residual.([a[1][0]], [want0]));
            ~ok.("...and channel 1 follows source * ramp/45, residual <= 1e-4",
                residual.([a[1][1]], [want1]) <= 1e-4, "residual " ++ residual.([a[1][1]], [want1]));
            ~ok.("...and channels 2-7 stay silent through the whole sweep",
                peak.(a[1][2..7]) <= 1e-4, "peak " ++ peak.(a[1][2..7]));
            rampBus.free;
        }.value;

        // ------------------------------------------------------------------
        // 3. Width 2: one 2-channel source, two mono pans, one per channel
        // ------------------------------------------------------------------
        {
            var priv2 = Bus.audio(s, 2), a, want;
            SynthDef(\t_two, { |out = 0|
                Out.ar(out, [SinOsc.ar(300, 0, 0.5), SinOsc.ar(450, 0, 0.25)]) }).add;
            s.sync;
            a = rec.([[priv2.index, 2], [outBus.index, 8]], { |g|
                Synth(\t_two, [\out, priv2.index], g, \addToTail);
                Synth(\lin8, [\in, priv2.index, \out, outBus.index,
                    \pos, 45], g, \addToTail);
                Synth(\lin8, [\in, priv2.index + 1, \out, outBus.index,
                    \pos, 225], g, \addToTail) });
            // input 0 on channel 1 (45 deg), input 1 on channel 5 (225 deg)
            want = 8.collect { |ch| case { ch == 1 } { a[0][0] } { ch == 5 } { a[0][1] }
                { 0 ! frames } };
            ~ok.("width 2: one pan puts channel 0 on speaker 1 and another channel 1 on speaker 5,"
                ++ " everything else silent (residual <= 1e-4)",
                residual.(a[1], want) <= 1e-4, "residual " ++ residual.(a[1], want));
            ~ok.("...and neither is silent", peak.([a[1][1], a[1][5]]) > 0.1);
            priv2.free;
        }.value;

        // ------------------------------------------------------------------
        // 4. Silent by default: unwired ends read and write nothing
        // ------------------------------------------------------------------
        {
            var a, b;
            // `out` left at -1, `in` live: nothing may reach hardware buses 0..1
            a = rec.([[0, 2]], { |g|
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail);
                Synth(\lin8, [\in, srcBus.index, \pos, 0], g, \addToTail) });
            ~ok.("a pan stage with `out` unset writes nothing to buses 0..1 (peak "
                ++ peak.(a[0]) ++ ")", peak.(a[0]) == 0);
            // `in` left at -1, `out` wired: the destination stays silent
            b = rec.([[outBus.index, 8]], { |g|
                Synth(\sine, [\out, srcBus.index, \freq, 300, \amp, 0.5], g, \addToTail);
                Synth(\lin8, [\out, outBus.index, \pos, 0], g, \addToTail) });
            ~ok.("a pan stage with `in` unset is silent on its wired output (peak "
                ++ peak.(b[0]) ++ ")", peak.(b[0]) == 0);
        }.value;

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("render_stage", 22);
    };
});
