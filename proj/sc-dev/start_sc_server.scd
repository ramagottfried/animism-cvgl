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
file from disk first (picks up a ~sends/~speakers/~synthDefs/etc. edit), then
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

~samplePath = ["/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav", 
"/Users/rgottfri/Documents/_r-lib/_samples/DOOM/GazzillionEar.mp3", "/Users/rgottfri/Documents/_r-lib/_samples/ircam_samples/sounds/bsn_tele_44.aif" ];

~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_48k";
// no, it does not resample -- it warns. Resample offline; for an IR nothing
// corrects the rate the way BufRateScale corrects a played sample.


// IR files in ACN order -- 0=W 1=Y 2=Z 3=X, not the FuMa W,X,Y,Z they are named in
~irACN = [ \Wx06y12_48k, \Yx06y12_48k, \Zx06y12_48k, \Xx06y12_48k ];

~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname } ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev" };

// Reloads this whole file from disk -- not just ~bootServer.() -- so an edit
// to ~sends/~speakers/~synthDefs/~hardware/etc. (anything outside ~bootServer's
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
    out: [ ( readsBus:  \mainOut, startCh: 0 ) ],       // -> outs 0..7
    in:  [ ( to:        \liveIn,  startCh: 0 ) ]        // ins 0..1 ->
);

~speakers = (
    main:    ( chans: ~nOuts,
               azim: [0, 45, 90, 135, 180, 225, 270, 315] ),

    monitor: ( chans: 2, azim: [-30, 30] )

    );

