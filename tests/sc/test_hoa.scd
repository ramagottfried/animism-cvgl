/*
============================================================================
Ambisonics end to end: an ambisonic ~sends destination -> ~panLib.hoa.encode -> its bus ->
~panLib.hoa.buildDecoders -> ~panLib.hoa.decode -> speaker feeds.

Its own file, like test_vbap.scd, so an ATK failure costs this suite only.

REQUIRES THE QUARK CLASS PATH -- atk-sc3 is a quark, not an Extensions plugin,
so a bare sclang reports every class here as "not defined". run.sh passes
-l ~/Documents/SuperCollider/config.yaml. ATK's startup warnings about missing
kernels/matrices do not apply: those back the FOA file-based decoders, and this
suite passing with both on screen is the evidence.

Section 0 validates the meter before anything is measured with it -- see
test_vbap.scd for why that is not ceremony.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var n = 0, recRMS, live, loudest, gains, dirsDeg;
        var speakers, ambi, fmt, busOf, decoders, spkDec, enc;

        // Record a multichannel graph straight into a buffer and return per
        // channel RMS. No Out.ar, no In.ar, no node ordering to get wrong.
        recRMS = { |func, chans = 4, dur = 0.25|
            var frames = (dur * s.sampleRate).ceil.asInteger;
            var rbuf = Buffer.alloc(s, frames, chans);
            var nm = ("__ht" ++ n).asSymbol, arr = nil, out;
            n = n + 1;
            s.sync;
            SynthDef(nm, { RecordBuf.ar(func.value, rbuf.bufnum, loop: 0, doneAction: 2) }).add;
            s.sync;
            Synth(nm);
            (dur + 0.35).wait;
            if (s.serverRunning.not) { nil } {
                rbuf.loadToFloatArray(action: { |d| arr = d });
                while { arr.isNil } { 0.05.wait };
                out = chans.collect { |ch|
                    var sum = 0;
                    frames.do { |f| var v = arr[(f * chans) + ch]; sum = sum + (v * v) };
                    (sum / frames).sqrt
                };
                rbuf.free; s.sync;
                out
            }
        };
        live = { s.serverRunning };
        loudest = { |g| if (g.isNil or: { g.sum < 1e-4 }) { -1 } { g.maxIndex } };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        gains = recRMS.value({ [DC.ar(0.1), DC.ar(0.2), DC.ar(0.4), DC.ar(0.8)] });
        ~ok.("the measurement reads a known 4-channel DC array back exactly",
            gains.notNil and: {
                (gains - [0.1, 0.2, 0.4, 0.8]).abs.every { |d| d < 1e-3 }
            },
            "got " ++ gains);

        // ------------------------------------------------------------------
        // 1. The boot script's chain, built exactly as start_sc_server.scd does
        // ------------------------------------------------------------------
        dirsDeg = (0..7).collect { |i| i * 45 };   // 8-channel ring, spk0 at 0 deg
        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        0.2.wait;

        speakers = ( ring:   ( chans: 8, azim: dirsDeg ),
                     stereo: ( chans: 2 ) );
        // A ~sends destination is a WIDTH and nothing else. "Which order does
        // this bus carry" is derived from that width, by orderFromChans -- the
        // bus never declares it, because a width that is not (order+1)^2 was
        // never B-format anyway.
        ambi = [ ( name: \first, bus: 100, chans: 4 ),
                 ( name: \third, bus: 200, chans: 16 ) ];
        // The config an ENCODE takes is built from a ~renders entry's `order:`,
        // not from the bus -- a ~sends destination is a width. Derived from that
        // width here so the fixture cannot encode at an order the bus cannot
        // hold, which is exactly the check routeRenders' adaptWidth performs.
        fmt = { |n|
            ( hoaOrder: ~panLib.hoa.orderFromChans(
                ambi.detect { |d| d[\name] == n }[\chans], n) )
        };
        busOf = { |n| ambi.detect { |d| d[\name] == n } };
        decoders = (
            ringDec:   ( from: \first, speakers: \ring,   method: \modeMatch, id: 2010 ),
            stereoDec: ( from: \first, speakers: \stereo, method: \panto,     id: 2011 )
        );

        ~eq.("4 harmonics is order 1",
            ~panLib.hoa.orderFromChans(busOf.(\first)[\chans], \first), 1);
        ~eq.("16 is order 3",
            ~panLib.hoa.orderFromChans(busOf.(\third)[\chans], \third), 3);

        ~ok.("buildDecoders returns one def name per entry",
            ~panLib.hoa.buildDecoders(s, decoders, speakers, ambi).asArray.sort
                == [\hoaDecode_ringDec, \hoaDecode_stereoDec],
            "got " ++ decoders.keys);
        s.sync;

        ~ok.("...and each one compiled, with in/out/gain",
            SynthDescLib.global[\hoaDecode_ringDec].notNil
                and: { SynthDescLib.global[\hoaDecode_ringDec].controls
                    .collect { |c| c.name }.asArray.sort == [\gain, \in, \out] });

        spkDec = decoders[\ringDec];
        ~ok.("the decode matrix is cached in the config, as the VBAP buffer is",
            spkDec[\matrix].notNil
                and: { ~panLib.hoa.decodeMatrix(spkDec, speakers, ambi)
                    === spkDec[\matrix] });
        ~eq.("...and it is as wide as the array it serves",
            spkDec[\matrix].numChannels, 8);

        ~ok.("\\panto needs no geometry, so a bare `channels` array still decodes",
            decoders[\stereoDec][\matrix].notNil,
            "~speakers[\\stereo] has no positions -- this is the kind that"
            ++ " works for an array declared by width alone");

        // ------------------------------------------------------------------
        // 2. encode -- a mono source becomes B-format
        // ------------------------------------------------------------------
        enc = { |deg| ~panLib.hoa.encode(PinkNoise.ar(1), deg, fmt.(\first)) };

        gains = recRMS.value({ enc.value(0) }, 4);
        ~ok.("encoding produces 4 harmonics with signal in them",
            gains.notNil and: { gains[0] > 0.01 },
            "got " ++ (gains !? { gains.round(1e-3) }));
        ~ok.("azimuth 0 puts energy in W and X, none in Y or Z",
            gains.notNil and: {
                (gains[1] < 1e-3) and: { gains[2] < 1e-3 } and: { gains[3] > 0.01 }
            },
            "ACN order is [W, Y, Z, X], NOT FuMa's [W, X, Y, Z]. got "
            ++ (gains !? { gains.round(1e-3) }));

        gains = recRMS.value({ ~panLib.hoa.encodeGains(0, fmt.(\first)) }, 4);
        ~ok.("encodeGains is the same thing on a unit source -- granubuf's amps:",
            gains.notNil and: { (gains[1] < 1e-3) } and: { gains[3] > 0.01 },
            "got " ++ (gains !? { gains.round(1e-3) }));

        // ------------------------------------------------------------------
        // 3. encode -> decode lands where it was asked to
        // ------------------------------------------------------------------
        // DEGREES, same sense as vbap: 0 ahead, positive clockwise (90 is RIGHT). This
        // is what keeps a def interchangeable between ~panLib.vbap and
        // ~panLib.hoa.encode without rewriting its cue values.
        [0, 90, 180, -90].do { |deg|
            var i = dirsDeg.indexOf(deg % 360);
            ~eq.(("azimuth % decodes loudest on speaker %").format(deg, i),
                loudest.value(recRMS.value({
                    ~panLib.hoa.decode(enc.value(deg), spkDec) }, 8)),
                i);
        };

        gains = recRMS.value({ ~panLib.hoa.decode(enc.value(22.5), spkDec) }, 8);
        ~ok.("a source between two speakers splits them evenly",
            gains.notNil and: { (gains[0] - gains[1]).abs < 0.03 }
                and: { gains[0] > 0.01 },
            "got " ++ (gains !? { gains.round(1e-3) }));
        ~ok.("...and first order still leaks to the opposite side",
            gains.notNil and: { gains[4] > 1e-3 },
            "unlike VBAP, which silences all but the two neighbours. got "
            ++ (gains !? { gains.round(1e-3) }));

        // ------------------------------------------------------------------
        // 4. one B-format, several decoders -- the reason decode is not per-synth
        // ------------------------------------------------------------------
        gains = recRMS.value({
            var bformat = enc.value(0);
            ~panLib.hoa.decode(bformat, decoders[\stereoDec])
                ++ ~panLib.hoa.decode(bformat, spkDec)[0..1]
        }, 4);
        ~ok.("a second decoder renders the same B-format independently",
            gains.notNil and: { gains[0] > 0.01 } and: { gains[2] > 0.01 },
            "a stereo monitor decode and the ring decode off one encode. got "
            ++ (gains !? { gains.round(1e-3) }));

        // ------------------------------------------------------------------
        // 5. higher order -- measured against first order, on the SAME array
        // ------------------------------------------------------------------
        // Compared against order 1 on the SAME array, rather than against a
        // threshold someone once read off this machine.
        {
            var dec3 = ( d: ( from: \third, speakers: \ring, method: \modeMatch, id: 2012 ) );
            var g1, g3;
            ~panLib.hoa.buildDecoders(s, dec3, speakers, ambi);
            s.sync;

            g1 = recRMS.value({ ~panLib.hoa.decode(enc.value(0), spkDec) }, 8);
            g3 = recRMS.value({
                ~panLib.hoa.decode(
                    ~panLib.hoa.encode(PinkNoise.ar(1), 0, fmt.(\third)), dec3[\d])
            }, 8);

            ~ok.("order 3 encodes 16 harmonics and decodes to 8 speakers",
                live.value and: { g3.notNil } and: { loudest.value(g3) == 0 },
                "got " ++ (g3 !? { g3.round(1e-3) }));
            ~ok.("...and the speaker OPPOSITE the source is quieter at order 3",
                (g1.notNil and: { g3.notNil })
                    and: { (g3[4] / g3[0]) < (g1[4] / g1[0]) },
                "localisation sharpening with order. order1 "
                ++ (g1 !? { g1.round(1e-3) })
                ++ " order3 " ++ (g3 !? { g3.round(1e-3) }));
        }.value;

        // ------------------------------------------------------------------
        // 5b. decoder settings reach ATK, and radius adds the radial stage
        // ------------------------------------------------------------------
        {
            var energy, plain, near, far, det;

            // beamShape/match are ATK's, and different settings must produce
            // different matrices -- otherwise the config keys are decorative
            energy = ( from: \first, speakers: \ring, method: \modeMatch,
                       beamShape: \energy, match: \energy );
            ~panLib.hoa.decodeMatrix(energy, speakers, ambi);
            ~ok.("beamShape/match reach the decoder design",
                (energy[\matrix].matrix.asArray.flat
                    - spkDec[\matrix].matrix.asArray.flat)
                    .abs.sum > 1e-3,
                "\energy/\energy must not produce \basic/\amp's matrix");

            // radius is the radial half of the panning law: omitted, no filters.
            // DETERMINISTIC source, not PinkNoise: recRMS gives each graph its
            // own synth, so a noise source is a different realisation every
            // call and the comparison measures its variance instead of the
            // filter. NFC is strongly low-frequency, hence 60 Hz.
            det = { |cfg| ~panLib.hoa.decode(
                ~panLib.hoa.encode(SinOsc.ar(60), 0, fmt.(\first)), cfg) };
            plain = recRMS.value({ det.value(spkDec) }, 8);
            near = recRMS.value({
                det.value(( matrix: spkDec[\matrix], radius: 0.5 )) }, 8);
            far = recRMS.value({
                det.value(( matrix: spkDec[\matrix], radius: AtkHoa.refRadius )) }, 8);

            // exact pole/zero cancellation: FOS(1.0, -0.995247, 0.995247)
            ~ok.("radius: refRadius is a no-op -- NFC from r to r is unity",
                (plain.notNil and: { far.notNil })
                    and: { (plain - far).abs.sum < 1e-4 },
                "plain " ++ (plain !? { plain.round(1e-3) })
                ++ " far " ++ (far !? { far.round(1e-3) }));
            ~ok.("...and a different radius changes the speaker feeds",
                (plain.notNil and: { near.notNil })
                    and: { (plain - near).abs.sum > 1e-3 },
                "HoaNFCtrl should be filtering the l>0 degrees. plain "
                ++ (plain !? { plain.round(1e-3) })
                ++ " near " ++ (near !? { near.round(1e-3) }));
        }.value;

        // ------------------------------------------------------------------
        // 6. errors name the fix
        // ------------------------------------------------------------------
        // SEQUENCED, not nested -- see the note above ~report in lib/harness.scd,
        // and the expected count passed to ~report below.
        {
            var msg = { |f|
                var out = "no error";
                try { f.value } { |e| out = e.errorString };
                out
            };
            var noOrder, notBuilt, noGeometry, badKind;

            noOrder = msg.({ ~panLib.hoa.orderFromChans(7, \odd) });
            ~ok.("a width that is no order at all says so",
                noOrder.contains("not"),
                "7 is not (order+1)^2 for any order. got " ++ noOrder);

            notBuilt = msg.({ ~panLib.hoa.decode(nil, ( )) });
            ~ok.("decoding before buildDecoders points at buildDecoders",
                notBuilt.contains("buildDecoders"), notBuilt);

            noGeometry = msg.({ ~panLib.hoa.decodeMatrix(
                ( from: \first, speakers: \stereo, method: \modeMatch ),
                speakers, ambi) });
            ~ok.("a geometry-less array with a geometry-needing kind names \\panto",
                noGeometry.contains("panto"), noGeometry);

            badKind = msg.({ ~panLib.hoa.decodeMatrix(
                ( from: \first, speakers: \ring, method: \bogus ),
                speakers, ambi) });
            ~ok.("an unknown kind lists the real ones",
                badKind.contains("modeMatch"), badKind);
        }.value;

        ~ok.("scsynth survived the whole suite", live.value);
        ~report.("hoa end to end", 28);
    };
});
