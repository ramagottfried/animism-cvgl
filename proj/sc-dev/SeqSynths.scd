

(

/** Server setup **/

var udp_port = 9999; // << make sure this matches the config.json

// 1. Clean up Language-side Hooks
ServerTree.removeAll;

s.options.maxLogins = 2; // Allow multiple CVGL restarts (ephemeral ports consume logins)

// create server (removing old one if it exists)
if(Server.named.includesKey(\myServer)) {
    m = Server.named[\myServer];
    "Found existing server instance.".postln;
} {
    m = Server(\myServer, 
        NetAddr("127.0.0.1", udp_port),
        s.options,
        1);
    "Created new server instance.".postln;
};
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);
//m.plotTree;

// Audio Bus Setup
m.options.numAudioBusChannels = 1024; // Ensure enough buses

/*
// Hardware IO
~nOuts = m.options.numOutputBusChannels; // hardware output channels
~nIns = m.options.numInputBusChannels; // hardware input channels
*/

// stop server completely with cmd-.
CmdPeriod.removeAll;
CmdPeriod.add({
    "Cmd-. pressed. Quitting server instance.".postln;
    if(Server.named.includesKey(\myServer)) {
        Server.named[\myServer].quit;
    }
});




/** Bus and Node ID definitions **/ 

// set persistent node and bus ids for synths
// be sure to mirror this in sc_id_bus_defs.lua
// also be sure that the bus numbers take into account the number of channels of the synths
// and that the min bus number is greater that the hardware IO channel count
~id_bus_defs = (
    reverb: (
        id: 2000, 
        inBus: 100,
        inChans: 2,
        outBus: 0, 
        outChans: 2
    ),
    delay: (
        id: 2001, 
        inBus: 102,
        inChans: 2,
        outBus: 0, 
        outChans: 2
    )
);


// Define Send Bus IDs (Order Matters for Lua Map)
// 1. Main Output (0)
// 2. FX Returns (from id_bus_defs)
// 3. Spares (Manual)

~sendIDs = [
    0, // Main Out
    ~id_bus_defs.reverb.inBus, // 100
    ~id_bus_defs.delay.inBus,  // 102
    104, // Spare 1 (102 + 2 chans = 104)
    106  // Spare 2
];




m.waitForBoot({
    NetAddr("127.0.0.1", 8888).sendBundle(0, ["/sc/reset", m.addr.port]);
    m.sync;

    m.freeAll; 
    m.sync;

    // Load the SeqLib library file
    {
        // scoped for sc var at tope of fn rule
        var libPath = thisProcess.nowExecutingPath.dirname +/+ "SeqLib.scd";
        if(File.exists(libPath), {
            libPath.load; // Executes the file, populating ~seqLib
        }, {
            "Library file not found!".error;
        });
    }.value;
    m.sync;

    // -------------------------------------------------------------
    // PRE-ALLOCATE BUFFER 0 ("Null Buffer")
    // SynthDefs default to bufnum 0 for unused args, so we need safe data here.
    // We explicitly reserve 0 to prevent ~bAuxBusMap from grabbing it.
    // -------------------------------------------------------------
    ~nullBuffer = Buffer.alloc(m, 128, 1, bufnum: 0); 
    ~nullBuffer.zero; // Make sure it's silence
    m.sync;
    "Buffer 0 allocated as Null Buffer.".postln;

    // 4. Global Aux Bus ID Map
    // Defines the destination of the Sends.
    ~bAuxBusMap = Buffer.sendCollection(m, ~sendIDs);
    m.sync;

    // Buffer Setup for Envelopes
    
    // Prepare Buffer Pool (IDs 512-1023) 
    // We allocate them on the server so Lua can fill them on-demand.
    // note: sclang does not know about these buffers,
    // but unless we use > 512 dynamic buffers, it should be safe.
    (512..1023).do { |id|
        m.sendMsg(\b_alloc, id, 128, 1);
    };
    m.sync; 

    // reusable output mapping, out, and busses as per sendIDs
    ~synthOutputWrapper = { |sig|
        ~seqLib.makeOutputMapped(
            sig, 
            \auxAmpBuf.kr(0), 
            ~bAuxBusMap.bufnum, 
            ~sendIDs.size
        );
    };

    // Synth Defs

    SynthDef(\sineSlider, {

        var driverGate, freqSig, ampSig, sig;
        # driverGate, freqSig, ampSig = ~seqLib.makePhasorDriverAndParams(
            \dur.kr(1), \loop.kr(0), \t_trig.tr(1),
            [\freqTimeBuf.kr(0), \freqValBuf.kr(0), \freqSlideBuf.kr(0), \fScale.kr(1).lag(0.1), \fOffset.kr(0).lag(0.1)],
            [\ampTimeBuf.kr(0), \ampValBuf.kr(0), \ampSlideBuf.kr(0), \aScale.kr(1).lag(0.01), \aOffset.kr(0).lag(0.01)]
        );
        
        sig = SinOsc.ar([freqSig, freqSig+1]) * ampSig * driverGate;
        
        ~synthOutputWrapper.value(sig);
        
    }).add;



    SynthDef(\reverb, {
        arg out=0, in=100, roomSize=0.5, damping=0.5, mix=0.5;
        var sig;
        sig = In.ar(in, 2);
        sig = FreeVerb.ar(sig, roomSize, damping, mix);
        Out.ar(out, sig);
    }).add;

    m.sync;


    // persistent processes
    // We use a fixed Node IDs so Lua can control it blindly without knowing the dynamic ID.
    // set in id_bus_defs

    ~reverb = Synth.basicNew(\reverb, m, ~id_bus_defs[\reverb][\id]);
    m.sync;

    m.sendBundle(0.2, ~reverb.newMsg(1, [
        \out, ~id_bus_defs[\reverb][\outBus],
        \in, ~id_bus_defs[\reverb][\inBus],
        \roomSize, 0.5,
        \damping, 0.5,
        \mix, 1.0
    ], \addToTail));    
    m.sync;

   
    "Ready.".postln;
});
)


