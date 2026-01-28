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
