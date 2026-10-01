/*
============================================================================
The bus map: a destination is a WIDTH, and nothing else.

`~sends` is a list of buses. Each says how wide it is -- as a number, or as a
FUNCTION resolved at pack time, because the helpers that answer "how wide is
the \main array" or "how wide is order 3" do not exist yet while the block is
being read.

What a bus CARRIES is not stated here. It is decided by whoever writes to it
(a ~renders entry, a ~hardware wrapper) and whoever reads it (a ~decoders
entry, a def's ~synthInputWrapper) -- so nothing here can disagree with
anything there, because nothing here restates it. That is the property this
file exists to hold onto.

Everything here is config-level, caught before a buffer is allocated or a def
compiled, because every number bakes into SynthDefs at build time.

The bug this whole shape exists to kill: the old wrapper wrote one
speaker-width signal to every send at a fixed spacing of 2, so a voice on a
4-channel array wrote its reverb send over buses 100..103 and the delay,
reading 102..103, got the back half of it. Section 2 asserts that overlap is
now impossible to declare.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var sends, renders;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        // ~chansOf resolves through ~speakerArray, so the venue has to be set
        // before a `chans:` function is evaluated at pack time.
        ~speakers = (
            main:  ( chans: 2 ),
            house: ( chans: 4, azim: [-135, -45, 45, 135] )
        );
        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: { ~chansOf.(\main) } ),
            ( name: \house,             chans: { ~chansOf.(\house) } ),
            ( name: \ambi,              chans: { ~hoaChans.(1) } ),
            ( name: \reverb,  bus: 100, chans: 2 ),
            ( name: \delay,             chans: 2 )
        ]);
        renders = ( voice: [ ( name: \encoded, method: \hoa, order: 1, to: \ambi ) ] );

        // ------------------------------------------------------------------
        // 0. `chans:` is a number OR a function, resolved at pack time
        // ------------------------------------------------------------------
        // The function is the point: ~speakers and ~panLib are not necessarily
        // loaded when the ~sends block is read, so a width that comes FROM one
        // of them cannot be a value yet.
        ~ok.("every width resolved, functions included",
            sends.collect { |d| d[\chans] } == [2, 4, 4, 2, 2],
            "the harness itself is wrong if this fails. got "
            ++ sends.collect { |d| d[\chans] });

        ~ok.("...and the widths lay the buses out",
            sends.collect { |d| d[\bus] } == [64, 66, 70, 100, 102],
            sends.collect { |d| d[\bus] }.asString);

        {
            var bad = { |map|
                var msg = nil;
                try { ~serverFramework.packSends(map) } { |e| msg = e.errorString };
                msg.asString
            };
            var noWidth, headless, unknownArray;

            noWidth = bad.([( name: \x, bus: 64 )]);
            ~ok.("a destination that says nothing about its width",
                noWidth.contains("no `chans`"), noWidth);

            headless = bad.([( name: \x, chans: 2 )]);
            ~ok.("a first destination with no bus has nothing to continue from",
                headless.contains("nothing for it to continue from"), headless);

            // The function is evaluated here, so a bad array name surfaces here
            // rather than as a nil width three checks later.
            unknownArray = bad.([( name: \x, bus: 64, chans: { ~chansOf.(\mian) } )]);
            ~ok.("a `chans:` function naming an array that does not exist",
                unknownArray.contains("no array called"), unknownArray);
        }.value;

        // ------------------------------------------------------------------
        // 1. `bus` is optional, and packing is idempotent
        // ------------------------------------------------------------------
        {
            var packed, repacked, reanchored;
            var buses = { |map| map.collect { |d| d[\bus] } };

            packed = ~serverFramework.packSends([
                ( name: \a, bus: 64, chans: 2 ),
                ( name: \b,          chans: 2 ),
                ( name: \c,          chans: 4 ),
                ( name: \d,          chans: 2 )
            ]);
            ~ok.("a destination with no bus starts where the previous one ended",
                buses.(packed) == [64, 66, 68, 72], buses.(packed).asString);
            ~ok.("...and an explicit bus stays exactly where it was written",
                (packed[0][\bus] == 64) and: { packed[0][\autoBus].isNil },
                "an anchor is not something to repack");

            // an anchor RE-BASES what follows -- that is how a group of
            // destinations gets its own region
            reanchored = ~serverFramework.packSends([
                ( name: \a, bus: 64,  chans: 2 ),
                ( name: \b,           chans: 2 ),
                ( name: \c, bus: 200, chans: 2 ),
                ( name: \d,           chans: 2 )
            ]);
            ~ok.("an explicit bus re-bases everything packed after it",
                buses.(reanchored) == [64, 66, 200, 202],
                buses.(reanchored).asString);

            // idempotent: a second ~bootServer.() must repack, not treat the
            // first pass's assignment as an anchor
            repacked = ~serverFramework.packSends(packed);
            ~ok.("re-packing an already-packed map is stable",
                buses.(repacked) == [64, 66, 68, 72], buses.(repacked).asString);

            packed[1][\chans] = 8;
            repacked = ~serverFramework.packSends(packed);
            ~ok.("...but a changed width DOES repack on the next boot",
                buses.(repacked) == [64, 66, 74, 78],
                "an auto-assigned bus must not survive as an anchor, or a"
                ++ " re-boot keeps the stale layout. got " ++ buses.(repacked));
        }.value;

        // ------------------------------------------------------------------
        // 2. validateSends -- checked before anything is built
        // ------------------------------------------------------------------
        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside an argument, so the result
        // of every `bad.(...)` lands in a variable before it is asserted on.
        {
            var bad = { |map|
                var msg = nil;
                try { ~serverFramework.validateSends(s,
                    ~serverFramework.packSends(map)) } { |e| msg = e.errorString };
                msg.asString
            };
            var good, overlap, inHardware, dupName, empty, zeroWide, aux;

            good = bad.(sends);
            ~ok.("the good map passes", good == "nil", "got " ++ good);

            overlap = bad.([
                ( name: \reverb, bus: 100, chans: 4 ),
                ( name: \delay,  bus: 102, chans: 2 )
            ]);
            ~ok.("overlapping bus ranges are caught",
                overlap.contains("overlaps"),
                "this exact overlap is what a 4-channel voice used to write."
                ++ " got " ++ overlap);

            // EVERY destination is private now: ~hardware owns the converter
            // channels in both directions, and its wrappers are the only synths
            // that name one.
            inHardware = bad.([( name: \x, bus: 0, chans: 2 )]);
            ~ok.("a destination inside the hardware range is caught",
                inHardware.contains("hardware range"),
                "the converter patch owns everything below. got " ++ inHardware);

            dupName = bad.([
                ( name: \main, bus: 64,  chans: 2 ),
                ( name: \main, bus: 100, chans: 2 )
            ]);
            ~ok.("two destinations with one name are caught",
                dupName.contains("two destinations"),
                "everything else addresses a bus by name. got " ++ dupName);

            zeroWide = bad.([( name: \x, bus: 64, chans: 0 )]);
            ~ok.("a width of zero is caught", zeroWide.contains("chans"), zeroWide);

            empty = bad.([]);
            ~ok.("an empty map is caught", empty.contains("~sends is empty"), empty);

            // the aux tap is gone; the flag must throw rather than be ignored
            aux = bad.([( name: \x, bus: 64, chans: 2, auxBus: true )]);
            ~ok.("a ~sends entry that still says auxBus: throws",
                aux.contains("auxBus") and: { aux.contains("sc_lib.send") }, aux);
        }.value;

        // ------------------------------------------------------------------
        // 3. validateRenders -- is every rendering attached to something real?
        // ------------------------------------------------------------------
        // ~renders is read while a SynthDef COMPILES, so a def that never loads
        // takes its renderings with it silently. Checked at boot instead.
        {
            var bad = { |rmap, list|
                var msg = nil;
                try { ~serverFramework.validateRenders(rmap, sends, list) }
                { |e| msg = e.errorString };
                msg.asString
            };
            var nowhere, dup, noName, orphans;

            // \direct throughout: every entry must say HOW it gets there, so
            // these cases have to be valid in that respect to reach the fault
            // each one is actually about.
            nowhere = bad.(( voice: [( name: \a, method: \direct, to: \nowhere )] ),
                [\voice]);
            ~ok.("a rendering writing to a destination that does not exist",
                nowhere.contains("not a ~sends destination"), nowhere);

            dup = bad.(( voice: [( name: \a, method: \direct, to: \ambi ),
                                 ( name: \a, method: \direct, to: \mainOut )] ),
                [\voice]);
            ~ok.("two renderings of one def sharing a name",
                dup.contains("two renderings"),
                "the name is a gain slot, so the second would take the first"
                ++ " one's level. got " ++ dup);

            noName = bad.(( voice: [( method: \direct, to: \ambi )] ), [\voice]);
            ~ok.("a rendering that does not name itself",
                noName.contains("no `name`"), noName);

            {
                var noMethod = bad.(( voice: [( name: \a, to: \ambi )] ), [\voice]);
                ~ok.("...or say how it gets there",
                    noMethod.contains("no `method`"),
                    "caught at BOOT, from the config, rather than when the def"
                    ++ " happens to compile. got " ++ noMethod);
            }.value;

            {
                var badMethod = bad.(( voice: [( name: \a, method: \pan2,
                    to: \ambi )] ), [\voice]);
                ~ok.("...with a method that exists",
                    badMethod.contains("which is not one of"), badMethod);
            }.value;

            // WARNS rather than throwing: declaring the rendering before adding
            // the def to ~synths is a normal state while building.
            orphans = ~serverFramework.validateRenders(renders, sends, []);
            ~ok.("a def in ~renders that ~synths never builds is reported",
                orphans == [\voice], orphans.asString);
        }.value;

        // ------------------------------------------------------------------
        // 4. The Lua mirror is generated, not typed
        // ------------------------------------------------------------------
        // The slot list is NOT the ~sends list: it is every distinct ~renders
        // name. A bus has no slot of its own -- the renderings writing to it
        // each have one.
        {
            var path = PathName.tmp +/+ "test_send_map.lua";
            var text;
            // def_slots is OBSERVED, not derived -- routeRenders records what
            // each def actually fed as it compiled, so a def has to be BUILT
            // before the map can say anything about it.
            SynthDef(\voice, {
                ~serverFramework.routeRenders(sends, renders, ~speakers,
                    ( render: ( sig: DC.ar(0.1), pos: 0 ) ));
            }).add;
            ~serverFramework.writeSendMap(path, sends,
                ( reverb: ( id: 2000 ) ),
                ( mainDec: ( id: 2010, defName: \hoaDecode_mainDec ) ),
                renders, ( source: 1500, fx: 1600 ));
            text = File.readAllString(path);

            ~ok.("the map names every gain slot in order -- render names only",
                text.contains("[\"encoded\"] = 1")
                    and: { text.contains("[\"reverb\"] = 1").not },
                "outAmpBuf is indexed by POSITION -- one entry out of step and a"
                ++ " cue's level lands on the wrong rendering");
            ~ok.("...and reports the count mix() pads against",
                text.contains("total_slots = 1"), text);
            ~ok.("...and which slots each def can address, in slot order",
                text.contains("[\"voice\"] = { \"encoded\" }"),
                text);
            ~ok.("...and no auxBus field or send_defs list is exported",
                text.contains("auxBus").not and: { text.contains("send_defs").not },
                text);
            ~ok.("...and the group map, so Lua need not mirror those IDs",
                text.contains("[\"source\"] = 1500"), text);
            ~ok.("...and node IDs, including generated decoders",
                text.contains("[\"reverb\"] = { id = 2000")
                    and: { text.contains("[\"mainDec\"] = { id = 2010") });
            File.delete(path);
        }.value;

        ~report.("bus map", 29);
    };
});
