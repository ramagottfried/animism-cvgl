/*
============================================================================
Standalone VBAP probe -- NOT part of the suite, and named probe_ rather than
test_ so run.sh's test_*.scd glob does not pick it up.

It is separate because it CRASHES SCSYNTH. The sc3-plugins VBAP binary is
broken on this machine: a static azimuth returns all-zero gains, and a moving
azimuth or a live input takes the server down. Inside tests/sc/run.sh that is
not a failing assertion, it is a 200-second timeout that swallows every result
after it -- so test_pan_methods.scd asserts only the safe parts and points here.

Run it by hand after rebuilding or reinstalling sc3-plugins:

    /Applications/SuperCollider.app/Contents/MacOS/sclang tests/sc/probe_vbap.scd < /dev/null

Expected output IF VBAP IS FIXED (4-speaker ring at 0/90/180/-90):

    static az=0    -> [1.0, 0.0, 0.0, 0.0]
    static az=45   -> [0.707, 0.707, 0.0, 0.0]
    static az=90   -> [0.0, 1.0, 0.0, 0.0]
    swept azimuth  -> some non-zero vector, and NO server exit
    gains are pure -> [0.0, 0.0, 0.0, 0.0]   (residual of sig*gains vs direct)

What it currently does instead: all-zero vectors, then "Server 'localhost'
exited" partway through.

If this starts passing, that is the signal to point ~panWrapper / ~panGains in
proj/sc-dev/start_sc_server.scd at ~panLib.vbap, which is already written and
waiting in lib/PanLib.scd -- VBAP is the only option that supports UNEVENLY
spaced speakers, which PanAz structurally cannot.
============================================================================
*/

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var buf, ring, probe, n = 0;

        ring = VBAPSpeakerArray.new(2, [0, 90, 180, -90]);
        buf = ring.loadToBuffer(s);
        s.sync; 0.5.wait;
        ("speaker buffer: bufnum " ++ buf.bufnum
            ++ ", " ++ buf.numFrames ++ " frames").postln;

        probe = { |label, func, wait = 0.5|
            var res = nil, name = ("__vbap_probe_" ++ n).asSymbol;
            n = n + 1;
            SynthDef(name, {
                SendReply.kr(Impulse.kr(30), '/vp', A2K.kr(func.value));
            }).add;
            s.sync;
            OSCFunc({ |msg| res = msg[3..] }, '/vp').oneShot;
            Synth(name);
            wait.wait;
            (label ++ " -> " ++ (res !? { res.round(1e-3) })).postln;
            s.freeAll; s.sync; 0.15.wait;
        };

        "".postln;
        "-- if the run stops after any line below, scsynth died there --".postln;

        probe.value("static az=0   ", { VBAP.ar(4, DC.ar(1), buf.bufnum, 0, 0, 0) });
        probe.value("static az=45  ", { VBAP.ar(4, DC.ar(1), buf.bufnum, 45, 0, 0) });
        probe.value("static az=90  ", { VBAP.ar(4, DC.ar(1), buf.bufnum, 90, 0, 0) });
        probe.value("swept azimuth ",
            { VBAP.ar(4, DC.ar(1), buf.bufnum, Line.kr(0, 90, 1), 0, 0) });
        probe.value("gains are pure", {
            var src = SinOsc.ar(220, 0.5pi);
            VBAP.ar(4, src, buf.bufnum, 37, 0, 0)
                - (src * VBAP.ar(4, DC.ar(1), buf.bufnum, 37, 0, 0))
        });

        "".postln;
        "-- reached the end without a crash --".postln;
        0.exit;
    };
});
