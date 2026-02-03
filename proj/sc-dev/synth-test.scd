s.boot;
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


{Disintegrator.ar(SinOsc.ar([400, 404], 0, 0.2), MouseX.kr(0, 1), MouseY.kr(0, 1))}.play

b = Buffer.read(s, ExampleFiles.child);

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

        var h_noise = HenonN.ar(
            hz, // freq
            a: 1.4, 
            b: \b.kr(0.3).lag(0.1)
        ) * 0.2;

//        var sine = SinOsc.ar(hz) * 0.2;
        //var filter = MoogFF.ar(h_noise, 10000, \res.kr(0.9));

        var freqHz = 5; 
        var coef = (-2 * pi * freqHz / SampleRate.ir).exp;
        var dc_block = LeakDC.ar(h_noise, coef);
        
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


