/*
~soloDecoder moves one decoder onto the main bus and MUTES the rest.

Both halves matter, and only the second is easy to get wrong: repointing without
muting sums two decodes into the same outs, which sounds like a broken decode
rather than like two decoders. Measured on the buses, so it catches that.

The bus is named now (`onto:`, defaulting to the first ~hardware.out entry)
rather than assumed to be 0 -- once a converter patch exists, bus 0 is a
hardware channel that only a wrapper may write.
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

        ~speakers = ( main:    ( chans: 8, azim: [0,45,90,135,180,225,270,315] ),
                      monitor: ( chans: 2, azim: [30, -30] ) );
        // Every destination is private -- ~hardware owns the converter channels.
        ~sends = [ ( name: \mainOut, bus: 64,  chans: 8 ),
                   ( name: \ambi,    bus: 100, chans: 16 ),
                   ( name: \monOut,            chans: 2 ) ];
        ~hardware = ( out: [ ( from: \mainOut, startCh: 0 ) ] );
        ~decoders = (
            mainDec: ( from: \ambi, speakers: \main,    to: \mainOut,
                       method: \modeMatch,  id: 2010 ),
            monDec:  ( from: \ambi, speakers: \monitor, to: \monOut,
                       method: \projection, id: 2011 ) );
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(s, ~sends);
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
            ~panLib.hoa.encode(SinOsc.ar(220, 0, 0.5), 0, ( hoaOrder: 3 ))) }.play;
        s.sync;

        // Started the way ~bootServer starts them, so the test exercises the
        // real path rather than a hand-wired imitation of it.
        ~groupIDs = ( decode: 1601 );
        s.sendMsg("/g_new", 1601, 1, 1);
        s.sync;
        ~decoderNodes = ~serverFramework.startDecoders(s, ~decoders, ~sends, ~groupIDs);
        0.5.wait;

        ~ok.("before solo: the 8ch decode is on \\mainOut",
            rms.(~sendNamed.(\mainOut)[\bus]) > 0.01,
            "got " ++ rms.(~sendNamed.(\mainOut)[\bus]).round(0.0001));
        ~ok.("...and the monitor decode is on its own bus, not that one",
            rms.(~sendNamed.(\monOut)[\bus]) > 0.01,
            "got " ++ rms.(~sendNamed.(\monOut)[\bus]).round(0.0001));

        ~soloDecoder.(\monDec);
        0.5.wait;
        ~ok.("after solo: \\mainOut is still live",
            rms.(~sendNamed.(\mainOut)[\bus]) > 0.01,
            "the monitor decode moved there. got "
            ++ rms.(~sendNamed.(\mainOut)[\bus]).round(0.0001));
        ~eq.("...and its channel 7 is silent -- the 8ch decode is MUTED,"
            ++ " not summing with the monitor one",
            rms.(~sendNamed.(\mainOut)[\bus] + 7), 0.0, 1e-4);

        ~soloDecoder.(\mainDec);
        0.5.wait;
        ~ok.("back to the array: channel 7 is live again",
            rms.(~sendNamed.(\mainOut)[\bus] + 7) > 0.01,
            "got " ++ rms.(~sendNamed.(\mainOut)[\bus] + 7).round(0.0001));

        voice.free;
        ~report.("soloDecoder", 5);
    };
});
