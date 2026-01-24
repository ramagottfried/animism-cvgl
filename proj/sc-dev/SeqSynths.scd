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
    
    // 2. DEFINE SYNTHS (Using ~seqLib)
    SynthDef(\libTestSynth, {
        arg out=0, 
            durBuf, valBuf, interpBuf,
            len=4, loop=0,          // Driver Loop (Rhythm)
            paramLoop=1,            // Param Loop (Values)
            scale=1, offset=0;
            
        var driver, sig;
        
        // Call Library
        driver = ~seqLib.makeDriver(durBuf, len, loop);
        
        sig = ~seqLib.makeParam(driver, valBuf, interpBuf, scale, offset, paramLoop);
        
        // Audio
        sig = SinOsc.ar(sig) * 0.1;
        sig = sig * EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate, doneAction: 2);
        
        Out.ar(out, sig!2);
    }).add;
    
    // 3. PHASOR SYNTH (New Feature)
    SynthDef(\phasorSynth, {
        arg out=0,
            freqTimeBuf, freqValBuf, freqSlideBuf,
            ampTimeBuf, ampValBuf, ampSlideBuf,
            dur=1, loop=0, t_trig=1,
            fScale=1, fOffset=0,
            aScale=1, aOffset=0;
            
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
    
    s.sync;
    
    // 4. TEST DATA
    // Existing Demands
    ~bVal = Buffer.sendCollection(s, [200, 400, 600, 800]);
    ~bDur = Buffer.sendCollection(s, [0.1, 0.1, 0.1, 0.2]); 
    ~bInterp = Buffer.sendCollection(s, [0, 0, 0, 0]);
    
    // New Breakpoints (Time must imply correlation to Value)
    // Triangle Shape: 0.0 -> 0.5 -> 1.0
    ~bTimeTri = Buffer.sendCollection(s, [0.0, 0.5, 0.65]);
    // Freq: 200 -> 800 -> 200
    ~bFreqTri = Buffer.sendCollection(s, [200, 800, 300]);
    // Amp: 0 -> 1 -> 0
    ~bAmpTri  = Buffer.sendCollection(s, [0, 1, 0.5]);
    
    // Curves: [1, 1, 1] for Linear, [0, 0, 0] for Step, or Mixed
    ~bSlideTime = Buffer.sendCollection(s, [0.5, 1.0, 0.2]); 
    
    s.sync;
    
    "Ready.".postln;
});
)


// 5. PLAY EXAMPLES

// --- A. SEQUENCER STYLE (Old) ---
// Loop Everything
x = Synth(\libTestSynth, [\durBuf, ~bDur, \valBuf, ~bVal, \interpBuf, ~bInterp, \len, 4, \loop, 1, \paramLoop, 1]);

// One Shot
x = Synth(\libTestSynth, [\durBuf, ~bDur, \valBuf, ~bVal, \interpBuf, ~bInterp, \len, 4, \loop, 0]);

// --- B. PHASOR STYLE (New) ---
~bSlideTime = Buffer.sendCollection(s, [0.5]); 
~bTimeTri = Buffer.sendCollection(s, [0.0]);
~bFreqTri = Buffer.sendCollection(s, [200]);
~bAmpTri  = Buffer.sendCollection(s, [0.25]);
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