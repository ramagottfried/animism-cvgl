/*
~soloDecoder moves one decoder onto the main bus and MUTES the rest.

Both halves matter, and only the second is easy to get wrong: repointing without
muting sums two decodes into the same outs, which sounds like a broken decode
rather than like two decoders. Measured on the buses, so it catches that.

The bus is named now (`onto:`, defaulting to the first ~hardware.out entry)
rather than assumed to be 0 -- once a converter patch exists, bus 0 is a
hardware channel that only a wrapper may write.

The decoders are ordinary ~synthDefs entries (body: \hoaDecode) run by ordinary
~nodes entries, started by ~serverFramework.startNodes exactly as ~bootServer does; the
source is an hoaEncode body (order 3, pos 0) on a DC input, so every bus level
is a constant the meter (lib/panprobe.scd) reads back exactly. Expected feeds
are the decoder's own  matrix . b  computed in the language, so "the 8ch decode
is on \mainOut" is checked as numbers, not just as "not silent".

Also measured here, because the decoder's `gain` is the one .kr control a cue
could map: whether /n_mapa (an AUDIO bus) works onto a .kr control. Recorded
as a note and asserted, so a change in scsynth shows up.
*/
(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;
s.options.numOutputBusChannels = 8;
s.waitForBoot({
    fork {
        var level, voice, inBus, enc, b, gainBus, gainSrc, feeds, mainBus, monBus, near;
        var mainDecWant, monDecWant, msg, mainEntry, monEntry;

        near = { |name, got, want, tol = 2e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.round(1e-4).asString ++ " want " ++ want.round(1e-4).asString)
        };
        feeds = { |m, bf| m.matrix.asArray.collect { |row| (row * bf).sum } };

        ~ppInit.(( main:    ( chans: 8, azim: [0,45,90,135,180,225,270,315] ),
                   monitor: ( chans: 2, azim: [30, -30] ) ));
        ~ppBuild.([ ( name: \enc3, body: \hoaEncode, inChans: 1, order: 3 ),
            ( name: \mainDec, body: \hoaDecode, inChans: 16, speakers: \main,
                method: \modeMatch ),
            ( name: \monDec,  body: \hoaDecode, inChans: 16, speakers: \monitor,
                method: \projection ) ]);
        mainEntry = ~synthDefs.detect { |e| e[\name] == \mainDec };
        monEntry  = ~synthDefs.detect { |e| e[\name] == \monDec };

        // Every destination is private -- ~hardware owns the converter channels.
        ~sends = [ ( name: \mainOut, bus: 64,  chans: 8 ),
                   ( name: \ambi,    bus: 100, chans: 16 ),
                   ( name: \monOut,            chans: 2 ) ];
        ~hardware = ( out: [ ( readsBus: \mainOut, startCh: 0 ) ] );
        ~nodes = (
            mainDec: ( readsBus: [ \ambi ], to: \mainOut, group: \decode ),
            monDec:  ( readsBus: [ \ambi ], to: \monOut,  group: \decode ) );
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(s, ~sends);
        ~serverFramework.packNodes(~nodes);
        ~hoaLib.checkDecoders(~synthDefs, ~nodes, ~sends);
        s.sync;
        mainBus = ~sendNamed.(\mainOut)[\bus];
        monBus  = ~sendNamed.(\monOut)[\bus];

        // One bus's levels. The meter runs at the TAIL of group 1, after the
        // decoders -- this server's default group precedes group 1, so a meter
        // there would read a cleared bus: silence that looks like a mute working.
        level = { |bus, chans| ~ppMeter.(bus, chans, 0.4) };

        // A steady encoded source on the B-format bus, straight ahead, ahead of
        // the decoders in node order (group 1700 is at the head of group 1).
        inBus = Bus.audio(s, 1);
        SynthDef(\__solosrc, { |b = 0| Out.ar(b, DC.ar(1)) }).add;
        s.sync;
        voice = Synth(\__solosrc, [\b, inBus.index], 1700);
        enc = Synth(\enc3, [\in, inBus.index, \out, ~sendNamed.(\ambi)[\bus], \pos, 0],
            1700, \addToTail);
        s.sync;

        // Started the way ~bootServer starts them, so the test exercises the
        // real path rather than a hand-wired imitation of it.
        ~groupIDs = ( decode: 1601 );
        s.sendMsg("/g_new", 1601, 1, 1);
        s.sync;
        ~nodeSynths = ~serverFramework.startNodes(s, ~nodes, ~sends, ~groupIDs, 200);
        0.5.wait;

        b = level.(~sendNamed.(\ambi)[\bus], 16);
        mainDecWant = feeds.(~hoaLib.decodeMatrix(mainEntry, ~speakers, 16), b);
        monDecWant  = feeds.(~hoaLib.decodeMatrix(monEntry, ~speakers, 16), b);
        ~ok.("the instrument: the B-format is the order-3 encode of pos 0 (W = 1)",
            (b[0] - 1).abs < 1e-3, "got " ++ b.round(1e-3));

        near.("before solo: the 8ch decode is on \\mainOut, equal to matrix . b",
            level.(mainBus, 8), mainDecWant);
        near.("...and the monitor decode is on its own bus, not that one",
            level.(monBus, 2), monDecWant);

        ~soloDecoder.(\monDec);
        0.5.wait;
        // the monitor decode now writes the main bus's channels 0..1 and the 8ch
        // decode is muted: channel 0..1 carry the MONITOR feeds, 2..7 are silent
        near.("after solo: \\mainOut carries the monitor decode on channels 0-1",
            level.(mainBus, 2), monDecWant);
        near.("...and channels 2-7 are silent -- the 8ch decode is MUTED, not"
            ++ " summing with the monitor one", level.(mainBus + 2, 6), 0 ! 6, 1e-4);

        ~soloDecoder.(\mainDec);
        0.5.wait;
        near.("back to the array: all 8 channels carry the 8ch decode again",
            level.(mainBus, 8), mainDecWant);

        // ------------------------------------------------------------------
        // /n_mapa from an audio bus onto a .kr control (the decoder's `gain`)
        // ------------------------------------------------------------------
        gainBus = Bus.audio(s, 1);
        SynthDef(\__gainsrc, { |b = 0, v = 1| Out.ar(b, K2A.ar(v)) }).add;
        s.sync;
        gainSrc = Synth(\__gainsrc, [\b, gainBus.index, \v, 0], 1700);
        s.sync;
        s.sendMsg("/n_mapa", ~nodeSynths[\mainDec].nodeID, "gain", gainBus.index);
        0.6.wait;
        near.("/n_mapa of the .kr `gain` onto an audio bus carrying 0 mutes the decoder",
            level.(mainBus, 8), 0 ! 8, 1e-4);
        gainSrc.set(\v, 0.5);
        0.6.wait;
        near.("...and the bus carrying 0.5 halves it (the .kr control follows the"
            ++ " audio bus; the lag is 50 ms)", level.(mainBus, 8), mainDecWant * 0.5);
        ~note.("MEASURED: /n_mapa of an audio bus onto a .kr control works");

        // ------------------------------------------------------------------
        // The removed ~decoders setting, and what checkDecoders refuses
        // ------------------------------------------------------------------
        msg = ~ppErr.({ ~serverFramework.checkRequirements(( decoders: ( x: 1 ) )) });
        ~ok.("a leftover ~decoders throws, naming the hoaDecode entry and node that replace it",
            msg.contains("~decoders") and: { msg.contains("hoaDecode") }
                and: { msg.contains("reads") }, msg);
        msg = ~ppErr.({ ~hoaLib.checkDecoders(~synthDefs, ( monDec: ~nodes[\monDec] ), ~sends) });
        ~ok.("checkDecoders: a hoaDecode entry no node runs is refused as silent",
            msg.contains("mainDec") and: { msg.contains("silent") }, msg);
        msg = ~ppErr.({ ~hoaLib.checkDecoders(~synthDefs,
            ( mainDec: ( readsBus: [ \ambi ], group: \decode ), monDec: ~nodes[\monDec] ), ~sends) });
        ~ok.("checkDecoders: a decoder node with no to: is refused",
            msg.contains("mainDec") and: { msg.contains("`to:`") }, msg);
        msg = ~ppErr.({ ~hoaLib.checkDecoders(~synthDefs,
            ( mainDec: ( readsBus: [ \ambi ], to: \monOut, group: \decode ),
              monDec: ~nodes[\monDec] ), ~sends) });
        ~ok.("checkDecoders: a to: narrower than the array is refused, naming both widths",
            msg.contains("8 channels") and: { msg.contains("monOut") }
                and: { msg.contains("2 wide") }, msg);
        ~ok.("checkDecoders passes the real layout and counts its decoders",
            ~hoaLib.checkDecoders(~synthDefs, ~nodes, ~sends) == 2);
        msg = ~ppErr.({ ~soloDecoder.(\nope, \mainOut) });
        ~ok.("~soloDecoder on a node that is no decoder lists the decoder nodes",
            msg.contains("mainDec") and: { msg.contains("monDec") }, msg);

        voice.free; enc.free; gainSrc.free;
        ~report.("soloDecoder", 14);
    };
});
