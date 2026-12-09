/*
If a node reads a bus that a LATER node writes, what does it get?

Decides whether a processor in an early stage can sample the master bus at the
cost of one block of delay, or whether it just gets silence.

A probe, not a test: run.sh skips probe_*.scd.
*/
(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;
s.waitForBoot({
    fork {
        var early, late, cbA, cbB, read;
        early = Group.new(s);            // runs first
        late  = Group.after(early);      // runs second
        s.sync;

        cbA = Bus.control(s, 1); cbB = Bus.control(s, 1);
        read = { |b| var v = nil; 0.3.wait; b.get({ |x| v = x });
                 while { v.isNil } { 0.05.wait }; v.round(0.0001) };

        // Readers in the EARLY group, on bus 40.
        { Out.kr(cbA, A2K.kr(In.ar(40, 1))) }.play(early);
        { Out.kr(cbB, A2K.kr(InFeedback.ar(40, 1))) }.play(early);
        s.sync;
        // Writer in the LATE group -- runs after both readers.
        { Out.ar(40, DC.ar(0.5)) }.play(late);
        s.sync; 0.5.wait;

        ~eq.("In.ar before the writer reads a CLEARED bus", read.(cbA), 0.0, 1e-5);
        ~eq.("InFeedback.ar gets the previous block", read.(cbB), 0.5, 1e-5);

        ~report.("reading a later stage", 2);
    };
});
