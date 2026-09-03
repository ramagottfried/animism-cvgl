/*
============================================================================
CVGL Server Boot Script

Project-specific boot script for the "cvgl" Lua-controlled server setup.
Generic mechanics live in ServerFramework.scd; this file holds only the
settings that make this project what it is (ports, bus/id defs, sample
path, synth load order, persistent synths).

See the SuperCollider repo z_backup/SeqSynths.scd for the original
monolithic version this was split from (reference only, nothing loads it).

Runs either in the IDE (evaluate the block below) or headless, via the
SuperCollider repo's sclang-run.sh, which adds a REPL and a Ctrl-C that
shuts down cleanly.

The ~bootServer.() at the end of this file is ACTIVE and runs on first load.
`~bootServer.()` re-boots without reloading the file; `~reload.()` reloads this
file from disk first (picks up a ~sends/~speakers/~decoders/etc. edit), then
calls ~bootServer.() itself. Both are safe to call repeatedly.
See ARCHITECTURE.md section 9 dev notes and CHANGELOG.md 2026-08-24.
============================================================================
*/


(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================


var udpPort = 9999;    // << make sure this matches the config.json for send to from lua
var sendToPort = 8888; // Port to send OSC messages to i.e. cvgl server

~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";
~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

~samplePath = "/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav";
~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_48k";
// no, it does not resample -- it warns. Resample offline; for an IR nothing
// corrects the rate the way BufRateScale corrects a played sample.

~irFFTSize = 2048;   // read by preparePartConv AND by the def; must match

// IR files in ACN order -- 0=W 1=Y 2=Z 3=X, not the FuMa W,X,Y,Z they are named in
~irACN = [ \Wx06y12_48k, \Yx06y12_48k, \Zx06y12_48k, \Xx06y12_48k ];

~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname } ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev" };

// Reloads this whole file from disk -- not just ~bootServer.() -- so an edit
// to ~sends/~speakers/~decoders/~hardware/etc. (anything outside ~bootServer's
// own body) is picked up without restarting sclang. Safe to call repeatedly:
// re-running the file re-defines everything and ends by calling ~bootServer.()
// itself, and every one-time registration it makes along the way already frees
// its own prior instance first (registerBootOSC, setupCmdPeriod). Captured now,
// not looked up when called, because nested loads later in this same file
// (ServerFramework.scd, synth bodies) change what nowExecutingPath reports.
~bootScriptPath = thisProcess.nowExecutingPath ?? { ~projDir +/+ "start_sc_server.scd" };
~reload = { ~bootScriptPath.load };

// Where designed decoder matrices live, and where ~writeVenue exports the room.
~venueDir = ~libPath +/+ "../venue";

~autoWatchSynths = true;

~nOuts = 8;

~hardware = (
    out: [ ( from: \mainOut, startCh: 0 ) ],       // -> outs 0..7
    in:  [ ( to:   \liveIn,  startCh: 0 ) ]        // ins 0..1 ->
);

~speakers = (
    main:    ( chans: ~nOuts,
               azim: [0, 45, 90, 135, 180, 225, 270, 315] ),

    monitor: ( chans: 2, azim: [30, -30] )

    );

