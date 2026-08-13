/*
============================================================================
CVGL Server Boot Script

Project-specific boot script for the "cvgl" Lua-controlled server setup.
Generic mechanics live in ServerFramework.scd; this file holds only the
settings that make this project what it is (ports, bus/id defs, sample
path, synth load order, persistent synths).

See the SuperCollider repo z_backup/SeqSynths.scd for the original
monolithic version this was split from (reference only, nothing loads it).

Runs either in the IDE (evaluate the block below) or headless, via the
SuperCollider repo's sclang-run.sh, which adds a REPL and a Ctrl-C that
shuts down cleanly.

KEEP the ~bootServer.() below commented out. Uncommented it precedes a block
with `var` declarations, and sclang requires every `var` to come before every
other statement in a file -- it then discards the whole file SILENTLY: no
error, no output, exit 0. It is a no-op on a fresh interpreter anyway (at that
point ~bootServer is still nil), and the block ends by calling it. Type
`~bootServer.()` at the prompt to re-boot by hand.
See ARCHITECTURE.md section 9 dev notes.
============================================================================
*/

//~bootServer.();

(

// ==========================================================================
// PROJECT SETTINGS -- paths and ports first, then the routing blocks.
// ==========================================================================

// `var` FIRST, before every other statement in the file: sclang compiles a file
// as one function body, and a declaration after any statement makes it discard
// the whole file silently -- no error, no output, exit 0.
var udpPort = 9999;    // << make sure this matches the config.json for send to from lua
var sendToPort = 8888; // Port to send OSC messages to i.e. cvgl server

~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";
~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

~samplePath = "/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav";

// Where this project lives, for writing the synth control manifest.
// Resolved at FILE scope on purpose, and it has to stay that way:
// thisProcess.nowExecutingPath is nil when you evaluate a selection in the IDE,
// so computing it inside a function would work headless and silently fall back
// to the literal interactively.
~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname }
    ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev" };

// Where designed decoder matrices live, and where ~writeVenue exports the room.
~venueDir = ~libPath +/+ "../venue";

// 8-channel surround test rig. The device does NOT have to have 8 outputs:
// scsynth boots whatever it is asked for -- measured at 2, 8 and 64 on a
// 2-channel built-in output -- and simply allocates buses the hardware never
// reads. ~bootServer warns which channels are inaudible rather than refusing.
~nOuts = 8;

// Re-run ~reloadSynths/~writeControls on every save. Set false for a show: the
// cost is not the polling (~80us/s) but that saving a SynthDef rewrites
// synth_controls.lua, which reloads the cue and resets cueTime.
~autoWatchSynths = true;

// ==========================================================================
// PROJECT SETTINGS -- everything specific to this project, in one place.
//
// The blocks below read top to bottom. Names are Symbols resolved at boot, so
// forward references between them are fine: ~hardware names a ~sends
// destination declared after it, and ~renders names one too.
//
// The through-line: a SynthDef names NONE of this. It offers a source and a
// position, and reads a bus by name. Where that goes, how it is placed, which
// speakers it ends on and which converter channel it leaves by are all decided
// here, per piece -- so the same def follows the piece rather than the piece
// following the def.
// ==========================================================================

// 1. THE CONVERTER PATCH -- the only place hardware channel numbers appear,
// and the generated wrappers are the only synths that touch them. Everything
// else writes to a private bus and never knows where the room is patched, so
// moving the rig to different converter channels is one number here.
//
//   out.from  a ~sends destination, carried OUT to `startCh`..
//   in.to     a ~sends destination, filled FROM input channel `startCh`..
//
// The width comes from the destination, so it is stated once. Each wrapper gets
// a lagged `gain` and an instant `mute`, and NO gains buffer -- an unset buffer
// reads bufnum 0 and every gain is zero, which here is the whole rig, silent,
// with no error. IDs are assigned and exported, so Lua can mute a stream.
~hardware = (
    out: [ ( from: \mainOut, startCh: 0 ) ],       // -> outs 0..7

    // The stereo monitor feed, if the interface has the channels for it:
    // , ( from: \monOut, startCh: 8 )             // -> outs 8..9

    in:  [ ( to:   \liveIn,  startCh: 0 ) ]        // ins 0..1 ->
);

