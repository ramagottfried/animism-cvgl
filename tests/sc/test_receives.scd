/*
============================================================================
The pull side: a def says HOW MANY sources it reads, never WHICH.

    var sig = ~synthInputWrapper.value(( in: 1, chans: 2 ));

The destination is named by whoever STARTS the node -- a ~nodes entry's
`readsBus: [ \reverb ]`, or sc_lib.chain for a link in a chain. That is what
lets one compiled def be two independent effects on two buses; a def that named
its own destination could only ever be the one thing it was written as.

`in:` on the offer, `readsBus:` on the ~nodes entry -- one is a COUNT and the
other a LIST OF NAMES. (`streams:`/`linkIn:` were the old spellings of the
offer; both throw now, as does a ~nodes `in:` level key -- input gain is gone.)

Four properties, each of which costs a rehearsal to find by ear:

  NOTHING IS SUMMED. One source returns the bare signal; N return an array of N,
  held apart, with no flag to ask for a mix. Sources meant to blend already
  summed on the bus they were written to, before any reader saw them -- so every
  remaining reason to read two at once is asymmetric (ducking, an envelope
  follower, a modulator) and needs them separate.

  THE BUS IS A CONTROL, THE WIDTH IS BAKED. `In.ar`'s numChannels must be a
  build-time literal; its bus may be a UGen and follows an /n_set live
  (measured, test_in_bus.scd). So a reader is pointed when it starts and can be
  moved while it runs.

  UNPOINTED IS SILENT. Every bus control defaults to -1, "not connected", read
  through linkRead. Bus 0 is hardware OUTPUT 0, so the alternative is a reader
  that hears the mains.

  THERE IS NO INPUT GAIN. No inAmpBuf, no gainSlot: a level lives on the
  send/sendDup node's `amp`.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

s.options.numOutputBusChannels = 8;

s.waitForBoot({
    fork {
        var n = 0, sends, speakers, width, readErr, ctlDefault;

        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        speakers = ( main: ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ) );
        ~speakers = speakers;   // ~chansOf resolves through ~speakerArray
        sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: { ~chansOf.(\main) } ),
            ( name: \reverb,  bus: 100, chans: 2 ),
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
            width.({ ( in: 1, chans: 2 ) }) == 2,
            "the harness itself is wrong if this fails. got "
            ++ width.({ ( in: 1, chans: 2 ) }));

        ~ok.("...and `reads` defaults to 1, so a lone `chans` is one source",
            width.({ ( chans: 4 ) }) == 4,
            "got " ++ width.({ ( chans: 4 ) }));

        // ------------------------------------------------------------------
        // 1. The def names no destination, so the controls carry it
        // ------------------------------------------------------------------
        ~ok.("the bus is an `in` control at -1, `not connected`",
            ctlDefault.({ ( in: 1, chans: 2 ) }, \in) == -1,
            "bus 0 is hardware output 0, so an unpointed reader would hear the"
            ++ " mains. got " ++ ctlDefault.({ ( in: 1, chans: 2 ) }, \in));

        ~ok.("...and there is no `gainSlot` or `inAmpBuf` control",
            ctlDefault.({ ( in: 1, chans: 2 ) }, \gainSlot).isNil
                and: { ctlDefault.({ ( in: 1, chans: 2 ) }, \inAmpBuf).isNil },
            "input gain is deleted");

        // ------------------------------------------------------------------
        // 2. in: N -- several inputs, HELD APART, each with its own control
        // ------------------------------------------------------------------
        // Nothing is summed and nothing asks for it. Two sources meant to blend
        // into one signal already summed at the point they were written to a
        // shared destination -- that is what a bus does -- so every remaining
        // reason to read two at once is asymmetric: ducking, an envelope
        // follower, a modulator. Section 0 is the other half of this: one source
        // returns the BARE signal (2 channels, not one tap holding two), so a
        // single-source def is written exactly as it always was.
        ~ok.("two sources come back as two taps, not one sum",
            width.({ ( in: 2, chans: 3 ) }) == 2,
            "taps[0] and taps[1]. got " ++ width.({ ( in: 2, chans: 3 ) }));

        {
            var got = nil;
            n = n + 1;
            SynthDef(("__tap" ++ n).asSymbol, {
                got = ~serverFramework.routeInput(( in: 2, chans: 3 ))[1]
                    .asArray.size;
                Out.ar(0, DC.ar(0));
            });
            ~ok.("...and each tap is `chans` wide", got == 3,
                "the width is per source, not shared out between them. got "
                ++ got);
        }.value;

        ~ok.("the second source gets `in2`",
            ctlDefault.({ ( in: 2, chans: 2 ) }, \in2) == -1,
            "got " ++ ctlDefault.({ ( in: 2, chans: 2 ) }, \in2));

        ~ok.("...and no `inAmpBuf` or `gainSlot2` beside it",
            ctlDefault.({ ( in: 2, chans: 2 ) }, \inAmpBuf).isNil
                and: { ctlDefault.({ ( in: 2, chans: 2 ) }, \gainSlot2).isNil },
            "input gain is deleted");

        ~ok.("a one-source read has no `in2` at all",
            ctlDefault.({ ( in: 1, chans: 2 ) }, \in2).isNil,
            "controls exist per source, not per possible source");

        // ------------------------------------------------------------------
        // 3. Everything that can be wrong, caught while the def compiles
        // ------------------------------------------------------------------
        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside an argument. See ~report's
        // expected count at the end of this file.
        {
            var noChans, streamsErr, linkErr, none, nonNum;

            noChans = readErr.({ ( in: 1 ) });
            ~ok.("a read that declares no width",
                noChans.contains("no `chans`"), noChans);

            streamsErr = readErr.({ ( streams: 1, chans: 2 ) });
            ~ok.("`streams:` throws, saying to write `in: N`",
                streamsErr.contains("in: N"), streamsErr);

            linkErr = readErr.({ ( linkIn: 1, chans: 2 ) });
            ~ok.("`linkIn:` throws, saying to write `in: N`",
                linkErr.contains("in: N"), linkErr);

            nonNum = readErr.({ ( in: [\reverb], chans: 2 ) });
            ~ok.("`in:` is a count, not a list of names",
                nonNum.contains("a count"), nonNum);

            none = readErr.({ ( in: 0, chans: 2 ) });
            ~ok.("in: 0", none.contains("reads 0 input"), none);
        }.value;

        // ------------------------------------------------------------------
        // 4. validateReaders reads ~nodes now (decoders included), alongside ~hardware
        // ------------------------------------------------------------------
        // Both routes are CONFIG. The one this replaced -- `pulled`,
        // observed as each def compiled -- could not survive a def that names no
        // destination, and did not need to: the name simply moved to the ~nodes
        // entry that starts the node, which is readable at boot like the rest.
        {
            var hardware = ( out: [ ( readsBus: \mainOut, startCh: 0 ) ] );
            var nodes = ( someFx: ( group: \fx, readsBus: [ \reverb ] ) );
            var unread = ~serverFramework.validateReaders(sends, [],
                hardware, nodes);
            ~ok.("a destination a ~nodes entry reads is not reported unread",
                unread.includes(\reverb).not,
                "got " ++ unread.asString);

            ~ok.("...while one nothing reads still is",
                unread == [\ambi],
                "a voice can send there and the signal is dropped. got "
                ++ unread.asString);

            ~ok.("...and with no ~nodes at all, the read goes unclaimed",
                ~serverFramework.validateReaders(sends, [], hardware, ())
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
            var want = [ [\fxA, \in, 100], [\fxB, \in, 102] ];

            // Written to a bus nothing reads rather than multiplied by zero:
            // sclang folds `sig * 0` to a constant and the whole read -- In.ar,
            // `in` -- would be optimised out of the def entirely.
            SynthDef(\__generic, {
                Out.ar(1000, ~serverFramework.routeInput(( in: 1, chans: 2 )));
            }).add;
            s.sync;

            nodes = (
                fxA: ( group: \fx, def: \__generic, id: 9100,
                       readsBus: [ \reverb ] ),
                fxB: ( group: \fx, def: \__generic, id: 9101,
                       readsBus: [ \ambi ] )
            );
            synths = ~serverFramework.startNodes(s, nodes, sends, ( fx: 1 ));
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
            var tooWide = nil, wrongCount = nil;

            ~ok.("routeInput records what a def read, per source",
                ~serverFramework.inWidths[\__generic] == [2],
                "one entry per source, in `in`, `in2`, ... order. got "
                ++ ~serverFramework.inWidths[\__generic].asString);

            SynthDef(\__wide, {
                Out.ar(1000, ~serverFramework.routeInput(( in: 1, chans: 8 )));
            }).add;
            SynthDef(\__two, {
                // Two taps, so one of them is summed HERE to be written -- which
                // is the def's own choice, not something the wrapper did for it.
                Out.ar(1000, ~serverFramework.routeInput(( in: 2, chans: 2 ))
                    .sum);
            }).add;
            s.sync;

            try {
                ~serverFramework.startNodes(s,
                    ( fxE: ( group: \fx, def: \__wide, id: 9104,
                             readsBus: [ \reverb ] ) ),
                    sends, ( fx: 1 ));
            } { |e| tooWide = e.errorString };
            ~ok.("a destination NARROWER than the def reads",
                tooWide.asString.contains("run into whatever"),
                "\\reverb is 2 wide and \\__wide reads 8. Nothing else can catch"
                ++ " this: the def and the bus meet here first. " ++ tooWide.asString);

            try {
                ~serverFramework.startNodes(s,
                    ( fxF: ( group: \fx, def: \__two, id: 9105,
                             readsBus: [ \reverb ] ) ),
                    sends, ( fx: 1 ));
            } { |e| wrongCount = e.errorString };
            ~ok.("one name for a def that reads two sources",
                wrongCount.asString.contains("Every source needs one"),
                "the unnamed one stays at bus -1 and is silent. "
                ++ wrongCount.asString);
        }.value;

        {
            var badName = nil, inKey = nil;

            try {
                ~serverFramework.startNodes(s,
                    ( fxC: ( group: \fx, def: \__generic, id: 9102,
                             readsBus: [ \nowhere ] ) ),
                    sends, ( fx: 1 ));
            } { |e| badName = e.errorString };
            ~ok.("a `readsBus:` name that is not a ~sends destination",
                badName.asString.contains("not a ~sends"), badName.asString);

            try {
                ~serverFramework.startNodes(s,
                    ( fxD: ( group: \fx, def: \__generic, id: 9103,
                             readsBus: [ \reverb ], in: ( reverb: 1.0 ) ) ),
                    sends, ( fx: 1 ));
            } { |e| inKey = e.errorString };
            ~ok.("a ~nodes `in:` level key THROWS -- input gain is gone",
                inKey.asString.contains("Input gain is gone"), inKey.asString);
        }.value;

        ~report.("receives", 23);
    };
});
