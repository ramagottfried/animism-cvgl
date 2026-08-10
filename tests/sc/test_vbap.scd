/*
============================================================================
VBAP, end to end: ~vbapDirections -> ~vbapBuffer -> ~panLib, as a SynthDef calls it.

Its own file, not part of test_pan_methods.scd, because VBAP can take scsynth
down and run.sh gives each file its own process -- a crash here costs this
suite only. Everything below uses ~panLib.makeVbapBuffer, which is the safe
path; the UNSAFE path (VBAPSpeakerArray's own loadToBuffer) is deliberately
never instantiated here. See tests/sc/probe_vbap.scd to exercise that by hand.

The bug being guarded against: for 2D, vbap.sc writes 10 floats per speaker set
while VBAP.cpp reads and strides 6, so the plugin believes there are more sets
than exist and reads speaker INDICES out of neighbouring sets' unread data. An
index past the output count writes outside the array and scsynth dies.
`makeVbapBuffer` repacks to 6. If someone "simplifies" it back to loadToBuffer,
this file stops passing -- by crashing, which run.sh reports as a timeout.

Section 0 validates the measurement before anything is measured with it. That
is not ceremony: an earlier version of this work read all-zero gains out of a
working VBAP and concluded the UGen was broken, because the reader itself was
wrong and had only ever been checked against constants.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var nch = 4, n = 0, recRMS, live, gains, loudest, dirs, spk;

        // Record a multichannel graph straight into a buffer and return per
        // channel RMS. No Out.ar, no In.ar, no node ordering to get wrong.
        recRMS = { |func, dur = 0.25|
            var frames = (dur * s.sampleRate).ceil.asInteger;
            var rbuf = Buffer.alloc(s, frames, nch);
            var nm = ("__vt" ++ n).asSymbol, arr = nil, out;
            n = n + 1;
            s.sync;
            SynthDef(nm, { RecordBuf.ar(func.value, rbuf.bufnum, loop: 0, doneAction: 2) }).add;
            s.sync;
            Synth(nm);
            (dur + 0.35).wait;
            if (s.serverRunning.not) { nil } {
                rbuf.loadToFloatArray(action: { |d| arr = d });
                while { arr.isNil } { 0.05.wait };
                out = nch.collect { |ch|
                    var sum = 0;
                    frames.do { |f| var v = arr[(f * nch) + ch]; sum = sum + (v * v) };
                    (sum / frames).sqrt
                };
                rbuf.free; s.sync;
                out
            }
        };
        live = { s.serverRunning };
        // index of the loudest channel, or -1 if everything is silent
        loudest = { |g| if (g.isNil or: { g.sum < 1e-4 }) { -1 } { g.maxIndex } };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        gains = recRMS.value({ [DC.ar(0.1), DC.ar(0.2), DC.ar(0.4), DC.ar(0.8)] });
        ~ok.("the measurement reads a known 4-channel DC array back exactly",
            gains.notNil and: {
                (gains - [0.1, 0.2, 0.4, 0.8]).abs.every { |d| d < 1e-3 }
            },
            "got " ++ gains);

        // ------------------------------------------------------------------
        // 1. The boot script's chain, built exactly as start_sc_server.scd does
        // ------------------------------------------------------------------
        dirs = [0, 90, 180, -90];   // spk0=0deg spk1=90 spk2=180 spk3=-90
        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        // exactly what the boot script does: named arrays, buffers built for
        // whichever declare directions
        ~speakers = ( house:  ( nChans: nch, dim: 2, directions: dirs ),
                      stereo: ( nChans: 2 ) );
        ~panLib.buildSpeakerBuffers(s, ~speakers);
        s.sync; 0.4.wait;
        spk = ~speakers[\house];

        ~ok.("buildSpeakerBuffers gave the array with directions a buffer",
            spk[\buffer].notNil);
        ~ok.("...and left the one without directions alone",
            ~speakers[\stereo][\buffer].isNil);
        ~eq.("repacked to 6 values per set, so the plugin counts the real sets",
            spk[\buffer].numFrames, 2 + (dirs.size * 6));
        ~ok.("~panLib.vbapBufnum reads it out of the config",
            ~panLib.vbapBufnum(spk) == spk[\buffer].bufnum);

        // ------------------------------------------------------------------
        // 2. ~panLib.vbap -- signal in, placed signal out
        // ------------------------------------------------------------------
        gains = recRMS.value({ ~panLib.vbap(PinkNoise.ar(1), 0, spk) });
        ~ok.("survives a VBAP synth at all (the as-shipped buffer does not)", live.value);
        ~eq.("azimuth 0 lands on channel 0", loudest.value(gains), 0);
        ~eq.("azimuth 90 lands on channel 1", loudest.value(
            recRMS.value({ ~panLib.vbap(PinkNoise.ar(1), 90, spk) })), 1);
        ~eq.("azimuth 180 lands on channel 2", loudest.value(
            recRMS.value({ ~panLib.vbap(PinkNoise.ar(1), 180, spk) })), 2);
        ~eq.("azimuth -90 lands on channel 3, not channel 1", loudest.value(
            recRMS.value({ ~panLib.vbap(PinkNoise.ar(1), -90, spk) })), 3);

        gains = recRMS.value({ ~panLib.vbap(PinkNoise.ar(1), 45, spk) });
        ~ok.("azimuth 45 splits its two neighbours and leaves the rest silent",
            gains.notNil and: {
                (gains[0] - gains[1]).abs < 0.03
                    and: { gains[0] > 0.01 }
                    and: { gains[2] < 1e-3 } and: { gains[3] < 1e-3 }
            },
            "got " ++ (gains !? { gains.round(1e-3) }));

        // ------------------------------------------------------------------
        // 3. ~panLib.vbapGains -- the DC.ar(1) path granubuf's `amps:` needs
        // ------------------------------------------------------------------
        gains = recRMS.value({ ~panLib.vbapGains(90, spk) });
        ~eq.("vbapGains(90) puts the gain on channel 1", loudest.value(gains), 1);
        ~near.("...and it is unity there, because the input is unity",
            gains[1], 1.0, 0.02);
        ~near.("...with nothing on channel 0", gains[0], 0.0, 0.01);

        gains = recRMS.value({ ~panLib.vbapGains(45, spk) });
        ~near.("vbapGains is equal-POWER between speakers, like PanAz",
            gains[0], 2.sqrt.reciprocal, 0.03);
        ~near.("gains square-sum to 1 between speakers",
            (gains.squared.sum), 1.0, 0.05);

        // ------------------------------------------------------------------
        // 4. `widen` over vbap -- the shape a multi-source def uses (sineSlider)
        //
        // There is no project-wide pan wrapper by design: each SynthDef names
        // its own method, so this is the call a def actually writes, not an
        // indirection through a global.
        // ------------------------------------------------------------------
        ~eq.("one mono sub-source through widen lands where asked", loudest.value(
            recRMS.value({
                ~panLib.widen([PinkNoise.ar(1)], [180], { |sg, p| ~panLib.vbap(sg, p, spk) })
            })), 2);

        gains = recRMS.value({
            ~panLib.widen([PinkNoise.ar(1), PinkNoise.ar(1)], [0, 180],
                { |sg, p| ~panLib.vbap(sg, p, spk) }) });
        ~ok.("a two-source spread reaches BOTH positions at once",
            gains.notNil and: {
                (gains[0] > 0.01) and: { gains[2] > 0.01 }
                    and: { gains[1] < 1e-3 } and: { gains[3] < 1e-3 }
            },
            "got " ++ (gains !? { gains.round(1e-3) }));

        // ------------------------------------------------------------------
        // 5. Still standing
        // ------------------------------------------------------------------
        ~ok.("scsynth survived the whole suite -- the repack holds", live.value);
        ~note.("if this file ever TIMES OUT rather than failing, suspect that "
            ++ "~panLib.makeVbapBuffer was replaced by VBAPSpeakerArray's "
            ++ "loadToBuffer: that buffer crashes the server");

        ~report.("vbap end to end");
    };
});
