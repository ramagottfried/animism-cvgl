

(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================


~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";

// First, so every ~helper used below is defined above its use: ~chansOf,
// ~hoaChans, ~irArgs ... (~help.() lists them). The framework reads the
// settings below when it is CALLED, so loading it first changes nothing else.
(~libPath +/+ "ServerFramework.scd").load;

~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

// Where the generated Lua files are written: this file's directory. Throws if
// the script is evaluated as a selection rather than run as a whole.
~projDir = ~serverFramework.scriptDir;

~samplePath = ["/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav",
"/Users/rgottfri/Documents/_r-lib/_samples/DOOM/GazzillionEar.mp3",
"/Users/rgottfri/Documents/_r-lib/_samples/ircam_samples/sounds/bsn_tele_44.aif" ];

~irPath = "/Users/rgottfri/Documents/Supercollider/lib/samps/IRs/greatHall-WXYZ_48k";

// IR files in ACN order -- 0=W 1=Y 2=Z 3=X, not the FuMa W,X,Y,Z they are named in
~irACN = [ \Wx06y12_48k, \Yx06y12_48k, \Zx06y12_48k, \Xx06y12_48k ];

// The converter patch. The server opens exactly the channels this uses
// (highest startCh + width); serverOptions: ( numOutputBusChannels: n ) for more.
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
// BOOT
// ==========================================================================

// Boot-only settings. Every key, its default and what it does:
// lib/FrameworkBootDefaults.scd -- an unknown key throws.
~serverFramework.boot((
    udpPort: 9999,       // << must match the cvgl app's config.json
    sendToPort: 8888,    // the cvgl app's port

    // serverOptions: ( memSize: 8192 * 64 ),   // only what differs from the defaults

    // After the buffer pools exist, BEFORE synths compile and ~nodes start.
    beforeNodes: { |server, cfg|
        // the sample library, and its map to the app (re-sent on /getBuffers)
        ~samps = SampleManager(~samplePath, server);
        ~serverFramework.shareSamples(~samps, "/sampleMap");
        server.sync;
        ~samps.print;

        // only used locally so not sent to lua. preparePartConv builds the
        // frequency-domain buffers PartConv actually reads; a convBFormat / conv
        // ~nodes entry hands them over as creation args (~irArgs).
        ~irManager = SampleManager(~irPath, server).preparePartConv(2048);   // = fftSize: of the (commented) convBFormat / conv entries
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
