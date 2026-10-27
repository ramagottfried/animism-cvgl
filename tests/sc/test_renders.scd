/*
============================================================================
Spatialisation as config: a PAN BODY is built by a ~synthDefs entry, and a source's
~nodes `to:` wires it through that pan.

A body offers a SOURCE (`out:`) and the def names no speaker array, no
ambisonic format, no panning method and no bus. Placement is a pan body
(synths/panLinear.scd, panRing.scd, panVbap.scd, hoaEncode.scd) built per
geometry by a ~synthDefs entry that carries the geometry as build keys:

    ( name: \renderRing, body: \panRing,   inChans: 1, speakers: \main )
    ( name: \renderHoa3, body: \hoaEncode, inChans: 1, order: 3 )

and a pan is its own ~nodes entry that its source names with `to:`:

    src:    ( group: \source, def: \src, to: \srcPan ),
    srcPan: ( group: \source, def: \renderRing, to: \mainOut,
              args: [ \pos, 45 ] )

The old shape (a `render:` offer, ~renders, `renders:` on a ~synthDefs entry, gain
slots, ~stages, `stage: \send`, a ~nodes `out:` level table) is GONE, and each of
those throws -- section 1 asserts every one throws and says what to do instead.

Sections:
  1. every removed form throws with its replacement named.
  2. a ~synthDefs entry carries the geometry: the widths the def announces follow
     the entry (one body file, several geometries), and a bad entry is
     caught while the def compiles.
  3. config-level checks on a ~nodes `to:` (startNodes refuses a width that
     does not fit, a def that is not a pan body, an unknown `to:`, a leftover
     `from:`/`reads:`/`render:`, a cycle, a reader whose group runs before its
     writer's, a name that is both a node and a bus, a node fed by `to:` AND
     `readsBus:`, no `to:`) and planLinks' start order (writer before reader
     whatever the names, fan-out).
  3b. PATCH CABLES (docs/nodes-to-plan.md 3a), pure: planBuses' buses and copy
     nodes for a fan-out writer, two writers into one node, the a->[pan,eq],
     b->pan case (exactly one linkCopy), writers sharing one target set, and a
     fan-out that mixes a node and a ~sends bus.
  4. FUNCTIONAL: startNodes with real ~nodes `to:` links and real audio -- the
     source is a DC body, and the level that reaches each channel of the
     destination bus is the pan law's gain (expected from the math), for a
     linear pan, an hoaEncode, and a two-position render.
============================================================================
*/

(thisProcess.nowExecutingPath.dirname +/+ "lib/harness.scd").load;
(thisProcess.nowExecutingPath.dirname +/+ "lib/panprobe.scd").load;

s.options.numOutputBusChannels = 8;
s.options.memSize = 8192 * 32;
s.options.maxNodes = 4096;

