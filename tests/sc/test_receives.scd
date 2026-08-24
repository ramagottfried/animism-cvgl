/*
============================================================================
The pull side: a def says HOW MANY sources it reads, never WHICH.

    var sig = ~synthInputWrapper.value(( streams: 1, chans: 2 ));

The destination is named by whoever STARTS the node -- a ~nodes entry's
`reads: [ \reverb ]`, or sc_lib.dynamic_input for a spawned voice. That is what
lets one compiled def be two independent effects on two buses; a def that named
its own destination could only ever be the one thing it was written as.

`streams:` on the offer, `reads:` on the ~nodes entry -- one is a COUNT and the
other a LIST OF NAMES, and they were both called `reads` until the ~synths work
renamed the offer key. Both spellings appear below; which is which is the point.

Five properties, each of which costs a rehearsal to find by ear:

  NOTHING IS SUMMED. One source returns the bare signal; N return an array of N,
  held apart, with no flag to ask for a mix. Sources meant to blend already
  summed on the bus they were written to, before any reader saw them -- so every
  remaining reason to read two at once is asymmetric (ducking, an envelope
  follower, a modulator) and needs them separate.

  THE BUS IS A CONTROL, THE WIDTH IS BAKED. `In.ar`'s numChannels must be a
  build-time literal; its bus may be a UGen and follows an /n_set live
  (measured, test_in_bus.scd). So a reader is pointed when it starts and can be
  moved while it runs.

  THE GAIN SLOT IS A CONTROL TOO. inAmpBuf is indexed by ~sends POSITION, and
  baking that index at compile time is what made a def structurally "the reverb
  def" -- repointing `in` still multiplied by \reverb's slot, silently wrong
  rather than an error.

  UNPOINTED IS SILENT. Every bus control defaults to -1, "not connected", read
  through linkRead. Bus 0 is hardware OUTPUT 0, so the alternative is a reader
  that hears the mains.

  A LEVEL IS DECLARED WHERE THE NODE IS. inAmpBuf reads bufnum 0 -- the zeroed
  null buffer -- until something sets it, and what sets it for a persistent node
  is its ~nodes entry: `in: ( reverb: 1.0 )`. A name in `reads:` with no level
  there THROWS: the two lists sit side by side and are meant to agree.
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
        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: { ~chansOf.(\main) } ),
            ( name: \reverb,  bus: 100, chans: 2, auxBus: true ),
            ( name: \ambi,              chans: { ~hoaChans.(3) } )
        ]);
        ~sends = sends;

        // Build a def whose body is just the read, and report how many channels
        // came back -- that IS the baked width.
        width = { |offers|
            var got = nil;
            n = n + 1;
            SynthDef(("__in" ++ n).asSymbol, {
                got = ~serverFramework.routeInput(offers.value).asArray.size;
                Out.ar(0, DC.ar(0));
            });
            got
        };
        readErr = { |offers|
            var msg = nil;
            n = n + 1;
            try {
                SynthDef(("__ie" ++ n).asSymbol, {
                    ~serverFramework.routeInput(offers.value);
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
                Out.ar(0, ~serverFramework.routeInput(offers.value));
            }).add;
            desc = SynthDescLib.global[nm];
            ctl = desc.controls.detect { |c| c.name == ctlName };
            ctl !? { ctl.defaultValue }
        };

        // ------------------------------------------------------------------
        // 0. The instrument, checked in this run, through this exact path
        // ------------------------------------------------------------------
        // `width` counts what came back, which for ONE source is its channels --
        // the bare signal, not a one-element array holding it. Section 2 leans
        // on the same helper meaning tap count once there is more than one.
        ~ok.("a read is as wide as the `chans` it declares",
            width.({ ( streams: 1, chans: 2 ) }) == 2,
            "the harness itself is wrong if this fails. got "
            ++ width.({ ( streams: 1, chans: 2 ) }));

        ~ok.("...and `reads` defaults to 1, so a lone `chans` is one source",
            width.({ ( chans: 4 ) }) == 4,
            "got " ++ width.({ ( chans: 4 ) }));

        // ------------------------------------------------------------------
        // 1. The def names no destination, so the controls carry it
        // ------------------------------------------------------------------
        ~ok.("the bus is an `in` control at -1, `not connected`",
            ctlDefault.({ ( streams: 1, chans: 2 ) }, \in) == -1,
            "bus 0 is hardware output 0, so an unpointed reader would hear the"
            ++ " mains. got " ++ ctlDefault.({ ( streams: 1, chans: 2 ) }, \in));

        ~ok.("...and the inAmpBuf index is a `gainSlot` control",
            ctlDefault.({ ( streams: 1, chans: 2 ) }, \gainSlot) == 0,
            "baked, this is what made a def permanently one destination's."
            ++ " got " ++ ctlDefault.({ ( streams: 1, chans: 2 ) }, \gainSlot));

        {
            var deflt = ctlDefault.({ ( streams: 1, chans: 2 ) }, \inAmpBuf);
            ~ok.("inAmpBuf defaults to bufnum 0, as outAmpBuf does",
                deflt == 0,
                "a reader declares its levels where it is started, rather than"
                ++ " having them defaulted into existence here. got " ++ deflt);
        }.value;

        // ------------------------------------------------------------------
        // 2. streams: N -- several sources, HELD APART, each with its own pair
        // ------------------------------------------------------------------
        // Nothing is summed and nothing asks for it. Two sources meant to blend
        // into one signal already summed at the point they were written to a
        // shared destination -- that is what a bus does -- so every remaining
        // reason to read two at once is asymmetric: ducking, an envelope
        // follower, a modulator. Section 0 is the other half of this: one source
        // returns the BARE signal (2 channels, not one tap holding two), so a
        // single-source def is written exactly as it always was.
        ~ok.("two sources come back as two taps, not one sum",
            width.({ ( streams: 2, chans: 3 ) }) == 2,
            "taps[0] and taps[1]. got " ++ width.({ ( streams: 2, chans: 3 ) }));

        {
            var got = nil;
            n = n + 1;
            SynthDef(("__tap" ++ n).asSymbol, {
                got = ~serverFramework.routeInput(( streams: 2, chans: 3 ))[1]
                    .asArray.size;
                Out.ar(0, DC.ar(0));
            });
            ~ok.("...and each tap is `chans` wide", got == 3,
                "the width is per source, not shared out between them. got "
                ++ got);
        }.value;

        ~ok.("the second source gets `in2`",
            ctlDefault.({ ( streams: 2, chans: 2 ) }, \in2) == -1,
            "got " ++ ctlDefault.({ ( streams: 2, chans: 2 ) }, \in2));

        ~ok.("...and `gainSlot2` with it",
            ctlDefault.({ ( streams: 2, chans: 2 ) }, \gainSlot2) == 0,
            "one pair per source, or two sources would share a level. got "
            ++ ctlDefault.({ ( streams: 2, chans: 2 ) }, \gainSlot2));

        ~ok.("a one-source read has no `in2` at all",
            ctlDefault.({ ( streams: 1, chans: 2 ) }, \in2).isNil,
            "controls exist per source, not per possible source");

        // ------------------------------------------------------------------
        // 3. Everything that can be wrong, caught while the def compiles
        // ------------------------------------------------------------------
        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside an argument. See ~report's
        // expected count at the end of this file.
        {
            var noChans, named, both, none;

            noChans = readErr.({ ( streams: 1 ) });
            ~ok.("a read that declares no width",
                noChans.contains("no `chans`"), noChans);

            named = readErr.({ ( linkIn: [\reverb] ) });
            ~ok.("a ~sends NAME in `linkIn:` -- the shape this replaced",
                named.contains("streams: 1"),
                "the message has to say where the name went, or a def written"
                ++ " the old way reads as broken rather than as moved. " ++ named);

            both = readErr.({ ( streams: 1, linkIn: 1, chans: 2 ) });
            ~ok.("a private bus and a `streams:` together",
                both.contains("one or the other"),
                "a chain link has no gain slot; a `streams:` source has one. "
                ++ both);

            none = readErr.({ ( streams: 0, chans: 2 ) });
            ~ok.("streams: 0", none.contains("reads 0 source"), none);
        }.value;

        // ------------------------------------------------------------------
        // 4. validateReaders reads ~nodes now, alongside ~hardware/~decoders
        // ------------------------------------------------------------------
        // All three routes are CONFIG. The one this replaced -- `pulled`,
        // observed as each def compiled -- could not survive a def that names no
        // destination, and did not need to: the name simply moved to the ~nodes
        // entry that starts the node, which is readable at boot like the rest.
        {
            var hardware = ( out: [ ( from: \mainOut, startCh: 0 ) ] );
            var nodes = ( someFx: ( group: \fx, reads: [ \reverb ],
                                    in: ( reverb: 1.0 ) ) );
            var unread = ~serverFramework.validateReaders(sends, (), [],
                hardware, nodes);
            ~ok.("a destination a ~nodes entry reads is not reported unread",
                unread.includes(\reverb).not,
                "got " ++ unread.asString);

            ~ok.("...while one nothing reads still is",
                unread == [\ambi],
                "a voice can send there and the signal is dropped. got "
                ++ unread.asString);

            ~ok.("...and with no ~nodes at all, the read goes unclaimed",
                ~serverFramework.validateReaders(sends, (), [], hardware, ())
                    .indexOfEqual(\reverb).notNil,
                "which is what makes the assertion above a property rather than"
                ++ " an artefact of \\reverb being read some other way");
        }.value;

        // ------------------------------------------------------------------
        // 5. ONE DEF, TWO NODES, TWO BUSES -- the whole point
        // ------------------------------------------------------------------
        // The claim this design exists for: a second instance of an effect on a
        // different destination at a different level is a second ~nodes entry,
        // not a second .scd file. Read back off the running nodes, because what
        // matters is what startNodes actually SENT.
        {
            var nodes, synths, got = ();
            var want = [ [\fxA, \in, 100], [\fxA, \gainSlot, 1],
                         [\fxB, \in, 102], [\fxB, \gainSlot, 2] ];

            // Written to a bus nothing reads rather than multiplied by zero:
            // sclang folds `sig * 0` to a constant and the whole read -- In.ar,
            // `in`, `gainSlot` -- would be optimised out of the def entirely.
            SynthDef(\__generic, {
                Out.ar(1000, ~serverFramework.routeInput(( streams: 1, chans: 2 )));
            }).add;
            s.sync;

            nodes = (
                fxA: ( group: \fx, def: \__generic, id: 9100,
                       reads: [ \reverb ], in: ( reverb: 1.0 ) ),
                fxB: ( group: \fx, def: \__generic, id: 9101,
                       reads: [ \ambi ],   in: ( ambi: 0.5 ) )
            );
            synths = ~serverFramework.startNodes(s, nodes, sends, (), ( fx: 1 ));
            // startPersistentSynth sends its /s_new in a bundle 0.2s ahead, and
            // s.sync does not wait for a scheduled bundle -- a /s_get before the
            // node exists is answered by nothing at all.
            s.sync;
            0.5.wait;

            want.do { |q|
                synths[q[0]].get(q[1], { |v| got[(q[0] ++ q[1]).asSymbol] = v });
            };
            0.4.wait;

            ~ok.("two nodes of ONE def read two different buses",
                (got[\fxAin] == 100) and: { got[\fxBin] == 102 },
                "\\reverb is at 100 and \\ambi at 102. got "
                ++ [got[\fxAin], got[\fxBin]].asString);

            ~ok.("...each at its own inAmpBuf index",
                (got[\fxAgainSlot] == 1) and: { got[\fxBgainSlot] == 2 },
                "~sends order: mainOut, reverb, ambi. got "
                ++ [got[\fxAgainSlot], got[\fxBgainSlot]].asString);

            synths.keysValuesDo { |k, sy| sy.free };
            s.sync;
        }.value;

        // ------------------------------------------------------------------
        // 6. ...and what startNodes refuses
        // ------------------------------------------------------------------
        // The last four are the only checks that can exist HERE and nowhere
        // else: a def's read width is a build-time literal in its body, a
        // destination's is config, and this is the first moment both are in the
        // room. routeInput records the widths as each def compiles; startNodes
        // reads them back.
        {
            var badName = nil, noLevel = nil, tooWide = nil, wrongCount = nil,
                readsNothing = nil;

            ~ok.("routeInput records what a def read, per source",
                ~serverFramework.readWidths[\__generic] == [2],
                "one entry per source, in `in`, `in2`, ... order. got "
                ++ ~serverFramework.readWidths[\__generic].asString);

            SynthDef(\__wide, {
                Out.ar(1000, ~serverFramework.routeInput(( streams: 1, chans: 8 )));
            }).add;
            SynthDef(\__two, {
                // Two taps, so one of them is summed HERE to be written -- which
                // is the def's own choice, not something the wrapper did for it.
                Out.ar(1000, ~serverFramework.routeInput(( streams: 2, chans: 2 ))
                    .sum);
            }).add;
            SynthDef(\__private, {
                Out.ar(1000, ~serverFramework.routeInput(( linkIn: 1, chans: 2 )));
            }).add;
            s.sync;

            try {
                ~serverFramework.startNodes(s,
                    ( fxE: ( group: \fx, def: \__wide, id: 9104,
                             reads: [ \reverb ], in: ( reverb: 1.0 ) ) ),
                    sends, (), ( fx: 1 ));
            } { |e| tooWide = e.errorString };
            ~ok.("a destination NARROWER than the def reads",
                tooWide.asString.contains("run into whatever"),
                "\\reverb is 2 wide and \\__wide reads 8. Nothing else can catch"
                ++ " this: the def and the bus meet here first. " ++ tooWide.asString);

            try {
                ~serverFramework.startNodes(s,
                    ( fxF: ( group: \fx, def: \__two, id: 9105,
                             reads: [ \reverb ], in: ( reverb: 1.0 ) ) ),
                    sends, (), ( fx: 1 ));
            } { |e| wrongCount = e.errorString };
            ~ok.("one name for a def that reads two sources",
                wrongCount.asString.contains("Every source needs one"),
                "the unnamed one stays at bus -1 and is silent. "
                ++ wrongCount.asString);

            try {
                ~serverFramework.startNodes(s,
                    ( fxG: ( group: \fx, def: \__private, id: 9106,
                             reads: [ \reverb ], in: ( reverb: 1.0 ) ) ),
                    sends, (), ( fx: 1 ));
            } { |e| readsNothing = e.errorString };
            ~ok.("a `reads:` on a def that reads a private bus",
                readsNothing.asString.contains("no ~sends destination"),
                "a chain bus takes no name and no level. "
                ++ readsNothing.asString);
        }.value;

        {
            var badName = nil, noLevel = nil;

            try {
                ~serverFramework.startNodes(s,
                    ( fxC: ( group: \fx, def: \__generic, id: 9102,
                             reads: [ \nowhere ], in: ( reverb: 1.0 ) ) ),
                    sends, (), ( fx: 1 ));
            } { |e| badName = e.errorString };
            ~ok.("a `reads:` name that is not a ~sends destination",
                badName.asString.contains("not a ~sends"), badName.asString);

            try {
                ~serverFramework.startNodes(s,
                    ( fxD: ( group: \fx, def: \__generic, id: 9103,
                             reads: [ \reverb ], in: ( ambi: 1.0 ) ) ),
                    sends, (), ( fx: 1 ));
            } { |e| noLevel = e.errorString };
            ~ok.("a `reads:` name with no `in:` level -- a THROW, not a warning",
                noLevel.asString.contains("SILENCE"),
                "the two lists sit side by side and are meant to agree entry"
                ++ " for entry, so a name in one and not the other is a typo. "
                ++ noLevel.asString);
        }.value;

        ~report.("receives", 25);
    };
});
