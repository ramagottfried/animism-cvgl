/*
============================================================================
/g_freeAll DELETES sub-groups; /g_deepFree does not.

This is the measurement the app's reset path rests on. The app empties the
spawnable groups at startup so a previous run's voices do not outlive it --
and if that command also destroyed any group structure underneath, a piece
could not put structure there at all.

    /g_freeAll   frees the children. A child that is a GROUP is freed too,
                 so the structure is gone, not emptied.
    /g_deepFree  frees synths recursively and leaves every group standing.

SuperColliderManager::reset() sent /g_deepFree for this reason until 2026-10-31;
it now sends /g_freeAll, because everything under a clearable group is the app's
own (voices, chain groups) and deepFree left each chain's group behind empty. The
difference is invisible until something tries to use the sub-group again, which
is why both halves below place a synth in it AFTERWARDS and listen.

Promoted from probe_group_clear.scd, which asked the question; this answers it
in both directions.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

s.waitForBoot({
    fork {
        var parent = 800, sub = 801, cb, read, place, after;

        cb = Bus.control(s, 1);
        read = { var v = nil; 0.3.wait; cb.get({ |x| v = x });
                 while { v.isNil } { 0.05.wait }; v.round(0.0001) };
        SynthDef(\gcProbe, { Out.kr(cb, DC.kr(0.7)) }).add;
        s.sync;

        // Rebuild the pair, put a synth in the sub-group, and report whether it
        // runs -- which is the only way to ask "does this group still exist?"
        // that does not depend on reading the server's own error text.
        place = { |nodeID|
            cb.set(0);
            s.sendMsg("/s_new", \gcProbe, nodeID, 0, sub);
            s.sync; 0.3.wait;
            read.()
        };

        // ------------------------------------------------------------------
        // 0. The instrument: a synth in a sub-group is audible to the meter
        // ------------------------------------------------------------------
        s.sendMsg("/g_new", parent, 0, 0);
        s.sendMsg("/g_new", sub, 0, parent);
        s.sync;
        ~eq.("a synth in the sub-group runs", place.(810), 0.7, 1e-5);

        // ------------------------------------------------------------------
        // 1. /g_freeAll empties AND demolishes
        // ------------------------------------------------------------------
        cb.set(0);
        s.sendMsg("/g_freeAll", parent);
        s.sync; 0.2.wait;
        ~eq.("/g_freeAll on the parent frees the synth", read.(), 0.0, 1e-5);

        after = place.(811);
        ~eq.("...and DELETES the sub-group with it", after, 0.0, 1e-5,
            "a synth placed in it afterwards does not run, because the group is"
            ++ " gone -- scsynth says `Group 801 not found`");

        // ------------------------------------------------------------------
        // 2. /g_deepFree empties and leaves the structure
        // ------------------------------------------------------------------
        // The reason SuperColliderManager::reset() sends this one.
        s.sendMsg("/g_new", parent, 0, 0);
        s.sendMsg("/g_new", sub, 0, parent);
        s.sync;
        ~eq.("rebuilt: a synth in the sub-group runs again", place.(812), 0.7, 1e-5);

        cb.set(0);
        s.sendMsg("/g_deepFree", parent);
        s.sync; 0.2.wait;
        ~eq.("/g_deepFree frees the synth too -- recursively", read.(), 0.0, 1e-5);

        after = place.(813);
        ~eq.("...but LEAVES the sub-group standing", after, 0.7, 1e-5,
            "a synth placed in it afterwards runs, so the structure survived."
            ++ " This is what lets the app empty a spawnable region without"
            ++ " destroying whatever a piece built inside it");

        ~report.("group clearing", 6);
    };
});
