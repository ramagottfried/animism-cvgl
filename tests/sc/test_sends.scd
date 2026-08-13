/*
============================================================================
The destination map: what each bus carries, and where it sits.

`~sends` is a list of destinations. Each says what it CARRIES, in one key, and
two of the three answers already contain its width:

    speakers: \main   feeds for that ~speakers array, as wide as the array
    hoaOrder: 3       B-format, (order+1)^2 harmonics
    chans: 2          a plain bus, which has to say

`inputMatrix: true` marks the buses every voice's dry tap feeds. WHICH signal
reaches a destination, and how it was placed, is ~renders -- test_renders.scd.
This file is the map itself: widths derived, buses packed, nothing overlapping,
and the Lua mirror generated rather than typed.

Everything here needs no audio, and most of it needs no server: these are
config-level errors, caught before a buffer is allocated or a def compiled,
because every number here bakes into SynthDefs at build time.

The bug this whole shape exists to kill: the old wrapper wrote one
speaker-width signal to every send at a fixed spacing of 2, so a voice on a
4-channel array wrote its reverb send over buses 100..103 and the delay, reading
102..103, got the back half of it. Section 2 asserts that overlap is now
impossible to declare.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 2;

s.waitForBoot({
    fork {
        var sends, speakers, renders;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        speakers = (
            main:  ( channels: 2 ),
            front: ( channels: 2 ),
            house: ( channels: 4, azim: [-135, -45, 45, 135] )
        );
        sends = ~serverFramework.packSends([
            ( name: \main,   bus: 0,   speakers: \main ),
            ( name: \reverb, bus: 100, chans: 2, inputMatrix: true ),
            ( name: \delay,            chans: 2, inputMatrix: true ),
            ( name: \house,  bus: 200, speakers: \house ),
            ( name: \ambi,   bus: 300, hoaOrder: 1 )
        ], speakers);
        renders = (
            voice: [ ( name: \main, method: \hoa, to: \ambi ) ]
        );

        // ------------------------------------------------------------------
        // 0. Widths are DERIVED from what a destination carries
        // ------------------------------------------------------------------
        // So the number that decides the bus layout cannot disagree with the
        // number that decides the harmonic count or the speaker count.
        ~ok.("the good map passes and every width was derived",
            sends.collect { |d| d[\chans] } == [2, 2, 2, 4, 4],
            "the harness itself is wrong if this fails. got "
            ++ sends.collect { |d| d[\chans] });

        {
            var bad = { |map|
                var msg = nil;
                try { ~serverFramework.packSends(map, speakers) }
                { |e| msg = e.errorString };
                msg.asString
            };
            var unknownArray, restated, bothKinds, noWidth, headless;

            unknownArray = bad.([( name: \x, bus: 0, speakers: \mian )]);
            ~ok.("a destination naming an array ~speakers does not define",
                unknownArray.contains("~speakers does not define"), unknownArray);

            restated = bad.([( name: \x, bus: 0, speakers: \house, chans: 2 )]);
            ~ok.("restating a width the array already decides",
                restated.contains("already decided"),
                "~speakers[\\house] declares 4. got " ++ restated);

            bothKinds = bad.([( name: \x, bus: 0, speakers: \main, hoaOrder: 1 )]);
            ~ok.("carrying both speaker feeds and B-format",
                bothKinds.contains("carries ONE thing"),
                "a decoder is what turns the second into the first. got "
                ++ bothKinds);

            noWidth = bad.([( name: \x, bus: 0 )]);
            ~ok.("a destination that says nothing about its width",
                noWidth.contains("no width"), noWidth);

            headless = bad.([( name: \x, chans: 2 )]);
            ~ok.("a first destination with no bus has nothing to continue from",
                headless.contains("nothing for it to continue from"), headless);
        }.value;

        // ------------------------------------------------------------------
        // 1. `bus` is optional, and packing is idempotent
        // ------------------------------------------------------------------
        {
            var packed, repacked, reanchored, wide, hoaPacked;
            var buses = { |map| map.collect { |d| d[\bus] } };

            packed = ~serverFramework.packSends([
                ( name: \main,   bus: 0,   speakers: \main ),
                ( name: \reverb, bus: 100, chans: 2, inputMatrix: true ),
                ( name: \delay,            chans: 2, inputMatrix: true ),
                ( name: \ambi,             hoaOrder: 1 )
            ], speakers);
            ~ok.("a destination with no bus starts where the previous one ended",
                buses.(packed) == [0, 100, 102, 104], buses.(packed).asString);
            ~ok.("...and an explicit bus stays exactly where it was written",
                (packed[1][\bus] == 100) and: { packed[1][\autoBus].isNil },
                "an anchor is not something to repack");

            // the point of the whole thing: change one width, everything after
            // it moves, and nothing had to be hand-edited
            wide = ~serverFramework.packSends([
                ( name: \main,   bus: 0,   speakers: \main ),
                ( name: \reverb, bus: 100, chans: 2, inputMatrix: true ),
                ( name: \house,            speakers: \house ),
                ( name: \delay,            chans: 2, inputMatrix: true )
            ], speakers);
            ~ok.("a wider destination pushes everything after it along",
                buses.(wide) == [0, 100, 102, 106], buses.(wide).asString);

            hoaPacked = ~serverFramework.packSends([
                ( name: \main,     bus: 0, speakers: \main ),
                ( name: \ambi,             hoaOrder: 3 ),
                ( name: \tail,             chans: 2 )
            ], speakers);
            ~ok.("hoaOrder derives chans -- 3 -> 16",
                hoaPacked.collect { |d| d[\chans] } == [2, 16, 2],
                hoaPacked.collect { |d| d[\chans] }.asString);
            ~ok.("...and the derived widths lay the buses out",
                buses.(hoaPacked) == [0, 2, 18], buses.(hoaPacked).asString);

            // an anchor RE-BASES what follows -- that is how a group of
            // destinations gets its own region
            reanchored = ~serverFramework.packSends([
                ( name: \head,   bus: 100, chans: 2 ),
                ( name: \a,                chans: 2 ),
                ( name: \b,                chans: 2 ),
                ( name: \anchor, bus: 200, chans: 2 ),
                ( name: \c,                chans: 2 )
            ], speakers);
            ~ok.("an explicit bus re-bases everything packed after it",
                buses.(reanchored) == [100, 102, 104, 200, 202],
                buses.(reanchored).asString);

            // idempotent: a second ~bootServer.() must repack, not treat the
            // first pass's assignment as an anchor
            repacked = ~serverFramework.packSends(packed, speakers);
            ~ok.("re-packing an already-packed map is stable",
                buses.(repacked) == [0, 100, 102, 104], buses.(repacked).asString);

            packed[2][\chans] = 4;
            repacked = ~serverFramework.packSends(packed, speakers);
            ~ok.("...but a changed width DOES repack on the next boot",
                buses.(repacked) == [0, 100, 102, 106],
                "an auto-assigned bus must not survive as an anchor, or a"
                ++ " re-boot keeps the stale layout. got " ++ buses.(repacked));
        }.value;

        // ------------------------------------------------------------------
        // 2. validateSends -- the map, checked before anything is built
        // ------------------------------------------------------------------
        // Each of these is a map that USED to be expressible and produce a
        // wrong sound rather than an error. Sequenced, never nested: sclang
        // discards a pending call frame when an exception is thrown and caught
        // deep inside an argument, so the result of every `bad.(...)` lands in a
        // variable before it is asserted on.
        {
            var bad = { |map|
                var msg = nil;
                try { ~serverFramework.validateSends(s,
                    ~serverFramework.packSends(map, speakers)) }
                { |e| msg = e.errorString };
                msg.asString
            };
            var good, overlap, matrixOnRendered, inHardware, pastOutputs, dupName;
            var empty;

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

            // A matrix bus takes every voice's UNPLACED tap, which is the one
            // thing a speaker array or a B-format bus must never receive.
            matrixOnRendered = bad.([
                ( name: \x, bus: 0, speakers: \main, inputMatrix: true )
            ]);
            ~ok.("inputMatrix on a rendered destination is caught",
                matrixOnRendered.contains("Drop one"), matrixOnRendered);

            inHardware = bad.([( name: \reverb, bus: 2, chans: 2 )]);
            ~ok.("a private destination inside the hardware range is caught",
                inHardware.contains("hardware range"),
                "bus 2 is a hardware input here, written every block. got "
                ++ inHardware);

            pastOutputs = bad.([( name: \house, bus: 0, speakers: \house )]);
            ~ok.("a speaker array running past the hardware outs is caught",
                pastOutputs.contains("hardware output"),
                "4 channels on a 2-output device. got " ++ pastOutputs);

            dupName = bad.([
                ( name: \main, bus: 0,   speakers: \main ),
                ( name: \main, bus: 100, chans: 2 )
            ]);
            ~ok.("two destinations with one name are caught",
                dupName.contains("two destinations"),
                "Lua addresses a slot by name. got " ++ dupName);

            empty = bad.([]);
            ~ok.("an empty map is caught", empty.contains("~sends is empty"), empty);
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

            nowhere = bad.(( voice: [( name: \main, to: \nowhere )] ), [\voice]);
            ~ok.("a rendering writing to a destination that does not exist",
                nowhere.contains("not a ~sends destination"), nowhere);

            dup = bad.(( voice: [( name: \a, to: \ambi ), ( name: \a, to: \main )] ),
                [\voice]);
            ~ok.("two renderings of one def sharing a name",
                dup.contains("two renderings"),
                "the name is a gain slot, so the second would take the first"
                ++ " one's level. got " ++ dup);

            noName = bad.(( voice: [( to: \ambi )] ), [\voice]);
            ~ok.("a rendering that does not name itself",
                noName.contains("no `name`"), noName);

            // WARNS rather than throwing: declaring the rendering before adding
            // the def to ~synthList is a normal state while building.
            orphans = ~serverFramework.validateRenders(renders, sends, []);
            ~ok.("a def in ~renders that ~synthList never loads is reported",
                orphans == [\voice], orphans.asString);
        }.value;

        // ------------------------------------------------------------------
        // 4. The Lua mirror is generated, not typed
        // ------------------------------------------------------------------
        // The slot list is NOT the ~sends list: it is the inputMatrix
        // destinations plus every distinct ~renders name. \main and \ambi
        // receive only placed signals, so neither has a slot of its own.
        {
            var path = PathName.tmp +/+ "test_send_map.lua";
            var text;
            ~serverFramework.writeSendMap(path, sends,
                ( reverb: ( id: 2000 ) ),
                ( mainDec: ( id: 2010, defName: \hoaDecode_mainDec ) ),
                renders);
            text = File.readAllString(path);

            ~ok.("the map names every gain slot in order",
                text.contains("[\"reverb\"] = 1")
                    and: { text.contains("[\"main\"] = 3") },
                "auxAmpBuf is indexed by POSITION -- one entry out of step and a"
                ++ " cue's reverb level becomes its delay level");
            ~ok.("...and reports the count mix() pads against",
                text.contains("total_slots = 3"), text);
            ~ok.("...and which slots each def can address",
                text.contains("[\"voice\"] = { \"main\", \"reverb\", \"delay\" }"),
                text);
            ~ok.("...and carries node IDs, including generated decoders",
                text.contains("[\"reverb\"] = { id = 2000 }")
                    and: { text.contains("[\"mainDec\"] = { id = 2010") });
            File.delete(path);
        }.value;

        ~report.("destination map", 29);
    };
});