// 2. THE ROOM -- geometry, and nothing else. Independent of the patch above:
// the same array moves to different converter channels at a different venue
// without its geometry changing.
//
//   chans     how many channels this array has. Required.
//   POSITIONS in IRCAM Spat's naming -- one key per array, flat and
//             interleaved, angles in DEGREES, distances in metres:
//
//               azim: [a, ...]        just angles, the common case
//               ad:   [a, d, ...]     azimuth + distance
//               aed:  [a, e, d, ...]  + elevation, for a dome
//               xy:   [x, y, ...]     cartesian, x front, y left
//               xyz:  [x, y, z, ...]  + z up
//
// Azimuth 0 is straight ahead, currently positive counter-clockwise (so 90 is
// LEFT) -- see the deferred fix in docs/sc-routing-plan.md; it is due to become
// positive clockwise. Everything is 3D: elevation and z are zero unless set,
// and VBAP's ring-vs-dome choice is derived from the positions rather than
// declared, so it cannot contradict them.
//
// Read these with ~speakerArray.(\name), which throws naming the known arrays;
// a bare ~speakers[\mian] returns nil and surfaces somewhere else entirely.
~speakers = (
    // The test rig: 8 speakers on an even ring, speaker 0 straight ahead. Even
    // spacing means `ring` (PanAz) works as well as `vbap`, and 8 speakers is
    // enough for ambisonics to actually resolve azimuth -- which two never was.
    main:    ( chans: ~nOuts,
               azim: [0, 45, 90, 135, 180, 225, 270, 315] ),

    // A conventional stereo pair, for the monitor decode below.
    monitor: ( chans: 2, azim: [30, -30] )

    // , house: ( chans: 4, azim: [-135, -45, 45, 135] )       // uneven: VBAP
    // , subs:  ( chans: 2, ad: [-90, 3.5, 90, 3.5] )          // with distance
    // , dome:  ( chans: 4, aed: [0, 30, 2,  90, 30, 2,        // with elevation
    //                            180, 30, 2,  270, 30, 2] )
    // , front: ( chans: 2 )                                   // no geometry
);

// 3. INTERNAL BUSES -- every bus a signal can be written to. NO bus numbers
// except the first anchor, and all of them private: ~hardware owns the
// converter channels in both directions, so nothing here may sit in the
// hardware range.
//
// A destination states a WIDTH and nothing else. What it CARRIES is decided by
// whoever writes to it (a ~renders entry, a ~hardware wrapper) and whoever
// reads it (a ~decoders entry, a def's ~synthInputWrapper) -- so nothing here
// can disagree with anything there, because nothing here restates it.
//
//   chans        a number, or a FUNCTION resolved at pack time. A function
//                because the helpers that answer "how wide is \main" or "how
//                wide is order 3" do not exist yet while this block is read.
//   inputMatrix  every voice's dry tap feeds this one -- the effect sends.
//                Declared once here rather than per synth, so adding a rig-wide
//                send is one line and no SynthDef edit; a def opts out by not
//                offering a `dry` tap, which is how the reverb avoids feeding
//                the bus it reads.
//   bus          optional: a destination without one starts where the previous
//                ended. An explicit bus ANCHORS it and re-bases what follows.
//                The first entry needs one, above the hardware range.
//
// The auxAmpBuf INDEX ORDER is NOT this list -- it is the gain slots: the
// inputMatrix destinations here, then every distinct ~renders name.
~sends = [
    ( name: \mainOut, bus: 64, chans: { ~chansOf.(\main) } ),   // -> 64..71
    ( name: \monOut,           chans: { ~chansOf.(\monitor) } ),// -> 72..73
    ( name: \ambi,             chans: { ~hoaChans.(3) } ),      // -> 74..89
    ( name: \reverb,           chans: 2, inputMatrix: true ),   // -> 90..91
    ( name: \delay,            chans: 2, inputMatrix: true ),   // -> 92..93
    ( name: \aux1,             chans: 2, inputMatrix: true ),   // -> 94..95
    ( name: \aux2,             chans: 2, inputMatrix: true ),   // -> 96..97
    ( name: \liveIn,           chans: 2 )                       // -> 98..99
];

