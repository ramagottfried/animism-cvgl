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

VBAP lives in its own file, test_vbap.scd, because it can take scsynth down and
run.sh gives each file its own process. Section 6 here only checks the parts of
VBAP that are safe from inside this suite.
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

            eqArr.value("linearGains centre of 2 channels", ~panLib.linearGains(0.5, ( chans: 2 )), [0.5, 0.5]);
            eqArr.value("linear hard left", ~panLib.linearGains(0, ( chans: 2 )), [1.0, 0.0]);
            eqArr.value("linear hard right", ~panLib.linearGains(1, ( chans: 2 )), [0.0, 1.0]);
            eqArr.value("linear sits on channel 1 of 4",
                ~panLib.linearGains(1, ( chans: 4 )), [0.0, 1.0, 0.0, 0.0]);
            eqArr.value("linear does NOT wrap (that is what ring is for)",
                ~panLib.linearGains(3.5, ( chans: 4 )), [0.0, 0.0, 0.0, 0.5]);

            // widen: the mono / stereo / wide contract every SynthDef relies on
            eqArr.value("widen of one mono source is just the pan",
                ~panLib.widen([1.0], [0.5], { |s, p| ~panLib.linear(s, p, ( chans: 2 )) }),
                [0.5, 0.5]);
            eqArr.value("widen of a stereo pair at width 1.0 is hard L/R -- "
                ++ "sineSlider's old behaviour, preserved by its default",
                ~panLib.widen([1.0, 1.0], [0.5 - 0.5, 0.5 + 0.5],
                    { |s, p| ~panLib.linear(s, p, ( chans: 2 )) }),
                [1.0, 1.0]);
            eqArr.value("widen narrows toward centre as width shrinks",
                ~panLib.widen([1.0, 0.0], [0.4, 0.6],
                    { |s, p| ~panLib.linear(s, p, ( chans: 2 )) }),
                [0.6, 0.4]);

            // SEQUENCED, not nested. Written as
            //     ~ok.(name, { thatThrows; false }.try { true })
            // these assertions can silently never run: sclang discards the
            // pending ~ok frame when the throw happens deep enough inside an
            // argument, and the suite gets shorter rather than redder. Two of
            // the five below were doing exactly that. Full note above ~report
            // in lib/harness.scd; ~report is given an expected count at the end
            // of this file so a repeat is a FAIL rather than a quiet shrink.
            {
                var threw = { |f| { f.value; false }.try { true } };
                var widenMismatch, encodeNoOrder, vbapNoConfig;
                var vbapNoDirections, bareCount;

                widenMismatch = threw.({
                    ~panLib.widen([1.0, 1.0], [0.5], { |s, p| [s] }) });
                ~ok.("widen rejects a position/signal count mismatch", widenMismatch);

                // hoa.encode is implemented now (see test_hoa.scd); what is
                // asserted here is that its config errors still name the fix
                encodeNoOrder = threw.({ ~panLib.hoa.nHarm(( chans: 2 )) });
                ~ok.("hoa rejects a config with no hoaOrder", encodeNoOrder);

                vbapNoConfig = threw.({ ~panLib.vbapGains(0, nil) });
                ~ok.("vbap without a speaker config says so instead of failing on nil",
                    vbapNoConfig);

                vbapNoDirections = threw.({ ~panLib.vbapBufnum(( chans: 2 )) });
                ~ok.("a config without positions says so instead of failing on nil",
                    vbapNoDirections);

                // `channels` and the positions describe the same array, so a
                // disagreement is a config bug and never a thing to guess at.
                // buildSpeakerBuffers runs positionsOf over every ~speakers
                // entry at boot, so this fails the BOOT rather than surfacing
                // later as a channel that never sounds.
                ~ok.("channels fewer than positions is refused",
                    threw.({ ~panLib.positionsOf(( chans: 2, azim: [0, 90, 180, 270] ), \x) }));
                ~ok.("...and more than positions, equally",
                    threw.({ ~panLib.positionsOf(( chans: 8, azim: [0, 90] ), \x) }));
                ~ok.("...caught at boot, by buildSpeakerBuffers",
                    threw.({ ~panLib.buildSpeakerBuffers(s, ( bad: ( chans: 8, azim: [0, 90] ) )) }));
                ~ok.("omitting channels is fine -- the positions are the count",
                    ~panLib.positionsOf(( azim: [0, 120, 240] ), \x).size == 3);

                // Spat's angles wrap: -180..180 and 0..360 are the same ring,
                // and nothing here normalises, because sin/cos are periodic.
                // AZIMUTH IS CLOCKWISE-POSITIVE, so 90 is the RIGHT speaker.
                // The two spellings have to agree about that, and only one of
                // them has a handedness of its own: atan2 is CCW-positive with
                // y to the left, so positionsOf negates for xy/xyz. Without
                // that, the same physical array declared both ways comes back
                // mirrored and nothing says so.
                //
                // A speaker at azimuth +90 (clockwise = right) has y = -1,
                // because the axes are x front, y LEFT.
                ~near.("azim +90 and xy [0, -1] are the same speaker",
                    ~panLib.positionsOf(( chans: 1, xy: [0, -1] ), \r)[0][0],
                    90, 1e-9);
                ~near.("...and azim -90 is xy [0, 1], to the left",
                    ~panLib.positionsOf(( chans: 1, xy: [0, 1] ), \l)[0][0],
                    -90, 1e-9);
                ~near.("straight ahead is 0 in both",
                    ~panLib.positionsOf(( chans: 1, xy: [1, 0] ), \f)[0][0],
                    0, 1e-9);
                ~near.("...and xyz keeps elevation positive UP",
                    ~panLib.positionsOf(( chans: 1, xyz: [1, 0, 1] ), \u)[0][1],
                    45, 1e-9);

                ~ok.("signed and unsigned azimuths give the same directions",
                    (~panLib.hoa.directionsOf(( azim: [-135, -45] ), \a).flop[0]
                        - ~panLib.hoa.directionsOf(( azim: [225, 315] ), \b).flop[0])
                        .collect { |r| (r / 2pi).round.absdif(r / 2pi) }.every { |d| d < 1e-9 });

                bareCount = threw.({ ~panLib.linearGains(0.5, 2) });
                ~ok.("a bare channel count is rejected, not silently accepted",
                    bareCount);
            }.value;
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
        // 5. A moving source: no dead zone anywhere.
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
        // 6. VBAP: language side only. The UGEN IS DELIBERATELY NOT ASSERTED.
        //
        // Not because it is broken -- it works; it pans correctly in a normal
        // sclang or IDE session. Because THIS HARNESS cannot measure it. Probed
        // headlessly it reported all-zero gains at every azimuth and repeatedly
        // took scsynth down, and none of that reproduced interactively. Whatever
        // that is -- the offline/NRT-ish conditions, the probe synths, the way
        // this file reads UGen output -- the readings were an artefact of the
        // measurement, not a property of VBAP, and an assertion built on them
        // would fail for the wrong reason and mislead the next person.
        //
        // What IS asserted below is the language side, which is deterministic
        // and harness-independent. For the UGen, use ears or a scope:
        //     tests/sc/probe_vbap.scd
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
            ~note.("the speaker matrices compute and land on the server "
                ++ "correctly -- that much is safe to assert here");
            ~note.("the UGen itself is NOT tested in this harness: probed "
                ++ "headlessly it read all-zero gains and crashed the server, "
                ++ "and neither reproduces in a normal session. Check VBAP by "
                ++ "ear or on a scope -- see tests/sc/probe_vbap.scd");

            buf.free;
            s.sync;
        }.value;

        // The count is not decoration: this file asserts on thrown errors, and
        // an assertion of that shape can vanish rather than fail. It reported
        // 32 for a while with 33 written.
        ~report.("pan methods", 42);
    };
});
