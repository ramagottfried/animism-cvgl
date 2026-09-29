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
    // phrase-chain stages: a clock and one curve per param, mapped onto a
    // later stage's control (sc_lib.chain map = { ... })
    ( name: \phraseDriver ),
    ( name: \phrase ),

    ( name: \noiseSynth ),
    ( name: \pinkNoise ),
    ( name: \sineSlider ),
    ( name: \sinewave ),
    ( name: \sine ),
    ( name: \bufPlayer ),

    // granubuf places each grain itself, so it cannot be placed after the
    // fact: `encode:` is the geometry it encodes with (~encodeSlot), and its
    // `out` is the finished 16-channel order-3 signal. A cue writes it
    // through \direct16 and taps harmonics 0..3 for the B-format reverb.
    ( name: \granubuf, encode: ( method: \hoa, order: 3 ) ),

    // a chain stage; inChans is the chain bus it reads, not a ~sends width
    ( name: \distortStage, inChans: 2 ),

    ( name: \reverb, inChans: 2 ),
    ( name: \lpMoog, inChans: 2 ),
    ( name: \biquad, inChans: 2 ),
    // generic N-band cascade (synth-inspector's \graphicEQ view)
    ( name: \graphicEQ, def: \biquadCascade, inChans: 2 ),

    // already B-format: written straight onto the prefix of \ambi (~nodes `to:`)
    ( name: \bformatReverb, inChans: { ~hoaChans.(1) } ),

    // ONE def, TWO ~nodes entries on two aux sends -- see \delay1 / \delay2
    ( name: \delay, inChans: 2 ),

    // ONE BODY, TWO WIDTHS. Same file, same DSP, compiled 8 wide across the
    // house rig and 2 wide across the monitor pair -- which is the whole reason
    // inChans is config and not a literal in the def.
    ( name: \mainComp, def: \outputStage, inChans: { ~chansOf.(\main) } ),
    ( name: \monComp,  def: \outputStage, inChans: { ~chansOf.(\monitor) } )
];

// Modular routing stages (SuperCollider docs/modular-routing-plan.md): generated
// defs, no body file. Every body writes its raw signal to its own `out`; a
// render stage places it on a destination (`pos`, `pos2`, ... one per channel
// read), a send stage feeds aux buses at levels from its sendAmpBuf. Cues reach
// them with sc_lib.render{} / sc_lib.send{} inside sc_lib.chain; ~nodes below
// with `render:`.
//
// renderHoa1 -> sendBRev is the per-voice wet send into the B-format reverb:
// placed at order 1 on a PRIVATE chain bus, then sent with a level. The chain
// bus pool is 16 wide so granubuf's order-3 out fits one slot.
~stages = [
    ( name: \renderHoa3,    stage: \render, method: \hoa,  order: 3, inChans: 1 ),
    ( name: \renderHoa3x2,  stage: \render, method: \hoa,  order: 3, inChans: 2 ),
    ( name: \renderHoa1,    stage: \render, method: \hoa,  order: 1, inChans: 1 ),
    ( name: \renderHoa1x2,  stage: \render, method: \hoa,  order: 1, inChans: 2 ),
    // \vbap, not \ring, for the monitor pair: \ring assumes equidistant
    // speakers around the full 360 and ignores azim, so on a +/-30 pair pos 0
    // lands on channel 0. \vbap reads the real positions.
    ( name: \renderVbapMon,  stage: \render, method: \vbap, speakers: \monitor, inChans: 1 ),
    ( name: \renderVbapMain, stage: \render, method: \vbap, speakers: \main,    inChans: 1 ),
    ( name: \renderVbapMain2, stage: \render, method: \vbap, speakers: \main,   inChans: 2 ),
    ( name: \renderRingMain2, stage: \render, method: \ring, speakers: \main,   inChans: 2 ),
    // an already-placed order-3 signal, written through
    ( name: \direct16,      stage: \render, method: \direct, inChans: 16 ),
    ( name: \sendFx,        stage: \send, to: [ \reverb, \delaySend1, \delaySend2 ], inChans: 1 ),
    ( name: \sendFx2,       stage: \send, to: [ \reverb, \delaySend1, \delaySend2 ], inChans: 2 ),
    ( name: \sendBRev,      stage: \send, to: [ \bRev ], inChans: 4 )
];

