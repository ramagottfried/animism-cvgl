/*
============================================================================
Runtime synth chains: private buses, one group, and a lifetime the audio
graph decides.

A cue assembles source -> distortion -> filter at spawn time. Three things
have to hold for that to be one logical unit rather than N voices that happen
to be playing:

  THE LINK IS PLUMBING, NOT A RENDERING. `\link` writes one private bus with
  no gain slot, and declares its own width because there
  is no ~sends entry behind it to read one from.

  AN UNWIRED STAGE IS SILENT. Both ends default to bus -1, which is not a bus.
  Bus 0 is hardware output 0, so the alternative to clamping-and-muting is a
  stage auditioned on its own arriving at a speaker unplaced, or reading the
  main outs back into itself.

  FREEING THE GROUP FREES THE CHAIN, AND SAYS SO. Section 4 is the one that
  cost a measurement rather than a reading: the client side hands chain buses
  back on /n_end, so it matters that scsynth sends one per child AND one for
  the group itself -- both when the group is freed explicitly and when a
  stage's doneAction 14 frees it.

Sections 0-3 and 5 are build-time properties, like test_renders.scd. Section 4
needs a running server and the notification path.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.waitForBoot({
    fork {
        var n = 0, build, buildErr, sends;
        var ctlDefault, controlNames, countIndex, ended, watcher;

        "/Users/rgottfri/Documents/SuperCollider/lib/PhraseLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: 2 ),
            ( name: \reverb,  bus: 100, chans: 2 )
        ]);

        // Build a def whose body is just the output wrapper, under a unique
        // def NAME (routeOffers records the widths it announces under it).
        // Returns what the wrapper returned.
        build = { |offers|
            var fed = nil, name;
            n = n + 1;
            name = ("__ch" ++ n).asSymbol;
            SynthDef(name, {
                fed = ~serverFramework.routeOffers(offers.value, name);
            });
            [name, fed]
        };
        // Sequenced, never nested at the call site: an exception two
        // Event-dispatch frames deep discards the pending ~ok call, and the
        // suite silently gets shorter instead of failing.
        buildErr = { |offers|
            var msg = nil;
            n = n + 1;
            try {
                SynthDef(("__ce" ++ n).asSymbol, {
                    ~serverFramework.routeOffers(offers.value, ("__ce" ++ n).asSymbol);
                });
            } { |e| msg = e.errorString };
            msg.asString
        };
        // What a generated control DEFAULTS to, read off the built def.
        ctlDefault = { |body, name|
            var def, idx;
            n = n + 1;
            def = SynthDef(("__cd" ++ n).asSymbol, { body.value });
            idx = def.allControlNames.detectIndex { |c| c.name == name };
            if(idx.isNil) { nil } { def.allControlNames[idx].defaultValue }
        };
        // How many UGens read an Index lookup -- 0 means no gain applied.
        // The Out.ar is load-bearing: SynthDef DROPS a UGen nothing consumes, so
        // a body that only returns its signal builds a def with no Index in it
        // whatever the code did, and every count here would be 0. Measured.
        countIndex = { |body|
            var def, idx;
            n = n + 1;
            def = SynthDef(("__ci" ++ n).asSymbol, { Out.ar(0, body.value) });
            idx = def.children.detect { |u| u.class == Index };
            // `? []` because not every child has inputs -- a Control's are nil.
            if(idx.isNil) { 0 } {
                def.children.count { |u| (u.inputs ? []).includes(idx) }
            }
        };
        controlNames = { |body|
            var def;
            n = n + 1;
            def = SynthDef(("__cn" ++ n).asSymbol, { body.value });
            def.allControlNames.collect { |c| c.name }
        };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        {
            var res = build.({ ( out: DC.ar(0.1) ! 2 ) });
            ~ok.("a def offering out: feeds it, as wide as the signal",
                res[1] == 2 and: { ~serverFramework.outWidths[res[0]] == 2 },
                "the harness itself is wrong if this fails. got " ++ res);
        }.value;
        ~ok.("...and its `out` control defaults to -1, 'not connected'",
            ctlDefault.({ ~serverFramework.routeOffers(( out: DC.ar(0.1) ), \__ctl1) },
                \out) == -1,
            "bus 0 is hardware output 0; an unwired def must not reach it");

        // A named output, `<name>Out:`, beside `out:`: one more control, same linkWrite.
        ~ok.("out: alone still builds only the `out` control",
            controlNames.({ ~serverFramework.routeOffers(( out: DC.ar(0.1) ), \__cno1) })
                == [\out],
            "routeOffers must not add controls for a def with no named output");
        ~ok.("out: with doneOut: adds a doneOut control defaulting to -1",
            controlNames.({ ~serverFramework.routeOffers(( out: DC.ar(0.1), doneOut: DC.ar(1) ), \__cno2) })
                == [\out, \doneOut]
            and: { ctlDefault.({ ~serverFramework.routeOffers(
                ( out: DC.ar(0.1), doneOut: DC.ar(1) ), \__cno3) }, \doneOut) == -1 },
            "an unwired named output is muted like `out`");
        {
            var msg = buildErr.({ ( out: DC.ar(0.1), doneOut: DC.ar(1) ! 2 ) });
            ~ok.("a named output wider than 1 throws", msg.contains("one channel"), msg);
        }.value;

        // ------------------------------------------------------------------
        // 1. \link is an offer key, and it is plumbing
        // ------------------------------------------------------------------
        {
            var res = build.({ ( link: ( sig: DC.ar(0.1), chans: 2 ) ) });
            ~ok.("a def offering only a link feeds only that", res[1] == ["link(2ch)"],
                "got " ++ res);
        }.value;

        {
            var msg = buildErr.({ ( out: DC.ar(0.1), link: ( sig: DC.ar(0.1), chans: 2 ) ) });
            ~ok.("out: and link: TOGETHER throw -- out: is the whole contract",
                msg.contains("together with"), msg);
        }.value;

        ~ok.("a link takes NO gain slot and no gain buffer",
            controlNames.({ ~serverFramework.routeOffers(
                ( link: ( sig: DC.ar(0.1), chans: 2 ) ), \__lk1) })
                .includes(\gainSlot).not
            and: { controlNames.({ ~serverFramework.routeOffers(
                ( link: ( sig: DC.ar(0.1), chans: 2 ) ), \__lk2) })
                .includes(\outAmpBuf).not },
            "a level between two halves of one instrument is not something a"
            ++ " cue should be able to set");

        {
            var res = build.({ ( link: ( sig: DC.ar(0.1), chans: 2 ) ) });
            ~ok.("one link channel fills the declared width", res[1] == ["link(2ch)"],
                "a mono stage must not need a `!2` at every call site");
        }.value;

        {
            var msg = buildErr.({ ( link: ( sig: DC.ar(0.1) ) ) });
            ~ok.("a link with no chans throws", msg.contains("chans"), msg);
        }.value;

        {
            var msg = buildErr.({ ( link: ( chans: 2 ) ) });
            ~ok.("a link with no sig throws", msg.contains("sig"), msg);
        }.value;

        {
            var msg = buildErr.({ ( link: ( sig: DC.ar(0.1) ! 3, chans: 2 ) ) });
            ~ok.("...and a mismatched link width throws",
                msg.contains("3 channels"),
                "a 3-channel write into a 2-channel slot runs into whatever"
                ++ " chain holds the next slot. " ++ msg);
        }.value;

        {
            var msg = buildErr.({ ( sideways: DC.ar(0.1) ) });
            ~ok.("an unknown offer key names what IS accepted",
                msg.contains("link") and: { msg.contains("out:") }, msg);
        }.value;

        // The removed forms throw and name their replacement.
        {
            var msg = buildErr.({ ( render: ( sig: DC.ar(0.1) ) ) });
            ~ok.("a leftover `render:` offer throws and says: offer out: and use a pan body",
                msg.contains("gone") and: { msg.contains("out:") }
                    and: { msg.contains("panVbap") }, msg);
        }.value;
        {
            var msg = buildErr.({ ( aux: DC.ar(0.1) ) });
            ~ok.("a leftover `aux:` offer throws and says: offer out: and send<W>",
                msg.contains("aux") and: { msg.contains("send<W>") }, msg);
        }.value;

        // ------------------------------------------------------------------
        // 2. Reading a private bus
        // ------------------------------------------------------------------
        // `in:` is a COUNT of buses, not a name and not a number. Nothing owns
        // one permanently, so the def states the width and no ~sends lookup
        // happens at all. Input gain is gone: no inAmpBuf, no gainSlot.
        ~ok.("in: builds the `in` control at -1",
            ctlDefault.({ ~serverFramework.routeInput(
                ( in: 1, chans: 2 )) }, \in) == -1,
            "-1 is `not connected`; sc_lib.chain sets the real bus at spawn");

        ~ok.("a read takes NO inAmpBuf gain",
            countIndex.({ ~serverFramework.routeInput(
                ( in: 1, chans: 2 )) }) == 0
            and: { controlNames.({ ~serverFramework.routeInput(
                ( in: 1, chans: 2 )) }).includes(\inAmpBuf).not },
            "input gain is deleted; the level lives on the send node's amp");

        {
            var names = controlNames.({ ~serverFramework.routeInput(
                ( in: 2, chans: 2 )).sum });
            ~ok.("an `in: 2` def has `in` and `in2` controls and no inAmpBuf",
                names.includes(\in) and: { names.includes(\in2) }
                    and: { names.includes(\inAmpBuf).not }
                    and: { names.includes(\gainSlot).not },
                names.asString);
        }.value;

        {
            var msg = nil;
            try {
                SynthDef(\__cn1, {
                    ~serverFramework.routeInput(( in: 1 ))
                });
            } { |e| msg = e.errorString };
            ~ok.("in: with no chans throws",
                msg.asString.contains("chans"),
                "nothing in the def names a destination, so the width is the"
                ++ " def's to state. " ++ msg.asString);
        }.value;

        {
            var msg = nil;
            try {
                SynthDef(\__cn2, {
                    ~serverFramework.routeInput(( streams: 1, chans: 2 ))
                });
            } { |e| msg = e.errorString };
            ~ok.("`streams:` throws and says to write `in: N`",
                msg.asString.contains("in: N"), msg.asString);
        }.value;

        {
            var msg = nil;
            try {
                SynthDef(\__cn3, {
                    ~serverFramework.routeInput(( linkIn: 1, chans: 2 ))
                });
            } { |e| msg = e.errorString };
            ~ok.("`linkIn:` throws and says to write `in: N`",
                msg.asString.contains("in: N"), msg.asString);
        }.value;

        // ------------------------------------------------------------------
        // 3. The pool sits above everything ~sends claimed
        // ------------------------------------------------------------------
        {
            var pool = ~serverFramework.packChainBusPool(sends, 2, 8);
            var last = sends.collect { |d| d[\bus] + d[\chans] }.maxItem;
            ~ok.("the pool starts above the last ~sends destination",
                pool[\base] == last,
                "got " ++ pool[\base] ++ ", ~sends ends at " ++ last);
            ~ok.("...and reports the width and count it was asked for",
                (pool[\width] == 2) and: { pool[\count] == 8 },
                pool.asString);
        }.value;

        {
            var msg = nil;
            try { ~serverFramework.packChainBusPool(sends, 2, 4096, s) }
                { |e| msg = e.errorString };
            ~ok.("a pool past numAudioBusChannels throws",
                msg.asString.contains("numAudioBusChannels"),
                "a bus past the end does not exist -- In.ar/Out.ar on one is"
                ++ " silence, with nothing said anywhere. Unlike output"
                ++ " CHANNELS, where scsynth happily allocates past the device."
                ++ " " ++ msg.asString);
        }.value;

        // ------------------------------------------------------------------
        // 4. Freeing a group tells the client about EVERY node in it
        // ------------------------------------------------------------------
        // The whole client-side design rests on this: chain buses are owned by
        // the chain's GROUP and released in onNodeEnd, so if scsynth stayed
        // quiet about a cascade the pool would leak one slot per chain and
        // nothing would say why. Measured rather than assumed.
        ended = IdentitySet.new;
        watcher = OSCFunc({ |msg| ended.add(msg[1]) }, '/n_end', s.addr);

        SynthDef(\__chainHold, { Out.ar(0, DC.ar(0) * \amp.kr(0)) }).add;
        // doneAction 14 is Done.freeGroup: this synth's envelope ending frees
        // the group it sits in and every node with it. NOT 7 (freeSelfToHead,
        // which reaches only the nodes BEFORE it) and not 13 (freeAllInGroup,
        // which frees the siblings and leaves the group itself behind).
        SynthDef(\__chainEnder, {
            var e = EnvGen.ar(Env.linen(0.01, 0.05, 0.01), doneAction: 14);
            Out.ar(0, DC.ar(0) * e);
        }).add;
        s.sync;

        {
            var g, kids;
            // Cleared BEFORE anything is made, not after: sclang recycles node
            // IDs, so a stale ID from an earlier block is a false positive
            // waiting to happen.
            ended = IdentitySet.new;
            g = Group.new(s, \addToTail);
            s.sync;
            kids = 3.collect { Synth(\__chainHold, [], g) };
            s.sync;
            0.2.wait;
            g.free;
            0.5.wait;

            ~ok.("freeing a group reports /n_end for every child",
                kids.every { |k| ended.includes(k.nodeID) },
                "got " ++ ended.asArray.sort.asString ++ ", children were "
                ++ kids.collect { |k| k.nodeID }.asString);
            ~ok.("...and for the group node itself",
                ended.includes(g.nodeID),
                "which is what releases the chain's buses -- they are owned by"
                ++ " the group, not by a stage. got "
                ++ ended.asArray.sort.asString);
        }.value;

        {
            var g, kid, ender;
            ended = IdentitySet.new;
            g = Group.new(s, \addToTail);
            s.sync;
            kid = Synth(\__chainHold, [], g);
            ender = Synth(\__chainEnder, [], g, \addToTail);
            s.sync;
            0.6.wait;

            ~ok.("a stage's doneAction 14 frees the whole chain",
                ended.includes(kid.nodeID) and: { ended.includes(ender.nodeID) },
                "one stage's phrase ending is what ends a chain. got "
                ++ ended.asArray.sort.asString);
            ~ok.("...including the group, so the buses come back",
                ended.includes(g.nodeID),
                "13 (freeAllInGroup) would free the siblings and leave the"
                ++ " group behind; every chain would then leak a group and a"
                ++ " bus slot. got " ++ ended.asArray.sort.asString);
        }.value;

        watcher.free;

        // ------------------------------------------------------------------
        // 5. phrase() passes doneAction through
        // ------------------------------------------------------------------
        {
            // Takes a FUNCTION, not an Event. `\name.kr` needs
            // UGen.buildSynthDef to be set, and an Event written as an argument
            // is built before the callee runs -- so a literal cfg here would
            // evaluate \doneAction.kr(2) outside the SynthDef and die with
            // "Message 'addKr' not understood", which then hangs the file at the
            // harness timeout rather than failing. Measured.
            //
            // EnvGen's inputs are [gate, levelScale, levelBias, timeScale,
            // doneAction, ...envelope], so doneAction is index 4.
            var doneOf = { |cfgFunc|
                var def, env;
                n = n + 1;
                def = SynthDef(("__cp" ++ n).asSymbol, {
                    Out.ar(0, ~phraseLib.phrase(cfgFunc.value).gate * DC.ar(0));
                });
                env = def.children.detect { |u| u.class == EnvGen };
                env.inputs[4]
            };
            ~ok.("phrase defaults to doneAction 2",
                doneOf.({ ( dur: \dur ) }) == 2,
                "unchanged, so every existing def is unaffected");
            ~ok.("...and a chain stage can ask for 14",
                doneOf.({ ( dur: \dur, doneAction: 14 ) }) == 14,
                "Done.freeGroup -- the phrase ending takes the chain with it");
            // What a chain stage relies on. Baking 14 into a def would make
            // EVERY instance end its chain, so a three-stage chain would live
            // only as long as its shortest phrase and a fan-out would be killed
            // by whichever leaf finished first. EnvGen reads doneAction when the
            // envelope completes, so a control reaches it like a literal does.
            ~ok.("...or take it from a CONTROL, so the cue decides per stage",
                doneOf.({ ( dur: \dur, doneAction: \doneAction.kr(2) ) })
                    .isKindOf(OutputProxy),
                "which is what lets one def be a middle stage in one chain and"
                ++ " the thing that ends another");
        }.value;

        ~report.("chain", 31);
    };
});
