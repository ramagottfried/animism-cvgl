/*
Is harmonic 0 (W) the source at unity, independent of direction?

granubuf takes its fx-send tap from sig[0] rather than sig.sum, because
GranuBuf applies the encode gains per grain and there is no pre-pan signal to
tap. That only works if W's gain is 1 for every direction. Documented as ATK's
N3D convention (spaudiopy's orthonormal 1/(2*sqrt(pi)) times the 2*sqrt(pi)
scalar the two differ by) -- measured here rather than reasoned about.

A probe, not a test: run.sh skips probe_*.scd.
    /Applications/SuperCollider.app/Contents/MacOS/sclang \
        -l ~/Documents/SuperCollider/config.yaml tests/sc/probe_hoa_w.scd
*/
(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
s.waitForBoot({
    fork {
        var root = "/Users/rgottfri/Documents/SuperCollider", enc, sum0, sum90;
        // The gains come from the hoaEncode body's own core run on a unit
        // signal -- the same thing a hoaEncode node with gainsMode 1 does for granubuf.
        ~libPath = root +/+ "lib";
        ~synthPath = root +/+ "synths";
        (~libPath +/+ "ServerFramework.scd").load;
        ~serverFramework.loadBody(~synthPath +/+ "hoaEncode.scd");
        0.2.wait;
        enc = { |deg| ~synthCores[\hoaEncode].(DC.ar(1), deg, 3) };   // order 3 = 16 harmonics

        // Section 0: a known answer through this exact path, before trusting
        // any number it produces.
        ~eq.("control: DC(0.5) reads back as 0.5",
            ~at.(~render.(0.05, { DC.ar(0.5) }), 0.5), 0.5, 1e-5);

        [0, 45, 90, 180, 270, 337.5].do { |deg|
            var w = ~at.(~render.(0.05, { enc.(deg)[0] }), 0.5);
            ~eq.("W gain at " ++ deg ++ " deg is 1.0", w, 1.0, 1e-5);
        };

        // ...and the thing granubuf's comment warns against: the SUM of all 16
        // harmonics is direction-dependent, so it is not the source.
        sum0  = ~at.(~render.(0.05, { enc.(0).sum }), 0.5);
        sum90 = ~at.(~render.(0.05, { enc.(90).sum }), 0.5);
        ~ok.("summing all harmonics is direction-dependent, so NOT the tap",
            (sum0 - sum90).abs > 0.1,
            "0 deg sums to " ++ sum0.round(0.0001) ++ ", 90 deg to " ++ sum90.round(0.0001));

        ~report.("granubuf mono tap", 8);
    };
});