// INTERNAL BUSES
//
// An `auxBus: true` width has to suit EVERY def's aux tap, not just this bus:
// the tap is one signal written to all of them, and adaptWidth fills a wider
// bus from a mono tap but refuses any other mismatch. \sineSlider offers a
// 2-channel tap (two detuned oscillators, kept decorrelated for FreeVerb2), so
// every auxBus destination has to be 2 wide while that is true.
//
// !! \lpMoog at chans: 1 therefore BREAKS THE BOOT -- sineSlider fails to
// compile with "\aux is 2 channels, but bus \lpMoog is 1 wide". Measured.
// Either put it back to 2 (lpMoog folds to mono internally anyway), or make
// sineSlider's tap mono and give up the decorrelated reverb feed.
//
// \mainPre / \monPre are PRE-MASTER: everything that used to write straight to
// \mainOut or \monOut writes to these instead, an outputStage node reads each
// one and renders \direct into the real destination, and only then does
// ~hardware carry it out. That is what makes an output stage an INSERT rather
// than a send -- reading and writing the same bus would be a loop -- and it is
// why the two exist at all.
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
    // NOT auxBus: the B-format reverb is fed by ~renders entries, so what
    // reaches it is ENCODED and keeps its direction
    ( name: \bRev,             chans: { ~hoaChans.(1) } ),      // -> 90..93
    ( name: \mainPre,          chans: { ~chansOf.(\main) } ),
    ( name: \monPre,           chans: { ~chansOf.(\monitor) } ),
    ( name: \reverb,           chans: 2, auxBus: true ),
    ( name: \delaySend1,       chans: 2, auxBus: true ),
    ( name: \delaySend2,       chans: 2, auxBus: true ),
    ( name: \example_fx1,      chans: 2, auxBus: true ),
    ( name: \example_fx2,      chans: 2, auxBus: true ),
    ( name: \lpMoog,           chans: 2, auxBus: true ),
    ( name: \biquad,           chans: 2, auxBus: true ),
    ( name: \graphicEQ,        chans: 2, auxBus: true ),
    ( name: \liveIn,           chans: 2 )
];

// EXECUTION ORDER 
~groups      = [ \hwIn, \source -> 1500, \fx, \decode, \master, \hwOut ]; //1500 is default group ID


// EVERY SYNTHDEF THIS PIECE RUNS -- one entry per INSTANCE, not per file.
//
//   name     what the compiled SynthDef is called: what a cue spawns, what a
//            ~nodes entry starts.
//   def      which body in synths/ to compile, when it differs from `name`.
//            \mainComp and \monComp are one file at two widths.
//   inChans  how wide this instance reads. A number, or a function when the
//            width comes from a helper that does not exist yet up here.
//            Absent for a source, whose body ignores it.
//   renders  how this def's signal is placed and where it lands -- exactly what
//            ~renders held, moved next to the entry that builds the def, so a
//            rendering for a def that does not exist cannot be written down.
~synths = [
    ( name: \noiseSynth,
      renders: [ ( name: \mainFlat,  method: \linear, speakers: \main, to: \mainPre ),
                 ( name: \mainRound, method: \vbap,   speakers: \main, to: \mainPre ),
                 ( name: \encoded,   method: \hoa,    order: 3,        to: \ambi    ),
                 // \bRevSend is the per-voice wetness into the B-format reverb --
                 // a gain slot like any other, so mix{ encoded = 1, bRevSend = 0.4 }.
                 ( name: \bRevSend,  method: \hoa,    order: 1,        to: \bRev    ) ] ),

    // \vbap, not \ring: \ring (PanAz) assumes the destination array is
    // EQUIDISTANT speakers spread around the full 360 -- for `main` (8
    // speakers every 45 degrees) that's true, but `monitor` is a close
    // stereo pair at +/-30, only 60 degrees of arc. \ring ignores azim
    // entirely and just divides 360 by chans, so pos 0 landed dead ON
    // channel 0 (the whole reason it looked like it "did nothing" near 0)
    // and only reached an equal-power split a quarter of the way around an
    // imaginary full circle. \vbap reads the real +/-30 positions, so pos 0
    // is genuinely centered -- equal power in both -- as expected.
    ( name: \pinkNoise,
      renders: [ ( name: \pinkOut, method: \vbap, speakers: \monitor, to: \graphicEQ ) ] ),

    ( name: \sineSlider,
      renders: [ ( name: \encoded,  method: \hoa, order: 3, to: \ambi ),
                 ( name: \bRevSend, method: \hoa, order: 1, to: \bRev ) ] ),

    ( name: \sinewave,
      renders: [ ( name: \encoded,  method: \hoa, order: 3, to: \ambi ),
                 ( name: \bRevSend, method: \hoa, order: 1, to: \bRev ) ] ),

    ( name: \bufPlayer,
      renders: [ ( name: \encoded,  method: \hoa, order: 3, to: \ambi ),
                 ( name: \bRevSend, method: \hoa, order: 1, to: \bRev ) ] ),

    // granubuf places \encoded itself, per grain; \bRevSend is harmonics 0..3
    // of that same array, so it is already B-format and already placed
    ( name: \granubuf,
      renders: [ ( name: \encoded,  method: \hoa,    order: 3, to: \ambi ),
                 ( name: \bRevSend, method: \direct, order: 1, to: \bRev ) ] ),

    // a chain stage is heard only if a cue gives \chainOut a level. inChans is
    // the chain bus pool's width, not a ~sends destination's.
    ( name: \distortStage, inChans: 2,
      renders: [ ( name: \chainOut, method: \hoa, order: 3, to: \ambi ) ] ),

    ( name: \reverb, inChans: 2,
      renders: [ ( name: \verbOut, method: \ring, speakers: \main, to: \mainPre ) ] ),

    ( name: \lpMoog, inChans: 2,
      renders: [ ( name: \moogOut, method: \hoa, order: 3, to: \ambi ) ] ),

    ( name: \biquad, inChans: 2,
      renders: [ ( name: \biquadOut, method: \hoa, order: 3, to: \ambi ) ] ),

    // generic N-band cascade (synth-inspector's \graphicEQ view) -- same
    // def/renders shape as \biquad above, just a different body
    ( name: \graphicEQ, def: \biquadCascade, inChans: 2,
      renders: [ ( name: \graphicEQOut, method: \hoa, order: 3, to: \ambi ) ] ),


    // already B-format, so nothing to place -- \direct, and order: 1 writes
    // harmonics 0..3 of the order-3 bus
    ( name: \bformatReverb, inChans: { ~hoaChans.(1) },
      renders: [ ( name: \bRevOut, method: \direct, order: 1, to: \ambi ) ] ),

    // ONE def, TWO ~nodes entries on two aux sends -- see \delay1 / \delay2
    // below. Reads 2 because every auxBus destination is 2 wide; the body folds
    // to mono itself, since a rendering places one signal at one position.
    ( name: \delay, inChans: 2,
      renders: [ ( name: \delayOut, method: \vbap, speakers: \main, to: \mainPre ) ] ),

    // ONE BODY, TWO WIDTHS. Same file, same DSP, compiled 8 wide across the
    // house rig and 2 wide across the monitor pair -- which is the whole reason
    // inChans is config and not a literal in the def.
    ( name: \mainComp, def: \outputStage, inChans: { ~chansOf.(\main) },
      renders: [ ( name: \mainCompOut, method: \direct, to: \mainOut ) ] ),
    ( name: \monComp,  def: \outputStage, inChans: { ~chansOf.(\monitor) },
      renders: [ ( name: \monCompOut,  method: \direct, to: \monOut ) ] )
];

