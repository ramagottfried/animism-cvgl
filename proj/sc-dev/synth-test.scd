
(

// (end - start) * freq / sr
s.waitForBoot({ 
    b = Buffer.read(s, ExampleFiles.child);
    s.sync;
    {
        var start = 0.2;
        var end = 0.3;
        BufRd.ar(1, b.bufnum, Phasor.ar(0, BufRateScale.kr(b.bufnum), start * BufFrames.kr(b.bufnum), end * BufFrames.kr(b.bufnum))) 
    }.play;

    //{ Phasor.kr(0, 1, start: 2, end: 2) }.plot(0.03).plotMode_(\dlines)

    {
        Select.ar(0, [
            0.5 + (Sweep.ar(0,1) * 0.5),           // 0: One Shot (Goes 0 -> inf)
            Phasor.ar(1, 1 * SampleDur.ir, 0, 1, 0) // 1: Loop (0 -> 1)
        ]);
    }.plot(0.03).plotMode_(\dlines)
    

});

)


s.boot;

{ SinOscFB.ar(440, MouseX.kr(0, 4))*0.1 }.play

play({ PMOsc.ar(Line.kr(600, 900, 5), 600, 3, 0, 0.1) }); // modulate carfreq

(
b = Buffer.alloc(s, 512, 1, { |buf| buf.sine1Msg(1.0/[1, 2, 3, 4, 5, 6, 7, 8, 9, 10]) });
{ COsc.ar(b.bufnum, 200, 0.17, 0.25) }.play;
)

(
~sig = { |lowFreq=120, lowGain=0, midFreq=1000, midGain=0, midRQ=1, hiFreq=8000, hiGain=0|
    var sig = In.ar(0, 8); // or your source
    sig = BLowShelf.ar(sig, lowFreq, 0.5, lowGain);
    sig = BPeakEQ.ar(sig, midFreq, midRQ, midGain);
    sig = BHiShelf.ar(sig, hiFreq, 0.5, hiGain);
    sig;
};

~synth = ~sig.play;
~synth.gui; // auto-generates sliders for every arg, live-updating
)

(
"/Users/rgottfri/Documents/SuperCollider/tools/synth-inspector/sc/SynthInspector.scd".load;
~setupInspector.();

SynthDef(\inspectorSmokeTest, { |out = 0, freq = 440, amp = 0|
    Out.ar(out, SinOsc.ar(freq) * amp)
}, metadata: (specs: (freq: [100, 2000, \exp], amp: [0, 1, \lin]))).add;
)

~t = Synth(\inspectorSmokeTest, [\freq, 440, \amp, 0]);
~openInspector.(~t);

OSCdef.all.keys.postln;
~inspectorRelay.postln;
~inspectorRelay.sendMsg('/inspector/value', 1001, "probe", 123.0);
(
{
    var sig;
    
    //sig = SinOsc.ar([440, 442], 0, 0.2);
    sig = WhiteNoise.ar(0.2);
    
    // MouseX controls sample rate (from 44.1k down to 400Hz)
    // MouseY controls bit depth (from 24 bits down to 2 bits)
    Decimator.ar(sig, MouseX.kr(0, 10000), MouseY.kr(1, 24));
}.play;
)


s.boot;
{Disintegrator.ar(SinOsc.ar([400, 404], 0, 0.2), MouseX.kr(0, 1), MouseY.kr(0, 1))}.play

b = Buffer.read(s, ExampleFiles.child);
// mouse control of trigger rate and startpos
SynthDef(\help_PlayBuf, { |out = 0, bufnum = 0|
    var trig;
    trig = Impulse.kr(MouseY.kr(0.5, 200, 1));
    Out.ar(out,
        PlayBuf.ar(1, bufnum, BufRateScale.kr(bufnum) * MouseX.kr(0, 1), 0, BufFrames.kr(bufnum), 1)
    )
}).play(s, [\out, 0, \bufnum, b]);


(
b = Buffer.read(s, ExampleFiles.child);

x = SynthDef(\bufPlayer, {
        var trig = Impulse.ar(\trigDur.ar(0)); // trigger dur will reset the player to startPos
        var sig = PlayBuf.ar(1, \bufNum.kr(0), 
            rate: \rate.kr(1) * BufRateScale.kr(\bufNum.kr(0)), 
            loop: \loop.kr(1), 
            trigger: trig,
            startPos: \startPos.kr(0),
            doneAction: 2);

        Out.ar(0, sig); // amp is set by auxAmpBuf mapping in the wrapper

    }).play(s, [\bufNum, b]);


)
x.free;

x.set(\trigDur, 1);
x.set(\trigDur, 0);
x.set(\rate, 0.5);
x.set(\rate, 1);