// INTERNAL BUSES
//
// Every destination is a plain bus: a width and nothing else. What feeds one is
// a ~nodes `to:`, or a send stage in a chain ({ def = "send2", to = "reverbSend" }).
// The old `auxBus: true` tap -- every voice's dry signal into every flagged bus --
// is gone, and a ~sends entry that still says it throws.
//
// \mainPre / \monPre are PRE-MASTER: everything that used to write straight to
// \mainOut or \monOut writes to these instead, an outputStage node reads each
// one and writes the real destination (`to:`), and only then does
// ~hardware carry it out. That is what makes an output stage an INSERT rather
// than a send -- reading and writing the same bus would be a loop -- and it is
// why the two exist at all.
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
    // The B-format reverb is fed by hoaEncode renders, so what reaches it is
    // ENCODED and keeps its direction
    ( name: \bRev,             chans: { ~hoaChans.(1) } ),      // -> 90..93
    ( name: \mainPre,          chans: { ~chansOf.(\main) } ),
    ( name: \monPre,           chans: { ~chansOf.(\monitor) } ),
    ( name: \reverbSend,       chans: 2 ),
    ( name: \delaySend1,       chans: 2 ),
    ( name: \delaySend2,       chans: 2 ),
    ( name: \example_fx1,      chans: 2 ),
    ( name: \example_fx2,      chans: 2 ),
    ( name: \lpMoogSend,       chans: 2 ),
    ( name: \biquadSend,       chans: 2 ),
    ( name: \graphicEQSend,    chans: 2 ),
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
//   (other)  the keys the body lists in its `~synthBuildKeys`: a pan body takes
//            `speakers:` (panLinear, panRing, panVbap) or `order:` (hoaEncode),
//            Anything else throws. (A pan body also takes the creation-time
//            arg `\gainsMode`, 1 = output the gains themselves; not an entry key.)
~synthDefs = [
    // phrase-chain stages: a clock and one curve per param, mapped onto a
    // later stage's control (sc_lib.chain to = "stage.control")
    ( name: \phraseDriver ),
    ( name: \phrase ),

    ( name: \noiseSynth ),
    ( name: \pinkNoise ),
    ( name: \sineSlider ),
    ( name: \sine ),
    ( name: \bufPlayer ),

    // granubuf does not place itself: it READS its per-grain gains on its input
    // bus, so its inChans is also its output width (16, order 3). The gains
    // come from \renderHoa3 spawned with `\gainsMode, 1` (it encodes a
    // unit signal, so it reads nothing and is a source; `pos` is degrees). A cue
    // chains pan -> granubuf, writes it with `to: \ambi` and taps harmonics 0..3
    // for the B-format reverb.
    ( name: \granubuf,  inChans: { ~hoaChans.(3) } ),

        // pitchAutoTune reads one voice (mono in, mono out). Its body is composed from the
    // cores of the five below, and loadBodies loads only what ~synthDefs names,
    // so they are listed too -- each is also usable as a node of its own.
    ( name: \pitchAutoTune, inChans: 1 ),
    ( name: \pitchTrack, inChans: 1 ),
    ( name: \pitchQuantize, inChans: 6 ),       // pitchTrack's analysis width
    ( name: \pitchQuantizeBuf, inChans: 6 ),    // same, offering its scale buffer's number
    ( name: \bufTap, inChans: 1 ),              // one frame of the buffer whose number it reads
    ( name: \sawChord ),
    ( name: \sawtooth ),
    ( name: \fftCrossSynth, inChans: 1 ),  // two 1-wide inputs: voice, harm
    ( name: \moogVocoder, inChans: 1 ),


    // a chain stage; inChans is the chain bus it reads, not a ~sends width
    ( name: \distStage, inChans: 2 ),

    ( name: \reverb, body: \reverbStereo, inChans: 2 ),
    ( name: \lpMoog, inChans: 2 ),
    ( name: \biquad, inChans: 2 ),
    // generic N-band cascade (synth-inspector's \graphicEQ view)
    ( name: \graphicEQ, body: \biquadCascade, inChans: 2 ),

    // already B-format: written straight onto the prefix of \ambi (~nodes `to:`)
    ( name: \convBFormat, inChans: { ~hoaChans.(1) }, fftSize: 2048 ),   // IRs are prepared at 2048 below

    // ONE def, TWO ~nodes entries on two delay sends -- see \delay1 / \delay2
    ( name: \delay, inChans: 2 ),

    // ONE BODY, TWO WIDTHS. Same file, same DSP, compiled 8 wide across the
    // house rig and 2 wide across the monitor pair -- which is the whole reason
    // inChans is config and not a literal in the def.
    ( name: \mainComp, body: \outputStage, inChans: { ~chansOf.(\main) } ),
    ( name: \monComp,  body: \outputStage, inChans: { ~chansOf.(\monitor) } ),

    // SENDS (synths/send.scd, synths/sendDup.scd), one pair per destination
    // width in ~sends: 2 (monitor, reverb, ...), 4 (bRev), 8 (main), 16 (ambi).
    // A W-wide stage reaches a W-wide destination through send<W>; a MONO
    // source reaches it through sendDup<W> (there,
    // inChans is the OUTPUT width). There is no send1: no destination is 1 wide.
    // A new destination width needs its pair added here -- a stage naming a
    // missing one is a red error when it is spawned.
    ( name: \send1, body: \send, inChans: 1 ),
    ( name: \send2, body: \send, inChans: 2 ),
    ( name: \send4, body: \send, inChans: 4 ),
    ( name: \send8, body: \send, inChans: 8 ),
    ( name: \send16, body: \send, inChans: 16 ),
    ( name: \sendDup2, body: \sendDup, inChans: 2 ),
    ( name: \sendDup4, body: \sendDup, inChans: 4 ),
    ( name: \sendDup8, body: \sendDup, inChans: 8 ),
    ( name: \sendDup16, body: \sendDup, inChans: 16 ),

    // AMBISONIC DECODERS (synths/hoaDecode.scd) -- an ordinary entry each, run by
    // the ~nodes entry of the same name. `inChans` is the width of the B-format
    // bus it reads (\ambi); speakers/method are the body's build keys.
    ( name: \mainDec, body: \hoaDecode, inChans: { ~hoaChans.(3) },
      speakers: \main, method: \modeMatch ),
    ( name: \monDec,  body: \hoaDecode, inChans: { ~hoaChans.(3) },
      speakers: \monitor, method: \projection )
];

// Pan renders, built per geometry from the pan bodies in synths/ -- one
// ~synthDefs entry each. Every body writes its raw signal to its own `out`; a pan
// def reads it on a private bus and places it on a destination (one mono input, one `pos` in
// degrees; a stereo source is two pan nodes, fed by `'0->'`/`'1->'` cables). Cues reach them as chain stages
// with `to =` (`{ def = "renderHoa3", to = "ambi", args = { pos = 0 } }`); ~nodes below, named by their source's `to:`. Sends are named above, the
// same way (send<W>, sendDup<W>).
//
// renderHoa1 -> send to \bRev is the per-voice wet send into the B-format reverb:
// placed at order 1 on a PRIVATE chain bus, then sent with a level. The chain
// bus pool is 16 wide so granubuf's order-3 out fits one slot.
~synthDefs = ~synthDefs ++ [
    ( name: \renderHoa3,    body: \hoaEncode, inChans: 1, order: 3 ),
    ( name: \renderHoa1,    body: \hoaEncode, inChans: 1, order: 1 ),
    // \panVbap, not \panRing, for the monitor pair: ring assumes equidistant
    // speakers around the full 360 and ignores azim, so on a +/-30 pair pos 0
    // lands on channel 0. VBAP reads the real positions.
    ( name: \renderVbapMon,   body: \panVbap, inChans: 1, speakers: \monitor ),
    ( name: \renderVbapMain,  body: \panVbap, inChans: 1, speakers: \main ),
    ( name: \renderRingMain, body: \panRing, inChans: 1, speakers: \main )
];

