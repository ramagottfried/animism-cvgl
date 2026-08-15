/*
============================================================================
Runtime synth chains: private buses, one group, and a lifetime the audio
graph decides.

A cue assembles source -> distortion -> filter at spawn time. Three things
have to hold for that to be one logical unit rather than N voices that happen
to be playing:

  THE LINK IS PLUMBING, NOT A RENDERING. `\link` writes one private bus with
  no gain slot and no ~renders entry, and declares its own width because there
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
        var n = 0, build, buildErr, sends, renders;
        var ctlDefault, countIndex, ended, watcher;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/PhraseLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: 2 ),
            ( name: \reverb,  bus: 100, chans: 2, auxBus: true )
        ]);
        // \direct: this fixture's "source" is already shaped for the bus, so
        // there is nothing to place. `method:` is required on every entry.
        renders = (
            stage: [ ( name: \chainOut, method: \direct, to: \mainOut ) ]
        );

        // Build a def whose body is just the wrapper, under a given def NAME --
        // the name matters, because that is how routeRenders finds the def's
        // renderings. Returns what it fed.
        build = { |offers, defName|
            var fed = nil;
            n = n + 1;
            SynthDef(("__ch" ++ n).asSymbol, {
                fed = ~serverFramework.routeRenders(sends, renders, (),
                    offers.value, defName);
            });
            fed
        };
        // Sequenced, never nested at the call site: an exception two
        // Event-dispatch frames deep discards the pending ~ok call, and the
        // suite silently gets shorter instead of failing.
        buildErr = { |offers, defName|
            var msg = nil;
            n = n + 1;
            try {
                SynthDef(("__ce" ++ n).asSymbol, {
                    ~serverFramework.routeRenders(sends, renders, (),
                        offers.value, defName ? \stage);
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
        // How many UGens read an inAmpBuf lookup -- 0 means no gain applied.
        //
        // The Out.ar is load-bearing: SynthDef DROPS a UGen nothing consumes,
        // so a body that only returns its signal builds a def with no Index in
        // it whatever the code did, and every count here would be 0. Measured.
        countIndex = { |body|
            var def, idx;
            n = n + 1;
            def = SynthDef(("__ci" ++ n).asSymbol, { Out.ar(0, body.value) });
            idx = def.children.detect { |u| u.class == Index };
            // `? []` because not every child has inputs -- a Control's are nil,
            // and nil.includes takes the whole file down with it.
            if(idx.isNil) { 0 } {
                def.children.count { |u| (u.inputs ? []).includes(idx) }
            }
        };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        ~ok.("a def offering a render feeds it",
            build.({ ( render: ( sig: DC.ar(0.1) ) ) }, \stage)
                == ["chainOut->mainOut"],
            "the harness itself is wrong if this fails");

        // ------------------------------------------------------------------
        // 1. \link is an offer key, and it is plumbing
        // ------------------------------------------------------------------
        ~ok.("a def offering only a link feeds only that",
            build.({ ( link: ( sig: DC.ar(0.1), chans: 2 ) ) }, \noRenders)
                == ["link(2ch)"],
            "and needs no ~renders entry: a link is not a rendering");

        ~ok.("...and a def may offer a link ALONGSIDE its renderings",
            build.({ ( aux: DC.ar(0.1), render: ( sig: DC.ar(0.1) ),
                link: ( sig: DC.ar(0.1), chans: 2 ) ) }, \stage)
                == ["reverb", "chainOut->mainOut", "link(2ch)"],
            "which is what lets one def be a source, a middle stage or the end"
            ++ " of a chain, with a cue's mix{} deciding which you hear");

        ~ok.("a link takes NO gain slot",
            ~serverFramework.gainSlots(sends, renders).includes(\link).not,
            "a level between two halves of one instrument is not something a"
            ++ " cue should be able to set; the level belongs to the rendering");

        ~ok.("one link channel fills the declared width",
            build.({ ( link: ( sig: DC.ar(0.1), chans: 2 ) ) }, \noRenders)
                == ["link(2ch)"],
            "a mono stage must not need a `!2` at every call site");

        {
            var msg = buildErr.({ ( link: ( sig: DC.ar(0.1) ) ) }, \noRenders);
            ~ok.("a link with no chans throws", msg.contains("chans"), msg);
        }.value;

        {
            var msg = buildErr.({ ( link: ( chans: 2 ) ) }, \noRenders);
            ~ok.("a link with no sig throws", msg.contains("sig"), msg);
        }.value;

        {
            var msg = buildErr.({ ( link: ( sig: DC.ar(0.1) ! 3, chans: 2 ) ) },
                \noRenders);
            ~ok.("...and a mismatched link width throws",
                msg.contains("3 channels"),
                "a 3-channel write into a 2-channel slot runs into whatever"
                ++ " chain holds the next slot. " ++ msg);
        }.value;

        {
            var msg = buildErr.({ ( sideways: DC.ar(0.1) ) });
            ~ok.("an unknown offer key names all four",
                msg.contains("link"),
                "the message lists what IS accepted, so a typo is one read"
                ++ " away. " ++ msg);
        }.value;

        // ------------------------------------------------------------------
        // 2. Reading a private bus
        // ------------------------------------------------------------------
        // A NUMBER in `from:` is a bus, not a name. Nothing owns it permanently,
        // so the def states the width and no ~sends lookup happens at all.
        ~ok.("a numeric from: builds the `in` control at that default",
            ctlDefault.({ ~serverFramework.routeInput(sends,
                ( from: [-1], chans: 2 )) }, \in) == -1,
            "-1 is `not connected`; sc_lib.chain sets the real bus at spawn");

        ~ok.("a private bus takes NO inAmpBuf gain",
            countIndex.({ ~serverFramework.routeInput(sends,
                ( from: [-1], chans: 2 )) }) == 0,
            "the mirror image of the link having no gain slot");

        // One per channel: In.ar(bus, 2) is an array, so the multiply expands.
        ~ok.("...while a ~sends name still does",
            countIndex.({ ~serverFramework.routeInput(sends,
                ( from: [\reverb] )) }) > 0,
            "which is what makes the private-bus count above a property rather"
            ++ " than an artefact of counting");

        {
            var msg = nil;
            try {
                SynthDef(\__cn1, {
                    ~serverFramework.routeInput(sends, ( from: [-1] ))
                });
            } { |e| msg = e.errorString };
            ~ok.("a numeric from: with no chans throws",
                msg.asString.contains("chans"),
                "a ~sends name carries its own width; a private bus does not. "
                ++ msg.asString);
        }.value;

        {
            var before = ~serverFramework[\pulled];
            var after;
            ~serverFramework[\pulled] = IdentitySet.new;
            SynthDef(\__cn2, {
                ~serverFramework.routeInput(sends, ( from: [-1], chans: 2 ))
            });
            after = ~serverFramework[\pulled].isEmpty;
            ~serverFramework[\pulled] = before;
            ~ok.("reading a private bus marks no ~sends destination as read",
                after,
                "validateReaders is about ~sends destinations; a chain bus is"
                ++ " not one, and recording it would make an unread send look"
                ++ " read");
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
            // What distortStage relies on. Baking 14 into a def would make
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

        ~report.("chain", 24);
    };
});