s.boot;
s.makeWindow;
s.plotTree;
s.meter;
s.queryAllNodes(true);

(
x = SynthDef(\preciseDelayLooper, { |out=0, bufnum, amp=0.5, loopActive=0, loopLenSecs=1|
    // Allocate an 8-second local buffer for the delay line. 
    // (Increase 8 if you want to be able to loop longer sections).
    var maxLoopSecs = 8; 
    var localBuf = LocalBuf(SampleRate.ir * maxLoopSecs, 2);
    
    var sr = SampleRate.ir;
    var frames = BufFrames.ir(localBuf);
    
    // We convert loopActive to Audio Rate so our triggers and pausing are sample-accurate
    var loopActiveAR = K2A.ar(loopActive);
    var loopTrig = HPZ1.ar(loopActiveAR) > 0;
    
    // --- 1. THE MAIN PLAYER ---
    // Multiply rate by (1 - loopActive). 
    // When loopActive is 1, rate is 0 and the track freezes perfectly!
    var mainRate = BufRateScale.kr(bufnum) * (1 - loopActiveAR);
    var mainSig = PlayBuf.ar(2, bufnum, rate: mainRate, loop: 1);

    // --- 2. THE RECORD HEAD ---
    // The Phasor moves forward when playing, and freezes when looping.
    var writePhase = Phasor.ar(0, 1 - loopActiveAR, 0, frames);
    
    // Write the playing audio into the circular buffer
    var tmp = BufWr.ar(mainSig, localBuf, writePhase);

    // --- 3. LOOP MATH ---
    // Grab the exact write head position the microsecond the loop is triggered
    var latchEnd = Latch.ar(writePhase, loopTrig);
    var loopFrames = loopLenSecs * sr;
    var startPhase = latchEnd - loopFrames;

    // --- 4. THE READ HEAD ---
    // This Phasor counts from 0 to loopFrames over and over.
    var readCounter = Phasor.ar(loopTrig, 1, 0, loopFrames, 0);
    
    // Offset by startPhase, and wrap around the circular buffer using modulo
    var readPhase = (startPhase + readCounter) % frames;
    
    // Read the looped audio!
    var loopSig = BufRd.ar(2, localBuf, readPhase, interpolation: 4);

    // --- 5. CROSSFADE ---
    // A 10ms crossfade between the main track and the delay line prevents popping
    var fade = Lag.ar(loopActiveAR, 0.000001);
    var finalSig = (mainSig * (1 - fade)) + (loopSig * fade);

    Out.ar(out, finalSig * amp);
}).play(s, [\out, 0, \bufnum, b]);


)

x.set(\loopActive, 1);
x.set(\loopActive, 0);
x.set(\loopLenSecs, 0.1);
x.free;


(
y = SynthDef(\granularPlayer, { |out=0, bufnum, amp=0.5, 
    timeRate=1,       // 1 = normal speed, 0 = freeze, -1 = reverse
    pitchRate=1,      // 1 = normal pitch, 2 = octave up (independent of time!)
    grainSize=0.08,   // Size of each grain in seconds (80ms is a good default)
    overlap=4,        // How many grains play simultaneously (density)
    loopActive=0,     // 0 = play whole file, 1 = loop region
    loopStartSecs=0, 
    loopEndSecs=10|

    var sr = SampleRate.ir;
    var dur = BufDur.kr(bufnum);

    // --- 1. DYNAMIC LOOP BOUNDARIES ---
    // Select normal file boundaries OR loop boundaries based on loopActive
    var startPos = Select.kr(loopActive, [0, loopStartSecs]);
    var endPos   = Select.kr(loopActive, [dur, loopEndSecs]);

    // Create a trigger exactly when Lua turns the loop on.
    // This forces the playhead to immediately jump to the loop start.
    var loopTrig = HPZ1.kr(loopActive) > 0;

    // --- 2. THE PLAYHEAD (Time) ---
    // Phasor counts in SECONDS. 
    // We divide timeRate by SampleRate so it adds the correct fraction of a second per frame.
    var playheadSecs = Phasor.ar(
        trig: loopTrig, 
        rate: timeRate / sr, 
        start: startPos, 
        end: endPos, 
        resetPos: startPos
    );

    // --- 3. THE GRANULAR ENGINE ---
    // Density (Hz) = overlap divided by grain size.
    // If grain is 0.1s and overlap is 4, we need 40 grains per second.
    var densityFreq = overlap / grainSize;
    var grainTrig = Impulse.ar(densityFreq);

    // TGrains arguments: 
    // numChannels, trigger, bufnum, rate (pitch), centerPos, dur, pan, amp, interpolation
    var sig = TGrains.ar(
        numChannels: 2,
        trigger: grainTrig,
        bufnum: bufnum,
        rate: pitchRate,      // Controls the PITCH of the audio inside the grain
        centerPos: playheadSecs, // Controlled by our independent time Phasor
        dur: grainSize,
        pan: 0,
        amp: 1,
        interp: 4
    );

    Out.ar(out, sig * amp);
}).play(s, [\out, 0, \bufnum, b]);


)

