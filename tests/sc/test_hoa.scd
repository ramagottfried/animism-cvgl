/*
============================================================================
Ambisonics as BODIES: synths/hoaEncode.scd -> B-format bus -> a def built by
the decoder handler (~speakerLib.hoa.buildDecoders, from synths/hoaDecode.scd)
-> speaker bus. Real audio, measured on the buses.

Its own file so an ATK failure costs this suite only. NEEDS THE QUARK CLASS
PATH -- run.sh passes -l ~/Documents/SuperCollider/config.yaml.

The encoder is checked against the MATH of ATK's convention (ACN order, N3D
normalisation, azimuth positive counter-clockwise, in degrees here):

    order 1:   [W, Y, Z, X] = [1, sqrt(3) sin(az), 0, sqrt(3) cos(az)]  (horizontal)
    any order: for a plane wave the squared harmonics sum to (order + 1)^2
               (the addition theorem for N3D), so 4 at order 1 and 16 at order 3.
    inputs add: a 2-channel encode at pos / pos2 is the sum of two one-source
               encodes, each at its own angle.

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
        var feeds, check, mtx;

        near = { |name, got, want, tol = 2e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.round(1e-4).asString ++ " want " ++ want.round(1e-4).asString)
        };

        ~ppInit.(( main: ( chans: 8, azim: azims ) ));
        ~ppBuild.([
            ( name: \enc1,  def: \hoaEncode, inChans: 1, order: 1 ),
            ( name: \enc3,  def: \hoaEncode, inChans: 1, order: 3 ),
            ( name: \enc3x2, def: \hoaEncode, inChans: 2, order: 3 ) ]);

        ~sends = ~serverFramework.packSends([
            ( name: \ambi1, bus: 120, chans: 4 ),
            ( name: \ambi3, bus: 140, chans: 16 ),
            ( name: \out8,  bus: 64,  chans: 8 ) ]);
        ~decoders = (
            d3: ( from: \ambi3, speakers: \main, to: \out8, method: \modeMatch, id: 2010 ),
            d1: ( from: \ambi1, speakers: \main, to: \out8, method: \panto,     id: 2011,
                orientation: \point ) );   // \flat (the default) straddles the front,
                                           // so no speaker sits AT 0; panto ignores
                                           // the azimuth list and derives its ring
        ~speakerLib.hoa.buildDecoders(s, ~decoders, ~speakers, ~sends);
        s.sync;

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
        near.("order 1, pos 90: [1, sqrt(3), 0, 0] -- ATK azimuth is counter-clockwise,"
            ++ " and the speaker positions pass through the same convention",
            r, [1, 3.sqrt, 0, 0]);
        r = ~ppLevels.(\enc1, [1], [\pos, 30], 4);
        near.("order 1, pos 30: sqrt(3) * [sin, cos] of 30 degrees",
            r, [1, 3.sqrt * 30.degrad.sin, 0, 3.sqrt * 30.degrad.cos]);
        r = ~ppLevels.(\enc3, [1], [\pos, 90], 16);
        near.("order 3 is 16 wide, and its W, Y, Z, X at pos 90 are the order-1 values"
            ++ " (the order-1 encode is a prefix of the order-3 one)",
            r[0..3], [1, 3.sqrt, 0, 0]);
        ~eq.("order 3: squared harmonics sum to (order+1)^2 = 16 at pos 90",
            r.squared.sum, 16, 5e-3);
        r = ~ppLevels.(\enc3, [1], [\pos, 33], 16);
        ~eq.("...and at an arbitrary pos 33", r.squared.sum, 16, 5e-3);
        r = ~ppLevels.(\enc1, [1], [\pos, 123], 4);
        ~eq.("order 1: squared harmonics sum to 4", r.squared.sum, 4, 2e-3);
        r = ~ppLevels.(\enc3x2, [1, 0.5], [\pos, 0, \pos2, 90], 16);
        near.("a 2-input encode places each source at its own angle and sums them"
            ++ " (W = 1.5; X = sqrt(3) from input 0; Y = 0.5 sqrt(3) from input 1)",
            r[0..3], [1.5, 0.5 * 3.sqrt, 0, 3.sqrt]);

        // ------------------------------------------------------------------
        // 2. The round trip: order 3, a computed (modeMatch) decoder
        // ------------------------------------------------------------------
        mtx = ~decoders[\d3][\matrix];
        ~ok.("buildDecoders resolved a matrix and left it on the entry",
            mtx.isKindOf(HoaMatrixDecoder) and: { mtx.numChannels == 8 }
                and: { mtx.numInputs == 16 });
        ~ok.("...and built a def with the controls startDecoders drives",
            SynthDescLib.global[\hoaDecode_d3].notNil
                and: { SynthDescLib.global[\hoaDecode_d3].controls
                    .collect { |c| c.name }.asArray.sort == [\gain, \in, \out] });

        feeds = { |m, b| m.matrix.asArray.collect { |row| (row * b).sum } };
        [0, 45, 90, 135, 200, 330, 20, 30].do { |deg|
            var res = ~ppHoa.(\enc3, [1], [\pos, deg], \hoaDecode_d3, 16, 8);
            var want = feeds.(mtx, res[0]);
            var near_i = ~ppNearest.(deg, azims);
            near.("order 3 pos " ++ deg ++ ": speaker feeds equal matrix . B-format",
                res[1], want, 2e-3);
            ~eq.("...and the greatest energy is at speaker " ++ near_i
                ++ ", the nearest to " ++ deg ++ " degrees",
                res[1].squared.maxIndex, near_i);
        };
        r = ~ppHoa.(\enc3, [1], [\pos, 90], \hoaDecode_d3, 16, 8)[1];
        ~ok.("order 3 pos 90: speaker 2 dominates -- at least 3x any other, and the"
            ++ " opposite speaker (6) is far below it",
            r[2] > (3 * (r.abs.copyRange(0, 1) ++ r.abs.copyRange(3, 7)).maxItem)
                and: { r[6].abs < (0.25 * r[2]) },
            "feeds " ++ r.round(1e-3));

        // ------------------------------------------------------------------
        // 3. Order 1, a different matrix (panto) off a different bus width
        // ------------------------------------------------------------------
        mtx = ~decoders[\d1][\matrix];
        [0, 45, 90, 225, 300, 30].do { |deg|
            var res = ~ppHoa.(\enc1, [1], [\pos, deg], \hoaDecode_d1, 4, 8);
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
            [( name: \badEnc, def: \hoaEncode, inChans: 1 )], ~synthBodies, ~synthBodyMeta) });
        ~ok.("a hoaEncode entry with no `order:` throws and says so",
            msg.contains("no `order:`"), msg);
        msg = ~ppErr.({ ~serverFramework.loadOrBuildSynths(
            [( name: \badEnc2, def: \hoaEncode, inChans: 1, order: 1, speakers: \main )],
            ~synthBodies, ~synthBodyMeta) });
        ~ok.("`speakers:` on hoaEncode is rejected by params: (it takes order:)",
            msg.contains("speakers") and: { msg.contains("hoaEncode") }
                and: { msg.contains("order") }, msg);
        msg = ~ppErr.({ ~speakerLib.hoa.decodeMatrix(
            ( from: \ambi3, speakers: \main, matrixFile: "x.scd", method: \panto ),
            ~speakers, ~sends) });
        ~ok.("a decoder with BOTH matrixFile: and method: is refused",
            msg.contains("matrixFile") and: { msg.contains("method") }, msg);
        msg = ~ppErr.({ ~speakerLib.hoa.decodeMatrix(
            ( from: \ambi3, speakers: \main, method: \bogus ), ~speakers, ~sends) });
        ~ok.("an unknown decoder method lists the real ones",
            msg.contains("bogus") and: { msg.contains("modeMatch") }, msg);
        msg = ~ppErr.({ ~speakerLib.hoa.decodeMatrix(
            ( from: \nowhere, speakers: \main ), ~speakers, ~sends) });
        ~ok.("a decoder `from:` that is no ~sends destination lists the known ones",
            msg.contains("nowhere") and: { msg.contains("ambi3") }, msg);
        msg = ~ppErr.({ ~speakerLib.hoa.nHarm(( chans: 2 )) });
        ~ok.("a width with no order says which key is missing", msg.contains("hoaOrder"), msg);
        ~eq.("~hoaChans.(3) is 16 wide", ~hoaChans.(3), 16);
        ~eq.("~hoaChans.(1) is 4 wide", ~hoaChans.(1), 4);

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("hoa encode/decode (bodies)", 49);
    };
});