// 4. EXECUTION ORDER -- ORDER ONLY, this routes nothing. It decides what runs
// before what, which is what makes a decoder hear the voices that encoded and
// a master processor hear both.
//
//   \name -> id   PINS that group's ID. \source is pinned because the app
//                 clears that group and needs a value before /sc/reset arrives.
//   \name         gets an ID assigned in list order.
//
// Reading a LATER group's bus with In.ar gets SILENCE, not last block's signal
// (measured) -- so post-processing adds a bus rather than reading backwards.
// Spawned fx run after \source, never in it: inside it they are ordered by
// creation time, so one spawned before a voice would read a cleared bus.
~groups      = [ \hwIn, \source -> 1500, \fx, \decode, \master, \hwOut ];

// ...and which of those the APP may EMPTY on reset -- the spawnable regions.
// Named rather than derived: "the group with nothing persistent in it" would be
// a rule living in code and invisible here. Sent with /sc/reset, so config.json
// does not mirror these IDs.
~spawnGroups = [ \source ];

// 5. SYNTHS TO LOAD -- load order, and what SynthWatcher watches. A def missing
// from this list is not loaded at boot and not watched for edits either.
~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];

// 6. PERSISTENT INSTANCES -- the long-lived synths. IDs assigned and exported,
// addressed by name.
//
//   group  a ~groups name. Required: "where does this run" has no default worth
//          guessing, and it is what decides what this node can hear.
//   out    levels for this node's RENDERINGS, by gain-slot name. WITHOUT THIS
//          THE NODE IS SILENT -- auxAmpBuf defaults to the zeroed null buffer,
//          so every render gain reads 0. Measured: the reverb's return was
//          silent exactly this way.
//   in     levels for what it READS, by ~sends name. Optional -- inAmpBuf
//          already defaults to all ones, so a reader hears what it points at.
~nodes = (
    reverb: ( group: \fx, in: ( reverb: 1.0 ), out: ( verbOut: 1.0 ) )
);

// 7. HOW EACH SYNTH REACHES A BUS -- every entry names itself and its
// destination, no defaults. The name is the mix{} slot name. Synth files know
// none of this. No `method:` means write through unchanged.
//
//   name      what this rendering is called, and its gain slot. Two renderings
//             to one bus get two names, so they CROSSFADE rather than sum.
//   method    \linear | \ring | \vbap | \hoa
//   speakers  which ~speakers array, for the geometric methods
//   order     which ambisonic order, for \hoa
//   to        a ~sends destination, by name
//
// POSITIONS ARE DEGREES for every method -- they have to be method-independent
// once this block picks the method, or re-routing an instrument would silently
// change what its pan values mean.
~renders = (
    // Two renderings to one bus, as a proof of concept: same source, two
    // panning laws, two gain slots, so a cue can crossfade between them.
    // Neither is used by the cues -- \encoded is what they set.
    noiseSynth: [
        ( name: \mainFlat,  method: \linear, speakers: \main, to: \mainOut ),
        ( name: \mainRound, method: \vbap,   speakers: \main, to: \mainOut ),
        ( name: \encoded,   method: \hoa,    order: 3,        to: \ambi    )
    ],
    sineSlider: [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],
    bufPlayer:  [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],
    granubuf:   [ ( name: \encoded, method: \hoa, order: 3, to: \ambi ) ],

    // The reverb RETURN. \ring rather than \linear because a return at -90 has
    // to wrap around the circle, and linear has no wraparound -- it would land
    // on nothing. Still a placeholder musically: a stereo reverb spread to two
    // points of a ring is not a multichannel reverb.
    reverb:     [ ( name: \verbOut, method: \ring, speakers: \main, to: \mainOut ) ]
);

// 8. AMBISONIC DECODING -- one persistent node per entry, reading a B-format
// bus and writing speaker feeds. Several decoders may read one bus, which is
// the point of decoding per venue: one encode, several renders.
//
//   from      the ~sends destination it reads. Its WIDTH gives the order.
//   speakers  which ~speakers array it renders for
//   to        the ~sends destination it writes
//   method    \panto (even ring from `chans`, needs no positions), \modeMatch,
//             \projection, \directions, \diametric
//   matrixFile  INSTEAD of method: a matrix designed in the python/ toolkit,
//             relative to ~venueDir. Both is an error, not a precedence rule.
//   matrixKey which decoder, when matrixFile is a --bank of candidates
//   group     which ~groups group the node runs in
//   id        fixed node ID, assigned if absent
//
// Built before the synths compile: the matrix and harmonic count bake in when
// a def compiles, so a change here is ~reloadSynths.() at minimum.
~decoders = (
    mainDec: ( from: \ambi, speakers: \main,    to: \mainOut,
               method: \modeMatch,  group: \decode ),

    // A SECOND decoder on the same B-format bus -- a stereo monitor/record
    // feed. Two speakers cannot resolve azimuth from B-format (measured), so
    // this is a DOWNMIX for checking balance and mono compatibility, not for
    // judging placement. Judge placement on \main.
    monDec:  ( from: \ambi, speakers: \monitor, to: \monOut,
               method: \projection, group: \decode )
);