(
    SynthDef(\noiseSynth, { arg out=0;
        var noise = HenonC.ar(MouseX.kr(10, 20000)); 
        var down = Latch.ar(noise, Impulse.ar(MouseY.kr(100, 10000)));
        //var down = Decimator.ar(noise, MouseY.kr(0, 10000), 24);
        var filter = MoogFF.ar(down, MouseX.kr(10, 20000)) * 0.2;
        Out.ar(out, filter!2);
    }).add;
 
    ~x = Synth("noiseSynth");
)
~x.free;












~bSlideTime = Buffer.sendCollection(m, [0.5, 0.5]); 
~bTimeTri = Buffer.sendCollection(m, [0.0, 1.0]);
~bFreqTri = Buffer.sendCollection(m, [200, 800]);
~bAmpTri  = Buffer.sendCollection(m, [0.25, 0.5]);

// Routing Presets (Just Amps) matches sendIDs.size (5)
~sw_dry  = Buffer.sendCollection(m, 0!sendIDs.size);     // No Sends
~sw_verb = Buffer.sendCollection(m, [1.0, 0.5, 0, 0, 0]); // Main + Reverb


x = Synth(\phasorSynth, [
    \freqTimeBuf, ~bTimeTri, \freqValBuf, ~bFreqTri, \freqSlideBuf, ~bSlideTime,
    \ampTimeBuf, ~bTimeTri, \ampValBuf, ~bAmpTri, \ampSlideBuf, ~bSlideTime,
    \dur, 0.25, \loop, 0,
    \out, 0,
    \auxBusBuf, ~bAuxBusMap, // Global Bus Map
    \auxAmpBuf, ~sw_dry      // Per-voice Send Levels
]);






// 2. Looping (Siren - 0.5 seconds)
x = Synth(\phasorSynth, [
    \freqTimeBuf, ~bTimeTri, \freqValBuf, ~bFreqTri, \freqSlideBuf, ~bSlideTime,
    \ampTimeBuf, ~bTimeTri, \ampValBuf, ~bAmpTri, \ampSlideBuf, ~bSlideTime,
    \dur, 0.5, \loop, 1
]);


x.set(\fScale, 0.01, \fOffset, 330, \aScale, 0, \aOffset, 0.125 );

x = Synth(\phasorSynth, [
    \dur, 1,
    \fScale, 0.0, \fOffset, 440, \aScale, 0, \aOffset, 0.125
]);