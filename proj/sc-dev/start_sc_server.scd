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

~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
    ( name: \reverb,           chans: 2, inputMatrix: true ),   // -> 90..91
    ( name: \delay,            chans: 2, inputMatrix: true ),   // -> 92..93
    ( name: \aux1,             chans: 2, inputMatrix: true ),   // -> 94..95
    ( name: \aux2,             chans: 2, inputMatrix: true ),   // -> 96..97
    ( name: \liveIn,           chans: 2 )                       // -> 98..99
];

// EXECUTION ORDER 
~groups      = [ \hwIn, \source -> 1500, \fx, \decode, \master, \hwOut ]; //1500 is default group ID


~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];

~nodes = (
    reverb: ( 
        group: \fx, 
        in: ( reverb: 1.0 ), 
        out: ( verbOut: 1.0 ) 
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

    reverb:     [ ( name: \verbOut, method: \ring, speakers: \main, to: \mainOut ) ]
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

        ~serverFramework.loadIfExists(~libPath +/+ "SeqLib.scd");
        ~serverFramework.loadIfExists(~libPath +/+ "PanLib.scd");
        m.sync;

        // Fill in every ~sends entry that left `bus` out
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(m, ~sends);

        // debug checks
        ~serverFramework.validateRenders(~renders, ~sends, ~synthList);
        ~serverFramework.checkOutputChannels(m);


        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        
        
        ~bAuxBusMap = ~serverFramework.makeSendBusMap(m,
            ~sends.collect { |dest| dest[\bus] });
        
            ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m, 1);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        ~panLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;


        ~generatedDefs = ~panLib.hoa.buildDecoders(m, ~decoders, ~speakers, ~sends);

        // no sync needed between these two: both only call SynthDef.add, which
        // fills SynthDescLib in the language and queues /d_recv. The m.sync
        // below is what waits for all of it to land.
        ~generatedDefs = ~generatedDefs ++ ~serverFramework.buildHardware(m, ~hardware, ~sends);
        m.sync;

        // This m.sync is the one that matters: it waits for /d_recv to land, so
        // the server knows \reverb before startPersistentSynth's /s_new asks for
        // it. (~writeControls needs no sync -- it reads SynthDescLib, which
        // SynthDef.add fills synchronously in the language.)
        ~reloadSynths.();
        m.sync;

        // ...and does anything READ each destination? AFTER the defs are built,
        // because that is when routeInput records which buses were pulled --
        // there is no `reader:` annotation on ~sends to go stale. Warns rather
        // than throws: declaring a send before writing the fx is normal.
        ~serverFramework.validateReaders(~sends, ~decoders, ~synthList, ~hardware);

        // Export what the SynthDefs actually accept, so lib/sc.lua can check
        // the argument names cues send. Written every boot, so it always
        // describes the server that is running.
        ~writeControls.();

        // Mirror the destination map and the node IDs to Lua, so a cue's
        // `mix{ reverb = 0.5 }` indexes the same array the server unrolled.
        ~writeSendMap.();

        // Export the room for the python/ decoder-design toolkit in the
        // SuperCollider repo. Nothing reads this at runtime -- it exists so the
        // geometry is described in exactly one place (here) rather than
        // restated in Python. See python/README.md.
        ~writeVenue.();

        // Persistent instances, from ~nodes: each in the group it names, with
        // the gain vectors it declares. `out` is what makes it audible at all --
        // an unset auxAmpBuf reads the zeroed null buffer, so every render gain
        // would be 0. Buses are not passed: the def resolved them from ~sends
        // when it compiled.
        ~levelBufs = List.new;
        // The Synth objects, by name -- so ~reverb.set(\roomSize, 0.5) still
        // works at the prompt. ~nodes is the CONFIG; this is what is running.
        ~nodeSynths = ();
        ~nodes.keys.asArray.sort.do { |name|
            var cfg = ~nodes[name];
            var args = List.new;
            var slots = ~serverFramework.gainSlots(~sends, ~renders);
            var busy;
            if(cfg[\out].notNil) {
                busy = ~serverFramework.makeLevelBuffer(m, cfg[\out], slots, "out");
                ~levelBufs.add(busy);
                args.addAll([\auxAmpBuf, busy.bufnum]);
            };
            if(cfg[\in].notNil) {
                busy = ~serverFramework.makeLevelBuffer(m, cfg[\in],
                    ~sends.collect { |d| d[\name] }, "in");
                ~levelBufs.add(busy);
                args.addAll([\inAmpBuf, busy.bufnum]);
            };
            // Only start what there is a SynthDef for -- \delay reserves an ID
            // and a place in the order without existing yet.
            if(SynthDescLib.global[cfg[\def] ? name].notNil) {
                ~nodeSynths[name] = ~serverFramework.startPersistentSynth(
                    m, cfg[\def] ? name, cfg[\id], args.asArray,
                    ~groupIDs[cfg[\group]]);
                ("  node " ++ name ++ " (id " ++ cfg[\id] ++ ") in group "
                    ++ cfg[\group] ++ " " ++ ~groupIDs[cfg[\group]]).postln;
            } {
                ("  node " ++ name ++ " reserved (id " ++ cfg[\id]
                    ++ ") -- no SynthDef, nothing started").postln;
            };
        };
        ~reverb = ~nodeSynths[\reverb];   // the running Synth, not its config

        // One decoder node per ~decoders entry, reading the B-format bus every
        // encoded voice writes to and rendering it to that decoder's speaker
        // array. Each entry names the ~groups group it runs in -- \decode by
        // default, which sits after \source in the list, so every voice has
        // already encoded by the time these read. A decoder placed before the
        // voices reads a cleared bus: silence that looks exactly like a broken
        // encoder. Naming it per entry rather than per KIND is deliberate, so
        // one decoder can be placed unusually without a rule in code.
        ~decoderNodes = ();
        ~decoders.keysValuesDo { |key, cfg|
            ~decoderNodes[key] = ~serverFramework.startPersistentSynth(
                m, cfg[\defName], cfg[\id], [
                    \in,   ~sendNamed.(cfg[\from])[\bus],
                    \out,  ~sendNamed.(cfg[\to])[\bus],
                    \gain, cfg[\gain] ? 1
                ], ~groupIDs[cfg[\group] ? \decode]);
            ("  decoder " ++ key ++ " (node " ++ cfg[\id] ++ ") running").postln;
        };

        // The converter patch, last in the node order (\hwOut). Everything
        // audible now leaves through these -- nothing else writes to an output
        // channel at all -- so each stream has one place to be gained, muted,
        // metered or recorded.
        ~hardwareNodes = ();
        ((~hardware ? ())[\in] ? []).do { |entry|
            ~hardwareNodes[entry[\to]] = ~serverFramework.startPersistentSynth(
                m, entry[\defName], entry[\id], [\gain, entry[\gain] ? 1],
                ~groupIDs[\hwIn]);
            ("  hardware wrapper " ++ entry[\to] ++ " (node " ++ entry[\id]
                ++ ") running").postln;
        };
        ((~hardware ? ())[\out] ? []).do { |entry|
            ~hardwareNodes[entry[\from]] = ~serverFramework.startPersistentSynth(
                m, entry[\defName], entry[\id], [\gain, entry[\gain] ? 1],
                ~groupIDs[\hwOut]);
            ("  hardware wrapper " ++ entry[\from] ++ " (node " ++ entry[\id]
                ++ ") running").postln;
        };

        // Tell the app to resync LAST, not first. It responds by clearing the
        // voice group and re-registering for /notify, both of which have to
        // land on a server that is already fully built -- sent earlier, the
        // m.freeAll above would wipe the group straight back out again.
        // ...and tell it which groups it may EMPTY, so that number lives here
        // rather than being mirrored in config.json where it would have to
        // match. The app corrects itself from this; its own value is only a
        // starting point.
        NetAddr("127.0.0.1", sendToPort).sendBundle(0,
            ["/sc/reset", m.addr.port] ++ [ ~groupIDs[\source] ]);
        m.sync;

        // Watcher last: a boot that failed earlier never leaves one polling,
        // and by here ~reloadSynths has run, so its priming scan records the
        // files in the state the server was actually built from. Idempotent --
        // a second ~bootServer.() finds the job already running and says so.
        if (~autoWatchSynths) { ~watchSynths.() };

        ("Ready -- sclang port: " + NetAddr.langPort + " and scsynth port: " + sendToPort).postln;
        ~help.();
    });
};

~serverFramework.registerBootOSC(sendToPort, ~bootServer);

~bootServer.();

)

