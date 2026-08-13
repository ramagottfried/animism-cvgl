/*
Does ~soloDecoder actually move the render to the hardware outs, and mute the
other decoder rather than summing with it?

Measured on the BUSES, so it catches the failure the helper exists to prevent:
repointing without muting, which puts two decodes into outs 0..1 at once.

A probe, not a test: run.sh skips probe_*.scd.
*/
(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
s.options.numOutputBusChannels = 8;
s.waitForBoot({
    fork {
        var lib = "/Users/rgottfri/Documents/SuperCollider/lib";
        var rms, voice;
        (lib +/+ "PanLib.scd").load;
        (lib +/+ "ServerFramework.scd").load;
        0.2.wait;

        ~speakers = ( main:    ( channels: 8, azim: [0,45,90,135,180,225,270,315] ),
                      monitor: ( channels: 2, azim: [30, -30] ) );
        ~sends = [ ( name: \main,    bus: 0, accepts: \main,    chans: 8 ),
                   // anchored above the hardware range, as the boot script does
                   ( name: \ambi,   bus: 100, accepts: \hoa,     hoaOrder: 3 ),
                   ( name: \monitor,         accepts: \monitor, chans: 2 ) ];
        ~decoders = ( mainDec:    ( ambi: \ambi, speakers: \main,    kind: \modeMatch,  id: 2010 ),
                      monitorDec: ( ambi: \ambi, speakers: \monitor, kind: \projection, id: 2011 ) );
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(s, ~sends, ~speakers);
        ~panLib.hoa.buildDecoders(s, ~decoders, ~speakers, ~sends);
        s.sync;

        // Read one output bus's RMS. A meter must run AFTER the decoders: this
        // server's default group precedes group 1, so \addToTail on nil would
        // read a cleared bus -- silence that looks exactly like a mute working.
        rms = { |bus|
            var b = Bus.control(s, 1), val = nil, m;
            m = SynthDef(("__m" ++ bus ++ 1000.rand).asSymbol, {
                Out.kr(b, RunningSum.rms(In.ar(bus, 1), 1024))
            }).add;
            s.sync;
            m = Synth(m.name, [], 1, \addToTail);
            0.4.wait;
            b.get({ |v| val = v });
            while { val.isNil } { 0.05.wait };
            m.free; b.free;
            val
        };

        // A steady encoded source on the B-format bus, straight ahead.
        voice = { Out.ar(~sendNamed.(\ambi)[\bus],
            ~panLib.hoa.encode(SinOsc.ar(220, 0, 0.5), 0, ~ambiFormat.(\ambi))) }.play;
        s.sync;

        ~decoderNodes = ();
        ~decoders.keysValuesDo { |k, cfg|
            ~decoderNodes[k] = ~serverFramework.startPersistentSynth(s, cfg[\defName], cfg[\id],
                [\in, ~sendNamed.(cfg[\ambi])[\bus], \out, ~sendFor.(cfg[\speakers])[\bus]]);
        };
        0.5.wait;

        ~ok.("before solo: the 8ch decode is on out 0", rms.(0) > 0.01,
            "got " ++ rms.(0).round(0.0001));
        ~ok.("...and the monitor is on its private bus, not out 0",
            rms.(~sendNamed.(\monitor)[\bus]) > 0.01,
            "got " ++ rms.(~sendNamed.(\monitor)[\bus]).round(0.0001));

        ~soloDecoder.(\monitorDec);
        0.5.wait;
        ~ok.("after solo: something is still on out 0", rms.(0) > 0.01,
            "the monitor decode moved there. got " ++ rms.(0).round(0.0001));
        ~eq.("...and out 7 is silent -- the 8ch decode is muted, not summing",
            rms.(7), 0.0, 1e-4);

        ~soloDecoder.(\mainDec);
        0.5.wait;
        ~ok.("back to the array: out 7 is live again", rms.(7) > 0.01,
            "got " ++ rms.(7).round(0.0001));

        voice.free;
        ~report.("soloDecoder", 5);
    };
});
