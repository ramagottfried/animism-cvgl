/*
============================================================================
Main: Using the Separated Library
============================================================================
*/

(
// 1. BOOT & LOAD LIBRARY
s.waitForBoot({

    // Load the library file relative to this document
    // NOTE: In the IDE, resolveRelative works. If running line-by-line, ensure path is correct.
    // We use executeFile for flat files or string loading.
    var libPath = thisProcess.nowExecutingPath.dirname +/+ "SeqLib.scd";
    
    if(File.exists(libPath), {
        libPath.load; // Executes the file, populating ~seqLib
    }, {
        "Library file not found!".error;
    });
    
    // 1.5. Prepare Buffer Pool (IDs 512-1023) 
    // We allocate them on the server so Lua can fill them on-demand.
    // 512 buffers * 128 frames is small memory footprint.
    (512..1023).do { |id|
        s.sendMsg(\b_alloc, id, 128, 1);
    };
    s.sync; 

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
        
        // DEBUG: Check buffer lookup manually
        IndexInBetween.ar(freqTimeBuf, driver.phase);//.poll(10, label: "FreqIdx");
        
        // DEBUG: Check what is actually IN the buffer at index 0 and 1
        BufRd.ar(1, freqTimeBuf, DC.ar(0), loop:0, interpolation:1);//.poll(10, label: "Buf@0");
        BufRd.ar(1, freqTimeBuf, DC.ar(1), loop:0, interpolation:1);//.poll(10, label: "Buf@1");
        
        // B. Params (Breakpoint Envelopes)
        freqSig = ~seqLib.makeXYParam(driver, freqTimeBuf, freqValBuf, freqSlideBuf, 
            scale: fScale, offset: fOffset);
        ampSig = ~seqLib.makeXYParam(driver, ampTimeBuf, ampValBuf, ampSlideBuf, 
            scale: aScale, offset: aOffset);
        
        // C. Synthesis
        sig = SinOsc.ar(freqSig);
        
        // Apply Amplitude Envelope
        sig = sig * ampSig;
        
        // DEBUG POLL

        // Master Gate (Auto-free over done)
        sig = sig * EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate, doneAction: 2);
        
        Out.ar(out, sig!2);
    }).add;
    
    s.sync;
    
    "Ready.".postln;
});
)

s.dumpOSC(1);

// --- B. PHASOR STYLE (New) ---
~bSlideTime = Buffer.sendCollection(s, [0.5, 0.5]); 
~bTimeTri = Buffer.sendCollection(s, [0.0, 1.0]);
~bFreqTri = Buffer.sendCollection(s, [200, 800]);
~bAmpTri  = Buffer.sendCollection(s, [0.25, 0.5]);
// 1. One Shot (Triangle Blip - 1 second)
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