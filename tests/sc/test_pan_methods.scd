/*
============================================================================
panLinear and panRing, as BODIES: a known `pos` puts signal on the expected
channels at the expected gains.

There is no panning library any more (lib/PanLib.scd was removed). Each method
is a body file in the SuperCollider repo's synths/ -- panLinear.scd,
panRing.scd -- built per geometry by a ~synthDefs entry, e.g.

    ( name: \lin8, body: \panLinear, inChans: 1, speakers: \main )

and these tests build them through the framework's real loadBodies /
loadOrBuildSynths path, spawn  source -> body -> meter, and read the per-channel
levels off the output bus (lib/panprobe.scd). The source is DC.ar, so a gain
stage's output is a constant the meter reads back exactly. The expected numbers
are DERIVED here from the math of each law, not copied from a run:

    panLinear   triangular window, amplitude-preserving: pos is DEGREES, one
                lap of the array is 360, so channel i sits at i * 360/n and the
                gain is max(0, 1 - |pos * n/360 - i|). Does NOT wrap.
    panRing     PanAz, orientation 0 (pos 0 ON channel 0), width 2: equal-power
                over the two nearest channels -- cos/sin of the fractional
                position * 90 degrees -- and it DOES wrap.

Also: a 2-channel build places each input at its own pos/pos2; `pos` follows an
audio-rate map (/n_mapa from an audio bus) because that is how cues map phrases
onto it; and the removed forms of the old render design throw with their
replacement. VBAP lives in test_vbap.scd (its own process -- it can take
scsynth down).
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var r, msg, ab, cb, writer, near, expectLin, expectRing;
        var n8 = 8;

        near = { |name, got, want, tol = 1e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.asString ++ " want " ++ want.round(1e-4).asString)
        };
        // Expected gains straight from each law, for an n-channel array.
        expectLin = { |deg, n|
            var p = deg * (n / 360);
            n.collect { |i| (1 - (p - i).abs).max(0) }
        };
        expectRing = { |deg, n|
            // equal-power over the two nearest; wraps. f in channel units.
            var f = ((deg / 360) * n) % n;
            var lo = f.floor.asInteger, frac = f - lo, g = 0 ! n;
            g[lo % n] = (frac * 0.5pi).cos;
            g[(lo + 1) % n] = g[(lo + 1) % n] + (frac * 0.5pi).sin;
            g
        };

        ~ppInit.(( main: ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ),
                   stereo: ( chans: 2 ) ));
        ~ppBuild.([
            ( name: \lin8,  body: \panLinear, inChans: 1, speakers: \main ),
            ( name: \ring8, body: \panRing,   inChans: 1, speakers: \main ),
            ( name: \lin8x2,  body: \panLinear, inChans: 2, speakers: \main ),
            ( name: \ring8x2, body: \panRing,   inChans: 2, speakers: \main ),
            ( name: \linSt,  body: \panLinear, inChans: 1, speakers: \stereo ),
            ( name: \ringSt, body: \panRing,   inChans: 1, speakers: \stereo ) ]);

        // ------------------------------------------------------------------
        // 0. The instrument, through this exact path
        // ------------------------------------------------------------------
        {
            var bus = Bus.audio(s, 4), src;
            SynthDef(\__known, { |b| Out.ar(b, [DC.ar(0.1), DC.ar(0.2), DC.ar(0.4), DC.ar(0.8)]) }).add;
            s.sync;
            src = Synth(\__known, [\b, bus.index], 1700);
            r = ~ppMeter.(bus.index, 4);
            src.free; bus.free;
            near.("the meter reads a known 4-channel DC array back exactly",
                r, [0.1, 0.2, 0.4, 0.8], 1e-4);
        }.value;
        r = ~ppLevels.(\lin8, [1], [\pos, 0], 8);
        ~ok.("...and the pan body actually builds and runs (a def with no \\out"
            ++ " would read all zeros here)", r.notNil and: { r.abs.sum > 0.5 },
            "got " ++ r);

        // ------------------------------------------------------------------
        // 1. panLinear on an 8-speaker ring
        // ------------------------------------------------------------------
        [0, 45, 135, 315].do { |deg|
            r = ~ppLevels.(\lin8, [1], [\pos, deg], 8);
            near.("panLinear pos " ++ deg ++ " sits ON channel " ++ (deg / 45).asInteger,
                r, expectLin.(deg, n8));
        };
        r = ~ppLevels.(\lin8, [1], [\pos, 22.5], 8);
        near.("panLinear pos 22.5 splits 0.5 / 0.5 over channels 0 and 1 (amplitude"
            ++ " preserving, so the pair sums to 1)", r, expectLin.(22.5, n8));
        r = ~ppLevels.(\lin8, [1], [\pos, 10], 8);
        near.("panLinear pos 10 is 1 - 10/45 on channel 0 and 10/45 on channel 1",
            r, expectLin.(10, n8));
        r = ~ppLevels.(\lin8, [1], [\pos, 337.5], 8);
        near.("panLinear does NOT wrap: 337.5 is half on channel 7 and nothing on 0",
            r, expectLin.(337.5, n8));

        // ------------------------------------------------------------------
        // 2. panRing on the same ring
        // ------------------------------------------------------------------
        [0, 90, 225].do { |deg|
            r = ~ppLevels.(\ring8, [1], [\pos, deg], 8);
            near.("panRing pos " ++ deg ++ " sits ON channel " ++ (deg / 45).asInteger
                ++ " (orientation 0, not PanAz's default 0.5)",
                r, expectRing.(deg, n8));
        };
        r = ~ppLevels.(\ring8, [1], [\pos, 22.5], 8);
        near.("panRing pos 22.5 is equal-POWER: 0.7071 on channels 0 and 1",
            r, expectRing.(22.5, n8));
        r = ~ppLevels.(\ring8, [1], [\pos, 10], 8);
        near.("panRing pos 10 follows cos/sin of the fraction * 90 deg",
            r, expectRing.(10, n8));
        ~near.("...and its squared gains sum to 1", r.squared.sum, 1.0, 1e-3);
        r = ~ppLevels.(\ring8, [1], [\pos, 337.5], 8);
        near.("panRing DOES wrap: 337.5 is 0.7071 on channel 7 AND on channel 0",
            r, expectRing.(337.5, n8));

        // ------------------------------------------------------------------
        // 3. a stereo pair -- the width comes from the array, not the method
        // ------------------------------------------------------------------
        r = ~ppLevels.(\linSt, [1], [\pos, 0], 2);
        near.("panLinear on a stereo pair: pos 0 is hard channel 0", r, [1, 0]);
        r = ~ppLevels.(\linSt, [1], [\pos, 180], 2);
        near.("...pos 180 is hard channel 1 (360 degrees is one lap of TWO channels)",
            r, [0, 1]);
        r = ~ppLevels.(\linSt, [1], [\pos, 90], 2);
        near.("...pos 90 is the centre, 0.5 / 0.5", r, [0.5, 0.5]);
        r = ~ppLevels.(\ringSt, [1], [\pos, 90], 2);
        near.("panRing on a stereo pair: pos 90 is the centre, 0.7071 / 0.7071",
            r, [0.5.sqrt, 0.5.sqrt]);

        // ------------------------------------------------------------------
        // 4. two input channels: each at its OWN position, summed
        // ------------------------------------------------------------------
        r = ~ppLevels.(\lin8x2, [1, 0.25], [\pos, 90, \pos2, 270], 8);
        near.("panLinear inChans 2: input 0 lands at pos (channel 2), input 1 at"
            ++ " pos2 (channel 6), each at its own level",
            r, [0, 0, 1, 0, 0, 0, 0.25, 0]);
        r = ~ppLevels.(\lin8x2, [1, 0.25], [\pos, 270, \pos2, 90], 8);
        near.("...swapping the positions swaps the channels, so input 0 follows"
            ++ " `pos` and input 1 follows `pos2`", r, [0, 0, 0.25, 0, 0, 0, 1, 0]);
        r = ~ppLevels.(\lin8x2, [1, 0.5], [\pos, 45, \pos2, 45], 8);
        near.("...two inputs at ONE place add (1 + 0.5 on channel 1)",
            r, [0, 1.5, 0, 0, 0, 0, 0, 0]);
        r = ~ppLevels.(\ring8x2, [1, 0.25], [\pos, 90, \pos2, 270], 8);
        near.("panRing inChans 2: same independence",
            r, [0, 0, 1, 0, 0, 0, 0.25, 0]);
        r = ~ppLevels.(\ring8x2, [1, 0.5], [\pos, 22.5, \pos2, 202.5], 8);
        near.("panRing inChans 2 between speakers: 0.7071 pairs at 0/1 and 4/5,"
            ++ " scaled by each input",
            r, [0.5.sqrt, 0.5.sqrt, 0, 0, 0.5.sqrt * 0.5, 0.5.sqrt * 0.5, 0, 0]);

        // ------------------------------------------------------------------
        // 5. `pos` follows an audio-rate map. Cues map phrases onto it with
        // /n_mapa from an audio bus. The value on the bus is DEGREES.
        // ------------------------------------------------------------------
        ab = Bus.audio(s, 1);
        cb = Bus.control(s, 1);
        SynthDef(\__posdc, { |b = 0, v = 0| Out.ar(b, K2A.ar(v)) }).add;
        s.sync;
        writer = Synth(\__posdc, [\b, ab.index, \v, 45], 1700);
        cb.set(22.5);

        r = ~ppLevels.(\lin8, [1], [], 8,
            { |syn| s.sendMsg("/n_mapa", syn.nodeID, "pos", ab.index) });
        near.("panLinear: /n_mapa of `pos` onto an audio bus carrying 45 -> channel 1",
            r, expectLin.(45, n8));
        writer.set(\v, 112.5);
        0.1.wait;
        r = ~ppLevels.(\lin8, [1], [], 8,
            { |syn| s.sendMsg("/n_mapa", syn.nodeID, "pos", ab.index) });
        near.("...a different value on the bus (112.5) lands where it says"
            ++ " (half on channels 2 and 3)", r, expectLin.(112.5, n8));
        r = ~ppLevels.(\ring8, [1], [], 8,
            { |syn| s.sendMsg("/n_mapa", syn.nodeID, "pos", ab.index) });
        near.("panRing: the same map follows too (112.5 -> 0.7071 on 2 and 3)",
            r, expectRing.(112.5, n8));
        r = ~ppLevels.(\lin8, [1], [], 8,
            { |syn| s.sendMsg("/n_map", syn.nodeID, "pos", cb.index) });
        ~ok.("a CONTROL-bus /n_map onto the .ar `pos` is applied too (22.5 -> 0.5/0.5)",
            ~ppNear.(r, expectLin.(22.5, n8)), "got " ++ r);
        writer.free; ab.free; cb.free;

        // ------------------------------------------------------------------
        // 6. Removed forms and bad entries THROW, naming what to do instead
        // ------------------------------------------------------------------
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \bad1, body: \panLinear, inChans: 1 )], ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a pan entry with no `speakers:` throws and says so",
            msg.contains("no `speakers:`"), msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \bad2, body: \panLinear, inChans: 1, speakers: \nowhere )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a `speakers:` that names no ~speakers array lists the known ones",
            msg.contains("nowhere") and: { msg.contains("main") }, msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \bad3, body: \panLinear, inChans: 1, speakers: \main, speker: \main )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a typo'd entry key is rejected by ~synthBuildKeys, naming entry, body and key",
            msg.contains("bad3") and: { msg.contains("panLinear") }
                and: { msg.contains("speker") } and: { msg.contains("speakers") }, msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \bad4, body: \panRing, inChans: 1, speakers: \main, order: 3 )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a key another pan body owns (order:) is rejected on panRing too",
            msg.contains("order") and: { msg.contains("panRing") }, msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \bad5, body: \panLinear, inChans: 1, speakers: \main,
               renders: [( to: \mainOut )] )], ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("`renders:` on a ~synthDefs entry throws and says what replaces it",
            msg.contains("renders:") and: { msg.contains("gone") }
                and: { msg.contains("panVbap") }, msg);
        msg = ~ppErr.({ SynthDef(\__badOffer, {
            ~synthOutputWrapper.value(( render: ( sig: DC.ar(0.1) ) )) }) });
        ~ok.("a leftover `render:` offer throws, saying to offer out: and use a pan body",
            msg.contains("render:") and: { msg.contains("out:") }
                and: { msg.contains("panVbap") }, msg);
        msg = ~ppErr.({ SynthDef(\__badAux, {
            ~synthOutputWrapper.value(( aux: DC.ar(0.1) )) }) });
        ~ok.("a leftover `aux:` offer throws, naming out: and send<W>",
            msg.contains("aux") and: { msg.contains("send<W>") }, msg);

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("pan methods (bodies)", 37);
    };
});
