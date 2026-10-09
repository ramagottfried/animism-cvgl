/*
============================================================================
Ambisonics as BODIES: synths/hoaEncode.scd -> B-format bus -> a def built from
an ordinary ~synthDefs entry (body: \hoaDecode, synths/hoaDecode.scd)
-> speaker bus. Real audio, measured on the buses.

Its own file so an ATK failure costs this suite only. NEEDS THE QUARK CLASS
PATH -- run.sh passes -l ~/Documents/SuperCollider/config.yaml.

The encoder is checked against the MATH of ATK's convention (ACN order, N3D
normalisation; ATK's azimuth is counter-clockwise, hoaEncode's `pos` is Spat style
(positive RIGHT) and negates it, so Y carries a minus sign here):

    order 1:   [W, Y, Z, X] = [1, -sqrt(3) sin(pos), 0, sqrt(3) cos(pos)]  (horizontal)
    any order: for a plane wave the squared harmonics sum to (order + 1)^2
               (the addition theorem for N3D), so 4 at order 1 and 16 at order 3.
    inputs add: two mono encodes at their own angles sum (one panner per
               source; a stereo source is two pan nodes).

The decoder is checked two ways, both independent of the UGen graph:
    - the speaker feeds must equal  matrix . b  computed in the language from
      the very HoaMatrixDecoder the def was built from and the B-format the
      encoder actually put on the bus; and
    - the speaker with the greatest energy must be the one nearest the encoded
      direction (circular distance, computed here from the azimuth list).

A source DC.ar makes every harmonic a constant, so a bus reads back exactly.
Section 0 checks the meter on a known array first.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var r, msg, near, azims = [0, 45, 90, 135, 180, 225, 270, 315];
        var feeds, check, mtx, d3entry, d1entry, keysBefore;

        near = { |name, got, want, tol = 2e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.round(1e-4).asString ++ " want " ++ want.round(1e-4).asString)
        };

        ~ppInit.(( main: ( chans: 8, azim: azims ) ));
        ~ppBuild.([
            ( name: \enc1,  body: \hoaEncode, inChans: 1, order: 1 ),
            ( name: \enc3,  body: \hoaEncode, inChans: 1, order: 3 ),
            // decoders are ordinary entries: inChans is the B-format width (it gives the order)
            ( name: \d3, body: \hoaDecode, inChans: 16, speakers: \main, method: \modeMatch ),
            ( name: \d1, body: \hoaDecode, inChans: 4,  speakers: \main, method: \panto,
                orientation: \point ) ]);   // \flat (the default) straddles the front,
                                            // so no speaker sits AT 0; panto ignores
                                            // the azimuth list and derives its ring
        d3entry = ~synthDefs.detect { |e| e[\name] == \d3 };
        d1entry = ~synthDefs.detect { |e| e[\name] == \d1 };

        // ------------------------------------------------------------------
        // 0. The instrument
        // ------------------------------------------------------------------
        {
            var bus = Bus.audio(s, 4), src;
            SynthDef(\__known, { |b| Out.ar(b, [DC.ar(0.1), DC.ar(0.2), DC.ar(0.4), DC.ar(0.8)]) }).add;
            s.sync;
            src = Synth(\__known, [\b, bus.index], 1700);
            r = ~ppMeter.(bus.index, 4);
            src.free; bus.free;
            near.("the meter reads a known 4-channel DC array back exactly",
                r, [0.1, 0.2, 0.4, 0.8], 1e-4);
        }.value;

        // ------------------------------------------------------------------
        // 1. hoaEncode alone: the B-format, against the math
        // ------------------------------------------------------------------
        r = ~ppLevels.(\enc1, [1], [\pos, 0], 4);
        near.("order 1, pos 0 (straight ahead): [W Y Z X] = [1, 0, 0, sqrt(3)]",
            r, [1, 0, 0, 3.sqrt]);
        r = ~ppLevels.(\enc1, [1], [\pos, 90], 4);
        near.("order 1, pos 90: [1, -sqrt(3), 0, 0] -- pos is Spat style (positive RIGHT),"
            ++ " ATK azimuth counter-clockwise, so hoaEncode negates it",
            r, [1, 3.sqrt.neg, 0, 0]);
        r = ~ppLevels.(\enc1, [1], [\pos, 30], 4);
        near.("order 1, pos 30: sqrt(3) * [-sin, cos] of 30 degrees",
            r, [1, 3.sqrt.neg * 30.degrad.sin, 0, 3.sqrt * 30.degrad.cos]);
        r = ~ppLevels.(\enc3, [1], [\pos, 90], 16);
        near.("order 3 is 16 wide, and its W, Y, Z, X at pos 90 are the order-1 values"
            ++ " (the order-1 encode is a prefix of the order-3 one)",
            r[0..3], [1, 3.sqrt.neg, 0, 0]);
        ~eq.("order 3: squared harmonics sum to (order+1)^2 = 16 at pos 90",
            r.squared.sum, 16, 5e-3);
        r = ~ppLevels.(\enc3, [1], [\pos, 33], 16);
        ~eq.("...and at an arbitrary pos 33", r.squared.sum, 16, 5e-3);
        r = ~ppLevels.(\enc1, [1], [\pos, 123], 4);
        ~eq.("order 1: squared harmonics sum to 4", r.squared.sum, 4, 2e-3);
        r = ~ppLevels.(\enc3, [1], [\pos, 0], 16) + ~ppLevels.(\enc3, [0.5], [\pos, 90], 16);
        near.("two mono encodes at their own angles sum (one panner per source;"
            ++ " W = 1.5; X = sqrt(3) from the first; Y = -0.5 sqrt(3) from the second)",
            r[0..3], [1.5, -0.5 * 3.sqrt, 0, 3.sqrt]);

        // ------------------------------------------------------------------
        // 2. The round trip: order 3, a computed (modeMatch) decoder
        // ------------------------------------------------------------------
        keysBefore = d3entry.keys.asArray.sort;
        mtx = ~ppDecode.(d3entry, ~speakers, 16);
        ~ok.("decodeMatrix resolves a matrix from the entry and the width",
            mtx.isKindOf(HoaMatrixDecoder) and: { mtx.numChannels == 8 }
                and: { mtx.numInputs == 16 });
        ~ok.("...and writes nothing into the entry (a cached key would break the next rebuild)",
            d3entry.keys.asArray.sort == keysBefore, "got " ++ d3entry.keys.asArray.sort);
        ~ok.("...and the def compiled, with the controls a decoder node is driven by",
            SynthDescLib.global[\d3].notNil
                and: { SynthDescLib.global[\d3].controls
                    .collect { |c| c.name }.asArray.sort == [\gain, \in, \out] });

        feeds = { |m, b| m.matrix.asArray.collect { |row| (row * b).sum } };
        [0, 45, 90, 135, 200, 330, 20, 30].do { |deg|
            var res = ~ppHoa.(\enc3, [1], [\pos, deg], \d3, 16, 8);
            var want = feeds.(mtx, res[0]);
            var near_i = ~ppNearest.(deg, azims);
            near.("order 3 pos " ++ deg ++ ": speaker feeds equal matrix . B-format",
                res[1], want, 2e-3);
            ~eq.("...and the greatest energy is at speaker " ++ near_i
                ++ ", the nearest to " ++ deg ++ " degrees",
                res[1].squared.maxIndex, near_i);
        };
        r = ~ppHoa.(\enc3, [1], [\pos, 90], \d3, 16, 8)[1];
        ~ok.("order 3 pos 90: speaker 2 dominates -- at least 3x any other, and the"
            ++ " opposite speaker (6) is far below it",
            r[2] > (3 * (r.abs.copyRange(0, 1) ++ r.abs.copyRange(3, 7)).maxItem)
                and: { r[6].abs < (0.25 * r[2]) },
            "feeds " ++ r.round(1e-3));

        // ------------------------------------------------------------------
        // 3. Order 1, a different matrix (panto) off a different bus width
        // ------------------------------------------------------------------
        mtx = ~ppDecode.(d1entry, ~speakers, 4);
        [0, 45, 90, 225, 300, 30].do { |deg|
            var res = ~ppHoa.(\enc1, [1], [\pos, deg], \d1, 4, 8);
            var want = feeds.(mtx, res[0]);
            var near_i = ~ppNearest.(deg, azims);
            near.("order 1 pos " ++ deg ++ ": speaker feeds equal matrix . B-format",
                res[1], want, 2e-3);
            ~eq.("...greatest energy at speaker " ++ near_i, res[1].squared.maxIndex, near_i);
        };

        // ------------------------------------------------------------------
        // 4. What the errors say
        // ------------------------------------------------------------------
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \badEnc, body: \hoaEncode, inChans: 1 )], ~synthBodies, ~synthMetadata, ~synthDefaults) });
        // CHANGED (~synthDefaults): `order:` defaults to 1, so an entry that leaves
        // it out builds a first-order (4-wide) encode instead of throwing.
        ~ok.("a hoaEncode entry with no `order:` builds at the default order 1",
            msg == "" and: { ~serverFramework.outWidths[\badEnc] == 4 }, msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \badEnc2, body: \hoaEncode, inChans: 1, order: 1, speakers: \main )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("`speakers:` on hoaEncode is rejected by params: (it takes order:)",
            msg.contains("speakers") and: { msg.contains("hoaEncode") }
                and: { msg.contains("order") }, msg);
        msg = ~ppErr.({ ~ppDecode.(
            ( name: \x, speakers: \main, matrixFile: "x.scd", method: \panto ),
            ~speakers, 16) });
        ~ok.("a decoder with BOTH matrixFile: and method: is refused",
            msg.contains("matrixFile") and: { msg.contains("method") }, msg);
        msg = ~ppErr.({ ~ppDecode.(
            ( name: \x, speakers: \main, method: \bogus ), ~speakers, 16) });
        ~ok.("an unknown decoder method lists the real ones",
            msg.contains("bogus") and: { msg.contains("modeMatch") }, msg);
        msg = ~ppErr.({ ~ppDecode.(
            ( name: \x, speakers: \nowhere ), ~speakers, 16) });
        ~ok.("a decoder `speakers:` that is no ~speakers array lists the known ones",
            msg.contains("nowhere") and: { msg.contains("main") }, msg);
        msg = ~ppErr.({ ~ppDecode.(
            ( name: \x, speakers: \main ), ~speakers, 5) });
        ~ok.("an inChans that is no ambisonic width (5) is refused, naming the entry",
            msg.contains("5 channels") and: { msg.contains("B-format") }
                and: { msg.contains("\\x") }, msg);
        msg = ~ppErr.({ ~hoaLib.nHarm(( chans: 2 )) });
        ~ok.("a width with no order says which key is missing", msg.contains("hoaOrder"), msg);
        ~eq.("~hoaChans.(3) is 16 wide", ~hoaChans.(3), 16);
        ~eq.("~hoaChans.(1) is 4 wide", ~hoaChans.(1), 4);

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("hoa encode/decode (bodies)", 51);
    };
});
