/*
============================================================================
The pull side: a def names the bus it reads.

    var sig = ~synthInputWrapper.value(( from: [\reverb] ));

Explicit ~sends names only -- no kind-based selection, because every real case
(the reverb, a one-shot filter, the hardware wrappers) names one bus.

Three properties, each of which costs a rehearsal to find by ear:

  THE BUS IS A CONTROL, THE WIDTH IS BAKED. `In.ar`'s numChannels must be a
  build-time literal; its bus may be a UGen and follows an /n_set live
  (measured, test_in_bus.scd). So a spawned filter is pointed at spawn time
  through the `in` control, and can be moved while running.

  GAINS MIRROR auxAmpBuf, default included. `inAmpBuf` reads bufnum 0 -- the
  zeroed null buffer -- until something sets it, and what sets it for a
  persistent node is its ~nodes entry: `in: ( reverb: 1.0 )`. A level belongs
  where the node is declared, not in a default that quietly makes an unset
  buffer audible.

  A PREFIX READ IS HOW LOWER ORDERS WORK. `order: 1` on an order-3 bus reads
  channels 0..3, because ACN is order-nested and encoding is linear -- which is
  why nothing truncates on write. Reading UP is refused.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 8;

s.waitForBoot({
    fork {
        var n = 0, sends, speakers, width, readErr, ctlDefault;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        speakers = ( main: ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ) );
        ~speakers = speakers;   // ~chansOf resolves through ~speakerArray
        // Widths only. The ambisonic bus says 16 and nothing else; "which order
        // is that" is derived by orderFromChans when a read asks for one.
        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: { ~chansOf.(\main) } ),
            ( name: \reverb,  bus: 100, chans: 2, auxBus: true ),
            ( name: \ambi,              chans: { ~hoaChans.(3) } )
        ]);

        // Build a def whose body is just the read, and report how many channels
        // came back -- that IS the baked width.
        width = { |offers|
            var got = nil;
            n = n + 1;
            SynthDef(("__in" ++ n).asSymbol, {
                got = ~serverFramework.routeInput(sends, offers.value).asArray.size;
                Out.ar(0, DC.ar(0));
            });
            got
        };
        readErr = { |offers|
            var msg = nil;
            n = n + 1;
            try {
                SynthDef(("__ie" ++ n).asSymbol, {
                    ~serverFramework.routeInput(sends, offers.value);
                    Out.ar(0, DC.ar(0));
                });
            } { |e| msg = e.errorString };
            msg.asString
        };
        ctlDefault = { |offers, ctlName|
            var desc, ctl, nm;
            n = n + 1;
            nm = ("__ic" ++ n).asSymbol;
            SynthDef(nm, {
                Out.ar(0, ~serverFramework.routeInput(sends, offers.value));
            }).add;
            desc = SynthDescLib.global[nm];
            ctl = desc.controls.detect { |c| c.name == ctlName };
            ctl !? { ctl.defaultValue }
        };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        ~ok.("a read with no width takes its destination's whole width",
            width.({ ( from: [\reverb] ) }) == 2,
            "the harness itself is wrong if this fails. got "
            ++ width.({ ( from: [\reverb] ) }));

        // ------------------------------------------------------------------
        // 1. The bus is a control, defaulting to the named destination
        // ------------------------------------------------------------------
        ~ok.("the read generates an `in` control at the destination's bus",
            ctlDefault.({ ( from: [\reverb] ) }, \in) == 100,
            "\\reverb is at bus 100. got "
            ++ ctlDefault.({ ( from: [\reverb] ) }, \in));

        ~ok.("...so a def names no bus NUMBER anywhere",
            ctlDefault.({ ( from: [\ambi] ) }, \in) == 102,
            "the same def shape reads a different bus purely from ~sends. got "
            ++ ctlDefault.({ ( from: [\ambi] ) }, \in));

        // ------------------------------------------------------------------
        // 2. A PREFIX read -- how a lower order works off a higher-order bus
        // ------------------------------------------------------------------
        // Nothing truncates on write: encoding is linear and buses sum, so
        // channels 0..3 of the order-3 bus already are the scene at order 1.
        ~ok.("the full ambisonic bus is 16 wide",
            width.({ ( from: [\ambi] ) }) == 16);

        ~ok.("order: 1 off it reads 4 -- a prefix, not a copy",
            width.({ ( from: [\ambi], order: 1 ) }) == 4,
            "(1+1)^2. got " ++ width.({ ( from: [\ambi], order: 1 ) }));

        ~ok.("chans: is the same prefix said non-ambisonically",
            width.({ ( from: [\ambi], chans: 9 ) }) == 9);

        // ------------------------------------------------------------------
        // 3. The gain buffer is the mirror of auxAmpBuf, with the same default
        // ------------------------------------------------------------------
        // Bufnum 0, the zeroed null buffer -- so a node that reads a bus has to
        // SAY what it should hear, in ~nodes: `in: ( reverb: 1.0 )`. That is
        // where a level belongs, and it is the same discipline the output side
        // already has, in the same place.
        {
            var deflt = ctlDefault.({ ( from: [\reverb] ) }, \inAmpBuf);
            ~ok.("inAmpBuf defaults to bufnum 0, as auxAmpBuf does",
                deflt == 0,
                "a reader declares its levels in ~nodes rather than having them"
                ++ " defaulted into existence here. got " ++ deflt);
        }.value;

        // ------------------------------------------------------------------
        // 4. Everything that can be wrong, caught while the def compiles
        // ------------------------------------------------------------------
        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside an argument. See ~report's
        // expected count at the end of this file.
        {
            var noFrom, badDest, both, notAmbi, tooHigh, tooWide, mixedWidth;

            noFrom = readErr.({ ( ) });
            ~ok.("a read that names no destination", noFrom.contains("no `from`"),
                noFrom);

            badDest = readErr.({ ( from: [\nowhere] ) });
            ~ok.("a destination that does not exist",
                badDest.contains("not a ~sends destination"), badDest);

            both = readErr.({ ( from: [\ambi], chans: 4, order: 1 ) });
            ~ok.("chans and order together are refused",
                both.contains("Keep one"),
                "order is the ambisonic spelling of a width. got " ++ both);

            notAmbi = readErr.({ ( from: [\reverb], order: 1 ) });
            ~ok.("an order on a bus whose width is no order at all",
                notAmbi.contains("not"),
                "2 channels is not (order+1)^2. got " ++ notAmbi);

            tooHigh = readErr.({ ( from: [\ambi], order: 5 ) });
            ~ok.("reading a bus at a HIGHER order than it carries",
                tooHigh.contains("inventing"),
                "ACN nests downward only. got " ++ tooHigh);

            tooWide = readErr.({ ( from: [\reverb], chans: 4 ) });
            ~ok.("reading more channels than the destination is wide",
                tooWide.contains("only 2 wide"),
                "In.ar would run into whatever sits next. got " ++ tooWide);

            mixedWidth = readErr.({ ( from: [\reverb, \ambi] ) });
            ~ok.("summing two destinations of different widths",
                mixedWidth.contains("agree in width"), mixedWidth);
        }.value;

        // ------------------------------------------------------------------
        // 5. validateReaders OBSERVES the defs rather than trusting the map
        // ------------------------------------------------------------------
        // There is no `reader:` annotation on a ~sends entry any more: routeInput
        // records what it read as each def compiled, which is why ~bootServer
        // validates readers AFTER ~reloadSynths. One statement, so no drift.
        {
            // A destination is read three ways now: a ~hardware.out wrapper
            // carries it to the converter, a ~decoders entry names it as its
            // `from:`, or a def did In.ar on it -- which routeInput recorded
            // above, as each def compiled.
            var hardware = ( out: [ ( from: \mainOut, startCh: 0 ) ] );
            var unread = ~serverFramework.validateReaders(sends, (), [], hardware);
            ~ok.("a destination a def actually read is not reported unread",
                unread.includes(\reverb).not,
                "sections 0-4 above read \\reverb and \\ambi. got "
                ++ unread.asString);

            ~ok.("...while one nothing has read still is",
                ~serverFramework.validateReaders(
                    sends ++ [( name: \orphan, bus: 900, chans: 2 )], (), [],
                    hardware) == [\orphan],
                "a voice can send there and the signal is dropped");
        }.value;

        // ------------------------------------------------------------------
        // 6. ...and it records WHICH DEF, not only which destination
        // ------------------------------------------------------------------
        // `pulled` answers "has anything read this bus", which is what
        // validateReaders needs. It cannot answer "does THIS def read a bus",
        // which is what startNodes needs to say a persistent node declaring no
        // `in:` levels will hear silence -- the mirror of packNodes' `out`
        // check, and impossible there because packNodes runs before any def has
        // compiled.
        {
            var byDef = nil;
            ~serverFramework[\pulledBy] = ();
            SynthDef(\__pulledA, {
                Out.ar(0, ~serverFramework.routeInput(sends, ( from: [\reverb] )));
            });
            SynthDef(\__pulledB, {
                Out.ar(0, ~serverFramework.routeInput(sends, ( from: [-1], chans: 2 )));
            });
            byDef = ~serverFramework[\pulledBy];

            ~ok.("routeInput records the def that read a destination",
                (byDef[\__pulledA] ? []).indexOfEqual(\reverb).notNil,
                "got " ++ byDef.asString);
            ~ok.("...and a def that read only a PRIVATE bus records nothing",
                (byDef[\__pulledB] ? []).isEmpty,
                "a chain bus is not a ~sends destination, so a node reading one"
                ++ " has no `in:` level to declare. got " ++ byDef.asString);
            ~ok.("...and a def that read nothing has no entry at all",
                byDef[\__neverBuilt].isNil, byDef.asString);
        }.value;

        ~report.("receives", 19);
    };
});