// persistent synths
// add other args to the node instantiation here?
//
//   reads which ~sends destinations this node's inputs read, in order: first
//         fills the def's `in`, second `in2`. The def says only how many.
//   in    levels for what this node READS, by ~sends destination name.
//   def   which ~synths entry this node runs, when the node's own name differs.
//         \delay1 / \delay2 are two instances of \delay on two sends.
//   out   levels for what it WRITES, by GAIN SLOT name -- which is a
//         rendering's `name` in ~synths, NOT a bus. \verbOut and \moogOut are
//         the names that entry's `renders:` gives these two nodes' renderings;
//         each writes to a real destination named by that rendering's `to:`.
//         Named apart from the bus on purpose: two renderings onto one
//         destination get two slots and so crossfade rather than sum.
//
// Both default to the zeroed null buffer, so a node declaring neither is silent
// in both directions. A name in `reads:` with no `in:` level throws.
~nodes = (
    pinkNoise: (
        group: \source,
        out: ( pinkOut: 1),
        args: (
            [\pan, 0.5]
        )
    ),
    reverb: (
        group: \fx,
        reads: [ \reverb ],
        in: ( reverb: 1.0 ),
        out: ( verbOut: 1.0 )
    ),
    lpMoog: (
        group: \fx,
        reads: [ \lpMoog ],
        in: ( lpMoog: 1.0 ),
        out: ( moogOut: 1.0 )
    ),
    biquad: (
        group: \fx,
        reads: [ \biquad ],
        in: ( biquad: 1.0 ),
        out: ( biquadOut: 1.0 )
    ),
    graphicEQ: (
        group: \fx,
        reads: [ \graphicEQ ],
        in: ( graphicEQ: 1.0 ),
        out: ( graphicEQOut: 1.0 )
    ),
    bformatReverb: (
        group: \fx,
        reads: [ \bRev ],
        in: ( bRev: 1.0 ),
        out: ( bRevOut: 1.0 ),
        // creation args: PartConv caches its IR bufnum, so /n_set is too late
        args: { ~irACN.collect { |name, i|
            [ ("ir" ++ i).asSymbol, ~irManager.specAt(name).bufnum ] }.flatten }
    ),

    // TWO DELAYS FROM ONE DEF. `def:` is what makes these two instances of
    // \delay rather than two files, and each reads its own send at its own
    // level. doneAction 0 is the override that keeps a phrase-driven def alive
    // past its phrase -- see synths/delay.scd; a cue spawning \delay gets the
    // default 2 and the voice frees itself.
    delay1: (
        group: \fx,
        def: \delay,
        reads: [ \delaySend1 ],
        in: ( delaySend1: 1.0 ),
        out: ( delayOut: 1.0 ),
        args: { [ \doneAction, 0 ] }
    ),
    delay2: (
        group: \fx,
        def: \delay,
        reads: [ \delaySend2 ],
        in: ( delaySend2: 1.0 ),
        out: ( delayOut: 1.0 ),
        args: { [ \doneAction, 0 ] }
    ),

    // THE OUTPUT STAGES, in \master: after \fx and \decode have written the
    // pre-master buses, before \hwOut carries the result to the converter.
    // Each reads its own pre-master bus and renders \direct into the
    // destination ~hardware actually reads.
    mainComp: (
        group: \master,
        reads: [ \mainPre ],
        in: ( mainPre: 1.0 ),
        out: ( mainCompOut: 1.0 )
    ),
    monComp: (
        group: \master,
        reads: [ \monPre ],
        in: ( monPre: 1.0 ),
        out: ( monCompOut: 1.0 )
    )
);

