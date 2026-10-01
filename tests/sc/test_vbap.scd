/*
============================================================================
VBAP, end to end, as a BODY: ~speakerLib.buildSpeakerBuffers -> synths/panVbap.scd
built from a ~synths entry -> real audio on a bus.

Its own file, not part of test_pan_methods.scd, because VBAP can take scsynth
down and run.sh gives each file its own process -- a crash here costs this
suite only. Everything below uses ~speakerLib.makeVbapBuffer (via
buildSpeakerBuffers), which is the safe path; the UNSAFE path (VBAPSpeakerArray's
own loadToBuffer) is deliberately never instantiated here. See
tests/sc/probe_vbap.scd to exercise that by hand.

The bug being guarded against: for 2D, vbap.sc writes 10 floats per speaker set
while VBAP.cpp reads and strides 6, so the plugin believes there are more sets
than exist and reads speaker INDICES out of neighbouring sets' unread data. An
index past the output count writes outside the array and scsynth dies.
makeVbapBuffer repacks to 6. If someone "simplifies" it back to loadToBuffer,
this file stops passing -- by crashing, which run.sh reports as a timeout.

What is measured, with the numbers derived from the MATH, not from a run:

  * a position ON a speaker puts unit gain on that channel and nothing else;
  * a position BETWEEN two speakers lands on exactly that pair and no other
    channel, with the gains the tangent law gives (VBAP on a symmetric pair IS
    the tangent law) normalised to unit power. At the pair's centre that is
    1/sqrt(2) each;
  * the +/-30 stereo pair, the usual monitor layout;
  * a 2-input build places each input at its own pos/pos2;
  * `pos` follows an audio-rate map (/n_mapa), which is how cues drive it.

Section 0 validates the measurement before anything is measured with it.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var r, msg, near, tangent, ab, writer, spk;
        var dirs = [0, 45, 90, 135, 180, 225, 270, 315];

        near = { |name, got, want, tol = 2e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.round(1e-4).asString ++ " want " ++ want.round(1e-4).asString)
        };
        // Tangent-law gains for a source `deg` off the bisector of a pair whose
        // half-angle is `half`, positive toward the FIRST speaker; unit power.
        tangent = { |deg, half|
            var ratio = deg.degrad.tan / half.degrad.tan;      // (ga-gb)/(ga+gb)
            var ga = 1 + ratio, gb = 1 - ratio;
            var norm = (ga.squared + gb.squared).sqrt;
            [ga / norm, gb / norm]
        };

        ~ppInit.(( main: ( chans: 8, azim: dirs ),
                   mon:  ( chans: 2, azim: [30, -30] ),
                   flat: ( chans: 2 ) ));
        ~ppBuild.([
            ( name: \vb8,    def: \panVbap, inChans: 1, speakers: \main ),
            ( name: \vb8x2,  def: \panVbap, inChans: 2, speakers: \main ),
            ( name: \vbMon,  def: \panVbap, inChans: 1, speakers: \mon ) ]);

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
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

        // ------------------------------------------------------------------
        // 1. The speaker-set buffer
        // ------------------------------------------------------------------
        spk = ~speakers[\main];
        ~ok.("buildSpeakerBuffers gave the array with directions a buffer",
            spk[\buffer].notNil);
        ~ok.("...and left the one without directions alone", ~speakers[\flat][\buffer].isNil);
        ~eq.("repacked to 6 values per set, so the plugin counts the real sets",
            spk[\buffer].numFrames, 2 + (dirs.size * 6));
        ~ok.("~speakerLib.vbapBufnum reads it out of the config",
            ~speakerLib.vbapBufnum(spk) == spk[\buffer].bufnum);
        msg = ~ppErr.({ ~speakerLib.vbapBufnum(~speakers[\flat]) });
        ~ok.("a config with no positions says so (and names panRing as the alternative)",
            msg.contains("no VBAP buffer") and: { msg.contains("panRing") }, msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \vbFlat, def: \panVbap, inChans: 1, speakers: \flat )],
            ~synthBodies, ~synthBodyMeta) });
        ~ok.("so a panVbap entry on that array fails the BUILD with that message",
            msg.contains("no VBAP buffer"), msg);

        // ------------------------------------------------------------------
        // 2. On the 8-speaker ring: ON a speaker, and BETWEEN two
        // ------------------------------------------------------------------
        r = ~ppLevels.(\vb8, [1], [\pos, 0], 8);
        ~ok.("survives a VBAP synth at all (the as-shipped buffer does not)", s.serverRunning);
        near.("pos 0 is unit gain on channel 0 and nothing else",
            r, [1, 0, 0, 0, 0, 0, 0, 0]);
        dirs.do { |d, i|
            var want = 0 ! 8;
            want[i] = 1;
            r = ~ppLevels.(\vb8, [1], [\pos, d], 8);
            near.("pos " ++ d ++ " is unit gain on channel " ++ i ++ " only", r, want);
        };
        r = ~ppLevels.(\vb8, [1], [\pos, 22.5], 8);
        near.("pos 22.5 (centre of speakers 0 and 1) is 0.7071 on exactly that pair",
            r, [0.5.sqrt, 0.5.sqrt, 0, 0, 0, 0, 0, 0]);
        r = ~ppLevels.(\vb8, [1], [\pos, 202.5], 8);
        near.("pos 202.5 lands on exactly speakers 4 and 5",
            r, [0, 0, 0, 0, 0.5.sqrt, 0.5.sqrt, 0, 0]);
        r = ~ppLevels.(\vb8, [1], [\pos, 337.5], 8);
        near.("pos 337.5 wraps: exactly speakers 7 and 0",
            r, [0.5.sqrt, 0, 0, 0, 0, 0, 0, 0.5.sqrt]);
        r = ~ppLevels.(\vb8, [1], [\pos, -22.5], 8);
        near.("a negative position is the same place (-22.5 = 337.5)",
            r, [0.5.sqrt, 0, 0, 0, 0, 0, 0, 0.5.sqrt]);
        r = ~ppLevels.(\vb8, [1], [\pos, 100], 8);
        {
            // 100 deg is 10 past speaker 2 (90) toward 3 (135): centre 112.5,
            // so 12.5 off the bisector, toward the FIRST speaker (2).
            var g = tangent.(112.5 - 100, 22.5);
            var want = 0 ! 8;
            want[2] = g[0]; want[3] = g[1];
            near.("pos 100 is the tangent law on speakers 2 and 3 (" ++ g.round(1e-3)
                ++ "), and nothing elsewhere", r, want);
            ~near.("...power-normalised: the squared gains sum to 1", r.squared.sum, 1.0, 2e-3);
        }.value;

        // ------------------------------------------------------------------
        // 3. The +/-30 stereo pair
        // ------------------------------------------------------------------
        r = ~ppLevels.(\vbMon, [1], [\pos, 30], 2);
        near.("monitor pair: pos 30 is the first speaker alone", r, [1, 0]);
        r = ~ppLevels.(\vbMon, [1], [\pos, -30], 2);
        near.("...pos -30 is the second alone", r, [0, 1]);
        r = ~ppLevels.(\vbMon, [1], [\pos, 0], 2);
        near.("...pos 0 is the centre, 0.7071 each", r, [0.5.sqrt, 0.5.sqrt]);
        r = ~ppLevels.(\vbMon, [1], [\pos, 15], 2);
        near.("...pos 15 is the tangent law, tan(15)/tan(30) off-centre",
            r, tangent.(15, 30));

        // ------------------------------------------------------------------
        // 4. Two inputs, each at its own place
        // ------------------------------------------------------------------
        r = ~ppLevels.(\vb8x2, [1, 0.25], [\pos, 0, \pos2, 180], 8);
        near.("inChans 2: input 0 at pos (speaker 0, level 1), input 1 at pos2"
            ++ " (speaker 4, level 0.25)", r, [1, 0, 0, 0, 0.25, 0, 0, 0]);
        r = ~ppLevels.(\vb8x2, [1, 0.25], [\pos, 180, \pos2, 0], 8);
        near.("...swapped positions swap channels", r, [0.25, 0, 0, 0, 1, 0, 0, 0]);
        r = ~ppLevels.(\vb8x2, [1, 1], [\pos, 22.5, \pos2, 202.5], 8);
        near.("...each input between ITS OWN pair of speakers at once",
            r, [0.5.sqrt, 0.5.sqrt, 0, 0, 0.5.sqrt, 0.5.sqrt, 0, 0]);

        // ------------------------------------------------------------------
        // 5. `pos` follows an audio-rate map, which is how cues drive it
        // ------------------------------------------------------------------
        ab = Bus.audio(s, 1);
        SynthDef(\__posdc, { |b = 0, v = 0| Out.ar(b, K2A.ar(v)) }).add;
        s.sync;
        writer = Synth(\__posdc, [\b, ab.index, \v, 90], 1700);
        r = ~ppLevels.(\vb8, [1], [], 8,
            { |syn| s.sendMsg("/n_mapa", syn.nodeID, "pos", ab.index) });
        near.("/n_mapa of `pos` onto a bus carrying 90 -> speaker 2",
            r, [0, 0, 1, 0, 0, 0, 0, 0]);
        writer.set(\v, 202.5);
        0.1.wait;
        r = ~ppLevels.(\vb8, [1], [], 8,
            { |syn| s.sendMsg("/n_mapa", syn.nodeID, "pos", ab.index) });
        near.("...the bus moved to 202.5 -> exactly speakers 4 and 5",
            r, [0, 0, 0, 0, 0.5.sqrt, 0.5.sqrt, 0, 0]);
        writer.free; ab.free;

        // ------------------------------------------------------------------
        // 6. Still standing
        // ------------------------------------------------------------------
        ~ok.("scsynth survived the whole suite -- the repack holds", s.serverRunning);
        ~note.("if this file ever TIMES OUT rather than failing, suspect that "
            ++ "~speakerLib.makeVbapBuffer was replaced by VBAPSpeakerArray's "
            ++ "loadToBuffer: that buffer crashes the server");

        ~report.("vbap end to end (panVbap body)", 33);
    };
});
