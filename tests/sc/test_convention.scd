/*
============================================================================
The SPATIAL CONVENTION, end to end: Spat style (IRCAM) -- azimuth 0 = front,
POSITIVE = RIGHT (clockwise); cartesian x RIGHT, y FRONT.

For every pan body, `pos` = a speaker's declared azimuth puts the loudest
output on that speaker's channel, and on a stereo pair azim [-30, 30] a source
at +30 is louder on channel 1 (right). That includes the ATK boundary:
hoaEncode (negates for ATK) -> hoaDecode (speaker angles negated for ATK).

  stereo pair   azim [-30, 30]            panVbap, panStereo
  8-ring        azim [0, 45, ... 315]     panVbap, panRing, panLinear,
                                          hoaEncode -> hoaDecode (order 3)
  panto ring    clockwise from +pi/n      pos 22.5 -> channel 0, 67.5 -> 1

panRing / panLinear assume equidistant speakers starting at azimuth 0, so they
are tested on the ring only. Plus a no-server check on the cartesian keys.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;

s.waitForBoot({
    fork {
        var r, ring, pair, p, loudest, chain;
        ring = [0, 45, 90, 135, 180, 225, 270, 315];
        pair = [-30, 30];

        ~ppInit.(( main: ( chans: 8, azim: ring ), pair: ( chans: 2, azim: pair ) ));

        // no-server: cartesian is x RIGHT, y FRONT
        p = ~speakerLib.positionsOf(( xy: [1, 0,  0, 1,  -1, 0,  0, -1] ), \xy);
        ~ok.("xy [1,0] -> azim +90 (right)", (p[0][0] - 90).abs < 1e-6, p[0].asString);
        ~ok.("xy [0,1] -> azim 0 (front)", p[1][0].abs < 1e-6, p[1].asString);
        ~ok.("xy [-1,0] -> azim -90 (left)", (p[2][0] + 90).abs < 1e-6, p[2].asString);
        ~ok.("xy [0,-1] -> azim +-180 (back)", (p[3][0].abs - 180).abs < 1e-6, p[3].asString);

        ~ppBuild.([
            ( name: \vbapPair,  body: \panVbap,   inChans: 1, speakers: \pair ),
            ( name: \stPair,    body: \panStereo, inChans: 1, speakers: \pair ),
            ( name: \vbapRing,  body: \panVbap,   inChans: 1, speakers: \main ),
            ( name: \ringRing,  body: \panRing,   inChans: 1, speakers: \main ),
            ( name: \linRing,   body: \panLinear, inChans: 1, speakers: \main ),
            ( name: \enc3,      body: \hoaEncode, inChans: 1, order: 3 ),
            ( name: \dec3,      body: \hoaDecode, inChans: 16, speakers: \main, method: \modeMatch ),
            ( name: \decPanto,  body: \hoaDecode, inChans: 16, speakers: \main, method: \panto ) ]);

        // a stereo pair: pos at a speaker's azimuth -> that channel
        [\vbapPair, \stPair].do { |def|
            pair.do { |a, ch|
                r = ~ppLevels.(def, [1], [\pos, a], 2);
                ~ok.(def ++ " pos " ++ a ++ " is loudest on channel " ++ ch,
                    ~ppLoudest.(r) == ch, r.asString);
            };
            r = ~ppLevels.(def, [1], [\pos, 30], 2);
            ~ok.(def ++ " pos 30 is louder on ch1 (right)", r[1] > r[0], r.asString);
            r = ~ppLevels.(def, [1], [\pos, -30], 2);
            ~ok.(def ++ " pos -30 is louder on ch0 (left)", r[0] > r[1], r.asString);
        };
        r = ~ppLevels.(\stPair, [1], [\pos, 0], 2);
        ~near.("panStereo pos 0 is the centre, equal power", r[0], 0.5.sqrt, 1e-3);
        r = ~ppLevels.(\stPair, [1], [\pos, 90], 2);
        ~ok.("panStereo clips outside the pair: pos 90 is hard right", ~ppNear.(r, [0, 1]),
            r.asString);

        // the 8-ring, direct bodies
        [\vbapRing, \ringRing, \linRing].do { |def|
            ring.do { |a, ch|
                r = ~ppLevels.(def, [1], [\pos, a], 8);
                ~ok.(def ++ " pos " ++ a ++ " is loudest on channel " ++ ch,
                    ~ppLoudest.(r) == ch, r.round(1e-3).asString);
            };
        };

        // hoaEncode -> hoaDecode
        chain = { |decDef, pos|
            var b0 = Bus.audio(s, 1), b1 = Bus.audio(s, 16), b2 = Bus.audio(s, 8), src, e, d, res;
            SynthDef(\__cvsrc, { |b = 0| Out.ar(b, DC.ar(1)) }).add;
            s.sync;
            src = Synth(\__cvsrc, [\b, b0.index], 1700);
            e = Synth(\enc3, [\in, b0.index, \out, b1.index, \pos, pos], 1700, \addToTail);
            d = Synth(decDef, [\in, b1.index, \out, b2.index], 1700, \addToTail);
            res = ~ppMeter.(b2.index, 8);
            [src, e, d].do(_.free); b0.free; b1.free; b2.free; s.sync;
            res
        };
        ring.do { |a, ch|
            r = chain.(\dec3, a);
            ~ok.("hoaEncode -> hoaDecode (modeMatch, order 3) pos " ++ a
                ++ " is loudest on channel " ++ ch, ~ppLoudest.(r) == ch,
                r.round(1e-3).asString);
        };
        r = chain.(\decPanto, 22.5);
        ~ok.("panto decoder: pos 22.5 lands on channel 0 (ring runs clockwise)",
            ~ppLoudest.(r) == 0, r.round(1e-3).asString);
        r = chain.(\decPanto, 67.5);
        ~ok.("panto decoder: pos 67.5 lands on channel 1", ~ppLoudest.(r) == 1,
            r.round(1e-3).asString);

        ~report.("spatial convention", 48);
    };
});