s.waitForBoot({
    fork {
        var msg, near, azims = [0, 45, 90, 135, 180, 225, 270, 315];
        var started, got, nodes, errOf;

        near = { |name, got, want, tol = 2e-3|
            ~ok.(name, ~ppNear.(got, want, tol),
                "got " ++ got.round(1e-4).asString ++ " want " ++ want.round(1e-4).asString)
        };

        ~ppInit.(( main:  ( chans: 8, azim: azims ),
                   front: ( chans: 2, azim: [-30, 30] ) ));
        // A test-local source body: a constant on its own `out` bus, 1 or 2 wide.
        ~synthBodies[\dcSrc] = { |inChans|
            ~synthOutputWrapper.value(( out: DC.ar(0.5) ! inChans )) };
        ~ppBuild.([
            ( name: \dc1,       body: \dcSrc,     inChans: 1 ),
            ( name: \dc2,       body: \dcSrc,     inChans: 2 ),
            ( name: \passMono, body: \reverb, inChans: 1 ),   // width in = width out, for the cycle test
            ( name: \renderLin, body: \panLinear, inChans: 1, speakers: \main ),
            ( name: \renderLinF, body: \panLinear, inChans: 1, speakers: \front ),
            ( name: \renderVbap, body: \panVbap,  inChans: 1, speakers: \main ),
            ( name: \renderRing, body: \panRing,  inChans: 1, speakers: \main ),
            ( name: \renderHoa3, body: \hoaEncode, inChans: 1, order: 3 ),
            ( name: \renderHoa1, body: \hoaEncode, inChans: 1, order: 1 ) ]);

        ~sends = ~serverFramework.packSends([
            ( name: \mainOut, bus: 64,  chans: 8 ),
            ( name: \frontOut,          chans: 2 ),
            ( name: \ambi,              chans: 16 ) ]);

        errOf = { |f| ~ppErr.(f) };

        // ------------------------------------------------------------------
        // 1. Every removed form throws, naming what replaced it
        // ------------------------------------------------------------------
        msg = errOf.({ SynthDef(\__rOffer, {
            ~synthOutputWrapper.value(( render: ( sig: DC.ar(0.1), pos: 0 ) )) }) });
        ~ok.("a `render:` OFFER throws: offer out: and place it with a pan body",
            msg.contains("render:") and: { msg.contains("gone") } and: { msg.contains("out:") }
                and: { msg.contains("panLinear") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x1, body: \panLinear, inChans: 1, speakers: \main,
               renders: [( name: \a, method: \hoa, to: \ambi )] )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("a `renders:` KEY on a ~synthDefs entry throws, pointing at a pan body entry"
            ++ " and the source's ~nodes to:",
            msg.contains("renders:") and: { msg.contains("gone") }
                and: { msg.contains("panVbap") } and: { msg.contains("to:") }, msg);
        msg = errOf.({ ~serverFramework.packNodes(
            ( v: ( group: \source, def: \dc1, out: ( encoded: 1.0 ) ) )) });
        ~ok.("a ~nodes `out:` LEVEL TABLE throws, pointing at to:",
            msg.contains("out:") and: { msg.contains("to:") }
                and: { msg.contains("\\v") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x2, body: \panLinear, inChans: 1, speakers: \main,
               stage: \send, to: [\mainOut] )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("a `stage: \\send` entry (the old ~stages form) is rejected by name",
            msg.contains("x2") and: { msg.contains("stage") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x3, body: \panRing, inChans: 1, speakers: \main, sepakers: \main )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("an UNKNOWN ~synthDefs entry key is rejected by checkEntryParams, naming it and the"
            ++ " accepted ones",
            msg.contains("sepakers") and: { msg.contains("speakers") }
                and: { msg.contains("panRing") }, msg);
        msg = errOf.({ SynthDef(\__rAux, {
            ~synthOutputWrapper.value(( aux: DC.ar(0.1) )) }) });
        ~ok.("an `aux:` offer throws, naming send<W>", msg.contains("send<W>"), msg);
        msg = errOf.({ ~serverFramework.validateSends(s, ~serverFramework.packSends(
            [( name: \x, bus: 64, chans: 2, auxBus: true )])) });
        ~ok.("an `auxBus:` ~sends entry throws, naming send<W>",
            msg.contains("auxBus") and: { msg.contains("send<W>") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x4, body: \noSuchBody, inChans: 1 )], ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("an entry naming a body nothing registered lists the known ones",
            msg.contains("noSuchBody") and: { msg.contains("panLinear") }, msg);

        // ------------------------------------------------------------------
        // 2. The ENTRY carries the geometry; the def announces its widths
        // ------------------------------------------------------------------
        ~ok.("panLinear on the 8 ring announces an 8-wide out, 1-wide read",
            ~serverFramework.outWidths[\renderLin] == 8
                and: { ~serverFramework.inWidths[\renderLin] == [1] },
            ~serverFramework.outWidths[\renderLin].asString);
        ~ok.("...the SAME body on a stereo array announces 2 (one file, two geometries)",
            ~serverFramework.outWidths[\renderLinF] == 2);
        ~ok.("...a pan body is mono in whatever the geometry (fixedInChans)",
            ~serverFramework.inWidths[\renderLinF] == [1]);
        ~ok.("hoaEncode order 3 announces 16, order 1 announces 4",
            ~serverFramework.outWidths[\renderHoa3] == 16
                and: { ~serverFramework.outWidths[\renderHoa1] == 4 });
        ~ok.("a body that offers out: announces its own width (the 2-wide source says 2)",
            ~serverFramework.outWidths[\dc2] == 2 and: { ~serverFramework.outWidths[\dc1] == 1 });
        ~ok.("...and the pan def's controls are in/out/pos, no pos2",
            SynthDescLib.global[\renderLin].controls.collect { |c| c.name }.asArray
                .includesAll([\in, \out, \pos, \gainsMode])
                and: { SynthDescLib.global[\renderLin].controls.collect { |c| c.name }
                    .includes(\pos2).not });
        ~ok.("...with no gain slot or gain buffer (placement is not levelled any more)",
            [\gainSlot, \outAmpBuf, \inAmpBuf].every { |k|
                SynthDescLib.global[\renderLin].controls.collect { |c| c.name }
                    .includes(k).not });
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x5, body: \panVbap, inChans: 1, speakers: \nowhere )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("a pan entry naming an array ~speakers does not have lists the known ones",
            msg.contains("nowhere") and: { msg.contains("main") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x6, body: \hoaEncode, inChans: 1, speakers: \main )],
            ~synthBodies, ~synthMetadata, ~synthDefaults) });
        ~ok.("geometry keys are per BODY: speakers: on hoaEncode is refused",
            msg.contains("speakers") and: { msg.contains("order") }, msg);

        // ------------------------------------------------------------------
        // 3. startNodes refuses a ~nodes entry whose widths do not fit
        // ------------------------------------------------------------------
        ~groupIDs = ( source: 1700, fx: 1701 );
        // each in its own call: startNodes throws at the first bad entry
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n1: ( group: \source, def: \dc1, id: 9300 ),
              n1r: ( group: \source, def: \renderLin, id: 9301, from: \n1, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("`from:` on a node throws, naming the node and `to:` on the source",
            msg.contains("n1r") and: { msg.contains("gone") }
                and: { msg.contains("`to: \\n1r`") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n1c: ( group: \fx, def: \renderLin, id: 9302, reads: [ \mainOut ],
                     to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("`reads:` on a node throws, naming readsBus:",
            msg.contains("n1c") and: { msg.contains("readsBus:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n2: ( group: \source, def: \dc1, id: 9302 ) ), ~sends, ~groupIDs, 300) });
        ~ok.("a body that writes out: but whose node declares neither is refused as SILENT",
            msg.contains("SILENT"), msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n3: ( group: \source, def: \dc1, id: 9303, to: \n3r ),
              n3r: ( group: \source, def: \dc2, id: 9304, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a to: target that is not a pan body (reads no chain bus) is refused",
            msg.contains("not a built ~synthDefs"), msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n4: ( group: \source, def: \dc2, id: 9305, to: \n4r ),
              n4r: ( group: \source, def: \renderLin, id: 9306, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a 2-wide source into a 1-input pan is refused, both widths named",
            msg.contains("writes 2 channels") and: { msg.contains("reads 1") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n5: ( group: \source, def: \dc1, id: 9307, to: \n5r ),
              n5r: ( group: \source, def: \renderLin, id: 9308, to: \frontOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("an 8-wide pan written to a 2-wide destination is refused",
            msg.contains("8 channels") and: { msg.contains("2 wide") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n6: ( group: \source, def: \dc1, id: 9309, to: \n6r ),
              n6r: ( group: \source, def: \renderLin, id: 9310, to: \nowhere ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a to: naming neither a node nor a bus lists the known nodes and buses",
            msg.contains("nowhere") and: { msg.contains("mainOut") } and: { msg.contains("n6r") },
            msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n7: ( group: \source, def: \dc1, id: 9311, to: \frontOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a to: that is narrower than the 1-wide body is fine (no throw)",
            msg.isEmpty or: { msg.contains("channels, but").not }, msg);
        0.4.wait; s.sendMsg("/n_free", 9311); s.sync;
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n7c: ( group: \source, def: \dc2, id: 9389, to: '1->frontOut' ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a one-channel cable into a wider ~sends bus fills its first channel (no throw)",
            msg.isEmpty or: { msg.contains("one channel, but").not }, msg);
        0.4.wait; s.sendMsg("/n_free", 9389); s.sync;
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n8r: ( group: \source, def: \renderLin, id: 9312, from: \ghost, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("an old from: throws, naming it, the node and to:",
            msg.contains("ghost") and: { msg.contains("n8r") } and: { msg.contains("to:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( mainOut: ( group: \source, def: \dc1, id: 9330 ),
              n8w: ( group: \source, def: \dc1, id: 9331, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a to: that is both a ~nodes entry and a ~sends bus is refused, naming it",
            msg.contains("both") and: { msg.contains("mainOut") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n8a: ( group: \source, def: \dc1, id: 9332, to: \n8p ),
              n8p: ( group: \source, def: \renderLin, id: 9333, to: \mainOut,
                     readsBus: [ \ambi ] ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a node fed by a to: link AND readsBus: is refused",
            msg.contains("n8p") and: { msg.contains("readsBus") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n9: ( group: \source, def: \dc1, id: 9313, to: \mainOut,
                    render: ( def: \renderLin, to: \mainOut, pos: 45 ) ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a leftover render: throws, naming to: as the replacement",
            msg.contains("n9") and: { msg.contains("render:") } and: { msg.contains("gone") }
                and: { msg.contains("to:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( c1: ( group: \source, def: \passMono, id: 9314, to: \c2 ),
              c2: ( group: \source, def: \passMono, id: 9315, to: \c1 ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a cycle of to: links throws", msg.contains("cycle"), msg);
        // across groups, the writer's group must come first in ~groups
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( g1: ( group: \fx, def: \dc1, id: 9316, to: \g1r ),
              g1r: ( group: \source, def: \renderLin, id: 9317, to: \mainOut ) ),
            ~sends, ~groupIDs, 300, [ \source, \fx ]) });
        ~ok.("a reader in an EARLIER group than its writer is refused, naming both groups",
            msg.contains("g1r") and: { msg.contains("source") } and: { msg.contains("fx") }
                and: { msg.contains("silence") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( g2: ( group: \source, def: \dc1, id: 9318, to: \g2r ),
              g2r: ( group: \fx, def: \renderLin, id: 9319, to: \mainOut ) ),
            ~sends, ~groupIDs, 300, [ \fx ]) });
        ~ok.("...and so is a cross-group link whose groups ~groups does not both list",
            msg.contains("g2r") and: { msg.contains("cannot be") }, msg);
        // start order: pure, no server
        {
            var plan = ~serverFramework.planLinks(
                ( a_pan: ( group: \source, def: \renderLin, to: \mainOut ),
                  b_pan: ( group: \fx,     def: \renderLin, to: \mainOut ),
                  z_src: ( group: \source, def: \dc1, to: [ \a_pan, \b_pan ] ),
                  m_free: ( group: \source, def: \dc1, to: \mainOut ) ),
                ~sends, [ \source, \fx ]);
            ~ok.("planLinks: the writer starts before BOTH of its readers (fan-out is fine),"
                ++ " otherwise name order",
                plan[\order] == [ \m_free, \z_src, \a_pan, \b_pan ], plan[\order].asString);
        }.value;

        // ------------------------------------------------------------------
        // 3b. PATCH CABLES, pure: planLinks + planBuses, no server. docs/nodes-to-plan.md 3a
        // ------------------------------------------------------------------
        {
            var pn = { |to| ( group: \fx, def: \renderLin, to: to ) };
            var plan = { |nodeCfgs|
                var p = ~serverFramework.planLinks(nodeCfgs, ~sends, [ \source, \fx ]);
                ( plan: p, buses: ~serverFramework.planBuses(nodeCfgs, ~sends, p, 300) ) };
            var r;

            // one writer, two pans: the writer's own bus, both read it, no copy
            r = plan.(( r: ( group: \source, def: \dc1, to: [ \p1, \p2 ] ),
                p1: pn.(\mainOut), p2: pn.(\mainOut) ));
            ~ok.("fan-out writer: one private bus, both pans read it directly, no copy",
                r[\buses][\copies].isEmpty
                    and: { r[\buses][\outBus][\r] == r[\buses][\inBus][\p1] }
                    and: { r[\buses][\inBus][\p1] == r[\buses][\inBus][\p2] }
                    and: { r[\buses][\nextBus] == 301 },
                r[\buses].asString);

            // two writers, one pan: both write the pan's bus, no copy
            r = plan.(( a: ( group: \source, def: \dc1, to: \p ),
                b: ( group: \source, def: \dc1, to: \p ), p: pn.(\mainOut) ));
            ~ok.("two writers into one node: both write its bus, it hears the sum, no copy",
                r[\buses][\copies].isEmpty
                    and: { r[\buses][\outBus][\a] == r[\buses][\inBus][\p] }
                    and: { r[\buses][\outBus][\b] == r[\buses][\inBus][\p] },
                r[\buses].asString);

            // the plan's example: a -> [pan, eq], b -> pan needs exactly one copy
            r = plan.(( a: ( group: \source, def: \dc1, to: [ \pan, \eq ] ),
                b: ( group: \source, def: \dc1, to: \pan ),
                pan: pn.(\mainOut), eq: pn.(\mainOut) ));
            ~ok.("a -> [pan, eq], b -> pan: exactly one copy, from a's bus onto pan's",
                r[\buses][\copies].size == 1
                    and: { r[\buses][\copies][0][\writer] == \a }
                    and: { r[\buses][\copies][0][\target] == \pan }
                    and: { r[\buses][\copies][0][\width] == 1 }
                    and: { r[\buses][\copies][0][\src] == r[\buses][\outBus][\a] }
                    and: { r[\buses][\copies][0][\dst] == r[\buses][\inBus][\pan] },
                r[\buses][\copies].asString);
            ~ok.("...b writes pan's bus, eq reads a's bus directly, two distinct buses",
                r[\buses][\outBus][\b] == r[\buses][\inBus][\pan]
                    and: { r[\buses][\inBus][\eq] == r[\buses][\outBus][\a] }
                    and: { [ r[\buses][\inBus][\pan], r[\buses][\inBus][\eq] ].asSet.size == 2 },
                r[\buses].asString);

            // writers with the SAME target set share one bus: no copies
            r = plan.(( a: ( group: \source, def: \dc1, to: [ \pan, \eq ] ),
                b: ( group: \source, def: \dc1, to: [ \eq, \pan ] ),
                pan: pn.(\mainOut), eq: pn.(\mainOut) ));
            ~ok.("two writers both to [pan, eq]: ONE shared bus, both read it, zero copies",
                r[\buses][\copies].isEmpty
                    and: { r[\buses][\outBus][\a] == r[\buses][\outBus][\b] }
                    and: { r[\buses][\inBus][\pan] == r[\buses][\outBus][\a] }
                    and: { r[\buses][\inBus][\eq] == r[\buses][\outBus][\a] }
                    and: { r[\buses][\nextBus] == 301 },
                r[\buses].asString);

            // a node and a ~sends bus in one fan-out: the send always gets a copy
            r = plan.(( a: ( group: \source, def: \dc1, to: [ \pan, \frontOut ] ),
                pan: pn.(\mainOut) ));
            ~ok.("a -> [pan, a ~sends bus]: pan reads a's bus, the send gets one copy",
                r[\buses][\copies].size == 1
                    and: { r[\buses][\copies][0][\kind] == \send }
                    and: { r[\buses][\copies][0][\dst] == ~sendNamed.(\frontOut)[\bus] }
                    and: { r[\buses][\inBus][\pan] == r[\buses][\outBus][\a] },
                r[\buses][\copies].asString);

            // a single send target is written straight, no private bus at all
            r = plan.(( a: ( group: \source, def: \dc1, to: \frontOut ) ));
            ~ok.("a -> one ~sends bus: written straight onto it, no private bus, no copy",
                r[\buses][\copies].isEmpty
                    and: { r[\buses][\outBus][\a] == ~sendNamed.(\frontOut)[\bus] }
                    and: { r[\buses][\nextBus] == 300 },
                r[\buses].asString);
        }.value;

        // ------------------------------------------------------------------
        // 4. FUNCTIONAL: a running source, panned by a to: node, onto a bus
        // ------------------------------------------------------------------
        {
            var level = { |bus, w| ~ppMeter.(bus, w, 0.4) };
            var run = { |nodeCfgs, w, bus|
                var res;
                started = ~serverFramework.startNodes(s, nodeCfgs, ~sends, ~groupIDs, 300);
                0.6.wait;     // startPersistentSynth schedules its /s_new 0.2 s ahead
                res = level.(bus, w);
                started.do(_.free);
                ~serverFramework.nodeCopies.do { |c| c[\synth].free };
                s.sync;
                res
            };
            // a source node `r` whose to: names the pan node `rp`
            var pan = { |src, panDef, to, pos|
                ( r: ( group: \source, def: src, id: 9400, to: \rp ),
                  rp: ( group: \source, def: panDef, id: 9401, to: to,
                        // a pan is mono: one `pos`
                        args: [ \pos, pos ] ) ) };

            got = run.(pan.(\dc1, \renderLin, \mainOut, 45), 8, 64);
            near.("~nodes to: panLinear pos 45: 0.5 (the DC body) on channel 1 only",
                got, [0, 0.5, 0, 0, 0, 0, 0, 0]);
            got = run.(pan.(\dc1, \renderLin, \mainOut, 22.5), 8, 64);
            near.("...pos 22.5: 0.25 on channels 0 and 1 (linear gains 0.5 / 0.5)",
                got, [0.25, 0.25, 0, 0, 0, 0, 0, 0]);
            got = run.(pan.(\dc1, \renderRing, \mainOut, 22.5), 8, 64);
            near.("...panRing pos 22.5: 0.5 * 0.7071 on channels 0 and 1",
                got, [0.5 * 0.5.sqrt, 0.5 * 0.5.sqrt, 0, 0, 0, 0, 0, 0]);
            got = run.(pan.(\dc1, \renderVbap, \mainOut, 135), 8, 64);
            near.("...panVbap pos 135: 0.5 on speaker 3 alone",
                got, [0, 0, 0, 0.5, 0, 0, 0, 0]);
            got = run.(( r: ( group: \source, def: \dc2, id: 9400, to: [ '0->rpL', '1->rpR' ] ),
                         rpL: ( group: \source, def: \renderLin, id: 9401, to: \mainOut, args: [ \pos, 0 ] ),
                         rpR: ( group: \source, def: \renderLin, id: 9402, to: \mainOut, args: [ \pos, 180 ] ) ), 8, 64);
            near.("...a 2-wide source through two mono pans ('0->'/'1->' cables) at 0 and 180:"
                ++ " each half at its own place (0.5 on channels 0 and 4)", got, [0.5, 0, 0, 0, 0.5, 0, 0, 0]);
            got = run.(pan.(\dc1, \renderHoa3, \ambi, 90), 16,
                ~sendNamed.(\ambi)[\bus]);
            near.("...hoaEncode order 3 onto \\ambi at pos 90: W = 0.5, Y = -0.5 sqrt(3)",
                got[0..3], [0.5, -0.5 * 3.sqrt, 0, 0]);
            got = run.(( r: ( group: \source, def: \dc1, id: 9400, to: \mainOut ) ), 8, 64);
            near.("a plain `to:` writes the body straight to the destination (0.5 on"
                ++ " channel 0, nothing placed)", got, [0.5, 0, 0, 0, 0, 0, 0, 0]);
            // fan-out: one source, two pans on the one private bus; they sum on the destination
            got = run.(( r: ( group: \source, def: \dc1, id: 9400, to: [ \p1, \p2 ] ),
                p1: ( group: \source, def: \renderLin, id: 9401, to: \mainOut,
                      args: [ \pos, 0 ] ),
                p2: ( group: \source, def: \renderLin, id: 9402, to: \mainOut,
                      args: [ \pos, 45 ] ) ), 8, 64);
            near.("fan-out: one source to [p1, p2] -- two pans sum on the destination"
                ++ " (0.5 on channel 0 and on channel 1)", got, [0.5, 0.5, 0, 0, 0, 0, 0, 0]);
            ~ok.("...and the fan-out needed no copy node", ~serverFramework.nodeCopies.isEmpty);
            // two writers into one pan: it hears the sum (0.5 + 0.5 = 1.0 on channel 0)
            got = run.(( a: ( group: \source, def: \dc1, id: 9400, to: \p ),
                b: ( group: \source, def: \dc1, id: 9403, to: \p ),
                p: ( group: \source, def: \renderLin, id: 9401, to: \mainOut,
                     args: [ \pos, 0 ] ) ), 8, 64);
            near.("two writers into one pan: it hears the SUM (1.0 on channel 0)",
                got, [1.0, 0, 0, 0, 0, 0, 0, 0]);
            // the plan's example: a -> [pan, eq], b -> pan. pan hears a+b, eq hears a.
            got = run.(( a: ( group: \source, def: \dc1, id: 9400, to: [ \pan, \eq ] ),
                b: ( group: \source, def: \dc1, id: 9403, to: \pan ),
                pan: ( group: \source, def: \renderLin, id: 9401, to: \mainOut,
                       args: [ \pos, 0 ] ),
                eq: ( group: \source, def: \renderLin, id: 9402, to: \mainOut,
                      args: [ \pos, 45 ] ) ), 8, 64);
            near.("a -> [pan, eq], b -> pan: pan (ch 0) hears a+b = 1.0, eq (ch 1) hears a = 0.5",
                got, [1.0, 0.5, 0, 0, 0, 0, 0, 0]);
            ~ok.("...through exactly one linkCopy1 node, after a and before pan",
                ~serverFramework.nodeCopies.size == 1
                    and: { ~serverFramework.nodeCopies[0][\def] == \linkCopy1 }
                    and: { ~serverFramework.nodeCopies[0][\writer] == \a },
                ~serverFramework.nodeCopies.asString);
            // two writers sharing one target set: one bus, no copy, both heard by both
            got = run.(( a: ( group: \source, def: \dc1, id: 9400, to: [ \pan, \eq ] ),
                b: ( group: \source, def: \dc1, id: 9403, to: [ \pan, \eq ] ),
                pan: ( group: \source, def: \renderLin, id: 9401, to: \mainOut,
                       args: [ \pos, 0 ] ),
                eq: ( group: \source, def: \renderLin, id: 9402, to: \mainOut,
                      args: [ \pos, 45 ] ) ), 8, 64);
            near.("two writers both to [pan, eq]: one shared bus, each pan hears a+b = 1.0",
                got, [1.0, 1.0, 0, 0, 0, 0, 0, 0]);
            ~ok.("...with no copy node", ~serverFramework.nodeCopies.isEmpty);
            // a node and a ~sends bus in one fan-out
            got = run.(( a: ( group: \source, def: \dc1, id: 9400, to: [ \pan, \frontOut ] ),
                pan: ( group: \source, def: \renderLin, id: 9401, to: \mainOut,
                       args: [ \pos, 0 ] ) ), 2, ~sendNamed.(\frontOut)[\bus]);
            near.("a -> [pan, a ~sends bus]: the send hears a through a copy (0.5 on its"
                ++ " channel 0)", got, [0.5, 0]);
            // linkCopy: -1 is "not connected", it must not touch hardware bus 0
            ~ok.("linkCopy1's in and out default to -1 (not connected), like every bus control",
                SynthDescLib.global[\linkCopy1].controls.collect { |c| [ c.name, c.defaultValue ] }
                    .asArray.sort { |a, b| a[0] <= b[0] } == [ [ \in, -1 ], [ \out, -1 ] ]);
            // what a boot builds: 1..the chain pool's slot width, plus every width a link carries
            ~serverFramework.buildLinkCopies(s, ~serverFramework.linkCopyWidthsFor(
                ( x: ( def: \dc2, group: \source, to: \y ) ), 3));
            ~ok.("buildLinkCopies(linkCopyWidthsFor(nodes, 3)) builds linkCopy1..3"
                ++ " (and linkCopyWidths, which the Lua send map exports, lists them)",
                ~serverFramework.linkCopyWidths.includesAll([1, 2, 3])
                    and: { SynthDescLib.global[\linkCopy3].notNil });
            {
                var syn = Synth(\linkCopy1, [ \out, 70 ], s);   // `in` left at -1
                var lvl;
                s.sync; 0.3.wait;
                lvl = ~ppMeter.(70, 1, 0.3);
                syn.free; s.sync;
                ~ok.("an unwired linkCopy (in = -1) writes silence", lvl.abs.maxItem < 1e-6, lvl.asString);
            }.value;
            // linkFade<W>: the same copy under an asr envelope; fadeGate 0 fades, then frees the group
            ~ok.("buildLinkCopies also builds linkFade<W> and records linkFadeWidths (the Lua send map's link_fade_widths)",
                ~serverFramework.linkFadeWidths.includesAll([1, 2, 3])
                    and: { SynthDescLib.global[\linkFade3].notNil });
            ~ok.("linkFade1 defaults: in -1, out -1, fadeGate 1, fadeTime 0, fadeCurve -4, doneAction 14",
                SynthDescLib.global[\linkFade1].controls.collect { |c| [ c.name, c.defaultValue ] }
                    .asArray.sort { |a, b| a[0] <= b[0] }
                    == [ [ \doneAction, 14 ], [ \fadeCurve, -4 ], [ \fadeGate, 1 ], [ \fadeTime, 0 ], [ \in, -1 ], [ \out, -1 ] ]);
            {
                var gid = 9450, gone = false, w;
                w = OSCFunc({ |msg| if(msg[1] == gid) { gone = true } }, '/n_end', s.addr);
                s.sendMsg("/g_new", gid, 0, 1);
                s.sendMsg("/s_new", \linkFade1, 9451, 1, gid, \fadeTime, 0.05);
                s.sync; 0.2.wait;
                ~ok.("...a linkFade at fadeGate 1 leaves its group standing", gone.not);
                s.sendMsg("/n_set", 9451, \fadeGate, 0);
                0.3.wait;
                w.free;
                ~ok.("...fadeGate 0 fades it out and then frees its group (doneAction 14)", gone);
                if(gone.not) { s.sendMsg("/n_free", gid) };
            }.value;
        }.value;

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("renders (pan bodies + ~nodes to:)", 64);
    };
});