// What this project adds to the shared ~help.() banner: rows in the table,
// then closing lines. The generic rows live in ServerFramework.printHelp.
~helpExtraRows = [
    ["m.sendMsg(\"/g_deepFree\", ~groupIDs[\\source])", "panic: free voices, KEEP the fx"]
];
~helpFooters = [
    "more, incl. panic notes:  quick_cmds.scd"
];

// ==========================================================================
// MECHANICS
// ==========================================================================

(~libPath +/+ "ServerFramework.scd").load;

s.options.maxLogins = 2; // Allow multiple CVGL restarts (ephemeral ports consume logins)

m = ~serverFramework.makeOrReuseServer(\myServer, udpPort);
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);
m.plotTree;


// tweak freely, same as today:
m.options.memSize = 8192 * 32;        // Increase real-time memory from 8MB to 256MB
m.options.maxNodes = 1024 * 16;       // Increase max active synths/groups from 1024 to 16384
m.options.numWireBufs = 1024;         // Increase wire buffers (needed if synths have complex routing)
m.options.numBuffers = 2048;
m.options.numAudioBusChannels = 1024; // Ensure enough buses

// Hardware width. ~sends puts \main at bus 0, so these ARE the first ~nOuts
// buses -- ask for fewer than the array declares and validateSends throws,
// because the far speakers would be writing into private buses instead.
// Asking for MORE than the device has is fine and boots; checkOutputChannels
// says which channels will be inaudible.
m.options.numOutputBusChannels = ~nOuts;

~serverFramework.setupCmdPeriod(\myServer); // stop server completely with cmd-.

