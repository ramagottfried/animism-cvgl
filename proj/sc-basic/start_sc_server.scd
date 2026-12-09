

(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================


~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";

(~libPath +/+ "ServerFramework.scd").load;

~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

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
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),
    ( name: \mainPre,          chans: { ~chansOf.(\main) } )
];

// EXECUTION ORDER
~groups      = [ \hwIn, \source -> 1500, \fx, \master, \hwOut ]; //1500 is default group ID

~synthDefs = [

    // SENDS (synths/send.scd, synths/sendDup.scd), one pair per destination width
    ( name: \send2, body: \send, inChans: 2 ),
    ( name: \sendDup2, body: \sendDup, inChans: 2 ),

    ( name: \mainComp, body: \outputStage, inChans: { ~chansOf.(\main) } )

    // B-FORMAT REVERB
    // , ( name: \convBFormat, inChans: { ~hoaChans.(1) }, fftSize: 2048 )

    // 2-CHANNEL CONVOLUTION template
    // , ( name: \conv, body: \convolve, inChans: 2, fftSize: 2048 )
];

// persistent synths
~nodes = (

    // THE OUTPUT STAGE, in \master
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

// Boot-only settings.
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
