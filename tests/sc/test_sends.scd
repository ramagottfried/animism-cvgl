/*
============================================================================
The bus map: a destination is a WIDTH, and nothing else.

`~sends` is a list of buses. Each says how wide it is -- as a number, or as a
FUNCTION resolved at pack time, because the helpers that answer "how wide is
the \main array" or "how wide is order 3" do not exist yet while the block is
being read.

What a bus CARRIES is not stated here. It is decided by whoever writes to it
(a ~nodes entry, a ~hardware wrapper) and whoever reads it (a ~nodes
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
        var sends;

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

        // ------------------------------------------------------------------
        // 0. `chans:` is a number OR a function, resolved at pack time
        // ------------------------------------------------------------------
        // The function is the point: ~speakers and ~speakerLib are not necessarily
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
                aux.contains("auxBus") and: { aux.contains("send<W>") }, aux);
        }.value;

        // ------------------------------------------------------------------
        // 3. validateReaders -- is every destination read by something real?
        // ------------------------------------------------------------------
        // Reads CONFIG (~hardware.out, ~nodes `readsBus:` -- decoders included), not built
        // defs. WARNS and returns the unread names: declaring a send before
        // writing the fx that reads it is a normal state while building.
        {
            var unread = ~serverFramework.validateReaders(sends,
                [],
                ( out: [( readsBus: \mainOut, startCh: 0 )] ),
                ( fx: ( group: \fx, readsBus: [\reverb] ),
                  dec: ( group: \decode, readsBus: [\ambi] ) ));
            ~ok.("only the destinations nothing reads are reported (hardware and"
                ++ " ~nodes readers each count -- a decoder is a node)",
                unread.sort { |a, b| a <= b } == [\delay, \house], unread.asString);
            unread = ~serverFramework.validateReaders(sends, [], (), ());
            ~ok.("with no readers at all, every destination is reported",
                unread.size == sends.size, unread.asString);
        }.value;

        // ------------------------------------------------------------------
        // 3b. The removed forms THROW, naming what replaced them
        // ------------------------------------------------------------------
        {
            var msg = nil, outTable;
            try { ~serverFramework.packNodes(
                ( voice: ( group: \source, out: ( encoded: 0.5 ) ) )) }
            { |e| msg = e.errorString };
            outTable = msg.asString;
            ~ok.("a ~nodes entry with an `out:` level table throws, pointing at to:",
                outTable.contains("out:") and: { outTable.contains("to:") }
                    and: { outTable.contains("voice") }, outTable);
        }.value;

        // ------------------------------------------------------------------
        // 4. The Lua mirror is generated, not typed
        // ------------------------------------------------------------------
        // Sends, groups, node IDs (decoders are ordinary nodes), and the widths each
        // def announced as it compiled. There is NO slot map any more: no
        // slot_map / def_slots / total_slots, because there are no output gain
        // slots -- a level is the source's own amp or a send's.
        {
            var path = PathName.tmp +/+ "test_send_map.lua";
            var text, res;
            // out_widths is OBSERVED -- routeOffers records what each def offered
            // as it compiled, so a def has to be BUILT before the map says so.
            SynthDef(\voice, { |freq = 200, amp = 0.5|
                res = ~serverFramework.routeOffers(( out: DC.ar(0.1) ! 4 ), \voice);
            }).add;
            ~serverFramework.writeSendMap(path, sends,
                ( reverb: ( id: 2000 ), mainDec: ( id: 2010, readsBus: [ \ambi ], to: \house ) ),
                ( source: 1500, fx: 1600 ));
            text = File.readAllString(path);

            ~ok.("the map lists every destination with its bus and width",
                text.contains("{ name = \"house\", bus = 66, chans = 4 }")
                    and: { text.contains("{ name = \"reverb\", bus = 100, chans = 2 }") },
                text);
            ~ok.("...the def's observed output width",
                text.contains("[\"voice\"] = 4"), text);
            ~ok.("...and the def's control names (def_controls), for the chain's map check",
                text.contains("def_controls = {") and: { text.contains("\"amp\"") }
                    and: { text.contains("[\"voice\"] = { ") }, text);
            ~ok.("...and the group map, so Lua need not mirror those IDs",
                text.contains("[\"source\"] = 1500"), text);
            ~ok.("...and node IDs, decoders included (they are ordinary nodes)",
                text.contains("[\"reverb\"] = { id = 2000")
                    and: { text.contains("[\"mainDec\"] = { id = 2010") });
            ~ok.("...a node's readsBus (was reads) and the linkCopy widths are exported",
                text.contains("readsBus = { \"ambi\" }") and: { text.contains(" reads = ").not }
                    and: { text.contains("link_copy_widths = {") }, text);
            ~ok.("...and NO slot map, def_slots, total_slots, auxBus or send_defs",
                [ "slot_map", "def_slots", "total_slots", "auxBus", "send_defs" ]
                    .every { |k| text.contains(k).not }, text);
            File.delete(path);
        }.value;

        ~report.("bus map", 27);
    };
});