// persistent synths
//
//   readsBus  which ~sends destinations this node's inputs read, in order: first
//           fills the def's `in`, second `in2`. The def says only how many. A
//           node has this OR nodes writing to it with `to:`, not both.
//   def     which ~synthDefs entry this node runs, when the node's own name differs.
//           \delay1 / \delay2 are two instances of \delay on two sends.
//   to      where `out` goes: a name or an ARRAY of names (fan-out), each a ~sends
//           destination or another ~nodes entry. How a body is PLACED: the pan is
//           its own node -- ( def: <a pan ~synthDefs entry>, to: <dest>,
//           args: [ \pos, deg ] ) -- and its source says
//           `to: \thePan`. The writer starts first (same group: node order; across
//           groups the writer's group must come first in ~groups). Every `to:` is
//           a patch cable: a node hears the SUM of the cables into it, and the
//           framework adds a copy node (linkCopy<W>) where one bus can't serve.
//           A pan is mono (fixedInChans): a stereo source says
//           `to: [ '0->panL', '1->panR' ]`, one pan node per channel.
//
// A node whose body writes `out` with no `to:` is refused as silent.
~nodes = (
    pinkNoise: ( 
        group: \source, 
        to: \pinkNoisePan, 
        args: [ \amp, 0.0 ]
    ),
    pinkNoisePan: (
        group: \source,
        def: \renderVbapMon,
        to: \graphicEQSend,
        args: [ \pos, 0.5 ]
    ),
    reverb: (
        group: \fx,
        readsBus: [ \reverbSend ],
        to: [ '0->reverbPanL', '1->reverbPanR' ]
    ),
    reverbPanL: (
        group: \fx,
        def: \renderRingMain,
        to: \mainPre,
        // L and R: 90 was inaudible on stereo -- see synths/reverb.scd
        args: [ \pos, -90 ]
    ),
    reverbPanR: (
        group: \fx,
        def: \renderRingMain,
        to: \mainPre,
        // L and R: 90 was inaudible on stereo -- see synths/reverb.scd
        args: [ \pos, 90 ]
    ),
    lpMoog: (
        group: \fx,
        readsBus: [ \lpMoogSend ],
        to: [ '0->lpMoogPanL', '1->lpMoogPanR' ]
    ),
    lpMoogPanL: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, -30 ]
    ),
    lpMoogPanR: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, 30 ]
    ),
    biquad: (
        group: \fx,
        readsBus: [ \biquadSend ],
        to: [ '0->biquadPanL', '1->biquadPanR' ]
    ),
    biquadPanL: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, -30 ]
    ),
    biquadPanR: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, 30 ]
    ),
    graphicEQ: (
        group: \fx,
        readsBus: [ \graphicEQSend ],
        to: [ '0->graphicEQPanL', '1->graphicEQPanR' ]
    ),
    graphicEQPanL: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, -30 ]
    ),
    graphicEQPanR: (
        group: \fx,
        def: \renderHoa3,
        to: \ambi,
        args: [ \pos, 30 ]
    ),
    // already B-format: harmonics 0..3 of the order-3 bus
    convBFormat: (
        group: \fx,
        readsBus: [ \bRev ],
        to: \ambi,
        // creation args: PartConv caches its IR bufnum, so /n_set is too late.
        // ~irArgs also checks each IR's prepared fftsize against the def's fftSize:.
        args: { ~irArgs.(~irManager, \convBFormat, ~irACN) }
    ),

    // TWO DELAYS FROM ONE DEF. `def:` is what makes these two instances of
    // \delay rather than two files, and each reads its own send at its own
    // level. doneAction 0 is the override that keeps this instance running
    // until it is freed rather than ending with its gate -- see synths/delay.scd; a
    // cue spawning \delay gets the default 2 and the voice frees itself.
    delay1: (
        group: \fx,
        def: \delay,
        readsBus: [ \delaySend1 ],
        to: [ '0->delay1PanL', '1->delay1PanR' ],
        args: { [ \doneAction, 0 ] }
    ),
    delay1PanL: (
        group: \fx,
        def: \renderVbapMain,
        to: \mainPre,
        args: [ \pos, -30 ]
    ),
    delay1PanR: (
        group: \fx,
        def: \renderVbapMain,
        to: \mainPre,
        args: [ \pos, 30 ]
    ),
    delay2: (
        group: \fx,
        def: \delay,
        readsBus: [ \delaySend2 ],
        to: [ '0->delay2PanL', '1->delay2PanR' ],
        args: { [ \doneAction, 0 ] }
    ),
    delay2PanL: (
        group: \fx,
        def: \renderVbapMain,
        to: \mainPre,
        args: [ \pos, -30 ]
    ),
    delay2PanR: (
        group: \fx,
        def: \renderVbapMain,
        to: \mainPre,
        args: [ \pos, 30 ]
    ),

    // THE OUTPUT STAGES, in \master: after \fx and \decode have written the
    // pre-master buses, before \hwOut carries the result to the converter.
    // Each reads its own pre-master bus and writes the destination ~hardware
    // actually reads.
    mainComp: (
        group: \master,
        readsBus: [ \mainPre ],
        to: \mainOut
    ),
    monComp: (
        group: \master,
        readsBus: [ \monPre ],
        to: \monOut
    ),

    // A decode lands on the PRE-MASTER bus like everything else, so the output
    // stage compresses the decoded scene rather than sitting in front of it.
    mainDec: ( readsBus: [ \ambi ], to: \mainPre, group: \decode ),
    monDec:  ( readsBus: [ \ambi ], to: \monPre,  group: \decode )
);


