/*
============================================================================
End-to-end audio probe: boot the REAL project, play each SynthDef, and read
the actual output buses.

Deliberately `probe_`, not `test_`, for two reasons: run.sh's test_*.scd glob
must skip it, and it boots the project's own server on the project's own port
rather than a scratch localhost one. Everything else in tests/sc/ measures a
UGen or a buffer in isolation; this measures the whole chain a cue actually
hears -- boot script -> ~speakers -> the synth -> its render (pan body) -> ~synthOutputWrapper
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
   voices live in group 1 (the `source` group is 1500 inside it). `Synth.tail(nil, ...)`
   therefore runs before every voice and reads a cleared bus. Add the meter with
   `Synth(name, [], 1, \addToTail)`. Check with m.queryAllNodes(true).

2. VALIDATE THE METER IN THE SAME RUN. Section 0 writes a known DC pair to the
   buses and reads it back before anything else is measured. An earlier version
   of this work concluded a UGen was broken off readings from an instrument that
   had never been checked against a known signal.


3. A SPAWNED DEF WITH NO \out IS SILENT BY DESIGN. A framework-built def's \out
   defaults to -1 ("not connected"), so a hand-spawned Synth writes nowhere and
   looks exactly like broken panning. Every voice below is given a private
   \out bus, and a pan body a private \in and \out.
----------------------------------------------------------------------------

To check a per-def method swap by hand: edit that one synth file (e.g. point
the pan ~nodes entry's `def:` (the one with `from:`) at another pan body, e.g. \panVbap), let the
watcher reload it, and re-run. Nothing else needs touching -- that is the design.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "../../proj/sc-dev/start_sc_server.scd").load;

fork {
    var cnt = 0, level, play, sampBuf, r, calBus;

    // ---- wait for ~bootServer to finish, not just for the server to exist ----
    while { m.isNil or: { m.serverRunning.not } or: { ~nodeSynths.isNil } } { 0.5.wait };
    2.0.wait;

    "".postln;
    "================ BOOT ================".postln;
    ("  ~nOuts        = " ++ ~nOuts).postln;
    ("  ~speakers     = " ++ ~speakers.keys).postln;
    ~speakers.keysValuesDo { |name, cfg|
        ("      " ++ name ++ ": channels " ++ ~speakerLib.chansOf(cfg)
            ++ ", positions " ++ (~speakerLib.positionKeys.detect { |k| cfg[k].notNil }
                !? { |k| k ++ ": " ++ cfg[k] } ? "none")
            ++ ", buffer " ++ (cfg[\buffer] !? { |b| b.bufnum })).postln;
    };

    // RMS per channel of audio bus `bus`, `chans` wide, over `dur` seconds. The
    // meter is added at the tail of group 1 (note 1 above).
    level = { |bus, chans, dur = 0.3|
        var fr = (dur * m.sampleRate).ceil.asInteger;
        var rbuf = Buffer.alloc(m, fr, chans);
        var nm = ("__probe_meter_" ++ cnt).asSymbol, arr = nil, out;
        cnt = cnt + 1; m.sync;
        SynthDef(nm, { |b = 0|
            RecordBuf.ar(In.ar(b, chans), rbuf.bufnum, loop: 0, doneAction: 2) }).add;
        m.sync;
        Synth(nm, [\b, bus], 1, \addToTail);
        (dur + 0.4).wait;
        rbuf.loadToFloatArray(action: { |d| arr = d });
        while { arr.isNil } { 0.05.wait };
        out = chans.collect { |ch|
            var sum = 0;
            fr.do { |f| var v = arr[(f * chans) + ch]; sum = sum + (v * v) };
            (sum / fr).sqrt };
        rbuf.free; m.sync;
        out
    };

    // def -> [placer ->] meter. `place` is nil (meter the def's own \out, `chans`
    // wide) or a pan-body ~synthDefs name plus its position and output width:
    //   [\renderVbapMon, pos, 2]  -- source on a private bus, pan body reads it
    play = { |label, defName, args, chans, place|
        var src, pan, srcBus, outBus, res;
        srcBus = Bus.audio(m, chans); src = Synth(defName, [\out, srcBus.index] ++ args, 1, \addToTail);
        if (place.notNil) {
            outBus = Bus.audio(m, place[2]);
            pan = Synth(place[0], [\in, srcBus.index, \out, outBus.index, \pos, place[1]], 1, \addToTail);
        } { outBus = srcBus };
        0.35.wait;
        res = level.value(outBus.index, outBus.numChannels);
        ("    " ++ label.padRight(28) ++ res.collect { |v| v.round(1e-3) }).postln;
        [src, pan].do { |n| n !? _.free };
        m.sync; 0.2.wait;
        [srcBus, outBus].asSet.do(_.free);
        res
    };

    // ---- 0. the meter itself, before anything is measured with it ----
    "".postln; "=========== METER CHECK (expect 0.3, 0.6) ===========".postln;
    SynthDef(\__probe_cal, { |out| Out.ar(out, [DC.ar(0.3), DC.ar(0.6)]) }).add; m.sync;
    r = play.value("known DC pair", \__probe_cal, [], 2);
    if ((r[0] - 0.3).abs > 1e-3 or: { (r[1] - 0.6).abs > 1e-3 }) {
        "".postln;
        "  *** METER IS WRONG -- everything below is meaningless. ***".postln;
        "  Check port 9999 was free, and that the meter is at the tail of".postln;
        "  group 1 (see note 1 in the header).".postln;
        m.quit; 1.0.wait; 1.exit;
    };
    "  meter ok".postln;

    // ---- shared resource: a noise "sample" ----
    sampBuf = Buffer.alloc(m, 48000, 1); m.sync;
    SynthDef(\__probe_fill, {
        RecordBuf.ar(PinkNoise.ar(0.7), sampBuf.bufnum, loop: 0, doneAction: 2) }).add;
    m.sync; Synth(\__probe_fill); 1.2.wait;

    // ---- every source def, raw, then through renderVbapMon (stereo, +-30 deg) ----
    // A def offers only its raw signal, so the pan sweep is the PAN BODY's:
    // pos is degrees, 30 = left speaker, -30 = right, 0 = centre.
    "".postln; "================ VOICES ================".postln;
    [
        [\noiseSynth, [\amp, 0.3, \henonFreq, 400, \lpFreq, 110, \downSamp, 0], 1],
        [\bufPlayer,  [\bufNum, sampBuf.bufnum, \loop, 1], 1],
        [\sineSlider, [\freq, 440, \amp, 0.3], 2]    // a detuned PAIR: 2 wide
    ].do { |pair|
        ("  " ++ pair[0]).postln;
        play.value("raw out", pair[0], pair[1], pair[2]);
        // the pan body (1 in) reads the source's first channel
        [30, 0, -30].do { |deg|
            play.value("pos " ++ deg ++ " (L, R)", pair[0], pair[1], pair[2],
                [\renderVbapMon, deg, 2]);
        };
    };

    // granubuf reads its per-grain gains on its input bus, 16 wide (order 3),
    // from a hoaEncode node run with gainsMode 1 (\renderHoa3; \pos in degrees).
    // The boot script must name both. W is channel 0.
    "  renderHoa3 (gainsMode 1) -> granubuf (16 ch HOA3; W, then the rest summed)".postln;
    [0, 90, 180].do { |p|
        var gBus = Bus.audio(m, 16), oBus = Bus.audio(m, 16), g, src, res;
        g = Synth(\renderHoa3, [\out, gBus.index, \pos, p, \gainsMode, 1], 1, \addToTail);
        src = Synth(\granubuf, [\in, gBus.index, \out, oBus.index,
            \envMode, 1, \envBuf, -1,
            \trigRate, 0.02,
            \dur, 0.08,
            \overlap, 0,
            \rate, 1,
            \pos, 0.2,
            \buf, sampBuf.bufnum,
            \shapeX, 1, \shapeY, 1,
            \amp, 0.5], 1, \addToTail);
        0.35.wait;
        res = level.value(oBus.index, 16);
        ("    " ++ ("pan " ++ p ++ " (W | rest)").padRight(28) ++ res.collect { |v| v.round(1e-3) }).postln;
        ("      W = " ++ res[0].round(1e-3) ++ ", rest sum = " ++ res[1..].sum.round(1e-3)).postln;
        [src, g].do(_.free);
        m.sync; 0.2.wait;
        [gBus, oBus].do(_.free);
    };

    // ---- freeing is where a corrupt real-time heap surfaces (see
    // ---- ~vbapLib.makeBuffer): if the server dies HERE, suspect the speaker buffer
    "".postln; "================ TEARDOWN ================".postln;
    m.freeAll; m.sync; 1.0.wait;
    ("  server alive after freeAll: " ++ m.serverRunning).postln;

    "".postln; "--- done ---".postln;
    m.quit; 1.0.wait;
    0.exit;
};
