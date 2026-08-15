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

KEEP the ~bootServer.() below commented out. Uncommented it precedes a block
with `var` declarations, and sclang requires every `var` to come before every
other statement in a file -- it then discards the whole file SILENTLY: no
error, no output, exit 0. It is a no-op on a fresh interpreter anyway (at that
point ~bootServer is still nil), and the block ends by calling it. Type
`~bootServer.()` at the prompt to re-boot by hand.
See ARCHITECTURE.md section 9 dev notes.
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
~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_441"; 
// does the sample manager resample to the server's sample rate? do we need that?

~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname } ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev" };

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
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
    ( name: \reverb,           chans: 2, auxBus: true ),   // -> 90..91
    ( name: \delay,            chans: 2, auxBus: true ),   // -> 92..93
    ( name: \example_fx1,      chans: 2, auxBus: true ),   // -> 94..95
    ( name: \example_fx2,      chans: 2, auxBus: true ),   // -> 96..97
    ( name: \lpMoog,           chans: 1, auxBus: true ),   // -> 98..99
    ( name: \liveIn,           chans: 2 )                       // -> 100..101
];

// EXECUTION ORDER 
~groups      = [ \hwIn, \source -> 1500, \fx, \decode, \master, \hwOut ]; //1500 is default group ID


~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth, \distortStage, \lpMoog];

// persistent synths
// add other args to the node instantiation here?
//
//   in    levels for what this node READS, by ~sends destination name.
//   out   levels for what it WRITES, by GAIN SLOT name -- which is a ~renders
//         entry's `name`, NOT a bus. \verbOut and \moogOut are the names the
//         ~renders block below gives these two nodes' renderings; each writes
//         to a real destination (\mainOut, \ambi) named by that entry's `to:`.
//         Named apart from the bus on purpose: two renderings onto one
//         destination get two slots and so crossfade rather than sum.
//
// Both default to the zeroed null buffer, so a node declaring neither is silent
// in both directions. startNodes warns if a def that does In.ar has no `in:`.
~nodes = (
    reverb: (
        group: \fx,
        in: ( reverb: 1.0 ),
        out: ( verbOut: 1.0 )
    ),
    lpMoog: (
        group: \fx,
        in: ( lpMoog: 1.0 ),
        out: ( moogOut: 1.0 )
    )
);

~renders = (
    noiseSynth: [
        ( name: \mainFlat,  method: \linear, speakers: \main, to: \mainOut ),
        ( name: \mainRound, method: \vbap,   speakers: \main, to: \mainOut ),
        ( name: \encoded,   method: \hoa,    order: 3,        to: \ambi    )
    ],
    sineSlider: [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],
    bufPlayer:  [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],
    granubuf:   [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],

    // a chain stage is heard only if a cue gives \chainOut a level
    distortStage: [ ( name: \chainOut, method: \hoa, order: 3, to: \ambi ) ],

    reverb:     [ ( name: \verbOut, method: \ring, speakers: \main, to: \mainOut ) ],
    lpMoog:     [ ( name: \moogOut, method: \hoa,  order: 3,        to: \ambi    ) ]
);

~decoders = (
    mainDec: ( from: \ambi, speakers: \main,    to: \mainOut,
               method: \modeMatch,  group: \decode ),

    monDec:  ( from: \ambi, speakers: \monitor, to: \monOut,
               method: \projection, group: \decode )
);


// ==========================================================================
// MECHANICS
// ==========================================================================

(~libPath +/+ "ServerFramework.scd").load;

s.options.maxLogins = 2; // Allow multiple CVGL restarts (ephemeral ports consume logins)

m = ~serverFramework.makeOrReuseServer(\myServer, udpPort);
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);
m.plotTree;


// tweak freely, same as today:
m.options.memSize = 8192 * 32;        // Increase real-time memory from 8MB to 256MB
m.options.maxNodes = 1024 * 16;       // Increase max active synths/groups from 1024 to 16384
m.options.numWireBufs = 1024;         // Increase wire buffers (needed if synths have complex routing)
m.options.numBuffers = 2048;
m.options.numAudioBusChannels = 1024; // Ensure enough buses

m.options.numOutputBusChannels = ~nOuts;

~serverFramework.setupCmdPeriod(\myServer); // stop server completely with cmd-.

~bootServer = {

    ~serverFramework.checkRequirements;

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
        ~serverFramework.validateRenders(~renders, ~sends, ~synthList);
        ~serverFramework.checkOutputChannels(m);


        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        
        ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m, 1);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        ~irManager = SampleManager(~irPath, m, 1);
        // only used locally so not sent to lua
        m.sync;
        ~irManager.print();
        // will need to convert buffers to PartConv FFT form, and then set the \irW, \irX, \irY, \irZ buffers in the bformatReverb synth.


        ~panLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;


        ~generatedDefs = ~panLib.hoa.buildDecoders(m, ~decoders, ~speakers, ~sends) 
            ++ ~serverFramework.buildHardware(m, ~hardware, ~sends);
        
        m.sync;

        ~reloadSynths.();
        m.sync;

        ~serverFramework.validateReaders(~sends, ~decoders, ~synthList, ~hardware);

        ~writeControls.();
        ~writeSendMap.();
        ~writeVenue.();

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

