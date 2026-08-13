/*
============================================================================
The output contract: typed destinations, and the bus map that describes them.

`~sends` is a list of destinations, each declaring the ONE thing it accepts --
\mono or \stereo (unrendered source taps, what an fx input wants) or the name of
a ~speakers array / a B-format bus. A voice offers an Event of what it produced, keyed by what it
produced it FOR, and ~serverFramework.routeOutput matches the two by NAME.

Matching by name rather than by width is the point, and section 2 is what makes
that concrete: a 2-channel signal rendered for \main and a 2-channel signal
rendered for \front are not interchangeable, and a reverb wants neither.

Almost everything here is a BUILD-time property -- the wrapper runs while a
SynthDef compiles -- so this file asserts on what building a def does, not on
what comes out of a bus. That is deliberate: the errors exist precisely so that
nothing has to be diagnosed by ear later. probe_audio_chain.scd measures the
levels; this measures the contract.

The bug this whole shape exists to kill: the old wrapper wrote one
speaker-width signal to every send at a fixed spacing of 2, so a voice on a
4-channel array wrote its reverb send over buses 100..103 and the delay, reading
102..103, got the back half of it. Section 3 asserts that overlap is now
impossible to declare.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var n = 0, build, buildErr, sends, speakers;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        speakers = (
            main:  ( channels: 2 ),
            front: ( channels: 2 ),
            house: ( channels: 4, azim: [-135, -45, 45, 135] )
        );
        sends = [
            ( name: \main,   bus: 0,   accepts: \main,     chans: 2 ),
            ( name: \reverb, bus: 100, accepts: \stereo,   chans: 2 ),
            ( name: \delay,  bus: 102, accepts: \mono,     chans: 2 ),
            ( name: \house,  bus: 200, accepts: \house,    chans: 4 ),
            ( name: \ambi,   bus: 300, accepts: \hoa,      hoaOrder: 1 )
        ];
        // An ambisonic destination has its `chans` DERIVED from hoaOrder, so
        // the fixture is packed exactly as ~bootServer packs ~sends. Skipping
        // this leaves `chans` nil and every width check downstream comparing
        // against it -- which routeOutput now names rather than failing as
        // "binary operator '>' failed".
        ~serverFramework.packSends(sends);

        // Build a SynthDef whose body is just the wrapper, and report which
        // destinations it fed -- routeOutput returns exactly that. Errors are
        // caught so a rejected offer is an assertion rather than a dead file.
        build = { |offers, map|
            var fed = nil, nm = ("__sd" ++ n).asSymbol;
            n = n + 1;
            SynthDef(nm, {
                fed = ~serverFramework.routeOutput(map ? sends, offers.value);
            }).add;
            fed
        };
        buildErr = { |offers, map|
            var msg = nil, nm = ("__se" ++ n).asSymbol;
            n = n + 1;
            try {
                SynthDef(nm, { ~serverFramework.routeOutput(map ? sends, offers.value) }).add;
            } { |e| msg = e.errorString };
            msg
        };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        ~ok.("a def offering everything feeds every destination",
            build.({ (
                mono:     DC.ar(0.1),
                main:     [DC.ar(0.1), DC.ar(0.1)],
                house:    DC.ar(0.1) ! 4,
                hoa:      DC.ar(0.1) ! 4
            ) }) == [\main, \reverb, \delay, \house, \ambi],
            "the harness itself is wrong if this fails");

        // ------------------------------------------------------------------
        // 0b. B-format TRUNCATES to a lower order, and only downward
        // ------------------------------------------------------------------
        // ACN is order-nested: channel 0 is W, 1..3 first order, 4..8 second,
        // 9..15 third -- so the first 4 channels of an order-3 signal ARE the
        // order-1 signal. Measured against spaudiopy at 0.0 difference, which
        // is what lets one encode feed effect sends at several orders.
        {
            var map, fed, tooNarrow;
            map = ~serverFramework.packSends([
                ( name: \ambi,     bus: 300, accepts: \hoa, hoaOrder: 3 ),
                ( name: \ambiVerb,           accepts: \hoa, hoaOrder: 1 )
            ]);
            fed = build.({ ( hoa: DC.ar(0.1) ! 16 ) }, map);
            ~ok.("one order-3 offer feeds an order-3 AND an order-1 destination",
                fed == [\ambi, \ambiVerb],
                "the order-1 send takes the first 4 harmonics. got " ++ fed);

            tooNarrow = buildErr.({ ( hoa: DC.ar(0.1) ! 4 ) },
                [( name: \ambi, bus: 300, accepts: \hoa, hoaOrder: 3, chans: 16 )]);
            ~ok.("an order-1 offer into an order-3 destination is refused",
                tooNarrow.contains("truncates DOWN"),
                "harmonics cannot be invented. got " ++ tooNarrow);
        }.value;

        // ------------------------------------------------------------------
        // 1. \mono is a different KIND, not a narrower speaker feed
        // ------------------------------------------------------------------
        ~ok.("a mono offer feeds the fx sends and nothing else",
            build.({ ( mono: DC.ar(0.1) ) }) == [\reverb, \delay]);

        ~ok.("...and a rendered offer feeds its array and NOT the fx",
            build.({ ( main: [DC.ar(0.1), DC.ar(0.1)] ) }) == [\main],
            "a reverb has no use for a signal already panned to speakers");

        ~ok.("one mono channel fills a wider fx input",
            build.({ ( mono: DC.ar(0.1) ) }).includes(\reverb),
            "In.ar(100, 2) would otherwise read silence on 101");

        // ------------------------------------------------------------------
        // 1b. \stereo -- the same KIND as \mono, at two widths
        // ------------------------------------------------------------------
        ~ok.("a \\stereo destination prefers a real pair when the def has one",
            build.({ ( mono: DC.ar(0.1), stereo: [DC.ar(0.1), DC.ar(0.2)] ) })
                == [\reverb, \delay],
            "sineSlider's two detuned oscillators reach FreeVerb2 decorrelated"
            ++ " rather than as dual mono");

        ~ok.("...and falls back to the mono tap when it does not",
            build.({ ( mono: DC.ar(0.1) ) }).includes(\reverb),
            "a genuinely mono def needs no special case");

        ~ok.("a \\mono destination does NOT take a stereo offer",
            build.({ ( stereo: [DC.ar(0.1), DC.ar(0.2)] ) }) == [\reverb],
            "\\delay accepts \\mono; summing the pair down would be a silent"
            ++ " decision made in the wrong place");

        {
            var wrongWidth = buildErr.({ ( stereo: DC.ar(0.1) ! 3 ) }).asString;
            ~ok.("a 3-channel \\stereo offer is rejected",
                wrongWidth.contains("3 channels"), wrongWidth);
        }.value;

        // ------------------------------------------------------------------
        // 2. The array NAME is the type -- equal widths are not enough
        // ------------------------------------------------------------------
        ~ok.("\\main and \\front are both 2 wide and still not interchangeable",
            build.({ ( front: [DC.ar(0.1), DC.ar(0.1)] ) },
                sends ++ [( name: \frontOut, bus: 400, accepts: \front, chans: 2 )])
                == [\frontOut],
            "a signal panned for one array must not reach another's buses");

        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside one of its arguments, so
        // `~ok.(name, tryHelper.({...}).contains(...))` can silently never call
        // ~ok at all. See the note above ~report in lib/harness.scd, and the
        // expected count passed to ~report at the end of this file.
        {
            var noDest, typo, tooWide;

            noDest = buildErr.({ ( subs: [DC.ar(0.1), DC.ar(0.1)] ) }).asString;
            ~ok.("a def whose array has no destination is REJECTED, not silent",
                noDest.contains("no destination"),
                "compiling, playing and going nowhere is the expensive failure."
                ++ " got " ++ noDest);

            typo = buildErr.({ ( mian: DC.ar(0.1) ) }).asString;
            ~ok.("a misspelled offer key is rejected too",
                typo.contains("no destination"), typo);

            tooWide = buildErr.({ ( main: DC.ar(0.1) ! 4 ) }).asString;
            ~ok.("a wrong-width offer names both sides",
                tooWide.contains("4 channels"),
                "4 channels offered for a 2-wide destination. got " ++ tooWide);
        }.value;

        ~ok.("a def offering nothing at all warns rather than compiling quietly",
            build.({ ( ) }) == []);

        // ------------------------------------------------------------------
        // 3. validateSends -- the bus map, checked before anything is built
        // ------------------------------------------------------------------
        // Each of these is a map that USED to be expressible and produce a
        // wrong sound rather than an error.
        // Same sequencing rule as above: the result of every `bad.(...)` lands
        // in a variable before it is asserted on.
        {
            var bad = { |map|
                var msg = nil;
                try { ~serverFramework.validateSends(s, map, speakers) }
                { |e| msg = e.errorString };
                msg.asString
            };
            var good, overlap, wrongArrayWidth, hoaNoOrder, orderNotHoa;
            var unknownAccepts, inHardware, pastOutputs, dupName, empty;

            good = bad.(sends);
            ~ok.("the good map passes", good == "nil", "got " ++ good);

            overlap = bad.([
                ( name: \reverb, bus: 100, accepts: \mono, chans: 4 ),
                ( name: \delay,  bus: 102, accepts: \mono, chans: 2 )
            ]);
            ~ok.("overlapping bus ranges are caught",
                overlap.contains("overlaps"),
                "this exact overlap is what a 4-channel voice used to write."
                ++ " got " ++ overlap);

            wrongArrayWidth = bad.([( name: \house, bus: 200, accepts: \house, chans: 2 )]);
            ~ok.("a width that disagrees with its array is caught",
                wrongArrayWidth.contains("4 wide"),
                "~speakers[\\house] declares 4. got " ++ wrongArrayWidth);

            // An ambisonic destination is declared by \hoa PLUS hoaOrder, and
            // the half that is missing is always the half that sets the width.
            hoaNoOrder = bad.([( name: \ambi, bus: 300, accepts: \hoa, chans: 4 )]);
            ~ok.("\\hoa without hoaOrder is caught",
                hoaNoOrder.contains("hoaOrder"),
                "its width would be undefined. got " ++ hoaNoOrder);

            orderNotHoa = bad.([( name: \x, bus: 300, accepts: \mono, chans: 2, hoaOrder: 1 )]);
            ~ok.("hoaOrder on a destination that is not \\hoa is caught",
                orderNotHoa.contains("not"),
                "only an ambisonic destination has an order. got " ++ orderNotHoa);

            unknownAccepts = bad.([( name: \x, bus: 200, accepts: \nowhere, chans: 2 )]);
            ~ok.("an accepts naming nothing is caught",
                unknownAccepts.contains("not \\mono, \\stereo or"), unknownAccepts);

            inHardware = bad.([( name: \reverb, bus: 2, accepts: \mono, chans: 2 )]);
            ~ok.("a private destination inside the hardware range is caught",
                inHardware.contains("hardware range"),
                "bus 2 is a hardware input here, written every block. got "
                ++ inHardware);

            pastOutputs = bad.([( name: \house, bus: 0, accepts: \house, chans: 4 )]);
            ~ok.("a speaker array running past the hardware outs is caught",
                pastOutputs.contains("hardware output"),
                "4 channels on a 2-output device. got " ++ pastOutputs);

            dupName = bad.([
                ( name: \main, bus: 0,   accepts: \main, chans: 2 ),
                ( name: \main, bus: 100, accepts: \mono, chans: 2 )
            ]);
            ~ok.("two destinations with one name are caught",
                dupName.contains("two destinations"),
                "Lua addresses a send by name. got " ++ dupName);

            empty = bad.([]);
            ~ok.("an empty map is caught", empty.contains("~sends is empty"), empty);
        }.value;

        // ------------------------------------------------------------------
        // 3b. packSends -- `bus` is optional, and derived from the widths
        // ------------------------------------------------------------------
        {
            var packed, repacked, reanchored, wide, headless, hoaPacked, restated;
            var buses = { |map| map.collect { |d| d[\bus] } };

            packed = ~serverFramework.packSends([
                ( name: \main,   bus: 0,   accepts: \main,     chans: 2 ),
                ( name: \reverb, bus: 100, accepts: \stereo,   chans: 2 ),
                ( name: \delay,            accepts: \mono,     chans: 2 ),
                ( name: \ambi,             accepts: \hoa,      hoaOrder: 1 )
            ]);
            ~ok.("a destination with no bus starts where the previous one ended",
                buses.(packed) == [0, 100, 102, 104],
                "got " ++ buses.(packed));
            ~ok.("...and an explicit bus stays exactly where it was written",
                (packed[1][\bus] == 100) and: { packed[1][\autoBus].isNil },
                "an anchor is not something to repack");

            // the point of the whole thing: change one width, everything after
            // it moves, and nothing had to be hand-edited
            wide = ~serverFramework.packSends([
                ( name: \main,   bus: 0,   accepts: \main,   chans: 2 ),
                ( name: \reverb, bus: 100, accepts: \stereo, chans: 2 ),
                ( name: \house,            accepts: \house,  chans: 4 ),
                ( name: \delay,            accepts: \mono,   chans: 2 )
            ]);
            ~ok.("a wider destination pushes everything after it along",
                buses.(wide) == [0, 100, 102, 106],
                "got " ++ buses.(wide));

            // An ambisonic destination declares hoaOrder and its width is
            // DERIVED, so the number that decides the bus layout cannot
            // disagree with the number that decides the harmonic count.
            hoaPacked = ~serverFramework.packSends([
                ( name: \main,     bus: 0, accepts: \main, chans: 2 ),
                ( name: \ambi,             accepts: \hoa,  hoaOrder: 3 ),
                ( name: \ambiVerb,         accepts: \hoa,  hoaOrder: 1 ),
                ( name: \tail,             accepts: \mono, chans: 2 )
            ]);
            ~ok.("hoaOrder derives chans -- 3 -> 16, 1 -> 4",
                hoaPacked.collect { |d| d[\chans] } == [2, 16, 4, 2],
                "got " ++ hoaPacked.collect { |d| d[\chans] });
            ~ok.("...and the derived widths lay the buses out",
                buses.(hoaPacked) == [0, 2, 18, 22],
                "got " ++ buses.(hoaPacked));

            restated = nil;
            try { ~serverFramework.packSends([
                ( name: \x, bus: 0, accepts: \hoa, hoaOrder: 1, chans: 9 )]) }
            { |e| restated = e.errorString };
            ~ok.("restating chans on an ambisonic destination is caught",
                restated.asString.contains("derived"),
                "9 is not (1+1)^2. got " ++ restated);

            // an anchor RE-BASES what follows -- that is how a group of
            // destinations gets its own region
            reanchored = ~serverFramework.packSends([
                ( name: \a,               accepts: \mono, chans: 2 ),
                ( name: \b,               accepts: \mono, chans: 2 ),
                ( name: \anchor, bus: 200, accepts: \mono, chans: 2 ),
                ( name: \c,               accepts: \mono, chans: 2 )
            ].addFirst(( name: \head, bus: 100, accepts: \mono, chans: 2 )));
            ~ok.("an explicit bus re-bases everything packed after it",
                buses.(reanchored) == [100, 102, 104, 200, 202],
                "got " ++ buses.(reanchored));

            // idempotent: a second ~bootServer.() must repack, not treat the
            // first pass's assignment as an anchor
            repacked = ~serverFramework.packSends(packed);
            ~ok.("re-packing an already-packed map is stable",
                buses.(repacked) == [0, 100, 102, 104],
                "got " ++ buses.(repacked));

            packed[2][\chans] = 4;
            repacked = ~serverFramework.packSends(packed);
            ~ok.("...but a changed width DOES repack on the next boot",
                buses.(repacked) == [0, 100, 102, 106],
                "an auto-assigned bus must not survive as an anchor, or a"
                ++ " re-boot keeps the stale layout. got " ++ buses.(repacked));

            headless = "no error";
            try { ~serverFramework.packSends([( name: \x, accepts: \mono, chans: 2 )]) }
            { |e| headless = e.errorString };
            ~ok.("a first destination with no bus has nothing to continue from",
                headless.contains("nothing for it to continue from"), headless);
        }.value;

        // ------------------------------------------------------------------
        // 4. The Lua mirror is generated, not typed
        // ------------------------------------------------------------------
        {
            var path = PathName.tmp +/+ "test_send_map.lua";
            var text;
            ~serverFramework.writeSendMap(path, sends,
                ( reverb: ( id: 2000 ) ),
                ( mainDec: ( id: 2010, defName: \hoaDecode_mainDec ) ));
            text = File.readAllString(path);

            ~ok.("the send map names every destination in order",
                text.contains("[\"main\"] = 1") and: { text.contains("[\"ambi\"] = 5") },
                "auxAmpBuf is indexed by POSITION -- one entry out of step and a"
                ++ " cue's reverb level becomes its delay level");
            ~ok.("...and reports the count mix() pads against",
                text.contains("total_sends = 5"));
            ~ok.("...and carries node IDs, including generated decoders",
                text.contains("[\"reverb\"] = { id = 2000 }")
                    and: { text.contains("[\"mainDec\"] = { id = 2010") });
            File.delete(path);
        }.value;

        ~report.("output contract", 38);
    };
});
