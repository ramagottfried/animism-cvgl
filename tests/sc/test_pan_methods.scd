/*
============================================================================
What lib/PanLib.scd is allowed to assume about its panners.

PanLib exposes panning two ways. `ring(sig, pos)` is the ordinary use -- signal
in, numChans panned signals out. `ringGains(pos)` instead feeds DC.ar(1) through
the SAME panner and uses the result AS AMPLITUDES, because GranuBuf applies its
`amps:` array per grain inside the granulator, where a downstream panner cannot
reach. That second use is only legitimate if the panner is a pure per-channel
gain on its input -- section 3 is the assertion the granular path rests on.

Also pins the numbers PanLib's channel-index convention depends on: that
orientation 0 puts pos 0 ON channel 0 (PanAz's own default of 0.5 does not),
that the pos scale is 0..2 for a full circle, and that width < 2 leaves DEAD
ZONES -- the one way to configure `ring` into silence.

VBAP (section 5) is a HAZARD block, not a PASS block. Reading the harness
strictly, HAZARD is for a defect in our own code; this is a defect in a
third-party binary that our code has to work around, which is the same
situation for the purpose that matters -- when someone rebuilds sc3-plugins the
hazard stops holding, the run FAILS, and that failure is the signal to move
~panWrapper onto VBAP and rewrite this block. That is exactly the workflow we
want, so it is filed as a hazard deliberately.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var chans, sumSq, activeCount, n = 0;

        // Reads a multichannel .ar graph as numbers. Deliberately NOT the
        // harness's ~render (mono only, one render per channel); this reads the
        // whole array in one synth. Section 0 proves the instrument before any
        // result measured with it is trusted -- an earlier version of this file
        // used RunningMax and quietly reported 0.0 for a plain SinOsc.
        chans = { |func, wait = 0.4|
            var res = nil, name = ("__pan_probe_" ++ n).asSymbol;
            n = n + 1;
            SynthDef(name, {
                SendReply.kr(Impulse.kr(30), '/panprobe', A2K.kr(func.value));
            }).add;
            s.sync;
            OSCFunc({ |msg| res = msg[3..] }, '/panprobe').oneShot;
            Synth(name);
            wait.wait;
            s.freeAll; s.sync; 0.1.wait;
            res
        };
        sumSq = { |g| g.squared.sum };
        activeCount = { |g| g.count { |x| x.abs > 1e-4 } };

        // ------------------------------------------------------------------
        // 0. The instrument itself
        // ------------------------------------------------------------------
        {
            var known = chans.value({ [DC.ar(0.11), DC.ar(0.22), DC.ar(0.33)] });
            ~ok.("probe reads a known 3-channel DC array back exactly",
                known.notNil and: {
                    (known - [0.11, 0.22, 0.33]).abs.every { |d| d < 1e-4 }
                },
                "got " ++ known);
        }.value;

        // ------------------------------------------------------------------
        // 0b. PanLib's language-side methods, against the real file.
        //
        // `linear` and `widen` are pure sclang -- they build arrays of numbers
        // when handed numbers -- so they are checked directly rather than
        // through a synth. This is the actual library, not a restatement of it.
        // ------------------------------------------------------------------
        {
            var eqArr = { |name, got, want|
                ~ok.(name,
                    (got.size == want.size) and: {
                        got.size.collect { |i| (got[i] - want[i]).abs < 1e-9 }
                            .every { |b| b }
                    },
                    "got " ++ got.asString ++ " want " ++ want.asString)
            };

            "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
            ~ok.("PanLib loads", ~panLib.notNil);

            eqArr.value("linear centre of 2 channels", ~panLib.linear(0.5, 2), [0.5, 0.5]);
            eqArr.value("linear hard left", ~panLib.linear(0, 2), [1.0, 0.0]);
            eqArr.value("linear hard right", ~panLib.linear(1, 2), [0.0, 1.0]);
            eqArr.value("linear sits on channel 1 of 4",
                ~panLib.linear(1, 4), [0.0, 1.0, 0.0, 0.0]);
            eqArr.value("linear does NOT wrap (that is what ring is for)",
                ~panLib.linear(3.5, 4), [0.0, 0.0, 0.0, 0.5]);

            // widen: the mono / stereo / wide contract every SynthDef relies on
            eqArr.value("widen of one mono source is just the pan",
                ~panLib.widen([1.0], [0.5], { |s, p| s * ~panLib.linear(p, 2) }),
                [0.5, 0.5]);
            eqArr.value("widen of a stereo pair at width 1.0 is hard L/R -- "
                ++ "sineSlider's old behaviour, preserved by its default",
                ~panLib.widen([1.0, 1.0], [0.5 - 0.5, 0.5 + 0.5],
                    { |s, p| s * ~panLib.linear(p, 2) }),
                [1.0, 1.0]);
            eqArr.value("widen narrows toward centre as width shrinks",
                ~panLib.widen([1.0, 0.0], [0.4, 0.6],
                    { |s, p| s * ~panLib.linear(p, 2) }),
                [0.6, 0.4]);

            ~ok.("widen rejects a position/signal count mismatch",
                { ~panLib.widen([1.0, 1.0], [0.5], { |s, p| [s] }); false }
                    .try { true });
            ~ok.("hoa.encode is an honest stub, not a silent no-op",
                { ~panLib.hoa.encode(1); false }.try { true });
            ~ok.("vbap without a speaker array says so instead of failing on nil",
                { ~panLib.vbapBufnum; false }.try { true });
        }.value;

        // ------------------------------------------------------------------
        // 1. Channel-index convention: pos 0 is ON channel 0
        //
        // PanLib passes orientation 0 rather than PanAz's default 0.5 so that
        // `ring` and `linear` agree on what a pan value means, and cue values
        // survive a switch between them.
        // ------------------------------------------------------------------
        {
            var atZero = chans.value({ PanAz.ar(4, DC.ar(1), 0, 1, 2, 0) });
            var scDefault = chans.value({ PanAz.ar(4, DC.ar(1), 0, 1, 2) });
            ~note.("orientation 0 at pos 0: " ++ atZero.round(1e-3));
            ~note.("PanAz's own default orientation at pos 0: " ++ scDefault.round(1e-3));
            ~near.("orientation 0 puts pos 0 fully on channel 0", atZero[0], 1.0);
            ~near.("...and nothing on channel 1", atZero[1], 0.0);
            ~near.("...and nothing on channel 3 (the other neighbour)", atZero[3], 0.0);
            ~ok.("PanAz's DEFAULT orientation would NOT have done that",
                (scDefault[0] - 1.0).abs > 0.01,
                "default put " ++ scDefault[0] ++ " on channel 0");
        }.value;

        // ------------------------------------------------------------------
        // 2. The pos scale: 0..2 spans the full circle, so PanLib scales a
        //    channel index by 2/numChans. Wraps.
        // ------------------------------------------------------------------
        {
            var toPos = { |chanIndex, numChans| chanIndex * (2 / numChans) };
            var onCh1 = chans.value({ PanAz.ar(4, DC.ar(1), toPos.value(1, 4), 1, 2, 0) });
            var onCh3 = chans.value({ PanAz.ar(4, DC.ar(1), toPos.value(3, 4), 1, 2, 0) });
            var wrapped = chans.value({ PanAz.ar(4, DC.ar(1), toPos.value(4, 4), 1, 2, 0) });
            ~near.("channel index 1 lands on channel 1", onCh1[1], 1.0);
            ~near.("channel index 3 lands on channel 3", onCh3[3], 1.0);
            ~near.("channel index 4 wraps back onto channel 0", wrapped[0], 1.0);
            ~note.("so a full circle is numChans in channel-index units, "
                ++ "and PanLib scales by 2/numChans to reach PanAz's 0..2");
        }.value;

        // ------------------------------------------------------------------
        // 3. THE ONE THAT MATTERS: PanAz is a pure per-channel gain.
        //
        // If this holds, ~panLib.ringGains is exact and GranuBuf's per-grain
        // `amps:` path gets the real panner, not an approximation of it.
        // ------------------------------------------------------------------
        {
            var pos = 0.37 * (2 / 4);   // deliberately not on a speaker
            var diff = chans.value({
                var src = SinOsc.ar(220, 0.5pi);
                PanAz.ar(4, src, pos, 1, 2, 0)
                    - (src * PanAz.ar(4, DC.ar(1), pos, 1, 2, 0))
            });
            ~ok.("PanAz(sig) equals sig * PanAz(1) on every channel",
                diff.every { |d| d.abs < 1e-6 },
                "residual " ++ diff);
            ~note.("so ~panLib.ringGains is the panner itself, not a model of it");
        }.value;

        // ------------------------------------------------------------------
        // 4. Equal power, only the bracketing pair, and the width dead zone
        // ------------------------------------------------------------------
        {
            var mid = chans.value({ PanAz.ar(4, DC.ar(1), 0.5 * (2 / 4), 1, 2, 0) });
            var narrow = chans.value({ PanAz.ar(4, DC.ar(1), 0, 1, 1, 0) });
            var narrowMid = chans.value({ PanAz.ar(4, DC.ar(1), 0.5 * (2 / 4), 1, 1, 0) });

            ~note.("halfway between channels 0 and 1: " ++ mid.round(1e-3));
            ~near.("halfway splits the pair evenly", mid[0], mid[1]);
            ~near.("the pair is equal-POWER (0.707), not equal-amplitude (0.5)",
                mid[0], 2.sqrt.reciprocal);
            ~near.("gains square-sum to 1 halfway", sumSq.value(mid), 1.0);
            ~near.("gains square-sum to 1 on a speaker",
                sumSq.value(chans.value({ PanAz.ar(4, DC.ar(1), 0, 1, 2, 0) })), 1.0);
            ~eq.("only the bracketing pair is active halfway",
                activeCount.value(mid), 2);

            // The one way to configure `ring` into silence, hence the warning
            // in PanLib's docstring.
            ~ok.("width 1 still works when sitting exactly on a speaker",
                narrow[0] > 0.9, "got " ++ narrow.round(1e-3));
            ~ok.("width 1 DROPS A SOURCE BETWEEN SPEAKERS INTO SILENCE",
                sumSq.value(narrowMid) < 0.01,
                "expected a dead zone, got " ++ narrowMid.round(1e-3));
            ~note.("that is why ~panLib.ring defaults width to 2 and its "
                ++ "docstring says below 2 leaves dead zones");
        }.value;

        // ------------------------------------------------------------------
        // 5. A moving source: no dead zone anywhere, and no crash.
        //    (VBAP, below, crashes scsynth on exactly this.)
        // ------------------------------------------------------------------
        {
            var swept = chans.value({
                PanAz.ar(4, DC.ar(1), Line.kr(0, 2, 0.2), 1, 2, 0)
            });
            ~ok.("a swept position survives and still sums to full power",
                swept.notNil and: { (sumSq.value(swept) - 1.0).abs < 0.05 },
                "got " ++ (swept !? { swept.round(1e-3) }));
        }.value;

        // ------------------------------------------------------------------
        // 6. VBAP: broken here, and NOT ASSERTED -- deliberately.
        //
        // The intent was a HAZARD, so that a rebuilt sc3-plugins would flip it
        // to FAIL and prompt moving ~panWrapper onto ~panLib.vbap. It cannot
        // be: instantiating a VBAP synth AT ALL takes scsynth down, so the
        // assertion hangs the suite rather than reporting anything. Measured
        // both ways -- a static azimuth returned all-zero gains on its own, and
        // running the same probe inside this suite killed the run.
        //
        // So this block asserts only the parts that are safe and that rule out
        // the innocent explanations, and leaves the UGen itself to the manual
        // probe. To re-check VBAP after a plugin rebuild, run:
        //     tests/sc/probe_vbap.scd        (standalone, may crash scsynth)
        // ------------------------------------------------------------------
        {
            var ring4, buf, back = nil;

            ring4 = VBAPSpeakerArray.new(2, [0, 90, 180, -90]);
            buf = ring4.loadToBuffer(s);
            s.sync; 0.4.wait;

            buf.getn(0, 4, { |a| back = a });
            while { back.isNil } { 0.05.wait };
            ~eq.("VBAPSpeakerArray's data reaches the server: dim", back[0], 2);
            ~eq.("VBAPSpeakerArray's data reaches the server: numSpeakers",
                back[1], 4);
            ~note.("the language side of VBAP is fine -- the speaker matrices "
                ++ "are computed and land on the server correctly");
            ~note.("the UGEN is what is broken: a static azimuth returns "
                ++ "all-zero gains, and a moving azimuth or live input crashes "
                ++ "scsynth. Not asserted here because it kills the suite.");
            ~note.("VBAP.scx is arm64 with api_version 3 and loads without "
                ++ "error; other sc3-plugins UGens (Gendy4) work, so this is "
                ++ "VBAP specifically, not the plugin install");

            buf.free;
            s.sync;
        }.value;

        ~report.("pan methods");
    };
});
