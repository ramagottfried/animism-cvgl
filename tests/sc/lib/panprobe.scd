/*
============================================================================
Functional probes for the pan / encode / decode BODIES (synths/pan*.scd,
hoaEncode.scd, hoaDecode.scd), shared by the rendering tests.

Loaded after harness.scd, from inside a booted server:

    (thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

Everything is a plain interpreter function in the environment. Everything that
waits (.sync, .wait) must be called from inside a Routine -- the test's fork.

    ~ppInit.(speakers, extraSends)   load the framework + bodies; build the VBAP
                                     buffers; set ~speakers/~synthPath/~libPath
    ~ppBuild.(entries)               compile ~synthDefs entries through the REAL
                                     loadBodies/loadOrBuildSynths path
    ~ppLevels.(defName, ins, args, outChans, mapper)
                                     spawn  source -> body -> meter  and return
                                     the per-channel levels the meter read

THE INSTRUMENT. Sources are DC.ar constants, so the output of a linear gain
stage is a constant and the meter (A2K of In.ar, read back with Bus.getn) reads
it exactly -- no RMS window to fool oneself with. Section 0 of each test checks
that a known DC array reads back unchanged through this very path before any
number measured with it is trusted.

NODE ORDER. This server's default group is not group 1 (clientID 1), so a meter
added to the default group runs before everything. Everything here lives in
group 1: sources/encoders in a group added to its HEAD (1700), the meter at its
TAIL, and the decode group (1601) between them.
============================================================================
*/

// SC_PP_ROOT lets a run point at another checkout of the SuperCollider repo
~ppRoot  = "SC_PP_ROOT".getenv ? "/Users/rgottfri/Documents/SuperCollider";
~ppN     = 0;

~ppInit = { |speakers, sends|
    var sf = ~ppRoot +/+ "lib/ServerFramework.scd";
    ~libPath = ~ppRoot +/+ "lib";
    ~synthPath = ~ppRoot +/+ "synths";
    sf.load;
    ~speakers = speakers;
    ~vbapLib.buildSpeakerBuffers(s, ~speakers);
    s.sync;
    0.3.wait;
    s.sendMsg("/g_new", 1700, 0, 1);      // addToHead of group 1
    s.sync;
};

// ~hoaLib.decodeMatrix takes a RESOLVED entry (the body's ~synthDefaults row under
// the entry's own keys), which is what the hoaDecode body is handed; a hand-written
// bare entry gets the same treatment here. Needs the hoaDecode body loaded.
~ppDecode = { |entry, speakers, chans|
    ~hoaLib.decodeMatrix(~serverFramework.resolveEntry(entry ++ ( body: \hoaDecode ),
        ~synthDefaults), speakers, chans)
};

~ppBuild = { |entries|
    ~synthDefs = entries;
    ~serverFramework.loadBodies(~synthPath, entries);
    ~serverFramework.loadOrBuildSynths(entries, ~synthBodies, ~synthMetadata, ~synthDefaults);
    s.sync;
};

// Per-channel DC levels of audio bus `bus`, `chans` wide, read with a meter at
// the tail of group 1.
~ppMeter = { |bus, chans, wait = 0.35|
    var cb = Bus.control(s, chans), val = nil, name, m;
    ~ppN = ~ppN + 1;
    name = ("__ppm" ++ ~ppN).asSymbol;
    SynthDef(name, { |b = 0, c = 0|
        Out.kr(c, A2K.kr(In.ar(b, chans)))
    }).add;
    s.sync;
    m = Synth(name, [\b, bus, \c, cb.index], 1, \addToTail);
    wait.wait;
    cb.getn(chans, { |v| val = v });
    while { val.isNil } { 0.05.wait };
    m.free; cb.free;
    val
};

// source (DC per input channel) -> body `defName` -> meter.
//   ins       DC value per input channel of the body
//   args      extra controls for the body, e.g. [\pos, 22.5]
//   mapper    optional Function(synth, inBus, outBus) run after spawn, for
//             /n_map tests; its return value is ignored
// Returns the per-channel output levels, or nil if the server died.
~ppLevels = { |defName, ins, args, outChans, mapper|
    var inBus = Bus.audio(s, ins.size), outBus = Bus.audio(s, outChans);
    var srcName, src, body, res;
    ~ppN = ~ppN + 1;
    srcName = ("__pps" ++ ~ppN).asSymbol;
    SynthDef(srcName, { |b = 0|
        Out.ar(b, ins.collect { |v| DC.ar(v) })
    }).add;
    s.sync;
    src = Synth(srcName, [\b, inBus.index], 1700);
    body = Synth(defName, [\in, inBus.index, \out, outBus.index] ++ args,
        1700, \addToTail);
    if (mapper.notNil) { mapper.value(body, inBus.index, outBus.index) };
    res = ~ppMeter.(outBus.index, outChans);
    src.free; body.free; inBus.free; outBus.free;
    s.sync;
    if (s.serverRunning) { res } { nil };
};

// index of the loudest channel by |level|, -1 when all silent
~ppLoudest = { |g| if (g.isNil or: { g.abs.sum < 1e-4 }) { -1 } { g.abs.maxIndex } };

// every element of `got` within `tol` of `want`
~ppNear = { |got, want, tol = 1e-3|
    got.notNil and: { got.size == want.size
        and: { got.every { |g, i| (g - want[i]).abs <= tol } } }
};

// SEQUENCED catch: returns the error string, or "" when nothing threw.
// Call as   msg = ~ppErr.({ ... });  ~ok.(..., msg.contains("x"));  never nested.
~ppErr = { |f|
    var msg = "";
    try { f.value } { |e| msg = e.errorString };
    msg.asString
};

~ppSpeakers8 = ( main: ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ),
                 monitor: ( chans: 2, azim: [-30, 30] ) );

// source (DC per input channel) -> encoder body -> B-format bus -> decoder def
// -> speaker bus, with a meter on each. Returns [bformatLevels, speakerLevels].
//   encDef    a hoaEncode ~synthDefs entry name; encArgs its controls ([\pos, 90])
//   decDef    a hoaDecode ~synthDefs entry's name (or a def built by hand)
// Everything runs in group 1700, in creation order: src, encoder, decoder.
~ppHoa = { |encDef, ins, encArgs, decDef, nB, nOut|
    var bBus = Bus.audio(s, nB), oBus = Bus.audio(s, nOut), inBus = Bus.audio(s, ins.size);
    var srcName, src, enc, dec, bf, sp;
    ~ppN = ~ppN + 1;
    srcName = ("__pph" ++ ~ppN).asSymbol;
    SynthDef(srcName, { |b = 0| Out.ar(b, ins.collect { |v| DC.ar(v) }) }).add;
    s.sync;
    src = Synth(srcName, [\b, inBus.index], 1700);
    enc = Synth(encDef, [\in, inBus.index, \out, bBus.index] ++ encArgs, 1700, \addToTail);
    dec = Synth(decDef, [\in, bBus.index, \out, oBus.index, \gain, 1], 1700, \addToTail);
    bf = ~ppMeter.(bBus.index, nB);
    sp = ~ppMeter.(oBus.index, nOut);
    [src, enc, dec].do(_.free);
    [bBus, oBus, inBus].do(_.free);
    s.sync;
    if (s.serverRunning) { [bf, sp] } { nil }
};

// nearest speaker (index) to azimuth `deg` among `azims`, by circular distance
~ppNearest = { |deg, azims|
    azims.collect { |a| var d = (a - deg).abs % 360; d.min(360 - d) }.minIndex
};
