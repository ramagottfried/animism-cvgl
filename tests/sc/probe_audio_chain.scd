/*
============================================================================
End-to-end audio probe: boot the REAL project, play each SynthDef, and read
the actual output buses.

Deliberately `probe_`, not `test_`, for two reasons: run.sh's test_*.scd glob
must skip it, and it boots the project's own server on the project's own port
rather than a scratch localhost one. Everything else in tests/sc/ measures a
UGen or a buffer in isolation; this measures the whole chain a cue actually
hears -- boot script -> ~speakers -> ~panLib -> the synth -> ~synthOutputWrapper
-> the send buses -> hardware out.

    /Applications/SuperCollider.app/Contents/MacOS/sclang \
        -l ~/Documents/SuperCollider/config.yaml \
        tests/sc/probe_audio_chain.scd < /dev/null

REQUIRES PORT 9999 TO BE FREE -- quit any running SC server (and anything else
holding it, e.g. Max) first, or the boot fails with "address in use" and every
reading below is silence.

It prints numbers; it does not assert. Panning is a musical judgement and the
right L/R balance for a given def is not something to freeze into a pass/fail.
Read it as: does each def make sound at all, and does the balance move the way
its pan control says it should?

----------------------------------------------------------------------------
THREE THINGS THIS FILE GETS RIGHT THAT COST A LOT TO LEARN. Keep them if you
adapt it -- each one silently reports plausible zeros when broken.

1. THE METER MUST RUN AFTER THE VOICES. This server takes clientID 1, so its
   default group is 67108865, which sits BEFORE group 1 in the node tree -- and
   voices live in ~voiceGroupID (1500) INSIDE group 1. `Synth.tail(nil, ...)`
   therefore runs before every voice and reads a cleared bus. Add the meter with
   `Synth(name, [], 1, \addToTail)`. Check with m.queryAllNodes(true).

2. VALIDATE THE METER IN THE SAME RUN. Section 0 writes a known DC pair to the
   buses and reads it back before anything else is measured. An earlier version
   of this work concluded a UGen was broken off readings from an instrument that
   had never been checked against a known signal.

3. auxAmpBuf MUST BE A REAL BUFFER. Unset, it reads buffer 0 -- the zeroed null
   buffer -- so ~synthOutputWrapper multiplies every send by 0 and the voice is
   routed nowhere. A spawn with no auxAmpBuf is silent BY DESIGN, and looks
   exactly like broken panning.
----------------------------------------------------------------------------

To check a per-def method swap by hand: edit that one synth file (e.g. point
noiseSynth at ~panLib.vbap(sig, panSig, ~speakers[\house])), let the watcher
reload it, and re-run. Nothing else needs touching -- that is the design.
============================================================================
*/

"/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev/start_sc_server.scd".load;