~bootServer = {
    // Did the SETTINGS block above actually set everything lib/ needs? Checked
    // BEFORE waitForBoot, so a missing setting costs no server start at all,
    // and reported all at once rather than one nil per cycle.
    // ~serverFramework.requirements is the list, with what each is for.
    ~serverFramework.checkRequirements;

    m.waitForBoot({
        m.freeAll;
        m.sync;

        // Recreate the app's voice group -- m.freeAll above just removed it
        // along with everything else. Must exist before /sc/reset tells the app
        // to clear it, and before any voice is spawned into it.
        // Build the execution order from ~groups -- including \source, the
        // group the app clears, which m.freeAll above just removed along with
        // everything else. Must exist before /sc/reset tells the app to clear
        // it, and before any voice is spawned into it.
        ~groupIDs = ~serverFramework.buildGroups(m, ~groups);
        ~serverFramework.packNodes(~nodes, 2000, ~renders);

        ~serverFramework.freeTrackedBuffers;
        m.sync;

        ~serverFramework.loadIfExists(~libPath +/+ "SeqLib.scd");
        ~serverFramework.loadIfExists(~libPath +/+ "PanLib.scd");
        m.sync;

        // Fill in every ~sends entry that left `bus` out, then check the whole
        // map -- widths against the arrays they claim to serve, overlaps,
        // hardware ranges. Both come FIRST, before a buffer is allocated or a
        // def compiled, because everything below reads these numbers and a bad
        // map should cost a boot rather than a rehearsal.
        ~serverFramework.packSends(~sends);
        ~serverFramework.validateSends(m, ~sends);

        // ...and is every rendering attached to something real? Checked here
        // rather than at build time because ~renders is read while a SynthDef
        // COMPILES, so a def that never loads takes its renderings with it
        // silently. Throws for a broken reference, warns for a def ~synthList
        // does not load.
        ~serverFramework.validateRenders(~renders, ~sends, ~synthList);

        // Does the interface actually have the channels ~nOuts asks for?
        // scsynth boots either way -- measured -- so this warns rather than
        // throwing: working on an 8-channel piece at a stereo desk is normal.
        ~serverFramework.checkOutputChannels(m);

        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        // ...and its opposite: the DEFAULT for inAmpBuf, so a def that reads a
        // bus hears it unless something says otherwise. Gating a send is the
        // sender's job (auxAmpBuf); a reader defaults to 1. Must precede
        // ~reloadSynths -- the bufnum bakes into every def that reads.
        ~onesBuffer = ~serverFramework.allocOnesBuffer(m, ~sends.size);
        ~bAuxBusMap = ~serverFramework.makeSendBusMap(m,
            ~sends.collect { |dest| dest[\bus] });
        ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m, 1);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        // Give every ~speakers config that declares positions its VBAP
        // buffer. Must happen BEFORE ~reloadSynths: the bufnum is baked into
        // each SynthDef at build time, like the channel count. A no-op for
        // configs with no positions.
        //
        // Note this uses ~panLib.makeVbapBuffer, NOT VBAPSpeakerArray's own
        // loadToBuffer -- that buffer corrupts scsynth's real-time heap (2D
        // layout bug in sc3-plugins; the whole story is in PanLib.scd).
        ~panLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;

        // One SynthDef per ~decoders entry, built from ~sends + ~speakers. Same
        // timing rule and the same reason as the VBAP buffers above: the decode
        // matrix and the harmonic count bake in when a def compiles. A no-op
        // while ~decoders is empty, which is how the project ships.
        ~generatedDefs = ~panLib.hoa.buildDecoders(m, ~decoders, ~speakers, ~sends);

        // One wrapper per ~hardware.out entry -- the only synths that name a
        // converter channel. Built here with the decoders because both bake
        // their numbers in when the def compiles.
        ~generatedDefs = ~generatedDefs
            ++ ~serverFramework.buildHardware(m, ~hardware, ~sends);
        m.sync;

        // No panning wrapper here on purpose: each SynthDef calls the ~panLib
        // method it wants directly, so one instrument can be VBAP'd while
        // another stays on a stereo line. See the PANNING block above.

        // ~synthOutputWrapper is NOT defined here any more -- it is generic
        // mechanics over ~sends and lives in ServerFramework.scd, so that
        // tests/sc/test_sends.scd can exercise it against a scratch destination
        // map without booting a show. What stays project-specific is ~sends
        // itself, in the SETTINGS block above.

        // This m.sync is the one that matters: it waits for /d_recv to land, so
        // the server knows \reverb before startPersistentSynth's /s_new asks for
        // it. (~writeControls needs no sync -- it reads SynthDescLib, which
        // SynthDef.add fills synchronously in the language.)
        ~reloadSynths.();
        m.sync;

        // ...and does anything READ each destination? AFTER the defs are built,
        // because that is when routeInput records which buses were pulled --
        // there is no `reader:` annotation on ~sends to go stale. Warns rather
        // than throws: declaring a send before writing the fx is normal.
        ~serverFramework.validateReaders(~sends, ~decoders, ~synthList, ~hardware);

        // Export what the SynthDefs actually accept, so lib/sc.lua can check
        // the argument names cues send. Written every boot, so it always
        // describes the server that is running.
        ~writeControls.();

        // Mirror the destination map and the node IDs to Lua, so a cue's
        // `mix{ reverb = 0.5 }` indexes the same array the server unrolled.
        ~writeSendMap.();

        // Export the room for the python/ decoder-design toolkit in the
        // SuperCollider repo. Nothing reads this at runtime -- it exists so the
        // geometry is described in exactly one place (here) rather than
        // restated in Python. See python/README.md.
        ~writeVenue.();

        // Persistent instances, from ~nodes: each in the group it names, with
        // the gain vectors it declares. `out` is what makes it audible at all --
        // an unset auxAmpBuf reads the zeroed null buffer, so every render gain
        // would be 0. Buses are not passed: the def resolved them from ~sends
        // when it compiled.
        ~levelBufs = List.new;
        // The Synth objects, by name -- so ~reverb.set(\roomSize, 0.5) still
        // works at the prompt. ~nodes is the CONFIG; this is what is running.
        ~nodeSynths = ();
        ~nodes.keys.asArray.sort.do { |name|
            var cfg = ~nodes[name];
            var args = List.new;
            var slots = ~serverFramework.gainSlots(~sends, ~renders);
            var busy;
            if(cfg[\out].notNil) {
                busy = ~serverFramework.makeLevelBuffer(m, cfg[\out], slots, "out");
                ~levelBufs.add(busy);
                args.addAll([\auxAmpBuf, busy.bufnum]);
            };
            if(cfg[\in].notNil) {
                busy = ~serverFramework.makeLevelBuffer(m, cfg[\in],
                    ~sends.collect { |d| d[\name] }, "in");
                ~levelBufs.add(busy);
                args.addAll([\inAmpBuf, busy.bufnum]);
            };
            // Only start what there is a SynthDef for -- \delay reserves an ID
            // and a place in the order without existing yet.
            if(SynthDescLib.global[cfg[\def] ? name].notNil) {
                ~nodeSynths[name] = ~serverFramework.startPersistentSynth(
                    m, cfg[\def] ? name, cfg[\id], args.asArray,
                    ~groupIDs[cfg[\group]]);
                ("  node " ++ name ++ " (id " ++ cfg[\id] ++ ") in group "
                    ++ cfg[\group] ++ " " ++ ~groupIDs[cfg[\group]]).postln;
            } {
                ("  node " ++ name ++ " reserved (id " ++ cfg[\id]
                    ++ ") -- no SynthDef, nothing started").postln;
            };
        };
        ~reverb = ~nodeSynths[\reverb];   // the running Synth, not its config

        // One decoder node per ~decoders entry, reading the B-format bus every
        // encoded voice writes to and rendering it to that decoder's speaker
        // array. Each entry names the ~groups group it runs in -- \decode by
        // default, which sits after \source in the list, so every voice has
        // already encoded by the time these read. A decoder placed before the
        // voices reads a cleared bus: silence that looks exactly like a broken
        // encoder. Naming it per entry rather than per KIND is deliberate, so
        // one decoder can be placed unusually without a rule in code.
        ~decoderNodes = ();
        ~decoders.keysValuesDo { |key, cfg|
            ~decoderNodes[key] = ~serverFramework.startPersistentSynth(
                m, cfg[\defName], cfg[\id], [
                    \in,   ~sendNamed.(cfg[\from])[\bus],
                    \out,  ~sendNamed.(cfg[\to])[\bus],
                    \gain, cfg[\gain] ? 1
                ], ~groupIDs[cfg[\group] ? \decode]);
            ("  decoder " ++ key ++ " (node " ++ cfg[\id] ++ ") running").postln;
        };

        // The converter patch, last in the node order (\hwOut). Everything
        // audible now leaves through these -- nothing else writes to an output
        // channel at all -- so each stream has one place to be gained, muted,
        // metered or recorded.
        ~hardwareNodes = ();
        ((~hardware ? ())[\in] ? []).do { |entry|
            ~hardwareNodes[entry[\to]] = ~serverFramework.startPersistentSynth(
                m, entry[\defName], entry[\id], [\gain, entry[\gain] ? 1],
                ~groupIDs[\hwIn]);
            ("  hardware wrapper " ++ entry[\to] ++ " (node " ++ entry[\id]
                ++ ") running").postln;
        };
        ((~hardware ? ())[\out] ? []).do { |entry|
            ~hardwareNodes[entry[\from]] = ~serverFramework.startPersistentSynth(
                m, entry[\defName], entry[\id], [\gain, entry[\gain] ? 1],
                ~groupIDs[\hwOut]);
            ("  hardware wrapper " ++ entry[\from] ++ " (node " ++ entry[\id]
                ++ ") running").postln;
        };

        // Tell the app to resync LAST, not first. It responds by clearing the
        // voice group and re-registering for /notify, both of which have to
        // land on a server that is already fully built -- sent earlier, the
        // m.freeAll above would wipe the group straight back out again.
        // ...and tell it which groups it may EMPTY, so that number lives here
        // rather than being mirrored in config.json where it would have to
        // match. The app corrects itself from this; its own value is only a
        // starting point.
        NetAddr("127.0.0.1", sendToPort).sendBundle(0,
            ["/sc/reset", m.addr.port] ++ ~spawnGroups.collect { |n| ~groupIDs[n] });
        m.sync;

        // Watcher last: a boot that failed earlier never leaves one polling,
        // and by here ~reloadSynths has run, so its priming scan records the
        // files in the state the server was actually built from. Idempotent --
        // a second ~bootServer.() finds the job already running and says so.
        if (~autoWatchSynths) { ~watchSynths.() };

        ("Ready -- sclang port: " + NetAddr.langPort + " and scsynth port: " + sendToPort).postln;
        ~help.();
    });
};

~serverFramework.registerBootOSC(sendToPort, ~bootServer);

~bootServer.();

)