y.set(\timeRate, 0, \grainSize, 0.3, \overlap, 1);
y.set(\timeRate, 1, \grainSize, 0.08, \overlap, 4);
y.set(\loopLenSecs, 0.1);
y.free;

(
// trig with MouseY
SynthDef("help-binScramble", { |out = 0, soundBufnum = 2|
    var in, chain;
    in = PlayBuf.ar(1, soundBufnum, BufRateScale.kr(soundBufnum), loop: 1);
    chain = FFT(LocalBuf(2048), in);
    chain = PV_BinScramble(chain, MouseX.kr, 0.1, MouseY.kr > 0.5);
    Out.ar(out, 0.1 * IFFT(chain).dup);
}).play(s, [\soundBufnum, b]);
)

(
{
    //var noise = Gendy1.ar(adist: 1, ddist: 1, ampusc: 0.1, durusc: 0.1, minfreq: 40, maxfreq: 600);
    //var noise = Dust.ar(MouseX.kr(1000, 20000, 1));
    // A chaotic noise source
    var noise = HenonC.ar(MouseX.kr(10, 20000)); 
    var down = Latch.ar(noise, Impulse.ar(MouseY.kr(100, 10000)));
    //var down = Decimator.ar(noise, MouseY.kr(0, 10000), 24);
    //LPF.ar(down, 5000) * 0.2;
    down;
}.play;
)

(
~dataBus = Bus.control(s, 1);
s.sampleRate;
s.waitForBoot({
    SynthDef(\henonNoise, { |out = 0|
        var aLFO = LFNoise1.kr(0.2).range(\aMin.kr(1.1), \aMax.kr(1.15)); 
        var hzLFO = LFNoise1.kr(0.2).range(\hzMin.kr(10000), \hzMax.kr(11000)); 
        

        var hz = MouseX.kr(1, 48000); //Clip.ar(K2A.ar(mouseX), 1, 48000);
        var test = Out.kr(~dataBus, hz);

        var h_noise = HenonC.ar(
            hz, // freq
            a: 1.4, 
            b: \b.kr(0.3).lag(0.1)
        ) * 0.2;

//        var sine = SinOsc.ar(hz) * 0.2;
        var filter = MoogFF.ar(h_noise, MouseY.kr(1, 10000), \res.kr(0.9));

        var freqHz = 5; 
        var coef = (-2 * pi * freqHz / SampleRate.ir).exp;
        var dc_block = LeakDC.ar(filter, coef);
        
        Out.ar(out, dc_block!2);
        
        hz.poll(label: "HZ");
        In.kr(~dataBus, 1).poll(label: "TRULY_UNBOUND");
    }).add;
    s.sync;

    x = Synth(\henonNoise);
    s.freqscope;
});

)

x.set( \sel, 1);
x.set( \sel, 0);
x.set( \sel, 2);
x.set( \sel, 3);

x.set( \aMin, 1.3, \aMax, 1.5);
x.set( \res, 1.0);

// ---------------------------------------------------------------------------
// noiseSynth -- mouse test against the PhraseLib phrase-system version
// (synths/noiseSynth.scd), via MouseTestLib rather than embedding
// MouseX/MouseY in the def. See MouseTestLib.scd for why.
// ---------------------------------------------------------------------------
(~libPath +/+ "MouseTestLib.scd").load;
~rebuildSynths.([\noiseSynth]);  // picks up edits without a reboot; it is in ~synthDefs
g = Group.basicNew(m, ~voiceGroupID); // the app's voice group, see quick_cmds.scd

// loop:1 so the phrase driver's gate never drops (no doneAction fires);
// ampOffset:0.3 because its default scale is 1 against the null buffer,
// i.e. silent until you pass an offset -- see MouseTestLib.scd header.
// x -> henonFreqOffset (Henon chaos osc freq), y -> downSampOffset (Latch/
// downsample rate), matching the original SeqSynths.scd scratch ranges.
(
~mt = ~mouseTestLib.test(m, \noiseSynth,
    \henonFreqOffset, [10, 20000, 1],
    \downSampOffset,  [100, 10000, 1],
    extraArgs: [\loop, 1, \ampOffset, 0.3],
    target: g
);
)

~mouseTestLib.stop(~mt);