fork {
    var cnt = 0, recStereo, play, auxBuf, sampBuf, r;

    // ---- wait for ~bootServer to finish, not just for the server to exist ----
    while { m.isNil or: { m.serverRunning.not } or: { ~panLib.isNil } } { 0.5.wait };
    2.0.wait;

    "".postln;
    "================ BOOT ================".postln;
    ("  ~nOuts        = " ++ ~nOuts).postln;
    ("  ~speakers     = " ++ ~speakers.keys).postln;
    ~speakers.keysValuesDo { |name, cfg|
        ("      " ++ name ++ ": channels " ++ cfg[\channels]
            ++ ", positions " ++ (~panLib.positionKeys.detect { |k| cfg[k].notNil }
                !? { |k| k ++ ": " ++ cfg[k] } ? "none")
            ++ ", buffer " ++ (cfg[\buffer] !? { |b| b.bufnum })).postln;
    };
    ("  voice group   = " ++ ~voiceGroupID).postln;

    // Records the real output buses. See note 1 above for the group 1 tail.
    recStereo = { |dur = 0.3|
        var fr = (dur * m.sampleRate).ceil.asInteger;
        var rbuf = Buffer.alloc(m, fr, 2);
        var nm = ("__probe_meter_" ++ cnt).asSymbol, arr = nil, out;
        cnt = cnt + 1; m.sync;
        SynthDef(nm, { RecordBuf.ar(In.ar(0, 2), rbuf.bufnum, loop: 0, doneAction: 2) }).add;
        m.sync;
        Synth(nm, [], 1, \addToTail);
        (dur + 0.4).wait;
        rbuf.loadToFloatArray(action: { |d| arr = d });
        while { arr.isNil } { 0.05.wait };
        out = 2.collect { |ch|
            var sum = 0;
            fr.do { |f| var v = arr[(f * 2) + ch]; sum = sum + (v * v) };
            (sum / fr).sqrt };
        rbuf.free; m.sync;
        out
    };

    play = { |label, defName, args|
        var syn, res;
        syn = Synth(defName, args, ~voiceGroupID);
        0.35.wait;
        res = recStereo.value;
        ("    " ++ label.padRight(28)
            ++ "L=" ++ res[0].round(1e-3).asString.padRight(8)
            ++ "R=" ++ res[1].round(1e-3)).postln;
        syn.free;
        m.sendMsg("/g_freeAll", ~voiceGroupID); m.sync; 0.2.wait;
        res
    };

    // ---- 0. the meter itself, before anything is measured with it ----
    "".postln; "=========== METER CHECK (expect L=0.3 R=0.6) ===========".postln;
    SynthDef(\__probe_cal, { Out.ar(0, [DC.ar(0.3), DC.ar(0.6)]) }).add; m.sync;
    r = play.value("known DC pair", \__probe_cal, []);
    if ((r[0] - 0.3).abs > 1e-3 or: { (r[1] - 0.6).abs > 1e-3 }) {
        "".postln;
        "  *** METER IS WRONG -- everything below is meaningless. ***".postln;
        "  Check port 9999 was free, and that the meter is at the tail of".postln;
        "  group 1 (see note 1 in the header).".postln;
        m.quit; 1.0.wait; 1.exit;
    };
    "  meter ok".postln;

    // ---- shared resources: a real send map, and a noise "sample" ----
    auxBuf = Buffer.loadCollection(m, [1.0, 0, 0, 0, 0]);   // main send only
    sampBuf = Buffer.alloc(m, 48000, 1); m.sync;
    SynthDef(\__probe_fill, {
        RecordBuf.ar(PinkNoise.ar(0.7), sampBuf.bufnum, loop: 0, doneAction: 2) }).add;
    m.sync; Synth(\__probe_fill); 1.2.wait;
    m.sendMsg("/g_freeAll", ~voiceGroupID); m.sync;

    // ---- every def, swept across its pan control ----
    "".postln; "================ VOICES ================".postln;

    "  noiseSynth".postln;
    [0.0, 0.5, 1.0].do { |p|
        play.value("panOffset " ++ p, \noiseSynth, [
            \dur, 4, \loop, 1, \auxAmpBuf, auxBuf.bufnum,
            \ampOffset, 0.3, \ampScale, 0,
            \henonFreqOffset, 400, \henonFreqScale, 0,
            \lpFreqOffset, 110, \lpFreqScale, 0,
            \downSampOffset, 0, \downSampScale, 0,
            \panOffset, p, \panScale, 0]);
    };

    "  bufPlayer".postln;
    [0.0, 0.5, 1.0].do { |p|
        play.value("pan " ++ p, \bufPlayer, [
            \bufNum, sampBuf.bufnum, \loop, 1, \auxAmpBuf, auxBuf.bufnum, \pan, p]);
    };

    "  sineSlider".postln;
    [[0.5, 1.0], [0.5, 0.0], [0.0, 0.0]].do { |pw|
        play.value("pan " ++ pw[0] ++ " width " ++ pw[1], \sineSlider, [
            \dur, 4, \loop, 1, \auxAmpBuf, auxBuf.bufnum,
            \freqOffset, 440, \freqScale, 0, \ampOffset, 0.3, \ampScale, 0,
            \panOffset, pw[0], \panScale, 0, \width, pw[1]]);
    };

    "  granubuf".postln;
    [0.0, 0.5, 1.0].do { |p|
        play.value("panOffset " ++ p, \granubuf, [
            \macroDur, 8, \loop, 1, \auxAmpBuf, auxBuf.bufnum,
            \envMode, 1, \envBuf, -1,
            \trigRateOffset, 0.02, \trigRateScale, 0,
            \durOffset, 0.08, \durScale, 0,
            \overlapOffset, 0, \overlapScale, 0,
            \rateOffset, 1, \rateScale, 0,
            \posOffset, 0.2, \posScale, 0,
            \bufOffset, sampBuf.bufnum, \bufScale, 0,
            \shapeXOffset, 1, \shapeYOffset, 1,
            \ampOffset, 0.5, \ampScale, 0,
            \panOffset, p, \panScale, 0]);
    };

    // ---- freeing is where a corrupt real-time heap surfaces (see PanLib on
    // ---- makeVbapBuffer): if the server dies HERE, suspect the speaker buffer
    "".postln; "================ TEARDOWN ================".postln;
    m.sendMsg("/g_freeAll", ~voiceGroupID); m.sync; 0.5.wait;
    m.freeAll; m.sync; 1.0.wait;
    ("  server alive after freeAll: " ++ m.serverRunning).postln;

    "".postln; "--- done ---".postln;
    m.quit; 1.0.wait;
    0.exit;
};
