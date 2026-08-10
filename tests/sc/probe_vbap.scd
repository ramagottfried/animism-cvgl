/*
============================================================================
Interactive VBAP check -- NOT part of the suite.

Named probe_ rather than test_ so run.sh's test_*.scd glob skips it, and
because VBAP is the one thing in this project that must be checked with EARS
OR A SCOPE rather than by assertion.

Why: probed inside the headless tests/sc harness, VBAP reported all-zero gains
at every azimuth and repeatedly took scsynth down. None of that reproduces in a
normal sclang or IDE session, where it pans correctly. So those headless
readings were an artefact of the measurement, not a property of the UGen --
do not reintroduce them as assertions, and do not conclude VBAP is broken from
a harness result.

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
    b = a.loadToBuffer;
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