// persistent synths
//
//   reads   which ~sends destinations this node's inputs read, in order: first
//           fills the def's `in`, second `in2`. The def says only how many.
//   in      levels for what this node READS, by ~sends destination name.
//   def     which ~synths entry this node runs, when the node's own name differs.
//           \delay1 / \delay2 are two instances of \delay on two sends.
//   render  where its `out` is placed: ( def: <a ~stages render>, to: <dest>,
//           pos: deg | [ deg, ... ] ). The body writes a private bus and the
//           render stage runs after it in the same group.
//   to      instead of `render:`, write `out` straight onto a destination --
//           for a signal already in the destination's shape.
//
// A node reading something with no `in:` level throws, and so does a node
// whose body writes `out` with neither `render:` nor `to:`.
~nodes = (
    pinkNoise: (
        group: \source,
        render: ( def: \renderVbapMon, to: \graphicEQ, pos: 0.5 )
    ),
    reverb: (
        group: \fx,
        reads: [ \reverb ],
        in: ( reverb: 1.0 ),
        // L and R: 90 was inaudible on stereo -- see synths/reverb.scd
        render: ( def: \renderRingMain2, to: \mainPre, pos: [ 0, 90 ] )
    ),
    lpMoog: (
        group: \fx,
        reads: [ \lpMoog ],
        in: ( lpMoog: 1.0 ),
        render: ( def: \renderHoa3x2, to: \ambi, pos: [ -30, 30 ] )
    ),
    biquad: (
        group: \fx,
        reads: [ \biquad ],
        in: ( biquad: 1.0 ),
        render: ( def: \renderHoa3x2, to: \ambi, pos: [ -30, 30 ] )
    ),
    graphicEQ: (
        group: \fx,
        reads: [ \graphicEQ ],
        in: ( graphicEQ: 1.0 ),
        render: ( def: \renderHoa3x2, to: \ambi, pos: [ -30, 30 ] )
    ),
    // already B-format: harmonics 0..3 of the order-3 bus
    bformatReverb: (
        group: \fx,
        reads: [ \bRev ],
        in: ( bRev: 1.0 ),
        to: \ambi,
        // creation args: PartConv caches its IR bufnum, so /n_set is too late
        args: { ~irACN.collect { |name, i|
            [ ("ir" ++ i).asSymbol, ~irManager.specAt(name).bufnum ] }.flatten }
    ),

    // TWO DELAYS FROM ONE DEF. `def:` is what makes these two instances of
    // \delay rather than two files, and each reads its own send at its own
    // level. doneAction 0 is the override that keeps this instance running
    // until it is freed rather than ending with its gate -- see synths/delay.scd; a
    // cue spawning \delay gets the default 2 and the voice frees itself.
    delay1: (
        group: \fx,
        def: \delay,
        reads: [ \delaySend1 ],
        in: ( delaySend1: 1.0 ),
        render: ( def: \renderVbapMain2, to: \mainPre, pos: [ -30, 30 ] ),
        args: { [ \doneAction, 0 ] }
    ),
    delay2: (
        group: \fx,
        def: \delay,
        reads: [ \delaySend2 ],
        in: ( delaySend2: 1.0 ),
        render: ( def: \renderVbapMain2, to: \mainPre, pos: [ -30, 30 ] ),
        args: { [ \doneAction, 0 ] }
    ),

    // THE OUTPUT STAGES, in \master: after \fx and \decode have written the
    // pre-master buses, before \hwOut carries the result to the converter.
    // Each reads its own pre-master bus and writes the destination ~hardware
    // actually reads.
    mainComp: (
        group: \master,
        reads: [ \mainPre ],
        in: ( mainPre: 1.0 ),
        to: \mainOut
    ),
    monComp: (
        group: \master,
        reads: [ \monPre ],
        in: ( monPre: 1.0 ),
        to: \monOut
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
m.options.numAudioBusChannels = 4096; // ~sends + a 16 x 128 chain bus pool + ~nodes' private buses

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
        ~chainBusPool = ~serverFramework.packChainBusPool(~sends, 16, 128, m);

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
        ~buildStages.();
        m.sync;

        ~serverFramework.validateReaders(~sends, ~decoders,
            ~synths.collect { |e| e[\name] }, ~hardware, ~nodes);

        ~writeControls.();
        ~writeSendMap.();
        ~writeVenue.();
        ~writeRoutingGraph.();

        // persistent instances, decoders, converter patch
        ~nodeSynths    = ~serverFramework.startNodes(m, ~nodes, ~sends, ~renders, ~groupIDs,
            ~chainBusPool[\base] + (~chainBusPool[\width] * ~chainBusPool[\count]));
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

