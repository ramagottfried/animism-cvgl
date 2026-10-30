/*
============================================================================
SampleManager.reload / .watch, and shareSamples' name-clash refusal.

What docs/score-curve-buffers-plan.md §3 needs from the curves folder: a file
rewritten on disk reaches its OWN buffer (same bufnum, new contents, any size),
a new file is added and its manager's map re-sent, a removed file stays
loaded, and two shared managers cannot both send one name.

Files are written the way svg-parse-to-data's exporter writes them: a temp
name, then a rename over the target.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var dir = PathName.tmp +/+ "sm_watch_" ++ 1000000.rand;
        var dir2 = dir ++ "_b";
        var write, read, maxDiff, settle;
        var m, m2, m3, events, bufA, numA, got, err, mapMsgs, osc;

        // Mono float32, temp + rename. The temp name ends in .tmp, which
        // audioFilesIn ignores -- as the exporter's does.
        write = { |path, values|
            var sf = SoundFile.new.headerFormat_("WAV").sampleFormat_("float")
                .numChannels_(1).sampleRate_(48000);
            sf.openWrite(path ++ ".tmp");
            sf.writeData(FloatArray.newFrom(values));
            sf.close;
            "mv % %".format((path ++ ".tmp").shellQuote, path.shellQuote).systemCmd;
        };
        read = { |buf, n|
            var c = Condition.new, r;
            buf.getn(0, n, { |v| r = v; c.unhang });
            c.hang;
            r
        };
        maxDiff = { |a, b| if(a.size != b.size) { inf } { (a - b).abs.maxItem } };
        // Two watch ticks, then the server's answers (allocRead, /b_query).
        settle = { 0.35.wait; s.sync; 0.1.wait };

        "mkdir -p % %".format(dir.shellQuote, dir2.shellQuote).systemCmd;
        write.(dir +/+ "a.wav", (1..9) / 10);

        // ------------------------------------------------------------------
        // 0. Known answer: a file loads as written.
        // ------------------------------------------------------------------
        m = SampleManager(dir, s, checkRates: false);
        bufA = m.at(\a);
        numA = bufA.bufnum;
        ~ok.("server running (0)", s.serverRunning);
        ~eq.("a loads as written", maxDiff.(read.(bufA, 9), (1..9) / 10), 0);

        events = List.new;
        m.addDependant({ |who, what, names| events.add([what, names]) });
        m.watch(0.1);
        ~ok.("watching", m.isWatching);

        // ------------------------------------------------------------------
        // 1. Same-size rewrite: same buffer, new contents.
        // ------------------------------------------------------------------
        write.(dir +/+ "a.wav", (9..1) / 10);
        settle.();
        ~ok.("server running (1)", s.serverRunning);
        ~ok.("rewrite keeps the Buffer object", m.at(\a) === bufA);
        ~eq.("rewrite keeps the bufnum", m.at(\a).bufnum, numA);
        ~eq.("rewrite reaches the buffer", maxDiff.(read.(bufA, 9), (9..1) / 10), 0);
        ~ok.("rewrite notifies \\reloaded [\\a]",
            events.any { |e| e[0] == \reloaded and: { e[1] == [\a] } }, events);

        // ------------------------------------------------------------------
        // 2. Resize: twice as long, same bufnum, numFrames follows.
        // ------------------------------------------------------------------
        write.(dir +/+ "a.wav", (1..18) / 100);
        settle.();
        ~ok.("server running (2)", s.serverRunning);
        ~eq.("resize keeps the bufnum", m.at(\a).bufnum, numA);
        ~eq.("resize updates numFrames", bufA.numFrames, 18);
        ~eq.("resize reaches the buffer", maxDiff.(read.(bufA, 18), (1..18) / 100), 0);

        // ------------------------------------------------------------------
        // 3. A new file is added under its bare name, on a new bufnum.
        // ------------------------------------------------------------------
        events.clear;
        write.(dir +/+ "d.wav", [0.5, 0.25, 0.125]);
        settle.();
        ~ok.("server running (3)", s.serverRunning);
        ~ok.("new file is loaded as \\d", m.at(\d).notNil, m.dict.keys);
        ~ok.("new file gets its own bufnum", m.at(\d) !? { |b| b.bufnum != numA } ? false);
        ~eq.("new file reads as written",
            maxDiff.(read.(m.at(\d), 3), [0.5, 0.25, 0.125]), 0);
        ~ok.("new file notifies \\added [\\d]",
            events.any { |e| e[0] == \added and: { e[1] == [\d] } }, events);
        ~eq.("lookup table lists both", m.lookupBuffer.numFrames, 2);

        // ------------------------------------------------------------------
        // 4. Removed: left loaded. Written back: a change to \a, not a new
        //    name (no "folder/a" from uniqueName).
        // ------------------------------------------------------------------
        File.delete(dir +/+ "a.wav");
        settle.();
        ~ok.("removed file stays loaded", m.at(\a) === bufA);
        write.(dir +/+ "a.wav", [0.75, 0.5]);
        settle.();
        ~ok.("server running (4)", s.serverRunning);
        ~eq.("written back: still two names", m.dict.size, 2);
        ~eq.("written back: reloads into \\a", maxDiff.(read.(bufA, 2), [0.75, 0.5]), 0);

        // ------------------------------------------------------------------
        // 5. unwatch: an edit is no longer followed.
        // ------------------------------------------------------------------
        m.unwatch;
        ~ok.("unwatched", m.isWatching.not);
        write.(dir +/+ "a.wav", [0.1, 0.1]);
        settle.();
        ~eq.("unwatched: edit not followed", maxDiff.(read.(bufA, 2), [0.75, 0.5]), 0);

        // ------------------------------------------------------------------
        // 6. shareSamples. The map goes to sendToPort; point it at sclang
        //    itself so the re-send on an add can be counted.
        // ------------------------------------------------------------------
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;
        ~bootConfig = (sendToPort: NetAddr.langPort);
        ~sharedSamples = nil;
        mapMsgs = List.new;
        osc = OSCFunc({ |msg| mapMsgs.add(msg[1].asSymbol) }, '/testMap');

        ~serverFramework.shareSamples(m, "/testMap");
        0.2.wait;
        ~ok.("share sends every name", mapMsgs.asSet == Set[\a, \d], mapMsgs);

        // A second manager holding \d under the same address: refused.
        write.(dir2 +/+ "d.wav", [0.0]);
        m2 = SampleManager(dir2, s, checkRates: false);
        err = try { ~serverFramework.shareSamples(m2, "/testMap"); nil } { |e| e.errorString };
        ~ok.("a clash under one address throws", err.notNil and: { err.contains("[d]") }, err);
        ~ok.("a refused manager is not shared",
            ~sharedSamples.any { |e| e[0] === m2 }.not);

        // Under another address it is a different map: allowed.
        err = try { ~serverFramework.shareSamples(m2, "/otherMap"); nil } { |e| e.errorString };
        ~ok.("same name under another address is allowed", err.isNil, err);

        // An add re-sends the shared map, new name included.
        mapMsgs.clear;
        write.(dir +/+ "e.wav", [0.0]);
        m.add(dir +/+ "e.wav");
        0.2.wait;
        ~ok.("an add re-sends the map", mapMsgs.asSet == Set[\a, \d, \e], mapMsgs);

        // An add that brings in a name a sibling shared under the same address
        // throws (after loading -- the clash is loud, not prevented).
        "rm %".format((dir2 +/+ "d.wav").shellQuote).systemCmd;
        write.(dir2 +/+ "f.wav", [0.0]);
        m3 = SampleManager(dir2, s, checkRates: false);   // \f alone
        ~serverFramework.shareSamples(m3, "/testMap");
        write.(dir2 +/+ "e.wav", [0.0]);
        err = try { m3.add(dir2 +/+ "e.wav"); nil } { |e| e.errorString };
        ~ok.("an add that clashes throws", err.notNil and: { err.contains("[e]") }, err);

        // freeTrackedBuffers drops the dependants: no re-send after it.
        ~serverFramework.freeTrackedBuffers(s);
        mapMsgs.clear;
        write.(dir +/+ "g.wav", [0.0]);
        m.add(dir +/+ "g.wav");
        0.2.wait;
        ~ok.("no re-send once unshared", mapMsgs.isEmpty, mapMsgs);

        osc.free;
        [m, m2, m3].do(_.freeAll);
        "rm -rf % %".format(dir.shellQuote, dir2.shellQuote).systemCmd;
        ~report.("SampleManager watch", 31);
    };
});
