/*
============================================================================
CVGL Server Boot Script

Project-specific boot script for the "cvgl" Lua-controlled server setup.
Generic mechanics live in ServerFramework.scd; this file holds only the
settings that make this project what it is (ports, bus/id defs, sample
path, synth load order, persistent synths).

Runs either in the IDE (evaluate the block below) or headless, via the
SuperCollider repo's sclang-run.sh, which adds a REPL and a Ctrl-C that
shuts down cleanly.

The ~bootServer.() at the end of this file is ACTIVE and runs on first load.
`~bootServer.()` re-boots without reloading the file; `~reload.()` reloads this
file from disk first (picks up a ~sends/~speakers/~synthDefs/etc. edit), then
calls ~bootServer.() itself. Both are safe to call repeatedly.
============================================================================
*/


(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================


~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";

// First: defines the ~helpers used below (~chansOf, ~hoaChans, ~irArgs, ...).
(~libPath +/+ "ServerFramework.scd").load;

~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

~samplePath = ["/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav", 
"/Users/rgottfri/Documents/_r-lib/_samples/DOOM/GazzillionEar.mp3", "/Users/rgottfri/Documents/_r-lib/_samples/ircam_samples/sounds/bsn_tele_44.aif" ];

~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_48k";
// no, it does not resample -- it warns. Resample offline; for an IR nothing
// corrects the rate the way BufRateScale corrects a played sample.


// IR files in ACN order -- 0=W 1=Y 2=Z 3=X, not the FuMa W,X,Y,Z they are named in
~irACN = [ \Wx06y12_48k, \Yx06y12_48k, \Zx06y12_48k, \Xx06y12_48k ];

~projDir = ~serverFramework.scriptDir;

// Where designed decoder matrices live, and where ~writeVenue exports the room.
~venueDir = ~libPath +/+ "../venue";

// The converter patch.
~hardware = (
    out: [ ( readsBus:  \mainOut, startCh: 0 ) ],       // -> outs 0..7
    in:  [ ( to:        \liveIn,  startCh: 0 ) ]        // ins 0..1 ->
);

~speakers = (
    main:    ( chans: 8,
               azim: [0, 45, 90, 135, 180, 225, 270, 315] ),

    monitor: ( chans: 2, azim: [-30, 30] )

    );

// INTERNAL BUSES
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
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


// SYNTHDEFS THAT DIFFER FROM A BODY'S DEFAULTS -- one entry per INSTANCE.
~synthDefs = [
    ( name: \granubuf,  inChans: { ~hoaChans.(3) } ),


    // a chain stage; inChans is the chain bus it reads, not a ~sends width
    ( name: \distSaturate, inChans: 2 ),

    ( name: \reverb, body: \reverbStereo, inChans: 2 ),
    ( name: \lpMoog, inChans: 2 ),
    ( name: \biquad, inChans: 2 ),
    // generic N-band cascade (synth-inspector's \graphicEQ view)
    ( name: \graphicEQ, body: \biquadCascade, inChans: 2 ),

    // already B-format: written straight onto the prefix of \ambi (~nodes `to:`)
    ( name: \convBFormat, inChans: { ~hoaChans.(1) }, fftSize: 2048 ),   // IRs are prepared at 2048 below

    // ONE def, TWO ~nodes entries on two delay sends -- see \delay1 / \delay2
    ( name: \delay, inChans: 2 ),

    // ONE BODY, TWO WIDTHS
    ( name: \mainComp, body: \outputStage, inChans: { ~chansOf.(\main) } ),
    ( name: \monComp,  body: \outputStage, inChans: { ~chansOf.(\monitor) } ),

    // SENDS (synths/send.scd, synths/sendDup.scd), one pair per destination width
    ( name: \send1, body: \send, inChans: 1 ),
    ( name: \send2, body: \send, inChans: 2 ),
    ( name: \send4, body: \send, inChans: 4 ),
    ( name: \send8, body: \send, inChans: 8 ),
    ( name: \send16, body: \send, inChans: 16 ),
    ( name: \sendDup2, body: \sendDup, inChans: 2 ),
    ( name: \sendDup4, body: \sendDup, inChans: 4 ),
    ( name: \sendDup8, body: \sendDup, inChans: 8 ),
    ( name: \sendDup16, body: \sendDup, inChans: 16 ),

    // AMBISONIC DECODERS (synths/hoaDecode.scd), run by the ~nodes entry of the same name
    ( name: \mainDec, body: \hoaDecode, inChans: { ~hoaChans.(3) },
      speakers: \main, method: \modeMatch ),
    ( name: \monDec,  body: \hoaDecode, inChans: { ~hoaChans.(3) },
      speakers: \monitor, method: \projection )
];

// Pan renders, one ~synthDefs entry per geometry (pan bodies in synths/).
~synthDefs = ~synthDefs ++ [
    ( name: \renderHoa3,    body: \hoaEncode, inChans: 1, order: 3 ),
    ( name: \renderHoa1,    body: \hoaEncode, inChans: 1, order: 1 ),
    ( name: \renderVbapMon,   body: \panVbap, inChans: 1, speakers: \monitor ),
    ( name: \renderVbapMain,  body: \panVbap, inChans: 1, speakers: \main ),
    ( name: \renderRingMain, body: \panRing, inChans: 1, speakers: \main )
];

// persistent synths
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
        args: [ \pos, -90 ]
    ),
    reverbPanR: (
        group: \fx,
        def: \renderRingMain,
        to: \mainPre,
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
        args: { ~irArgs.(~irManager, \convBFormat, ~irACN) }
    ),

    // TWO DELAYS FROM ONE DEF
    delay1: (
        group: \fx,
        def: \delay,
        readsBus: [ \delaySend1 ],
        to: [ '0->delay1PanL', '1->delay1PanR' ]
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
        to: [ '0->delay2PanL', '1->delay2PanR' ]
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

    // THE OUTPUT STAGES, in \master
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

    mainDec: ( readsBus: [ \ambi ], to: \mainPre, group: \decode ),
    monDec:  ( readsBus: [ \ambi ], to: \monPre,  group: \decode )
);


// ==========================================================================
// BOOT
// ==========================================================================

// Boot-only settings.
~serverFramework.boot((
    udpPort: 9999,       // << must match the cvgl app's config.json
    sendToPort: 8888,    // the cvgl app's port

    // After the buffer pools exist, BEFORE synths compile and ~nodes start.
    beforeNodes: { |server, cfg|
        // the sample library, and its map to the app (re-sent on /getBuffers)
        ~samps = SampleManager(~samplePath, server);
        ~serverFramework.shareSamples(~samps, "/sampleMap");
        server.sync;
        ~samps.print;

        ~irManager = SampleManager(~irPath, server).preparePartConv(2048);   // = the convBFormat entry's fftSize:
        server.sync;
        ~irManager.print;
    },

    // Frees what beforeNodes allocated, before the next boot and on cmd-.
    onFree: { |server, cfg|
        ~samps.freeAll;
        ~irManager.freeAll;
    }
));

)
