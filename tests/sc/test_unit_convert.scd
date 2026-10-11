/*
============================================================================
synths/mtof.scd, ftom.scd, dbtoa.scd, atodb.scd: the unit-conversion stages.

Sections:
  0. instrument: a DC value read back unchanged through scaleOffset at identity.
  1. known answers per body (DC in, A2K meter out), two or three channels at
     once, so each channel is converted independently.
  2. guards: ftom of 0 and of a negative is finite; atodb of 0 and of a
     negative is exactly -120.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.waitForBoot({
    fork {
        var v, finite = { |x| x.isNaN.not and: { x.abs < inf } };

        ~ppInit.(( main: ( chans: 2, azim: [-30, 30] ) ));
        ~ppBuild.([
            ( name: \t_so,    body: \scaleOffset, inChans: 1 ),
            ( name: \t_mtof,  body: \mtof,  inChans: 2 ),
            ( name: \t_ftom,  body: \ftom,  inChans: 3 ),
            ( name: \t_dbtoa, body: \dbtoa, inChans: 2 ),
            ( name: \t_atodb, body: \atodb, inChans: 3 ) ]);

        // ---------------- 0. instrument ----------------
        v = ~ppLevels.(\t_so, [0.25], [], 1);
        ~eq.("scaleOffset identity passes DC 0.25", v[0], 0.25, 1e-6);

        // ---------------- 1. known answers ----------------
        v = ~ppLevels.(\t_mtof, [69, 60], [], 2);
        ~eq.("mtof 69 -> 440", v[0], 440, 1e-3);
        ~eq.("mtof 60 -> 261.6256", v[1], 261.6256, 1e-3);

        v = ~ppLevels.(\t_ftom, [440, 0, -10], [], 3);
        ~eq.("ftom 440 -> 69", v[0], 69, 1e-4);

        ~ok.("ftom 0 is finite (" ++ v[1] ++ ")", finite.(v[1]));
        ~ok.("ftom -10 is finite (" ++ v[2] ++ ")", finite.(v[2]));

        v = ~ppLevels.(\t_dbtoa, [0, -6], [], 2);
        ~eq.("dbtoa 0 -> 1", v[0], 1, 1e-6);
        ~eq.("dbtoa -6 -> 0.501187", v[1], 0.501187, 1e-5);

        // ---------------- 2. atodb floor ----------------
        v = ~ppLevels.(\t_atodb, [1, 0, -0.5], [], 3);
        ~eq.("atodb 1 -> 0", v[0], 0, 1e-4);
        ~eq.("atodb 0 -> -120 (floor)", v[1], -120, 1e-3);
        ~eq.("atodb -0.5 -> -120 (floor)", v[2], -120, 1e-3);

        ~ok.("scsynth survived", s.serverRunning);
        ~report.("unit_convert", 12);
    };
});
