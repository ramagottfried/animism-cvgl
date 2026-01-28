

(

/** Server setup **/

var udp_port = 58009; // << make sure this matches the config.json

// 1. Clean up Language-side Hooks
ServerTree.removeAll;

// 2. Handle Server Object Registry (Fixing the Warning)
// If it exists, we reuse it. If not, we create it.
if(Server.named.includesKey(\myServer)) {
    m = Server.named[\myServer];
    "Found existing server instance.".postln;
} {
    m = Server(\myServer, NetAddr("127.0.0.1", udp_port));
    "Created new server instance.".postln;
};
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);

// Audio Bus Setup
m.options.numAudioBusChannels = 1024; // Ensure enough buses

// Hardware IO
var nOuts = m.options.numOutputBusChannels; // hardware output channels
var nIns = m.options.numInputBusChannels; // hardware input channels





/** Bus and Node ID definitions **/ 

// set persistent node and bus ids for synths
// be sure to mirror this in sc_id_bus_defs.lua
// also be sure that the bus numbers take into account the number of channels of the synths
// and that the min bus number is greater that the hardware IO channel count
var id_bus_defs = (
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

var sendIDs = [
    0, // Main Out
    id_bus_defs.reverb.inBus, // 100
    id_bus_defs.delay.inBus,  // 102
    104, // Spare 1 (102 + 2 chans = 104)
    106  // Spare 2
];






m.waitForBoot({
    // Strict Cleanup
    m.freeAll; // removes any previous instances
    m.sync;

    // Load the library file relative to this document
    // scoped for sc var at tope of fn rule
    {
        var libPath = thisProcess.nowExecutingPath.dirname +/+ "SeqLib.scd";
        if(File.exists(libPath), {
            libPath.load; // Executes the file, populating ~seqLib
        }, {
            "Library file not found!".error;
        });
    }.value;
    m.sync;

    // 4. Global Aux Bus Map
    // Defines the destination of the Sends.
    // Must be allocated BEFORE SynthDefs if we want to bake the ID as a default.
    ~bAuxBusMap = Buffer.sendCollection(m, sendIDs);
    m.sync;

    // Synth Defs

    SynthDef(\phasorSynth, {
        arg out=0,
            freqTimeBuf, freqValBuf, freqSlideBuf,
            fScale=1, fOffset=0,

            ampTimeBuf, ampValBuf, ampSlideBuf,
            aScale=1, aOffset=0,
            
            dur=1, loop=0, t_trig=1,
            
            // Output Routing (Separated)
            // Default to Global Map
            auxBusBuf = ~bAuxBusMap.bufnum, 
            auxAmpBuf; // Buffer holding Send Levels
            
            

        var driver, freqSig, ampSig, sig;
        
        // A. Driver (Phasor/Sweep)
        driver = ~seqLib.makePhasorDriver(dur, loop, t_trig);
        
        // B. Params (Breakpoint Envelopes)
        freqSig = ~seqLib.makeXYParam(driver, freqTimeBuf, freqValBuf, freqSlideBuf, 
            scale: fScale, offset: fOffset);
        ampSig = ~seqLib.makeXYParam(driver, ampTimeBuf, ampValBuf, ampSlideBuf, 
            scale: aScale, offset: aOffset);
        
        // C. Synthesis
        sig = SinOsc.ar(freqSig);
        
        // Apply Amplitude Envelope
        sig = sig * ampSig;
        
        // Master Gate (Auto-free over done)
        sig = sig * EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate, doneAction: 2);
        
        // D. Output Routing
        // 1. Direct Main Output (Efficient)
        Out.ar(out, sig!2);
        
        // 2. Mapped Aux Sends
        // Fixed Loop Size based on Global Map
        ~seqLib.makeOutputMapped(sig!2, auxAmpBuf, auxBusBuf, sendIDs.size);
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

    ~reverb = Synth.basicNew(\reverb, m, id_bus_defs[\reverb][\id]);
    m.sendBundle(nil, ~reverb.newMsg(0, [
        \out, id_bus_defs[\reverb][\outBus],
        \in, id_bus_defs[\reverb][\inBus],
        \roomSize, 0.5,
        \damping, 0.5,
        \mix, 0.5
    ], \addToTail));
    

    m.sync;




    // Buffer Setup for Envelopes

    // 1. Prepare Null Buffer (Buffer 0) for default envelope
    // on reload it will free and reallocate
    m.sendMsg(\b_alloc, 0, 128, 1);
    // Ensure sclang client allocator knows Buffer 0 is taken.
    {
        var check = m.bufferAllocator.alloc(1);
        if(check != 0) {
            m.bufferAllocator.free(check);
            "Buffer 0 was already reserved in client allocator.".postln;
        } {
            "Buffer 0 successfully reserved in client allocator.".postln;
        };
    }.value;
    //m.bufferAllocator.debug; // Prints the internal array state
    m.sync;

    // Prepare Buffer Pool (IDs 512-1023) 
    // We allocate them on the server so Lua can fill them on-demand.
    // note: sclang does not know about these buffers,
    // but unless we use > 512 dynamic buffers, it should be safe.
    (512..1023).do { |id|
        m.sendMsg(\b_alloc, id, 128, 1);
    };
    m.sync; 

    m.plotTree;
    "Ready.".postln;
});
)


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