/*
============================================================================
The SEND BODIES (synths/send.scd, synths/sendDup.scd), checked against a real server. A send is one
plain node: `send<W>` (W in, W out) and `sendDup<W>` (1 in, W out, the channel
duplicated) -- ordinary ~synthDefs entries compiled from the `send` / `sendDup`
bodies, nothing generated. The graph is Out.ar(\out, In.ar(\in) * \amp), with
\in / \out defaulting to -1 ("not connected", silence) and \amp to 0. All
sources here are DC, so a level is a number you can read off the recording.

Checks:
  1. sendDup2 at amp 0.5, fed DC 1 on a mono bus: 0.5 on BOTH channels of a
     2-ch destination.
  2. send2 passes both channels through, scaled by amp.
  3. amp defaults to 0: the send is silent.
  4. out = -1 writes nothing to hardware buses 0..1.
  5. two sends off one source, to two destinations, each deliver their own
     level.
  6. out_widths records send<W> as W and sendDup<W> as W (the OUTPUT width),
     sendDup4 writes all 4 channels, and a ~synthDefs entry still carrying the old
     `stage: \send` key is rejected (there is no ~stages any more).
  7. an `aux:` offer throws, and so does an `auxBus:` ~sends entry.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numAudioBusChannels = 1024;

s.waitForBoot({
    fork {
        var sclib = "/Users/rgottfri/Documents/SuperCollider/";
        var sr, probe, atomically;
        var destA, destB, dest4, mono, stereo, m, threw, msg;

        (sclib ++ "lib/PhraseLib.scd").load;
        (sclib ++ "lib/ServerFramework.scd").load;
        1.0.wait;

        sr = s.sampleRate;
        atomically = { |func| s.makeBundle(nil, func) };

        destA = Bus.audio(s, 2);
        destB = Bus.audio(s, 2);
        dest4 = Bus.audio(s, 4);
        mono = Bus.audio(s, 1);
        stereo = Bus.audio(s, 2);

        ~speakers = ();
        ~sends = [
            (name: \destA, bus: destA.index, chans: 2),
            (name: \destB, bus: destB.index, chans: 2),
            (name: \dest4, bus: dest4.index, chans: 4)
        ];
        // The send bodies come from synths/send.scd and sendDup.scd, compiled from ~synthDefs
        // entries exactly as a boot script's would be.
        ~synthDefs = [2, 4].collect { |w|
                ( name: ("send" ++ w).asSymbol, body: \send, inChans: w ) }
            ++ [2, 4].collect { |w|
                ( name: ("sendDup" ++ w).asSymbol, body: \sendDup, inChans: w ) };
        ~serverFramework.loadBody(sclib ++ "synths/send.scd");
        ~serverFramework.loadBody(sclib ++ "synths/sendDup.scd");
        ~serverFramework.loadOrBuildSynths(~synthDefs, ~synthBodies);

        SynthDef(\t_dc1, { |out = 0, val = 1| Out.ar(out, DC.ar(val)) }).add;
        SynthDef(\t_dc2, { |out = 0, a = 1, b = 0.25| Out.ar(out, [DC.ar(a), DC.ar(b)]) }).add;
        SynthDef(\t_rec2, { |bus = 0, bufnum = 0|
            RecordBuf.ar(In.ar(bus, 2), bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        s.sync;

        // `build` spawns into the group handed to it; one 2-ch recorder per bus
        // in `buses` goes on the tail. Returns, per bus, the mean of each
        // channel after the first 1000 frames.
        probe = { |buses, build|
            var frames = (0.3 * sr).round.asInteger;
            var bufs = buses.collect { Buffer.alloc(s, frames, 2) };
            var g, arrs;
            s.sync;
            g = Group.new(s, \addToTail);
            atomically.({
                build.(g);
                buses.do { |b, i|
                    Synth.tail(g, \t_rec2, [\bus, b, \bufnum, bufs[i].bufnum]) };
            });
            0.4.wait;
            arrs = bufs.collect { |b|
                var a = nil;
                b.loadToFloatArray(action: { |x| a = x });
                while { a.isNil } { 0.05.wait };
                a.clump(2).flop.collect { |c| c[1000..].mean }
            };
            g.free;
            bufs.do(_.free);
            arrs
        };

        // 1. sendDup2: mono duplicated across both channels
        {
            var r = probe.([destA.index], { |g|
                Synth.tail(g, \t_dc1, [\out, mono.index, \val, 1]);
                Synth.tail(g, \sendDup2, [\in, mono.index, \out, destA.index, \amp, 0.5]);
            })[0];
            ~ok.("1. sendDup2 amp 0.5 puts 0.5 on channel 0 (" ++ r[0] ++ ")",
                (r[0] - 0.5).abs < 1e-4);
            ~ok.("1. ...and 0.5 on channel 1 (" ++ r[1] ++ ")", (r[1] - 0.5).abs < 1e-4);
        }.value;

        // 2. send2: both channels through, scaled
        {
            var r = probe.([destA.index], { |g|
                Synth.tail(g, \t_dc2, [\out, stereo.index, \a, 1, \b, 0.25]);
                Synth.tail(g, \send2, [\in, stereo.index, \out, destA.index, \amp, 0.5]);
            })[0];
            ~ok.("2. send2 channel 0 = 0.5 (" ++ r[0] ++ ")", (r[0] - 0.5).abs < 1e-4);
            ~ok.("2. send2 channel 1 = 0.125 (" ++ r[1] ++ ")", (r[1] - 0.125).abs < 1e-4);
        }.value;

        // 3. amp defaults to 0
        {
            var r = probe.([destA.index], { |g|
                Synth.tail(g, \t_dc1, [\out, mono.index, \val, 1]);
                Synth.tail(g, \sendDup2, [\in, mono.index, \out, destA.index]);
            })[0];
            ~ok.("3. amp unset: the send is silent (" ++ r ++ ")", r.every { |x| x == 0 });
        }.value;

        // 4. out = -1 writes nothing to hardware
        {
            var r = probe.([0], { |g|
                Synth.tail(g, \t_dc1, [\out, mono.index, \val, 1]);
                Synth.tail(g, \sendDup2, [\in, mono.index, \amp, 1]);   // no \out
            })[0];
            ~ok.("4. out unset writes nothing to buses 0..1 (" ++ r ++ ")",
                r.every { |x| x == 0 });
        }.value;

        // 5. two sends from one source, two destinations
        {
            var r = probe.([destA.index, destB.index], { |g|
                Synth.tail(g, \t_dc1, [\out, mono.index, \val, 1]);
                Synth.tail(g, \sendDup2, [\in, mono.index, \out, destA.index, \amp, 0.3]);
                Synth.tail(g, \sendDup2, [\in, mono.index, \out, destB.index, \amp, 0.7]);
            });
            ~ok.("5. destination A gets 0.3 (" ++ r[0] ++ ")",
                r[0].every { |x| (x - 0.3).abs < 1e-4 });
            ~ok.("5. destination B gets 0.7 (" ++ r[1] ++ ")",
                r[1].every { |x| (x - 0.7).abs < 1e-4 });
        }.value;

        // 6. widths as recorded, the 4-wide dup, and the old stage entry
        {
            var r = probe.([dest4.index, dest4.index + 2], { |g|
                Synth.tail(g, \t_dc1, [\out, mono.index, \val, 1]);
                Synth.tail(g, \sendDup4, [\in, mono.index, \out, dest4.index, \amp, 0.25]);
            });
            ~ok.("6. out_widths: send2/send4 = their width, sendDup2/sendDup4 = the OUTPUT width",
                [\send2, \send4, \sendDup2, \sendDup4].collect { |d|
                    ~serverFramework.outWidths[d] } == [2, 4, 2, 4],
                ~serverFramework.outWidths.asString);
            ~ok.("6. sendDup4 writes 0.25 on all four channels (" ++ r ++ ")",
                r.flatten.every { |x| (x - 0.25).abs < 1e-4 });
        }.value;

        // ~stages and buildStages are gone, so `stage: \send` has no handler to
        // throw a replacement message. What is left to catch the old spelling is
        // the entry check: a ~synthDefs entry carrying `stage:`/`to:` is not a
        // framework key and not in send's params, so it is refused by name.
        threw = false;
        try {
            ~serverFramework.loadOrBuildSynths(
                [(name: \oldSend, body: \send, stage: \send, to: [\destA], inChans: 1)],
                ~synthBodies, ~synthBuildKeys, ~synthMetadata)
        } { |e| threw = true; msg = e.errorString };
        ~ok.("6. a ~synthDefs entry with the old `stage: \\send` key throws, naming the key"
            ++ " and the entry", threw and: { msg.find("stage").notNil }
            and: { msg.find("oldSend").notNil }, msg);

        // 7. the aux tap is gone, loudly
        threw = false;
        try {
            SynthDef(\t_auxOffer, {
                ~synthOutputWrapper.value(( aux: DC.ar(0.1) )) }).add
        } { |e| threw = true; msg = e.errorString };
        ~ok.("7. offering aux: throws, pointing at out: and send<W>", threw
            and: { msg.find("aux: is gone").notNil }
            and: { msg.find("send<W>").notNil }, msg);

        threw = false;
        try {
            ~serverFramework.validateSends(s, ~serverFramework.packSends(
                [( name: \x, bus: 64, chans: 2, auxBus: true )]))
        } { |e| threw = true; msg = e.errorString };
        ~ok.("7. a ~sends entry with auxBus: throws, pointing at send<W>", threw
            and: { msg.find("auxBus").notNil } and: { msg.find("send<W>").notNil }, msg);

        ~report.("send_stage", 13);
    };
});
