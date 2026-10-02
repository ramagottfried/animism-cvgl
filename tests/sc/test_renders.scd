/*
============================================================================
Spatialisation as config: a PAN BODY is built by a ~synthDefs entry, and a ~nodes
entry with `from:` wires a source through it.

A body offers a SOURCE (`out:`) and the def names no speaker array, no
ambisonic format, no panning method and no bus. Placement is a pan body
(synths/panLinear.scd, panRing.scd, panVbap.scd, hoaEncode.scd) built per
geometry by a ~synthDefs entry that carries the geometry as build keys:

    ( name: \renderRing, body: \panRing,   inChans: 1, speakers: \main )
    ( name: \renderHoa3, body: \hoaEncode, inChans: 1, order: 3 )

and a pan is its own ~nodes entry that names its source with `from:`:

    src:    ( group: \source, def: \src ),
    srcPan: ( group: \source, def: \renderRing, from: \src, to: \mainOut,
              args: [ \pos, 45 ] )

The old shape (a `render:` offer, ~renders, `renders:` on a ~synthDefs entry, gain
slots, ~stages, `stage: \send`, a ~nodes `out:` level table) is GONE, and each of
those throws -- section 1 asserts every one throws and says what to do instead.

Sections:
  1. every removed form throws with its replacement named.
  2. a ~synthDefs entry carries the geometry: the widths the def announces follow
     the entry (one body file, several geometries), and a bad entry is
     caught while the def compiles.
  3. config-level checks on a ~nodes `to:`/`from:` (startNodes refuses a
     width that does not fit, a def that is not a pan body, an unknown `from:`,
     a `from:` target with `to:`, a leftover `render:`, a cycle, a reader whose
     group runs before its source's, neither `to:` nor a reader) and planLinks'
     start order (source before reader whatever the names, fan-out).
  4. FUNCTIONAL: startNodes with a real ~nodes `from:` link and real audio -- the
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
                   front: ( chans: 2, azim: [30, -30] ) ));
        // A test-local source body: a constant on its own `out` bus, 1 or 2 wide.
        ~synthBodies[\dcSrc] = { |inChans|
            ~synthOutputWrapper.value(( out: DC.ar(0.5) ! inChans )) };
        ~ppBuild.([
            ( name: \dc1,       body: \dcSrc,     inChans: 1 ),
            ( name: \dc2,       body: \dcSrc,     inChans: 2 ),
            ( name: \renderLin, body: \panLinear, inChans: 1, speakers: \main ),
            ( name: \renderLin2, body: \panLinear, inChans: 2, speakers: \main ),
            ( name: \renderLinF, body: \panLinear, inChans: 1, speakers: \front ),
            ( name: \renderLinF2, body: \panLinear, inChans: 2, speakers: \front ),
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
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a `renders:` KEY on a ~synthDefs entry throws, pointing at a pan body entry"
            ++ " and ~nodes from:",
            msg.contains("renders:") and: { msg.contains("gone") }
                and: { msg.contains("panVbap") } and: { msg.contains("from:") }, msg);
        msg = errOf.({ ~serverFramework.packNodes(
            ( v: ( group: \source, def: \dc1, out: ( encoded: 1.0 ) ) )) });
        ~ok.("a ~nodes `out:` LEVEL TABLE throws, pointing at to: / from:",
            msg.contains("out:") and: { msg.contains("to:") } and: { msg.contains("from:") }
                and: { msg.contains("\\v") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x2, body: \panLinear, inChans: 1, speakers: \main,
               stage: \send, to: [\mainOut] )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a `stage: \\send` entry (the old ~stages form) is rejected by name",
            msg.contains("x2") and: { msg.contains("stage") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x3, body: \panRing, inChans: 1, speakers: \main, sepakers: \main )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("an UNKNOWN ~synthDefs entry key is rejected by ~synthBuildKeys, naming it and the"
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
            [( name: \x4, body: \noSuchBody, inChans: 1 )], ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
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
        ~ok.("...with two inputs it reads 2 and still writes 8",
            ~serverFramework.inWidths[\renderLin2] == [2]
                and: { ~serverFramework.outWidths[\renderLin2] == 8 });
        ~ok.("hoaEncode order 3 announces 16, order 1 announces 4",
            ~serverFramework.outWidths[\renderHoa3] == 16
                and: { ~serverFramework.outWidths[\renderHoa1] == 4 });
        ~ok.("a body that offers out: announces its own width (the 2-wide source says 2)",
            ~serverFramework.outWidths[\dc2] == 2 and: { ~serverFramework.outWidths[\dc1] == 1 });
        ~ok.("...and the pan def's controls are in/out and one pos per input",
            SynthDescLib.global[\renderLin2].controls.collect { |c| c.name }.asArray
                .includesAll([\in, \out, \pos, \pos2]));
        ~ok.("...with no gain slot or gain buffer (placement is not levelled any more)",
            [\gainSlot, \outAmpBuf, \inAmpBuf].every { |k|
                SynthDescLib.global[\renderLin].controls.collect { |c| c.name }
                    .includes(k).not });
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x5, body: \panVbap, inChans: 1, speakers: \nowhere )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("a pan entry naming an array ~speakers does not have lists the known ones",
            msg.contains("nowhere") and: { msg.contains("main") }, msg);
        msg = errOf.({ ~serverFramework.loadOrBuildSynths(
            [( name: \x6, body: \hoaEncode, inChans: 1, speakers: \main )],
            ~synthBodies, ~synthBuildKeys, ~synthMetadata) });
        ~ok.("geometry keys are per BODY: speakers: on hoaEncode is refused",
            msg.contains("speakers") and: { msg.contains("order") }, msg);

        // ------------------------------------------------------------------
        // 3. startNodes refuses a ~nodes entry whose widths do not fit
        // ------------------------------------------------------------------
        ~groupIDs = ( source: 1700, fx: 1701 );
        // each in its own call: startNodes throws at the first bad entry
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n1: ( group: \source, def: \dc1, id: 9300, to: \mainOut ),
              n1r: ( group: \source, def: \renderLin, id: 9301, from: \n1, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a node that is read with from: AND has to: is refused",
            msg.contains("n1") and: { msg.contains("has `to:`") }
                and: { msg.contains("from:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n2: ( group: \source, def: \dc1, id: 9302 ) ), ~sends, ~groupIDs, 300) });
        ~ok.("a body that writes out: but whose node declares neither is refused as SILENT",
            msg.contains("SILENT"), msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n3: ( group: \source, def: \dc1, id: 9303 ),
              n3r: ( group: \source, def: \dc2, id: 9304, from: \n3, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a from: reader that is not a pan body (reads no chain bus) is refused",
            msg.contains("not a built ~synthDefs"), msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n4: ( group: \source, def: \dc2, id: 9305 ),
              n4r: ( group: \source, def: \renderLin, id: 9306, from: \n4, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a 2-wide source into a 1-input pan is refused, both widths named",
            msg.contains("writes 2 channels") and: { msg.contains("reads 1") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n5: ( group: \source, def: \dc1, id: 9307 ),
              n5r: ( group: \source, def: \renderLin, id: 9308, from: \n5, to: \frontOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("an 8-wide pan written to a 2-wide destination is refused",
            msg.contains("8 channels") and: { msg.contains("2 wide") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n6: ( group: \source, def: \dc1, id: 9309 ),
              n6r: ( group: \source, def: \renderLin, id: 9310, from: \n6, to: \nowhere ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a from: reader to a destination that does not exist lists the known ones",
            msg.contains("nowhere") and: { msg.contains("mainOut") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n7: ( group: \source, def: \dc1, id: 9311, to: \frontOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a to: that is narrower than the 1-wide body is fine (no throw)",
            msg.isEmpty or: { msg.contains("channels, but").not }, msg);
        0.4.wait; s.sendMsg("/n_free", 9311); s.sync;
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n8r: ( group: \source, def: \renderLin, id: 9312, from: \ghost, to: \mainOut ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("an unknown from: throws, naming it and the known nodes",
            msg.contains("ghost") and: { msg.contains("n8r") } and: { msg.contains("from:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( n9: ( group: \source, def: \dc1, id: 9313, to: \mainOut,
                    render: ( def: \renderLin, to: \mainOut, pos: 45 ) ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a leftover render: throws, naming from: as the replacement",
            msg.contains("n9") and: { msg.contains("render:") } and: { msg.contains("gone") }
                and: { msg.contains("from:") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( c1: ( group: \source, def: \renderLinF2, id: 9314, from: \c2 ),
              c2: ( group: \source, def: \renderLinF2, id: 9315, from: \c1 ) ),
            ~sends, ~groupIDs, 300) });
        ~ok.("a cycle of from: links throws", msg.contains("cycle"), msg);
        // across groups, the source's group must come first in ~groups
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( g1: ( group: \fx, def: \dc1, id: 9316 ),
              g1r: ( group: \source, def: \renderLin, id: 9317, from: \g1, to: \mainOut ) ),
            ~sends, ~groupIDs, 300, [ \source, \fx ]) });
        ~ok.("a reader in an EARLIER group than its source is refused, naming both groups",
            msg.contains("g1r") and: { msg.contains("source") } and: { msg.contains("fx") }
                and: { msg.contains("silence") }, msg);
        msg = errOf.({ ~serverFramework.startNodes(s,
            ( g2: ( group: \source, def: \dc1, id: 9318 ),
              g2r: ( group: \fx, def: \renderLin, id: 9319, from: \g2, to: \mainOut ) ),
            ~sends, ~groupIDs, 300, [ \fx ]) });
        ~ok.("...and so is a cross-group link whose groups ~groups does not both list",
            msg.contains("g2r") and: { msg.contains("cannot be") }, msg);
        // start order: pure, no server
        {
            var plan = ~serverFramework.planLinks(
                ( a_pan: ( group: \source, def: \renderLin, from: \z_src, to: \mainOut ),
                  b_pan: ( group: \fx,     def: \renderLin, from: \z_src, to: \mainOut ),
                  z_src: ( group: \source, def: \dc1 ),
                  m_free: ( group: \source, def: \dc1, to: \mainOut ) ),
                ~sends, [ \source, \fx ]);
            ~ok.("planLinks: the source starts before BOTH of its readers (fan-out is fine),"
                ++ " otherwise name order",
                plan[\order] == [ \m_free, \z_src, \a_pan, \b_pan ], plan[\order].asString);
        }.value;

        // ------------------------------------------------------------------
        // 4. FUNCTIONAL: a running source, panned by a from: node, onto a bus
        // ------------------------------------------------------------------
        {
            var level = { |bus, w| ~ppMeter.(bus, w, 0.4) };
            var run = { |nodeCfgs, w, bus|
                var res;
                started = ~serverFramework.startNodes(s, nodeCfgs, ~sends, ~groupIDs, 300);
                0.6.wait;     // startPersistentSynth schedules its /s_new 0.2 s ahead
                res = level.(bus, w);
                started.do(_.free);
                s.sync;
                res
            };
            // a source node `r` with no to:, and the pan node `rp` reading it
            var pan = { |src, panDef, to, pos|
                ( r: ( group: \source, def: src, id: 9400 ),
                  rp: ( group: \source, def: panDef, id: 9401, from: \r, to: to,
                        // one `pos`, `pos2`, ... control per channel read: a flat
                        // list, NOT [ \pos, [ a, b ] ] -- an array value sets only
                        // `pos` (measured: both halves land at the first position)
                        args: pos.asArray.collect { |deg, i|
                            [ if(i == 0) { \pos } { ("pos" ++ (i + 1)).asSymbol }, deg ] }.flatten ) ) };

            got = run.(pan.(\dc1, \renderLin, \mainOut, 45), 8, 64);
            near.("~nodes from: panLinear pos 45: 0.5 (the DC body) on channel 1 only",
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
            got = run.(pan.(\dc2, \renderLin2, \mainOut, [0, 180]), 8, 64);
            near.("...a 2-wide source with pos [0, 180]: each half at its own place"
                ++ " (0.5 on channels 0 and 4)", got, [0.5, 0, 0, 0, 0.5, 0, 0, 0]);
            got = run.(pan.(\dc1, \renderHoa3, \ambi, 90), 16,
                ~sendNamed.(\ambi)[\bus]);
            near.("...hoaEncode order 3 onto \\ambi at pos 90: W = 0.5, Y = 0.5 sqrt(3)",
                got[0..3], [0.5, 0.5 * 3.sqrt, 0, 0]);
            got = run.(( r: ( group: \source, def: \dc1, id: 9400, to: \mainOut ) ), 8, 64);
            near.("a plain `to:` writes the body straight to the destination (0.5 on"
                ++ " channel 0, nothing placed)", got, [0.5, 0, 0, 0, 0, 0, 0, 0]);
            // fan-out: one source, two pans on the one private bus; they sum on the destination
            got = run.(( r: ( group: \source, def: \dc1, id: 9400 ),
                p1: ( group: \source, def: \renderLin, id: 9401, from: \r, to: \mainOut,
                      args: [ \pos, 0 ] ),
                p2: ( group: \source, def: \renderLin, id: 9402, from: \r, to: \mainOut,
                      args: [ \pos, 45 ] ) ), 8, 64);
            near.("fan-out: two pans reading one source sum on the destination"
                ++ " (0.5 on channel 0 and on channel 1)", got, [0.5, 0.5, 0, 0, 0, 0, 0, 0]);
        }.value;

        ~ok.("scsynth survived the whole suite", s.serverRunning);
        ~report.("renders (pan bodies + ~nodes from:)", 39);
    };
});
