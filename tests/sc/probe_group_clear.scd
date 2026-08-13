/*
Does /g_freeAll on a parent group DELETE its sub-groups, or just empty them?

Decides whether spawned fx can nest under the group the app already clears,
or whether they need a clearable group of their own (which the C++ side would
have to be told about).

Measured by trying to use the sub-group afterwards: if it survived, a synth
placed in it plays; if it was deleted, /s_new fails and the bus stays silent.
*/
(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
s.waitForBoot({
    fork {
        var parent = 800, sub = 801, cb, read, r1, r2;
        cb = Bus.control(s, 1);
        read = { var v = nil; 0.3.wait; cb.get({ |x| v = x });
                 while { v.isNil } { 0.05.wait }; v.round(0.0001) };
        SynthDef(\gcProbe, { Out.kr(cb, DC.kr(0.7)) }).add;
        s.sync;

        s.sendMsg("/g_new", parent, 0, 0);
        s.sendMsg("/g_new", sub, 0, parent);
        s.sync;
        s.sendMsg("/s_new", \gcProbe, 810, 0, sub);
        s.sync;
        ~eq.("control: a synth in the sub-group runs", read.(), 0.7, 1e-5);

        cb.set(0);
        s.sendMsg("/g_freeAll", parent);
        s.sync; 0.2.wait;
        ~eq.("...and /g_freeAll on the parent frees it", read.(), 0.0, 1e-5);

        // The question: does the SUB-GROUP still exist?
        cb.set(0);
        s.sendMsg("/s_new", \gcProbe, 811, 0, sub);
        s.sync; 0.3.wait;
        r1 = read.();
        ~ok.("sub-group SURVIVES /g_freeAll on its parent", r1 > 0.5,
            "a synth placed in it after the clear " ++ if(r1 > 0.5) { "runs" } { "does NOT run" });

        ~report.("g_freeAll and sub-groups", 3);
    };
});
