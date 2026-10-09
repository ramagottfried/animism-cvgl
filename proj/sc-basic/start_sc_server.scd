

(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================


var udpPort = 9999;    // << make sure this matches the config.json for send to from lua
var sendToPort = 8888; // Port to send OSC messages to i.e. cvgl server

~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";
~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

~samplePath = ["/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav", 
"/Users/rgottfri/Documents/_r-lib/_samples/DOOM/GazzillionEar.mp3", 
"/Users/rgottfri/Documents/_r-lib/_samples/ircam_samples/sounds/bsn_tele_44.aif" ];

~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_48k";

// IR files in ACN order -- 0=W 1=Y 2=Z 3=X, not the FuMa W,X,Y,Z they are named in
~irACN = [ \Wx06y12_48k, \Yx06y12_48k, \Zx06y12_48k, \Xx06y12_48k ];

~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname } ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-basic" };

~bootScriptPath = thisProcess.nowExecutingPath ?? { ~projDir +/+ "start_sc_server.scd" };
~reload = { ~bootScriptPath.load };


~autoWatchSynths = true;

~nOuts = 2;

~hardware = (
    out: [ ( readsBus:  \mainOut, startCh: 0 ) ]       // -> outs 0..1
);

// Spat style (IRCAM): azimuth 0 = front, POSITIVE = RIGHT. Channel 0 is the left speaker.
~speakers = (

    main: ( chans: 2, azim: [-30, 30] )

);

// INTERNAL BUSES
// Everything lands on \mainPre; the output stage reads it and writes \mainOut,
// which ~hardware carries to the converter.
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),
    ( name: \mainPre,          chans: { ~chansOf.(\main) } )
];

// EXECUTION ORDER
~groups      = [ \hwIn, \source -> 1500, \fx, \master, \hwOut ]; //1500 is default group ID

// Every other body in synths/ is PRELOADED under its own name (~preloadAllSynthDefs),
// panStereo included, so no pan entry is needed here: a cue spawns
// { def = "panStereo", to = "mainPre", args = { pos = -30 } } directly.
~synthDefs = [

    // SENDS (synths/send.scd, synths/sendDup.scd), one pair per destination width
    // in ~sends. A W-wide stage reaches a W-wide destination through send<W>; a MONO
    // source reaches it through sendDup<W> (there, inChans is the OUTPUT width).
    ( name: \send2, body: \send, inChans: 2 ),
    ( name: \sendDup2, body: \sendDup, inChans: 2 ),

    ( name: \mainComp, body: \outputStage, inChans: { ~chansOf.(\main) } )

    // B-FORMAT REVERB (needs the order-1 IR set prepared in ~bootServer, and an
    // \ambi + \bRev bus in ~sends, and a decoder to hear it):
    // , ( name: \convBFormat, inChans: { ~hoaChans.(1) }, fftSize: 2048 )

    // 2-CHANNEL CONVOLUTION template: needs a STEREO IR set (two mono IRs, one per
    // channel) prepared at 2048 in ~bootServer, and its IRs handed over with ~irArgs.
    // , ( name: \conv, body: \convolve, inChans: 2, fftSize: 2048 )
];

// persistent synths
//
//   readsBus  which ~sends destinations this node's inputs read, in order: first
//           fills the def's `in`, second `in2`. The def says only how many. A
//           node has this OR nodes writing to it with `to:`, not both.
//   def     which ~synthDefs entry this node runs, when the node's own name differs.
//   to      where `out` goes: a name or an ARRAY of names (fan-out), each a ~sends
//           destination or another ~nodes entry. How a body is PLACED: the pan is
//           its own node -- ( def: <a pan def>, to: <dest>, args: [ \pos, deg ] ) --
//           and its source says `to: \thePan`. The writer starts first (same group:
//           node order; across groups the writer's group must come first in
//           ~groups). Every `to:` is a patch cable: a node hears the SUM of the
//           cables into it. A pan is mono: a stereo source says
//           `to: [ '0->panL', '1->panR' ]`, one pan node per channel.
//
// A node whose body writes `out` with no `to:` is refused as silent.
~nodes = (

    // THE OUTPUT STAGE, in \master: after \fx has written \mainPre, before \hwOut
    // carries \mainOut to the converter.
    mainComp: (
        group: \master,
        readsBus: [ \mainPre ],
        to: \mainOut
    )

    // B-format reverb node (pairs with the commented convBFormat entry):
    // , convBFormat: (
    //     group: \fx,
    //     readsBus: [ \bRev ],
    //     to: \ambi,
    //     // creation args: PartConv caches its IR bufnum, so /n_set is too late.
    //     args: { ~irArgs.(~irManager, \convBFormat, ~irACN) }
    // )

    // 2-channel convolution node template (pairs with the commented \conv entry):
    // , conv: (
    //     group: \fx,
    //     readsBus: [ \convSend ],      // a 2-wide bus added to ~sends
    //     to: \mainPre,
    //     args: { ~irArgs.(~irManager, \conv, [ \irLeft, \irRight ]) }
    // )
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
        // frequency-domain buffers PartConv actually reads; a convBFormat / conv
        // ~nodes entry hands them over as creation args (~irArgs).
        ~irManager = SampleManager(~irPath, m).preparePartConv(2048);   // = fftSize: of the (commented) convBFormat / conv entries
        m.sync;
        ~irManager.print();


        ~vbapLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;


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

