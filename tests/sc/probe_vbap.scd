/*
============================================================================
Interactive VBAP check -- NOT part of the suite.

Named probe_ rather than test_ so run.sh's test_*.scd glob skips it, and
because VBAP is the one thing in this project that must be checked with EARS
OR A SCOPE rather than by assertion.

NOTE: this file uses VBAPSpeakerArray's own `loadToBuffer`, which is the
UNSAFE path -- it is here precisely to exercise what the project does not do.
That buffer crashes scsynth (2D layout bug: vbap.sc writes 10 floats per
speaker set, VBAP.cpp reads and strides 6), so expect this to die partway,
especially with few speakers. Project code goes through
`~speakerLib.makeVbapBuffer`, which repacks to 6 and is asserted in
tests/sc/test_vbap.scd.

Run this by EVALUATING IT IN THE IDE (or sclang-run.sh), not by piping it to a
headless sclang, and watch the scope:

    a source should walk one step around the ring per second, and with
    ~nOuts = 2 you will only hear the first two channels -- use the scope,
    which shows all 8.

Speaker ring below: spk0=0deg spk1=45 spk2=90 spk3=135 spk4=180 spk5=-135
spk6=-90 spk7=-45. So azi=45 should sit on spk1 alone, azi=22.5 should split
spk0/spk1 evenly, and spr=100 should light every speaker at once.
============================================================================
*/

(
s.waitForBoot({
    var a, b, x;

    a = VBAPSpeakerArray.new(2, [0, 45, 90, 135, 180, -135, -90, -45]);
    b = a.loadToBuffer;          // the UNSAFE buffer -- see the header
    // For the safe one, and what project code actually uses:
    //   "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
    //   b = ~speakerLib.makeVbapBuffer(s, [0, 45, 90, 135, 180, -135, -90, -45], 2);
    s.sync;

    x = { |azi = 0, ele = 0, spr = 0|
        VBAP.ar(8, PinkNoise.ar(1), b.bufnum, azi, ele, spr);
    }.scope;
    s.sync;

    // walk it round the ring; each step should land on the next speaker
    fork {
        [45, 90, 135, 180, -135, -90, -45, 0].do { |ang|
            ("azi = " ++ ang).postln;
            x.set(\azi, ang);
            1.wait;
        };
        "spread 100 -- every speaker at once".postln;
        x.set(\spr, 100);
    };
});
)

// x.free; b.free;
