

(

// setting here so that the config file is consistent otherwise it gets generated randomly
m = Server(\myServer, NetAddr("127.0.0.1", 58009)); 
m.dumpOSC(0);
m.plotTree;
m.meter;
m.options.numAudioBusChannels;
m.options.numOutputBusChannels; // hardware output channels
m.options.numInputBusChannels; // hardware input channels

m.waitForBoot({

    // Load the library file relative to this document
    // NOTE: In the IDE, resolveRelative works. If running line-by-line, ensure path is correct.
    // We use executeFile for flat files or string loading.
    var libPath = thisProcess.nowExecutingPath.dirname +/+ "SeqLib.scd";
    
    if(File.exists(libPath), {
        libPath.load; // Executes the file, populating ~seqLib
    }, {
        "Library file not found!".error;
    });
    

    // 1.4. Prepare Null Buffer (Buffer 0)
    // We allocate and zero this buffer to serve as a safe default.
    // on reload it will free and reallocate
    m.sendMsg(\b_alloc, 0, 128, 1);
    
    //m.bufferAllocator.debug; // Prints the internal array state

    // CRITICAL: Ensure sclang client allocator knows Buffer 0 is taken.
    // We ask for 1 buffer. 
    // - If we get 0, we keep it (marking it used). 
    // - If we get >0, it means 0 was ALREADY used by client, so we free the new one.
    //   (This handles re-running the script safely).
    
    // Scoping check to a block so 'check' var doesn't leak
    {
        var check = m.bufferAllocator.alloc(1);
        if(check != 0) {
            m.bufferAllocator.free(check);
            "Buffer 0 was already reserved in client allocator.".postln;
        } {
            "Buffer 0 successfully reserved in client allocator.".postln;
        };
    }.value;
    m.sync;

    // 1.5. Prepare Buffer Pool (IDs 512-1023) 
    // We allocate them on the server so Lua can fill them on-demand.
    // NOTE: We do not reserve these in the client allocator because it fills from 0.
    // Unless we use > 512 dynamic buffers, we are safe.
    (512..1023).do { |id|
        m.sendMsg(\b_alloc, id, 128, 1);
    };
    m.sync; 


    // 2. PHASOR SYNTH (New Feature)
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
    
    m.sync;
    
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