// A decode lands on the PRE-MASTER bus like everything else, so the output
// stage compresses the decoded scene rather than sitting in front of it.
~decoders = (
    mainDec: ( from: \ambi, speakers: \main,    to: \mainPre,
               method: \modeMatch,  group: \decode ),

    monDec:  ( from: \ambi, speakers: \monitor, to: \monPre,
               method: \projection, group: \decode )
);


// ==========================================================================
// MECHANICS
// ==========================================================================

(~libPath +/+ "ServerFramework.scd").load;

// Generic live-Synth GUI inspector -- ~openInspector.(aSynth) opens a browser
// panel once tools/synth-inspector's relay is running. See its README.md.
(~libPath +/+ "../tools/synth-inspector/sc/SynthInspector.scd").load;
~setupInspector.();

// ~renders, derived from ~synths rather than written a second time. Pure and
// needs no server -- but it does need ~serverFramework, which is why it sits
// here and not up in the settings block beside ~synths.
~renders = ~serverFramework.extractRenders(~synths);

s.options.maxLogins = 2; // Allow multiple CVGL restarts (ephemeral ports consume logins)

m = ~serverFramework.makeOrReuseServer(\myServer, udpPort);
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);
//m.plotTree;


// tweak freely, same as today:
m.options.memSize = 8192 * 32;        // Increase real-time memory from 8MB to 256MB
m.options.maxNodes = 1024 * 16;       // Increase max active synths/groups from 1024 to 16384
m.options.numWireBufs = 1024;         // Increase wire buffers (needed if synths have complex routing)
m.options.numBuffers = 2048;
m.options.numAudioBusChannels = 1024; // Ensure enough buses

m.options.numOutputBusChannels = ~nOuts;
m.options.sampleRate = 48000;         // the sample + IR libraries are 48k

