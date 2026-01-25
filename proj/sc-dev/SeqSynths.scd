

(

var udp_port = 58009; // << make sure this matches the config.json

var id_bus_defs = (
    reverb: (
        id: 2000, 
        inBus: 100, 
        outBus: 0, 
        chans: 2
    )
);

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


m.dumpOSC(0);

// Hardware Options
m.options.numAudioBusChannels = 1024; // Ensure enough buses
m.options.numOutputBusChannels = 2; // hardware output channels
m.options.numInputBusChannels = 2; // hardware input channels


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

    // Synth Defs

    SynthDef(\phasorSynth, {
        arg out=0,
            freqTimeBuf, freqValBuf, freqSlideBuf,
            fScale=1, fOffset=0,

            ampTimeBuf, ampValBuf, ampSlideBuf,
            aScale=1, aOffset=0,
            
            dur=1, loop=0, t_trig=1;
            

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
        
        Out.ar(out, sig!2);
    }).add;

    SynthDef(\reverb, {
        arg out=0, in=100, roomSize=0.5, damping=0.5, mix=0.5;
        var sig;
        sig = In.ar(in, 2);
        sig = FreeVerb.ar(sig, roomSize, damping, mix);
        Out.ar(out, sig);
    }).add;
    
    m.sync;

    // Bus Routing
    /*
    master out -> 0-1 stereo
    reverb in -> 2-3 stereo
    */
    // persistent processes

    // 2. Persistent Processes (Reverb)
    // We use a fixed Node ID (2000) so Lua can control it blindly without knowing the dynamic ID.
    ~reverb = Synth.basicNew(\reverb, m, id_bus_defs[\reverb][\id]);
    m.sendBundle(nil, ~reverb.newMsg(0, [
        \out, id_bus_defs[\reverb][\outBus],
        \in, id_bus_defs[\reverb][\inBus],
        \roomSize, 0.5,
        \damping, 0.5,
        \mix, 0.5
    ], \addToTail)); // Add to Tail of Root Node (Group 0)
    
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

x = Synth(\phasorSynth, [
    \freqTimeBuf, ~bTimeTri, \freqValBuf, ~bFreqTri, \freqSlideBuf, ~bSlideTime,
    \ampTimeBuf, ~bTimeTri, \ampValBuf, ~bAmpTri, \ampSlideBuf, ~bSlideTime,
    \dur, 0.25, \loop, 0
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