// ==========================================================================
// MECHANICS
// ==========================================================================

(~libPath +/+ "ServerFramework.scd").load;

// Generic live-Synth GUI inspector -- ~openInspector.(aSynth) opens a browser
// panel once tools/synth-inspector's relay is running. See its README.md.
(~libPath +/+ "../tools/synth-inspector/sc/SynthInspector.scd").load;
~setupInspector.();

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
        ~serverFramework.packNodes(~nodes, 2000);

        ~serverFramework.freeTrackedBuffers;
        m.sync;

        ~serverFramework.loadIfExists(~libPath +/+ "PhraseLib.scd");
        m.sync;

        // Fill in every ~sends entry that left `bus` out
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(m, ~sends);

        // private buses for runtime synth chains, above everything ~sends took
        ~chainBusPool = ~serverFramework.packChainBusPool(~sends, 16, 128, m);

        // debug checks
        ~serverFramework.checkOutputChannels(m);

        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        
        ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        // only used locally so not sent to lua. preparePartConv builds the
        // frequency-domain buffers PartConv actually reads; ~nodes[\convBFormat]
        // hands them over as creation args, in ~irACN order.
        ~irManager = SampleManager(~irPath, m).preparePartConv(2048);   // = the convBFormat entry's fftSize:
        m.sync;
        ~irManager.print();


        ~vbapLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;


        // Every decoder (a hoaDecode ~synthDefs entry) is run by a ~nodes entry, is
        // not silent, and writes the full width of its `to:`.
        ~hoaLib.checkDecoders(~synthDefs, ~nodes, ~sends);

        ~generatedDefs = ~serverFramework.buildHardware(m, ~hardware, ~sends);
        
        m.sync;

        // Load the body files ~synthDefs names, then compile one SynthDef per
        // entry. Two steps because they are two different questions -- which
        // FILES back this piece, and which DEFS it runs -- and \mainComp /
        // \monComp are the case where the answers differ.
        // ~rebuildSynths.() is loadBodies + loadOrBuildSynths over ~allSynthDefs:
        // ~synthDefs plus, unless ~preloadAllSynthDefs = false, a default entry for
        // every other synths/ body.
        ~rebuildSynths.();
        // linkCopy1 .. linkCopyN for the chain's slot width and every width a ~nodes
        // `to:` link carries -- the copy nodes a fan-out needs (the Lua chain spawns them too).
        ~serverFramework.buildLinkCopies(m,
            ~serverFramework.linkCopyWidthsFor(~nodes, ~chainBusPool[\width]));
        m.sync;

        ~serverFramework.validateReaders(~sends,
            ~synthDefs.collect { |e| e[\name] }, ~hardware, ~nodes);

        ~writeControls.();
        ~writeSendMap.();
        ~writeVenue.();
        ~writeRoutingGraph.();

        // persistent instances (decoders included), converter patch
        ~nodeSynths    = ~serverFramework.startNodes(m, ~nodes, ~sends, ~groupIDs,
            ~chainBusPool[\base] + (~chainBusPool[\width] * ~chainBusPool[\count]));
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