~serverFramework.setupCmdPeriod(\myServer); // stop server completely with cmd-.

~bootServer = {

    ~serverFramework.checkRequirements;
    ~serverFramework.checkPortFree(m);

    m.waitForBoot({
        m.freeAll;
        m.sync;

        // Recreate the app's voice group 
        ~groupIDs = ~serverFramework.buildGroups(m, ~groups);
        ~serverFramework.packNodes(~nodes, 2000, ~renders);

        ~serverFramework.freeTrackedBuffers;
        m.sync;

        ~serverFramework.loadIfExists(~libPath +/+ "PhraseLib.scd");
        ~serverFramework.loadIfExists(~libPath +/+ "PanLib.scd");
        m.sync;

        // Fill in every ~sends entry that left `bus` out
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(m, ~sends);

        // private buses for runtime synth chains, above everything ~sends took
        ~chainBusPool = ~serverFramework.packChainBusPool(~sends, 2, 64, m);

        // debug checks
        ~serverFramework.validateRenders(
            ~renders, 
            ~sends, 
            ~synths.collect { |e| e[\name] }
        );

        ~serverFramework.checkOutputChannels(m);

        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        
        ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m, 1);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        // only used locally so not sent to lua. preparePartConv builds the
        // frequency-domain buffers PartConv actually reads; ~nodes[\bformatReverb]
        // hands them over as creation args, in ~irACN order.
        ~irManager = SampleManager(~irPath, m, 1).preparePartConv(~irFFTSize);
        m.sync;
        ~irManager.print();


        ~panLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;


        ~generatedDefs = ~panLib.hoa.buildDecoders(m, ~decoders, ~speakers, ~sends) 
            ++ ~serverFramework.buildHardware(m, ~hardware, ~sends);
        
        m.sync;

        // Load the body files ~synths names, then compile one SynthDef per
        // entry. Two steps because they are two different questions -- which
        // FILES back this piece, and which DEFS it runs -- and \mainComp /
        // \monComp are the case where the answers differ.
        ~serverFramework.loadBodies(~synthPath, ~synths);
        ~serverFramework.loadOrBuildSynths(~synths, ~synthBodies, ~synthBodyMeta);
        m.sync;

        ~serverFramework.validateReaders(~sends, ~decoders,
            ~synths.collect { |e| e[\name] }, ~hardware, ~nodes);

        ~writeControls.();
        ~writeSendMap.();
        ~writeVenue.();
        ~writeRoutingGraph.();

        // persistent instances, decoders, converter patch
        ~nodeSynths    = ~serverFramework.startNodes(m, ~nodes, ~sends, ~renders, ~groupIDs);
        ~decoderNodes  = ~serverFramework.startDecoders(m, ~decoders, ~sends, ~groupIDs);
        ~hardwareNodes = ~serverFramework.startHardware(m, ~hardware, ~groupIDs);
        
        ~reverb = ~nodeSynths[\reverb]; // << why is this needed? it is already in ~nodes, and the synth is in ~nodeSynths
        // i think previously we set some parameters here?
        // this might be the way we need to set the IRs for the bformat? or maybe that could be in the nodes structure which gets evaluated?


        // Tell the app to resync: the clearable group, every ~groups name
        // (sc:groupID), and the chain bus pool. The last two are re-sent in
        // answer to /getBuffers too, so either boot order works.
        NetAddr("127.0.0.1", sendToPort).sendBundle(0,
            ["/sc/reset", m.addr.port] ++ [ ~groupIDs[\source] ],
            ["/sc/groups"] ++ ~groupIDs.asAssociations.collect { |a| [a.key.asString, a.value] }.flatten,
            ["/sc/chainBusPool", ~chainBusPool[\base], ~chainBusPool[\width], ~chainBusPool[\count]]);
        m.sync;

        // Watcher 
        if (~autoWatchSynths) { ~watchSynths.() };

        ("Ready -- sclang port: " + NetAddr.langPort + " and scsynth port: " + sendToPort).postln;
        ~help.();
    });
};

~serverFramework.registerBootOSC(sendToPort, ~bootServer);

~bootServer.();

)

