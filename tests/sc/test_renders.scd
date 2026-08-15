/*
============================================================================
Spatialisation as config: ~renders places a def's source, the def does not.

A SynthDef offers a SOURCE and where it is; `~renders[<defName>]` says how that
source is placed and onto which ~sends destination. The def names no speaker
array, no ambisonic format, no panning method and no bus -- which is the whole
point, because the same def then follows the piece rather than the piece
following the def.

Everything here is a BUILD-time property: the wrapper runs while a SynthDef
compiles, so this asserts on what building a def DOES rather than on what comes
out of a bus. That is deliberate -- these errors exist precisely so nothing has
to be diagnosed by ear later. test_sends.scd covers the destination map itself;
probe_audio_chain.scd measures levels.

Section 4 is the one structural assertion: the gain folds in AHEAD of the
panner, which the old offer-based shape could not do. A def used to hand over an
already-placed array, so its level could only ever multiply afterwards -- 16
multiplies for an order-3 encode instead of 1.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;

// The ring below sits on the hardware outs, so the server has to claim 8 of
// them or validateSends is right to refuse the map.
s.options.numOutputBusChannels = 8;

s.waitForBoot({
    fork {
        var n = 0, build, buildErr, buildDef, sends, speakers, renders;
        var gainConsumers;

        "/Users/rgottfri/Documents/SuperCollider/lib/PanLib.scd".load;
        "/Users/rgottfri/Documents/SuperCollider/lib/ServerFramework.scd".load;
        0.2.wait;

        speakers = (
            main:  ( chans: 8, azim: [0, 45, 90, 135, 180, 225, 270, 315] ),
            front: ( chans: 2 )
        );
        // Widths only -- a bus states how wide it is and nothing about what it
        // carries. `chans:` may be a function, resolved at pack time.
        sends = ~serverFramework.packSends([
            ( name: \mainOut,  bus: 64,  chans: 8 ),
            ( name: \reverb,   bus: 100, chans: 2, auxBus: true ),
            ( name: \delay,              chans: 2, auxBus: true ),
            ( name: \ambi,               chans: 16 ),
            ( name: \bRev,               chans: 4 ),
            ( name: \frontOut,           chans: 2 )
        ]);
        // VBAP bakes a speaker buffer into the def at build time, so the arrays
        // need theirs before anything below compiles -- the same ordering rule
        // ~bootServer follows.
        ~panLib.buildSpeakerBuffers(s, speakers);
        s.sync;

        // The RENDER carries the geometry -- `order:` for an encode, `speakers:`
        // for a panning method. The bus it writes to is only a width.
        renders = (
            voice:  [ ( name: \main, method: \hoa,  order: 3,        to: \ambi ) ],
            spread: [ ( name: \main, method: \vbap, speakers: \main, to: \mainOut ) ]
        );

        // Build a def whose body is just the wrapper, under a given def NAME --
        // the name matters, because that is how routeRenders finds the def's
        // renderings. Returns what it fed.
        buildDef = { |defName, offers, map, rmap|
            var fed = nil;
            SynthDef(defName, {
                fed = ~serverFramework.routeRenders(map ? sends, rmap ? renders,
                    speakers, offers.value);
            }).add;
            fed
        };
        build = { |offers, map, rmap|
            n = n + 1;
            buildDef.(("__sd" ++ n).asSymbol, offers, map, rmap)
        };
        buildErr = { |defName, offers, map, rmap|
            var msg = nil;
            n = n + 1;
            try {
                SynthDef(("__se" ++ n).asSymbol, {
                    ~serverFramework.routeRenders(map ? sends, rmap ? renders,
                        speakers, offers.value, defName);
                }).add;
            } { |e| msg = e.errorString };
            msg.asString
        };

        // How many UGens consume the auxAmpBuf lookup. One per sub-source means
        // the level folded in ahead of the panner; one per output channel means
        // it did not.
        gainConsumers = { |defName, offers, rmap|
            var def, idx;
            def = SynthDef(defName, {
                ~serverFramework.routeRenders(sends, rmap ? renders, speakers,
                    offers.value);
            });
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
        ~ok.("a def with an aux tap and a source feeds both",
            buildDef.(\voice, { ( aux: DC.ar(0.1),
                render: ( sig: DC.ar(0.1), pos: 0 ) ) })
                == ["reverb", "delay", "main->ambi"],
            "the harness itself is wrong if this fails");

        // ------------------------------------------------------------------
        // 1. The aux tap goes to the matrix buses, and ONLY those
        // ------------------------------------------------------------------
        // Declared once on the bus rather than listed per synth: adding a
        // rig-wide effect send is one line in ~sends and no SynthDef edit.
        ~ok.("a def offering only an aux tap feeds every auxBus destination",
            buildDef.(\dryOnly, { ( aux: DC.ar(0.1) ) })
                == ["reverb", "delay"],
            "and nothing else -- \\mainOut and \\ambi take placed signals only");

        ~ok.("...and a def offering NO aux tap feeds none of them",
            buildDef.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) })
                == ["main->ambi"],
            "this is the opt-out: the reverb does not offer one, so it cannot"
            ++ " feed the bus it reads");

        // indexOfEqual, not includes: Array:includes is IDENTITY-based, so two
        // equal-but-distinct Strings compare false. (Symbol comparisons are safe
        // because Symbols are interned -- which is why this only bites here.)
        ~ok.("one aux channel fills a wider matrix bus",
            buildDef.(\dryOnly, { ( aux: DC.ar(0.1) ) })
                .indexOfEqual("reverb").notNil,
            "In.ar(100, 2) would otherwise read silence on 101");

        ~ok.("...and a real pair goes to it unsummed",
            buildDef.(\dryOnly, { ( aux: [DC.ar(0.1), DC.ar(0.2)] ) })
                == ["reverb", "delay"],
            "FreeVerb2 gets sineSlider's two oscillators decorrelated");

        // ------------------------------------------------------------------
        // 2. A rendering is placed by the CONFIG's method, onto its destination
        // ------------------------------------------------------------------
        {
            var vbapFed, encFed;

            encFed = buildDef.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 45 ) ) });
            ~ok.("a \\hoa rendering reaches the ambisonic destination",
                encFed == ["main->ambi"], encFed.asString);

            // The SAME offer, a different config entry: this is the property the
            // whole stage exists for.
            vbapFed = buildDef.(\spread, { ( render: ( sig: DC.ar(0.1), pos: 45 ) ) });
            ~ok.("...and the same offer VBAPs onto the ring when config says so",
                vbapFed == ["main->mainOut"],
                "no edit to the def -- only ~renders changed. got "
                ++ vbapFed.asString);
        }.value;

        ~ok.("a source made of sub-sources is placed and summed",
            buildDef.(\voice, { ( render: [
                ( sig: DC.ar(0.1), pos: -22.5 ),
                ( sig: DC.ar(0.1), pos:  22.5 ) ] ) }) == ["main->ambi"],
            "sineSlider's two detuned oscillators, each at its own azimuth");

        // A def that placed its own signal offers an ordinary `render` with no
        // `pos`. What marks it is having asked ~renderSlot for the geometry --
        // recorded in `placedBy` -- so nothing is written twice and there is no
        // second offer key. Simulated here by setting the record directly; the
        // real call needs ~renders/~sends as environment variables.
        {
            var selfPlaced;
            ~serverFramework.placedBy[\voice] = [\main];
            selfPlaced = buildDef.(\voice,
                { ( render: ( sig: DC.ar(0.1) ! 16 ) ) });
            ~serverFramework.placedBy = ();
            ~ok.("a def that placed its own signal has it written through",
                selfPlaced == ["main->ambi"],
                "granubuf applies gains per grain, inside the granulator, so"
                ++ " the encode must not run again. got " ++ selfPlaced.asString);
        }.value;

        // A def whose renderings need DIFFERENT signals keys `render:` by
        // rendering name. granubuf is why: \encoded is its per-grain order-3
        // encode and \bRevSend is harmonics 0..3 of that same array, which IS
        // the order-1 signal -- no second granulator, no second gain array.
        {
            var twoWay, byName = ( voice: [
                ( name: \main,     method: \hoa,    order: 3, to: \ambi ),
                ( name: \bRevSend, method: \direct, order: 1, to: \bRev ) ] );
            var sixteen = DC.ar(0.1) ! 16;
            ~serverFramework.placedBy[\voice] = [\main];
            twoWay = buildDef.(\voice, { ( render: (
                main:     ( sig: sixteen ),
                bRevSend: ( sig: sixteen[0..3] ) ) ) }, nil, byName);
            ~serverFramework.placedBy = ();
            ~ok.("renderings keyed by NAME each get their own signal",
                twoWay == ["main->ambi", "bRevSend->bRev"],
                "one self-placed, one \\direct prefix of the same array. got "
                ++ twoWay.asString);
        }.value;

        // The by-name form is told from a one-source offer by having no `sig`
        // of its own, so a name the config does not ask for has to say so
        // rather than silently placing nothing.
        {
            var wrongName = buildErr.(\voice,
                { ( render: ( notARendering: ( sig: DC.ar(0.1), pos: 0 ) ) ) });
            ~ok.("...and a name ~renders never asked for is caught",
                wrongName.contains("none of them is"), wrongName);
        }.value;

        ~ok.("...and without the record, the same offer IS placed",
            buildDef.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) })
                == ["main->ambi"],
            "which is what makes the record the thing that decides");

        // ------------------------------------------------------------------
        // 3. Everything that can be wrong, caught while the def compiles
        // ------------------------------------------------------------------
        // Sequenced, never nested: sclang discards a pending call frame when an
        // exception is thrown and caught deep inside an argument, so a nested
        // `~ok.(name, buildErr.(...).contains(...))` can silently never call ~ok
        // at all. See ~report's expected count at the end of this file.
        {
            var noEntry, badDest, badMethod, notAmbi, noGeometry, noPos;
            var wrongWidth, badKey, wide;

            noEntry = buildErr.(\unlisted, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) });
            ~ok.("a def with no ~renders entry that offers a source is REJECTED",
                noEntry.contains("~renders has no entry"),
                "compiling, playing and going nowhere is the expensive failure."
                ++ " got " ++ noEntry);

            badDest = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) },
                nil, ( voice: [( name: \main, method: \hoa, order: 3, to: \nowhere )] ));
            ~ok.("a rendering writing to a destination that does not exist",
                badDest.contains("not a ~sends destination"), badDest);

            badMethod = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) },
                nil, ( voice: [( name: \main, method: \pan2, order: 3, to: \ambi )] ));
            ~ok.("a method that is not one of the four",
                badMethod.contains("which is not"), badMethod);

            // The destination supplies the geometry, so these two are what
            // replaces the old "a signal rendered for one array reached
            // another's buses" error -- caught earlier, from the config.
            notAmbi = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) },
                nil, ( voice: [( name: \main, method: \hoa, to: \ambi )] ));
            ~ok.("an encode that declares no order:",
                notAmbi.contains("no `order:`"),
                "the bus states a width, so the render has to say what it"
                ++ " produces. got " ++ notAmbi);

            noGeometry = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) },
                nil, ( voice: [( name: \main, method: \vbap, to: \reverb )] ));
            ~ok.("a panning method that declares no speakers:",
                noGeometry.contains("no `speakers:`"), noGeometry);

            noPos = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1) ) ) });
            ~ok.("a source with no position, for a method that needs one",
                noPos.contains("no `pos`"), noPos);

            // Widths still have to agree; adaptWidth is the one place that rule
            // lives, and it names the RENDERING rather than an offer key.
            wide = ( voice: [( name: \main, method: \direct, to: \ambi )] );
            wrongWidth = buildErr.(\voice, { ( render: ( sig: DC.ar(0.1) ! 4 ) ) },
                nil, wide);
            ~ok.("a write-through of the wrong width names both sides",
                wrongWidth.contains("4 channels") and: {
                    wrongWidth.contains("\\main") }, wrongWidth);

            ~ok.("...and says to read a PREFIX rather than write a narrow copy",
                wrongWidth.contains("READ a prefix"),
                "ACN is order-nested, so a lower-order consumer reads channels"
                ++ " 0..3 of this same bus. got " ++ wrongWidth);

            // ...unless the rendering DECLARES an order. That is the one short
            // write allowed, and it is the mirror of ~synthInputWrapper's
            // prefix read: ACN is order-nested, so writing harmonics 0..3 of an
            // order-3 bus and leaving 4..15 alone IS the correct order-1
            // contribution on a bus that sums. This is how the B-format reverb
            // returns an order-1 tail onto \ambi.
            {
                var lowOrder = ( voice: [( name: \main, method: \direct,
                    order: 1, to: \ambi )] );
                ~ok.("a \\direct render declaring a LOWER order writes the prefix",
                    buildDef.(\voice, { ( render: ( sig: DC.ar(0.1) ! 4 ) ) },
                        nil, lowOrder) == ["main->ambi"],
                    "4 harmonics onto a 16-wide ambisonic bus, no padding");

                // The order has to match what was actually offered, or the
                // declaration is just a way to smuggle a bad width past the
                // check above.
                {
                    var mismatched = buildErr.(\voice,
                        { ( render: ( sig: DC.ar(0.1) ! 5 ) ) }, nil, lowOrder);
                    ~ok.("...but only if the channel count IS that order",
                        mismatched.contains("4 harmonics")
                            and: { mismatched.contains("5 channels") },
                        mismatched);
                }.value;

                // Reading down works because the harmonics are already there;
                // writing UP is refused by the ordinary width rule, and needs no
                // check of its own -- a higher order is more channels than the
                // bus is wide, so it is never a short write in the first place.
                {
                    var tooHigh = buildErr.(\voice,
                        { ( render: ( sig: DC.ar(0.1) ! 16 ) ) }, nil,
                        ( voice: [( name: \main, method: \direct, order: 3,
                            to: \bRev )] ));
                    ~ok.("...and an order ABOVE the destination's is still refused",
                        tooHigh.contains("16 channels")
                            and: { tooHigh.contains("\\bRev") }, tooHigh);
                }.value;

                // orderFromChans is the guard that the destination is
                // ambisonic at all: 8 speakers are not order 2 (which is 9),
                // and a short write there really would leave speakers silent.
                {
                    var notAmbiDest = buildErr.(\voice,
                        { ( render: ( sig: DC.ar(0.1) ! 4 ) ) }, nil,
                        ( voice: [( name: \main, method: \direct, order: 1,
                            to: \mainOut )] ));
                    ~ok.("...and a NON-ambisonic destination is not a prefix at all",
                        notAmbiDest.isEmpty.not,
                        "8 channels is not (order+1)^2, so orderFromChans"
                        ++ " refuses. got " ++ notAmbiDest);
                }.value;

                // Not a \direct special case: `order:` states the order of the
                // signal, so an order-1 ENCODE onto the order-3 bus is the same
                // short write and is equally legitimate.
                ~ok.("...and a \\hoa encode below the bus's order writes a prefix too",
                    buildDef.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) },
                        nil, ( voice: [( name: \main, method: \hoa, order: 1,
                            to: \ambi )] )) == ["main->ambi"],
                    "encoding is linear and buses sum, so nothing needs a"
                    ++ " second write per voice");
            }.value;

            badKey = buildErr.(\voice, { ( main: DC.ar(0.1) ) });
            ~ok.("an offer key that is not aux/render/link is rejected",
                badKey.contains("not one of"),
                "a def no longer names its destination. got " ++ badKey);

            // A MISSING method is now an error, where it used to mean \direct
            // silently -- the one field in the map whose absence carried
            // behaviour instead of throwing.
            {
                var noMethod = buildErr.(\voice,
                    { ( render: ( sig: DC.ar(0.1) ) ) },
                    nil, ( voice: [( name: \main, to: \ambi )] ));
                ~ok.("a rendering that does not say HOW it gets there",
                    noMethod.contains("no `method`"),
                    "say \\direct rather than leaving it out. got " ++ noMethod);
                ~ok.("...and the message offers \\direct by name",
                    noMethod.contains("direct"), noMethod);
            }.value;

            // \direct places nothing, so the two things a panning method
            // demands are exactly the two it must NOT demand.
            {
                // buildDef, not build: `build` auto-names the def __sdN, and
                // routeRenders looks its renderings up BY DEF NAME, so an rmap
                // keyed \voice would find nothing.
                var direct = buildDef.(\voice, { ( render: ( sig: DC.ar(0.1) ! 16 ) ) },
                    nil, ( voice: [( name: \main, method: \direct, to: \ambi )] ));
                ~ok.("\\direct needs no `pos` on the offered source",
                    direct == ["main->ambi"],
                    "there is nothing to place, so a position would be a value"
                    ++ " nothing reads. got " ++ direct.asString);
            }.value;

            {
                var directNoGeom = buildErr.(\voice,
                    { ( render: ( sig: DC.ar(0.1) ! 16 ) ) },
                    nil, ( voice: [( name: \main, method: \direct, to: \ambi )] ));
                ~ok.("...and no `speakers:` or `order:` either",
                    directNoGeom == "nil",
                    "a method with no `needs` resolves no geometry. got "
                    ++ directNoGeom);
            }.value;
        }.value;

        // ------------------------------------------------------------------
        // 4. The gain folds in AHEAD of the panner
        // ------------------------------------------------------------------
        // What the old shape could not do. A def handed over an already-placed
        // array, so `auxAmpBuf` could only multiply afterwards -- once per
        // OUTPUT CHANNEL. Folding it into the mono source ahead of the encoder
        // makes it once per SUB-SOURCE, which on an order-3 encode is 1 rather
        // than 16, and identical arithmetic either way because every method here
        // is linear.
        {
            var one, two, placed;

            one = gainConsumers.(\voice, { ( render: ( sig: DC.ar(0.1), pos: 0 ) ) });
            ~ok.("one sub-source into a 16-wide encode is ONE gain multiply",
                one == 1,
                "16 would mean the level multiplied the encoded array instead."
                ++ " got " ++ one);

            two = gainConsumers.(\voice, { ( render: [
                ( sig: DC.ar(0.1), pos: -22.5 ),
                ( sig: DC.ar(0.1), pos:  22.5 ) ] ) });
            ~ok.("...and scales with SUB-SOURCES, not with channels",
                two == 2, "got " ++ two);

            // The exception, and it is honest about being one: a def that placed
            // its own signal has no pre-pan point left, so the level multiplies
            // the array it produced.
            ~serverFramework.placedBy[\voice] = [\main];
            placed = gainConsumers.(\voice,
                { ( render: ( sig: DC.ar(0.1) ! 16 ) ) });
            ~serverFramework.placedBy = ();
            ~ok.("a def that placed its own signal pays the per-channel multiply",
                placed == 16,
                "there is no panner left to fold into. got " ++ placed);
        }.value;

        // ------------------------------------------------------------------
        // 5. Gain slots -- what a cue's mix{} can address
        // ------------------------------------------------------------------
        {
            var slots = ~serverFramework.gainSlots(sends, renders);
            ~ok.("slots are the matrix buses, then the distinct render names",
                slots == [\reverb, \delay, \main], slots.asString);
            ~ok.("...so two defs rendering under one name share one slot",
                slots.occurrencesOf(\main) == 1,
                "which is what keeps mix{ main = 1 } meaning one thing across a"
                ++ " piece; each instance still has its own buffer");
        }.value;

        ~report.("renders", 35);
    };
});
