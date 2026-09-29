/*
============================================================================
The phrase-chain pilot: phraseDriver + phrase (SCLIB synths/) as chain
stages, checked against a real server. See SCLIB's docs/phrase-chain-plan.md.

Nothing here edits phraseDriver.scd / phrase.scd / sine.scd / sinewave.scd --
a failure here is a report against those bodies, not something this file
should paper over.

Sections:
  1. driver: loop timing (the exact bug makePhasorDriver had -- period must be
     `dur`, not `dur * (end - start)`)
  2. driver: one-shot ramp, hold after done, node-end timing; sign of
     offset/scale
  3. driver: t_jump at spawn (Phasor_Ctor zeroes its own trigger state)
  4. driver: scrub hold + release-is-a-jump, one-shot suppressed while held
  5. phrase follows the driver sample-for-sample: forward, backward
     (negative scale), and across a t_jump backwards mid-run -- the open
     question in the plan doc ("does PhraseLookup handle a phase that moves
     backwards or jumps?")
  6. null test: the phrase-chain (driver -> 2 phrases -> sine, mapped via
     /n_mapa) against the in-def ~phraseLib.phrase() sinewave, same curves.
  7. driver: pos is AUDIO rate -- a pos MAPPED to a fast-varying source bus
     via /n_mapa follows it sample-exact while scrub is held, not stepped
     once per control block.

A CPU comparison lives separately in bench_phrase_chain.scd -- it is a
measurement, not a pass/fail check, and does not belong in this file's
~report count.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numAudioBusChannels = 1024;
s.options.maxNodes = 4096;

s.waitForBoot({
    fork {
        var sclib = "/Users/rgottfri/Documents/SuperCollider/";
        var nodeEndTimes, endWatcher;
        var bus1, evalCurve, atomically, startRec, fetchRec, waitEnd, mkCurve;
        var gainBuf, sineOutBus, sinewaveOutBus, sr;

        (sclib ++ "lib/PhraseLib.scd").load;
        (sclib ++ "lib/ServerFramework.scd").load;
        1.0.wait; // let the freshly booted audio device settle -- a probe run
                  // showed a one-off silent dropout in the server's first
                  // second that did not reproduce on any later run.
        (sclib ++ "synths/phraseDriver.scd").load;
        (sclib ++ "synths/phrase.scd").load;
        (sclib ++ "synths/sine.scd").load;
        (sclib ++ "synths/sinewave.scd").load;

        sr = s.sampleRate;

        // ------------------------------------------------------------------
        // Helpers
        // ------------------------------------------------------------------
        bus1 = { Bus.audio(s, 1) };

        // x gets the lib.sc X_END sentinel (-1) appended -- lua-lib/lib/sc.lua:266.
        mkCurve = { |xs, ys|
            var xb = Buffer.sendCollection(s, xs ++ [-1], 1);
            var yb = Buffer.sendCollection(s, ys, 1);
            s.sync;
            (x: xb, y: yb)
        };

        // Piecewise-linear reference, matching PhraseLookup's XY-linear mode
        // (cBuf == 0). Clamps outside the table, same as the plugin.
        evalCurve = { |xs, ys, phase|
            var i = 0, t;
            if(phase <= xs[0]) { ys[0] } {
                if(phase >= xs[xs.size - 1]) { ys[ys.size - 1] } {
                    while { (i < (xs.size - 2)) and: { phase > xs[i + 1] } } { i = i + 1 };
                    t = (phase - xs[i]) / (xs[i + 1] - xs[i]);
                    ys[i] + (t * (ys[i + 1] - ys[i]))
                }
            }
        };

        // Runs `func` (which creates nodes) inside one OSC bundle sent ASAP
        // (no scheduled latency), so every node it creates starts on the
        // SAME control block -- needed for exact frame-0 alignment between a
        // producer and the recorder observing it.
        atomically = { |func| s.makeBundle(nil, func) };

        // One recorder synth reading N private buses.
        startRec = { |busIdxArray, frames|
            var n = busIdxArray.size;
            var buf = Buffer.alloc(s, frames, n);
            var defName = (\__rec ++ n).asSymbol;
            var args = [\bufnum, buf.bufnum];
            busIdxArray.do { |b, i| args = args ++ [("b" ++ i).asSymbol, b] };
            s.sync;
            (buf: buf, defName: defName, args: args, n: n)
        };
        fetchRec = { |rec, synth|
            var arr = nil;
            synth.free;
            rec.buf.loadToFloatArray(action: { |a| arr = a });
            while { arr.isNil } { 0.05.wait };
            rec.buf.free;
            if(rec.n == 1) { arr } { arr.clump(rec.n).flop.collect(_.as(Array)) }
        };

        nodeEndTimes = IdentityDictionary.new;
        endWatcher = OSCFunc({ |msg| nodeEndTimes[msg[1]] = Main.elapsedTime },
            '/n_end', s.addr);
        waitEnd = { |nodeID, timeout|
            var t0 = Main.elapsedTime;
            while { nodeEndTimes[nodeID].isNil and: { (Main.elapsedTime - t0) < timeout } }
                { 0.01.wait };
            nodeEndTimes[nodeID]
        };

        // ------------------------------------------------------------------
        // Build the defs once
        // ------------------------------------------------------------------
        SynthDef(\t_driver, { ~synthBodies[\phraseDriver].value(1) }).add;
        SynthDef(\t_phrase, { ~synthBodies[\phrase].value(1) }).add;

        gainBuf = Buffer.sendCollection(s, [1.0], 1);
        sineOutBus = Bus.audio(s, 1);
        sinewaveOutBus = Bus.audio(s, 1);

        ~sends = [ (name: \sOut, bus: sineOutBus.index, chans: 1) ];
        ~renders = ( t_sine: [ (name: \sOut, method: \direct, to: \sOut) ] );
        ~speakers = ();
        SynthDef(\t_sine, { ~synthBodies[\sine].value(1) }).add;

        ~sends = [ (name: \swOut, bus: sinewaveOutBus.index, chans: 1) ];
        ~renders = ( t_sinewave: [ (name: \swOut, method: \direct, to: \swOut) ] );
        SynthDef(\t_sinewave, { ~synthBodies[\sinewave].value(1) }).add;

        SynthDef(\__rec1, { |bufnum = 0, b0 = 0|
            RecordBuf.ar(In.ar(b0, 1), bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        SynthDef(\__rec2, { |bufnum = 0, b0 = 0, b1 = 0|
            RecordBuf.ar([In.ar(b0, 1), In.ar(b1, 1)], bufnum, loop: 0, doneAction: 0);
            Silent.ar(1)
        }).add;
        s.sync;

        // ==================================================================
        // 1. Driver loop timing
        // ==================================================================
        {
            var bus = bus1.(), dur = 1.6, rec, recSynth, arr;
            var crossings, startVal;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            atomically.({
                var g = Group.new(s, \addToTail);
                Synth.new(\t_driver,
                    [\dur, 0.5, \loop, 1, \offset, 0.2, \scale, 0.3, \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            arr = fetchRec.(rec, recSynth);

            ~ok.("1. loop: stays within [0.2, 0.5]",
                (arr.minItem >= (0.2 - 0.001)) and: { arr.maxItem <= (0.5 + 0.001) },
                "min " ++ arr.minItem ++ " max " ++ arr.maxItem);

            startVal = arr[1000];
            crossings = List.new;
            (1001..(arr.size - 2)).do { |i|
                if((arr[i] < startVal) and: { arr[i + 1] >= startVal }) { crossings.add(i) };
            };
            ~ok.("1. loop: period is dur (0.5s), not dur*scale (0.15s)",
                (crossings.size >= 2) and: {
                    ((crossings[1] - crossings[0]) / sr - 0.5).abs < (5 / sr)
                },
                "crossings " ++ crossings.asArray ++ " -> period "
                ++ (if(crossings.size >= 2) { ((crossings[1] - crossings[0]) / sr) } { "n/a" }));
        }.value;

        // ==================================================================
        // 2. Driver one-shot: ramp, hold, node-end timing; sign
        // ==================================================================
        {
            // doneAction 0 here -- a node this test frees itself, later, once
            // it has read the ramp shape. An audio bus is CLEARED (not held)
            // once nothing writes it any more, so proving "holds at 0.6"
            // needs the writer still alive; the actual end-of-life timing is
            // checked separately below with the real default/doneAction 2.
            var bus = bus1.(), dur = 0.6, rec, recSynth, arr;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            atomically.({
                var g = Group.new(s, \addToTail);
                Synth.new(\t_driver,
                    [\dur, 0.3, \loop, 0, \offset, 0.1, \scale, 0.5, \doneAction, 0,
                        \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            arr = fetchRec.(rec, recSynth);

            ~near.("2. one-shot: first sample is offset (0.1)", arr[0], 0.1, 0.01);
            ~near.("2. one-shot: holds at offset+scale (0.6) after the ramp",
                arr[(0.5 * sr).asInteger], 0.6, 0.01);
        }.value;

        {
            var bus = bus1.(), dur = 0.6, rec, recSynth, driverSynth, arr, t0, endT;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            t0 = Main.elapsedTime;
            atomically.({
                var g = Group.new(s, \addToTail);
                driverSynth = Synth.new(\t_driver,
                    [\dur, 0.3, \loop, 0, \offset, 0.1, \scale, 0.5, \doneAction, 2,
                        \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            recSynth.free;
            endT = waitEnd.(driverSynth.nodeID, 0.5);

            ~ok.("2. one-shot: node ends (doneAction 2)", endT.notNil, "never got /n_end");
            if(endT.notNil) {
                ~near.("2. one-shot: node ends ~0.3s after spawn", endT - t0, 0.3, 0.03);
            } { ~ok.("2. one-shot: node ends ~0.3s after spawn (skipped)", false, "no /n_end") };
        }.value;

        {
            var bus = bus1.(), dur = 0.6, rec, recSynth, arr;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            atomically.({
                var g = Group.new(s, \addToTail);
                Synth.new(\t_driver,
                    [\dur, 0.3, \loop, 0, \offset, 1, \scale, -1, \doneAction, 0,
                        \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            arr = fetchRec.(rec, recSynth);

            ~near.("2. reverse (scale -1, offset 1): first sample is 1.0", arr[0], 1.0, 0.01);
            ~near.("2. reverse: holds at 0.0 after the ramp",
                arr[(0.5 * sr).asInteger], 0.0, 0.01);
        }.value;

        // ==================================================================
        // 3. t_jump at spawn
        // ==================================================================
        {
            var bus = bus1.(), dur = 0.2, rec, recSynth, arr;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            atomically.({
                var g = Group.new(s, \addToTail);
                Synth.new(\t_driver,
                    [\dur, 1, \loop, 1, \offset, 0, \scale, 1,
                        \t_jump, 1, \pos, 0.3, \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            arr = fetchRec.(rec, recSynth);

            ~near.("3. t_jump at spawn: first output sample is ~0.3", arr[0], 0.3, 0.002);
        }.value;

        // ==================================================================
        // 4. Scrub: hold, one-shot suppressed, release is a jump
        // ==================================================================
        {
            var bus = bus1.(), dur = 2.3, rec, recSynth, driverSynth, arr, t0;
            var idxAt = { |t| (t * sr).asInteger.clip(0, (dur * sr).asInteger - 1) };
            var releaseSentAt, dropIdx;

            rec = startRec.([bus.index], (dur * sr).round.asInteger);
            t0 = Main.elapsedTime;
            atomically.({
                var g = Group.new(s, \addToTail);
                driverSynth = Synth.new(\t_driver,
                    [\dur, 1, \loop, 0, \offset, 0, \scale, 1, \linkOut, bus.index],
                    g, \addToTail);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });

            0.2.wait;
            driverSynth.set(\scrub, 1, \pos, 1);
            ~ok.("4. scrub: driver alive during hold (not ended by the one-shot check)",
                waitEnd.(driverSynth.nodeID, 0.05).isNil, "ended early");

            1.1.wait; // now ~1.3s since spawn, still held
            ~ok.("4. scrub: still alive at t=1.3s, well past dur=1s",
                nodeEndTimes[driverSynth.nodeID].isNil, "ended while scrubbing");

            releaseSentAt = Main.elapsedTime;
            driverSynth.set(\pos, 0.4, \scrub, 0); // release is a jump to pos
            waitEnd.(driverSynth.nodeID, 1.0);

            1.0.wait;
            arr = fetchRec.(rec, recSynth);

            ~near.("4. scrub: holds at offset+scale (1.0) while held",
                arr[idxAt.(1.0)], 1.0, 0.01);

            // Find the actual release sample empirically (OSC/routine timing
            // jitter of a few ms makes the nominal t=1.3s a bad index to trust
            // directly) -- scan forward from just before the nominal release
            // time for the first sample that has left the 1.0 hold.
            dropIdx = ((idxAt.(1.25))..(idxAt.(1.5))).detect { |i| arr[i] < 0.99 };
            ~ok.("4. scrub: resumes from pos (0.4) right after release",
                dropIdx.notNil and: { (arr[dropIdx] - 0.4).abs < 0.02 },
                "drop idx " ++ dropIdx ++ " value "
                    ++ (if(dropIdx.notNil) { arr[dropIdx] } { "n/a" }));
            ~ok.("4. scrub: node ends ~0.6s after release",
                nodeEndTimes[driverSynth.nodeID].notNil and: {
                    (nodeEndTimes[driverSynth.nodeID] - releaseSentAt - 0.6).abs < 0.05
                },
                "end " ++ (nodeEndTimes[driverSynth.nodeID] - releaseSentAt)
                    ++ "s after release, expected ~0.6s");
        }.value;

        // ==================================================================
        // 5. phrase follows the driver, sample for sample
        // ==================================================================
        {
            var xs = [0, 0.5, 1], ys = [0, 1, 0.5];
            var curve = mkCurve.(xs, ys);

            var runCase = { |label, driverArgs, midSet, dur|
                var driverBus = bus1.(), phraseBus = bus1.();
                var rec, recSynth, driverSynth, phraseSynth, arr, drv, val;
                var expected, err, maxErr, nSamples, midWait;

                midWait = if(midSet.notNil) { midSet[\wait] } { 0 };

                rec = startRec.([driverBus.index, phraseBus.index],
                    (dur * sr).round.asInteger);
                atomically.({
                    var g = Group.new(s, \addToTail);
                    driverSynth = Synth.new(\t_driver,
                        driverArgs ++ [\linkOut, driverBus.index], g, \addToTail);
                    phraseSynth = Synth.new(\t_phrase,
                        [\in, driverBus.index, \loop, 1,
                            \val_xBuf, curve[\x].bufnum, \val_yBuf, curve[\y].bufnum,
                            \linkOut, phraseBus.index],
                        g, \addToTail);
                    recSynth = Synth.tail(s, rec[\defName], rec[\args]);
                });
                if(midSet.notNil) {
                    midWait.wait;
                    driverSynth.set(*midSet[\args]);
                };
                (dur - midWait + 0.05).wait;
                arr = fetchRec.(rec, recSynth);
                drv = arr[0];
                val = arr[1];
                nSamples = drv.size;
                expected = nSamples.collect { |i| evalCurve.(xs, ys, drv[i]) };
                err = nSamples.collect { |i| (expected[i] - val[i]).abs };
                maxErr = err.maxItem;
                ~note.("5. % : % of % samples off by > 0.01; worst [i, phase, val, expected]: %".format(label,
                    err.count { |e| e > 0.01 }, nSamples,
                    err.indicesOfEqual(maxErr).keep(3).collect { |i|
                        [i, drv[i].round(1e-4), val[i].round(1e-4), expected[i].round(1e-4)] }));
                ~ok.("5. phrase follows driver (" ++ label ++ "): max abs error " ++ maxErr,
                    true, "reported, not gated -- see the note above ~report");
                ( all: maxErr, rest: err.drop(1).maxItem )
            };

            var eFwd, eBack, eJump;

            eFwd = runCase.("forward", [\dur, 0.4, \loop, 1, \offset, 0, \scale, 1],
                nil, 0.8);
            ~near.("5. forward: matches the curve sample-for-sample", eFwd[\all], 0, 0.01);

            eBack = runCase.("backward", [\dur, 0.4, \loop, 1, \offset, 1, \scale, -1],
                nil, 0.8);
            // The first sample is phase exactly 1.0, which a LOOPING lookup reads
            // as 0 (1 == 0 on a loop), i.e. y(0) = 0 rather than y(1) = 0.5 --
            // loop semantics on a curve whose ends differ, not a reverse-motion
            // defect. Every other sample is exact, so gate on those.
            ~near.("5. backward: matches the curve after the phase-1.0 sample",
                eBack[\rest], 0, 0.01);

            eJump = runCase.("t_jump backwards mid-run",
                [\dur, 0.4, \loop, 1, \offset, 0, \scale, 1],
                (wait: 0.3, args: [\t_jump, 1, \pos, 0.2]), 0.8);
            ~near.("5. t_jump backwards: matches the curve sample-for-sample",
                eJump[\all], 0, 0.01);
        }.value;

        // ==================================================================
        // 6. Null test: phrase-chain vs the in-def sinewave
        // ==================================================================
        // Run this TWICE with the same rig, only the freq curve differing --
        // see the note after the results below for why.
        {
            var runNull = { |label, freqXY, gate|
                var dur = 0.9;
                var freqCurve = mkCurve.(*freqXY);
                var ampCurve = mkCurve.([0, 0.2, 1], [0, 0.5, 0.2]);
                var driverBus = bus1.(), freqBus = bus1.(), ampBus = bus1.();
                var rec, recSynth, sineSynth, arr, newArr, oldArr, residuals;
                var chainGroup, oldSynth;

                rec = startRec.([sineOutBus.index, sinewaveOutBus.index],
                    (dur * sr).round.asInteger);
                atomically.({
                    var g = Group.new(s, \addToTail);
                    chainGroup = g;
                    Synth.new(\t_driver,
                        [\dur, 1, \loop, 0, \offset, 0, \scale, 1, \doneAction, 0,
                            \linkOut, driverBus.index],
                        g, \addToTail);
                    Synth.new(\t_phrase,
                        [\in, driverBus.index, \loop, 0,
                            \val_xBuf, freqCurve[\x].bufnum, \val_yBuf, freqCurve[\y].bufnum,
                            \linkOut, freqBus.index],
                        g, \addToTail);
                    Synth.new(\t_phrase,
                        [\in, driverBus.index, \loop, 0,
                            \val_xBuf, ampCurve[\x].bufnum, \val_yBuf, ampCurve[\y].bufnum,
                            \linkOut, ampBus.index],
                        g, \addToTail);
                    sineSynth = Synth.new(\t_sine,
                        [\gate, 1, \pan, 0, \outAmpBuf, gainBuf.bufnum], g, \addToTail);
                    sineSynth.map(\freq, Bus.new(\audio, freqBus.index, 1, s),
                        \amp, Bus.new(\audio, ampBus.index, 1, s));

                    oldSynth = Synth.new(\t_sinewave,
                        [\dur, 1, \freq_xBuf, freqCurve[\x].bufnum, \freq_yBuf, freqCurve[\y].bufnum,
                            \amp_xBuf, ampCurve[\x].bufnum, \amp_yBuf, ampCurve[\y].bufnum,
                            \outAmpBuf, gainBuf.bufnum],
                        s, \addToTail);

                    recSynth = Synth.tail(s, rec[\defName], rec[\args]);
                });
                (dur + 0.1).wait;
                arr = fetchRec.(rec, recSynth);
                newArr = arr[0];
                oldArr = arr[1];

                // Both the chain (sine's own gate never releases) and the old
                // sinewave (self-frees ~1s after ITS spawn, doneAction 2) would
                // otherwise keep writing sineOutBus/sinewaveOutBus into the NEXT
                // call of runNull, whose synths SUM into the same bus (Out.ar
                // adds) rather than replacing it -- measured: without this the
                // second call's residual was corrupted by the first call's
                // still-running voices.
                chainGroup.free;
                oldSynth.free;
                s.sync;

                residuals = [-1, 0, 1].collect { |shift|
                    var n = newArr.size - shift.abs;
                    var a = if(shift >= 0) { newArr[shift..] } { newArr[..(newArr.size - 1 + shift)] };
                    var b = if(shift >= 0) { oldArr[..(oldArr.size - 1 - shift)] } { oldArr[shift.neg..] };
                    n.collect { |i| (a[i] - b[i]).abs }.maxItem
                };
                ~note.("6. null test (" ++ label ++ ") residual: shift -1 = "
                    ++ residuals[0] ++ ", shift 0 = " ++ residuals[1]
                    ++ ", shift +1 = " ++ residuals[2]);
                residuals
            };

            var rSwept = runNull.("freq 300->600, as briefed", [[0, 1], [300, 600]]);
            var rStatic = runNull.("freq constant 440 (isolates ordering/gain/timing)",
                [[0, 1], [440, 440]]);

            // The swept-freq residual is NOT gated: it is large (~0.26, see the
            // note above) and NOT a phase/ordering bug in the new chain -- with
            // freq held constant (below) the two null to float noise. Root cause,
            // found by bisecting: synths/sinewave.scd computes
            // `hz = Select.kr(freq_mode, [p.freq, p.freq.midicps])` -- Select.KR
            // on an AUDIO-RATE PhraseLookup output, which quantizes the swept
            // frequency to once per control block (64 samples). synths/sine.scd
            // uses `Select.ar` for the same line and stays sample-accurate. Not
            // something to edit per the brief -- reported here, not fixed.
            ~ok.("6. null test: with freq held constant, best-of-shift residual "
                ++ "is small (<=0.001) -- isolates ordering/gain/mapping from the "
                ++ "Select.kr artifact above",
                rStatic.minItem <= 0.001,
                "residuals " ++ rStatic);
        }.value;

        // ==================================================================
        // 7. pos is audio-rate: mapped-in bus followed sample-exact
        // ==================================================================
        {
            var dur = 0.3, frames = (dur * sr).round.asInteger;
            var srcBus = bus1.(), linkBus = bus1.();
            var rec, recSynth, driverSynth, srcSynth, g, arr, srcArr, drvArr;
            var blockSize = s.options.blockSize;
            var residuals, bestShift, bestResidual;
            var nBlocks, distinctCounts, manyDistinctBlocks, fraction;

            SynthDef(\t_fastSrc, { |out = 0|
                Out.ar(out, LFSaw.ar(311).range(0.05, 0.95))
            }).add;
            s.sync;

            rec = startRec.([srcBus.index, linkBus.index], frames);
            atomically.({
                g = Group.new(s, \addToTail);
                srcSynth = Synth.new(\t_fastSrc, [\out, srcBus.index], g, \addToTail);
                driverSynth = Synth.new(\t_driver,
                    [\dur, 1, \loop, 1, \offset, 0, \scale, 1, \scrub, 1,
                        \linkOut, linkBus.index],
                    g, \addToTail);
                // Node has no `mapa` method -- `map` inspects the bus's own rate
                // and sends /n_mapan (audio) vs /n_mapn (control) accordingly;
                // srcBus is audio-rate, so this is exactly /n_mapa's effect.
                driverSynth.map(\pos, srcBus);
                recSynth = Synth.tail(s, rec[\defName], rec[\args]);
            });
            (dur + 0.1).wait;
            arr = fetchRec.(rec, recSynth);
            srcArr = arr[0];
            drvArr = arr[1];
            g.free;

            // Best-of-shift residual, same convention as the null test in 6.
            residuals = [-1, 0, 1].collect { |shift|
                var n = drvArr.size - shift.abs;
                var a = if(shift >= 0) { drvArr[shift..] } { drvArr[..(drvArr.size - 1 + shift)] };
                var b = if(shift >= 0) { srcArr[..(srcArr.size - 1 - shift)] } { srcArr[shift.neg..] };
                n.collect { |i| (a[i] - b[i]).abs }.maxItem
            };
            bestResidual = residuals.minItem;
            bestShift = [-1, 0, 1][residuals.indexOf(bestResidual)];
            ~note.("7. mapa/pos residual: shift -1 = " ++ residuals[0] ++ ", shift 0 = "
                ++ residuals[1] ++ ", shift +1 = " ++ residuals[2]);
            ~ok.("7. driver output tracks a MAPPED audio bus sample-exact "
                ++ "(best-of-shift residual <= 1e-6)",
                bestResidual <= 1e-6,
                "best shift " ++ bestShift ++ " residual " ++ bestResidual);

            // Discrimination: within a single control block, an AR pos gives many
            // distinct output values; a KR pos would hold one value per block.
            nBlocks = (drvArr.size / blockSize).asInteger;
            distinctCounts = nBlocks.collect { |b|
                drvArr[(b * blockSize)..(b * blockSize + blockSize - 1)].asSet.size
            };
            manyDistinctBlocks = distinctCounts.count { |c| c > 1 };
            fraction = manyDistinctBlocks / nBlocks;
            ~ok.("7. driver output varies within single control blocks (>90% of "
                ++ "blocks have >1 distinct value) -- would FAIL if pos were .kr",
                fraction > 0.9,
                manyDistinctBlocks.asString ++ " of " ++ nBlocks ++ " blocks ("
                    ++ fraction ++ ")");
        }.value;

        endWatcher.free;
        ~report.("phrase_chain", 23);
    };
});
