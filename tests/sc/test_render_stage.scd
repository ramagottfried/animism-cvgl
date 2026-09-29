/*
============================================================================
The modular-routing RENDER STAGE, checked against a real server. See SCLIB's
docs/modular-routing-plan.md. A ported body (synths/sine.scd) writes its raw
signal to its own `\out` bus; placement is a separate generated render stage
(~serverFramework.buildStages). The OLD path (a body offering
`( aux:, render: ( sig:, pos: ) )`, placed by routeRenders) is kept alive here
as a test-local reference body `sineRef`, and the two are nulled against each
other. Nothing under SCLIB is edited: a failing null is a report against the
framework, not something to loosen.

Sections:
  1. static null at several azimuths (0, 45, -120, 180 deg): sine -> t_rHoa1
     vs sineRef (old path, hoa order 3), all 16 channels. Also asserts the new
     output is not silent (peak on W > 0.05), so two silences cannot null.
  2. full voice chain: driver -> phrase(freq 300->600) -> phrase(amp) ->
     sine -> t_rHoa1 (pos 30), against sineRef mapped to the SAME phrase
     buses. Identical inputs, so the residual is float noise even swept.
  3. width 2: one 2-ch source through t_rHoa2 with pos [a, b] vs the two mono
     signals each through their own t_rHoa1 at a and b, summing into one bus.
  4. silent by default: a render stage fed a live `in` but with `out` left at
     its default -1 writes nothing to hardware buses 0..1.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numAudioBusChannels = 1024;
s.options.maxNodes = 4096;

s.waitForBoot({
    fork {
        var sclib = "/Users/rgottfri/Documents/SuperCollider/";
        var atomically, mkCurve, startRec, fetchRec, bestResidual, sr;
        var gainBuf, refBus, newBus, cmpBus;

        (sclib ++ "lib/PanLib.scd").load;
        (sclib ++ "lib/PhraseLib.scd").load;
        (sclib ++ "lib/ServerFramework.scd").load;
        1.0.wait;
        (sclib ++ "synths/phraseDriver.scd").load;
        (sclib ++ "synths/phrase.scd").load;
        (sclib ++ "synths/sine.scd").load;

        sr = s.sampleRate;

        atomically = { |func| s.makeBundle(nil, func) };

        mkCurve = { |xs, ys|
            var xb = Buffer.sendCollection(s, xs ++ [-1], 1);
            var yb = Buffer.sendCollection(s, ys, 1);
            s.sync;
            (x: xb, y: yb)
        };

        // Records ONE bus of `width` channels into a `width`-channel buffer.
        startRec = { |bus, width, frames|
            var buf = Buffer.alloc(s, frames, width);
            s.sync;
            (buf: buf, bus: bus, width: width)
        };
        // Returns an array of `width` channel arrays. Call inside atomically.
        // (spawn: returns the recorder synth)
        fetchRec = { |rec, synth|
            var arr = nil;
            synth.free;
            rec.buf.loadToFloatArray(action: { |a| arr = a });
            while { arr.isNil } { 0.05.wait };
            rec.buf.free;
            arr.clump(rec.width).flop.collect(_.as(Array))
        };

        // Max abs difference over ALL channels, best of shifts -1, 0, 1.
        bestResidual = { |a, b|
            var res = [-1, 0, 1].collect { |shift|
                var m = 0;
                a.size.do { |ch|
                    var x = a[ch], y = b[ch];
                    var n = x.size - shift.abs;
                    var xs = if(shift >= 0) { x[shift..] } { x[..(x.size - 1 + shift)] };
                    var ys = if(shift >= 0) { y[..(y.size - 1 - shift)] } { y[shift.neg..] };
                    n.do { |i| m = max(m, (xs[i] - ys[i]).abs) };
                };
                m
            };
            (best: res.minItem, all: res)
        };

        // ------------------------------------------------------------------
        // Setup
        // ------------------------------------------------------------------
        gainBuf = Buffer.sendCollection(s, [1.0], 1);
        refBus = Bus.audio(s, 16);
        newBus = Bus.audio(s, 16);
        cmpBus = Bus.audio(s, 16);

        ~speakers = ();
        ~sends = [ (name: \hoaRef, bus: refBus.index, chans: 16) ];
        ~renders = ( t_sineRef: [ (name: \h, method: \hoa, order: 3, to: \hoaRef) ] );

        // Test-local reference body: the pre-port sine offer, exactly.
        ~synthBodies[\sineRef] = { |inChans|
            var freq = \freq.ar(440);
            var hz = Select.ar(\freq_mode.kr(0), [freq, freq.midicps]);
            var env = EnvGen.ar(Env.asr(0.001, 1, 0.01), \gate.kr(1), doneAction: 2);
            var sig = SinOsc.ar(hz) * \amp.ar(0.1) * env;
            ~synthOutputWrapper.value(( aux: sig, render: ( sig: sig, pos: \pan.kr(0).lag(0.01) ) ));
        };
        SynthDef(\t_sineRef, { ~synthBodies[\sineRef].value(1) }).add;
        SynthDef(\t_sine, { ~synthBodies[\sine].value(1) }).add;

        ~serverFramework.buildStages([
            (name: \t_rHoa1, stage: \render, method: \hoa, order: 3, inChans: 1),
            (name: \t_rHoa2, stage: \render, method: \hoa, order: 3, inChans: 2)
        ], ~sends, ~speakers, []);

        SynthDef(\t_driver, { ~synthBodies[\phraseDriver].value(1) }).add;
        SynthDef(\t_phrase, { ~synthBodies[\phrase].value(1) }).add;

        // A fixed two-channel source on a 2-ch private bus.
        SynthDef(\t_src2, { |out = 0|
            Out.ar(out, [SinOsc.ar(440) * 0.2, SinOsc.ar(660) * 0.2])
        }).add;
        // A fixed mono source, freq settable, for the section-3 reference.
        SynthDef(\t_src1, { |out = 0, freq = 440|
            Out.ar(out, SinOsc.ar(freq) * 0.2)
        }).add;

        SynthDef(\__rec, { |bufnum = 0, bus = 0, width = 16|
            // width is fixed at 16 (hoa3); the 2-ch bus-0 check uses \__rec2.
            RecordBuf.ar(In.ar(bus, 16), bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        SynthDef(\__recHw, { |bufnum = 0|
            RecordBuf.ar(In.ar(0, 2), bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        s.sync;

        // ==================================================================
        // 1. Static null at several azimuths
        // ==================================================================
        {
            var dur = 0.4, frames = (dur * sr).round.asInteger;
            [0, 45, -120, 180].do { |deg|
                var priv = Bus.audio(s, 1);
                var recNew = startRec.(newBus, 16, frames);
                var recRef = startRec.(refBus, 16, frames);
                var g, sNew, sRef, aNew, aRef, r;

                atomically.({
                    g = Group.new(s, \addToTail);
                    Synth.new(\t_sine, [\freq, 440, \amp, 0.2, \out, priv.index],
                        g, \addToTail);
                    Synth.new(\t_rHoa1, [\in, priv.index, \pos, deg, \out, newBus.index],
                        g, \addToTail);
                    Synth.new(\t_sineRef, [\freq, 440, \amp, 0.2, \pan, deg,
                        \outAmpBuf, gainBuf.bufnum], g, \addToTail);
                    sNew = Synth.tail(s, \__rec, [\bufnum, recNew.buf.bufnum, \bus, newBus.index]);
                    sRef = Synth.tail(s, \__rec, [\bufnum, recRef.buf.bufnum, \bus, refBus.index]);
                });
                (dur + 0.1).wait;
                aNew = fetchRec.(recNew, sNew);
                aRef = fetchRec.(recRef, sRef);
                g.free;
                s.sync;

                r = bestResidual.(aNew, aRef);
                ~note.("1. deg % residual: shifts -1/0/+1 = %; W peak new % ref %".format(
                    deg, r[\all], aNew[0].abs.maxItem, aRef[0].abs.maxItem));
                ~ok.("1. static null at % deg: 16-ch residual <= 1e-4".format(deg),
                    r[\best] <= 1e-4, "residuals " ++ r[\all]);
                ~ok.("1. static null at % deg: output not silent (W peak > 0.05)".format(deg),
                    aNew[0].abs.maxItem > 0.05, "W peak " ++ aNew[0].abs.maxItem);
            };
        }.value;

        // ==================================================================
        // 2. Full voice chain, swept freq
        // ==================================================================
        {
            var dur = 0.9, frames = (dur * sr).round.asInteger;
            var freqCurve = mkCurve.([0, 1], [300, 600]);
            var ampCurve = mkCurve.([0, 0.2, 1], [0, 0.5, 0.2]);
            var driverBus = Bus.audio(s, 1), freqBus = Bus.audio(s, 1), ampBus = Bus.audio(s, 1);
            var priv = Bus.audio(s, 1);
            var recNew = startRec.(newBus, 16, frames);
            var recRef = startRec.(refBus, 16, frames);
            var g, sNew, sRef, aNew, aRef, r;
            var fB = Bus.new(\audio, freqBus.index, 1, s);
            var aB = Bus.new(\audio, ampBus.index, 1, s);

            atomically.({
                g = Group.new(s, \addToTail);
                Synth.new(\t_driver, [\dur, 1, \loop, 0, \offset, 0, \scale, 1,
                    \doneAction, 0, \out, driverBus.index], g, \addToTail);
                Synth.new(\t_phrase, [\in, driverBus.index, \loop, 0,
                    \val_xBuf, freqCurve[\x].bufnum, \val_yBuf, freqCurve[\y].bufnum,
                    \out, freqBus.index], g, \addToTail);
                Synth.new(\t_phrase, [\in, driverBus.index, \loop, 0,
                    \val_xBuf, ampCurve[\x].bufnum, \val_yBuf, ampCurve[\y].bufnum,
                    \out, ampBus.index], g, \addToTail);
                Synth.new(\t_sine, [\gate, 1, \out, priv.index], g, \addToTail)
                    .map(\freq, fB, \amp, aB);
                Synth.new(\t_rHoa1, [\in, priv.index, \pos, 30, \out, newBus.index],
                    g, \addToTail);
                Synth.new(\t_sineRef, [\gate, 1, \pan, 30, \outAmpBuf, gainBuf.bufnum],
                    g, \addToTail).map(\freq, fB, \amp, aB);
                sNew = Synth.tail(s, \__rec, [\bufnum, recNew.buf.bufnum, \bus, newBus.index]);
                sRef = Synth.tail(s, \__rec, [\bufnum, recRef.buf.bufnum, \bus, refBus.index]);
            });
            (dur + 0.1).wait;
            aNew = fetchRec.(recNew, sNew);
            aRef = fetchRec.(recRef, sRef);
            g.free;
            s.sync;

            r = bestResidual.(aNew, aRef);
            ~note.("2. chain residual: shifts -1/0/+1 = %; W peak new %".format(
                r[\all], aNew[0].abs.maxItem));
            ~ok.("2. voice chain (swept freq) nulls vs mapped sineRef: residual <= 1e-4",
                r[\best] <= 1e-4, "residuals " ++ r[\all]);
            ~ok.("2. voice chain output not silent (W peak > 0.05)",
                aNew[0].abs.maxItem > 0.05, "W peak " ++ aNew[0].abs.maxItem);
        }.value;

        // ==================================================================
        // 3. Width 2
        // ==================================================================
        {
            var dur = 0.4, frames = (dur * sr).round.asInteger;
            var a = 20, b = -100;
            var priv2 = Bus.audio(s, 2), privA = Bus.audio(s, 1), privB = Bus.audio(s, 1);
            var cmpNew = Bus.audio(s, 16), cmpRef = Bus.audio(s, 16);
            var recNew = startRec.(cmpNew, 16, frames);
            var recRef = startRec.(cmpRef, 16, frames);
            var g, sNew, sRef, aNew, aRef, r;

            atomically.({
                g = Group.new(s, \addToTail);
                Synth.new(\t_src2, [\out, priv2.index], g, \addToTail);
                Synth.new(\t_rHoa2, [\in, priv2.index, \pos, a, \pos2, b, \out, cmpNew.index],
                    g, \addToTail);
                Synth.new(\t_src1, [\freq, 440, \out, privA.index], g, \addToTail);
                Synth.new(\t_src1, [\freq, 660, \out, privB.index], g, \addToTail);
                Synth.new(\t_rHoa1, [\in, privA.index, \pos, a, \out, cmpRef.index],
                    g, \addToTail);
                Synth.new(\t_rHoa1, [\in, privB.index, \pos, b, \out, cmpRef.index],
                    g, \addToTail);
                sNew = Synth.tail(s, \__rec, [\bufnum, recNew.buf.bufnum, \bus, cmpNew.index]);
                sRef = Synth.tail(s, \__rec, [\bufnum, recRef.buf.bufnum, \bus, cmpRef.index]);
            });
            (dur + 0.1).wait;
            aNew = fetchRec.(recNew, sNew);
            aRef = fetchRec.(recRef, sRef);
            g.free;
            s.sync;

            r = bestResidual.(aNew, aRef);
            ~note.("3. width-2 residual: shifts -1/0/+1 = %; W peak new %".format(
                r[\all], aNew[0].abs.maxItem));
            ~ok.("3. t_rHoa2 [a,b] nulls vs two t_rHoa1 summed: residual <= 1e-4",
                r[\best] <= 1e-4, "residuals " ++ r[\all]);
            ~ok.("3. width-2 output not silent (W peak > 0.05)",
                aNew[0].abs.maxItem > 0.05, "W peak " ++ aNew[0].abs.maxItem);
        }.value;

        // ==================================================================
        // 4. Silent by default: `out` unset -> nothing on hardware buses
        // ==================================================================
        {
            var dur = 0.3, frames = (dur * sr).round.asInteger;
            var priv = Bus.audio(s, 1);
            var buf = Buffer.alloc(s, frames, 2);
            var g, sRec, arr, peak;
            s.sync;
            atomically.({
                g = Group.new(s, \addToTail);
                Synth.new(\t_src1, [\freq, 440, \out, priv.index], g, \addToTail);
                Synth.new(\t_rHoa1, [\in, priv.index, \pos, 45], g, \addToTail); // no \out
                sRec = Synth.tail(s, \__recHw, [\bufnum, buf.bufnum]);
            });
            (dur + 0.1).wait;
            arr = nil;
            sRec.free;
            buf.loadToFloatArray(action: { |x| arr = x });
            while { arr.isNil } { 0.05.wait };
            g.free;
            peak = arr.abs.maxItem;
            ~ok.("4. render stage with out unset writes nothing to buses 0..1 (peak " ++ peak ++ ")",
                peak == 0, "peak " ++ peak);
        }.value;

        ~report.("render_stage", 13);
    };
});
