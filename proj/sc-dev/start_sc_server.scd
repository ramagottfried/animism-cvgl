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
// PROJECT SETTINGS -- everything specific to this project, in one place.
//
// Nothing below this block is project configuration: ~reloadSynths,
// ~writeControls, ~watchSynths and ~help are all defined by ServerFramework.scd
// and read these settings at call time. Change what this project *is* here;
// change how a server boots in ServerFramework.scd.
// ==========================================================================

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
// Declared here rather than left to its default because lib/ READS it: an
// undeclared setting is invisible in this block, which is the one place the
// project is supposed to be described. tools/audit_globals.py fails if lib/
// reads a global no boot script sets.
~venueDir = ~libPath +/+ "../venue";

// 8-channel surround test rig.
//
// The device does NOT have to have 8 outputs. scsynth boots whatever it is
// asked for -- measured at 2, 8 and 64 on a 2-channel built-in output, all of
// which start cleanly -- and simply allocates buses the hardware never reads.
// So an 8-channel piece can be worked on at a stereo desk; ~bootServer calls
// ~serverFramework.checkOutputChannels and warns which channels are inaudible,
// rather than refusing.
//
// Back to a genuinely stereo setup: set this to 2 and give ~speakers.main an
// `azim` pair, or drop its positions entirely.
~nOuts = 8; // n.b. for now assuming that granubuf outputs the same n chans as main outs

// -------------------------------- PANNING --------------------------------
// This block is the VENUE. It does NOT choose a panning method: each SynthDef
// names the one it wants, in its own file, because that is a per-instrument
// musical decision. Methods are in lib/PanLib.scd:
//
//   ~panLib.linear(sig, pan, cfg)      a LINE of channels, no wraparound,
//   ~panLib.linearGains(pan, cfg)      amplitude-preserving. CHANNEL-INDEX units.
//   ~panLib.ring(sig, pan, cfg)        a RING of EQUIDISTANT speakers,
//   ~panLib.ringGains(pan, cfg)        equal-power (PanAz). CHANNEL-INDEX units.
//   ~panLib.vbap(sig, azi, cfg)        explicit speaker angles, in DEGREES. The
//   ~panLib.vbapGains(azi, cfg)        only method handling UNEVEN spacing.
//                                      Needs a cfg with positions (azim etc).
//   ~panLib.hoa.encode(sig, azi, cfg)  spherical harmonics, in DEGREES. `cfg` is
//   ~panLib.hoa.encodeGains(azi, cfg)  an ambisonic ~sends destination, NOT a
//                                      speaker array -- ~ambiFormat.(\ambi).
//                                      A decoder turns it into speaker feeds.
//   ~panLib.widen(sigs, poss, f)       a source made of several sub-signals
//
// The *Gains variants return a per-channel gain array instead of a signal, for
// UGens that do their own mixing -- granubuf applies `amps:` per grain, inside
// the granulator. Prefer the signal form otherwise.
//
// Channel counts and speaker bufnums bake in when a SynthDef compiles, so
// changing anything here is ~reloadSynths.() at minimum.

// SPEAKER ARRAYS, by name. A SynthDef picks the one it plays through, so two
// instruments can use different arrays and different methods.
//
//   channels  how many channels this array has. Required.
//   POSITIONS in IRCAM Spat's naming -- one key per array, flat and interleaved,
//             angles in DEGREES, distances in metres:
//
//               azim: [a, ...]        just angles, the common case
//               ad:   [a, d, ...]     azimuth + distance
//               aed:  [a, e, d, ...]  + elevation, for a dome
//               xy:   [x, y, ...]     cartesian, x front, y left
//               xyz:  [x, y, z, ...]  + z up
//
// Azimuth 0 is straight ahead, positive counter-clockwise (so 90 is LEFT).
// Everything is 3D: elevation and z are zero unless you say otherwise, and there
// is no `dim` key -- VBAP's ring-vs-dome distinction is derived from whether any
// elevation is non-zero, so it cannot contradict the positions beside it.
// Positions are what VBAP and the geometry-based decoders need; ~bootServer
// turns them into a VBAP `buffer` before the synths compile.
//
// Read these as ~speakers[\name], NOT ~speakers.name -- a real method wins over
// the key, so an array called `pair` or `front` would return something else.
~speakers = (
    // The test rig: 8 speakers on an even ring, speaker 0 straight ahead,
    // counter-clockwise. Even spacing means `ring` (PanAz) works on it as well
    // as `vbap`, and 8 speakers is enough for ambisonics to actually resolve
    // azimuth -- which two never was.
    main: ( channels: ~nOuts,
            azim: [0, 45, 90, 135, 180, 225, 270, 315] ),

    // A conventional stereo pair, for the monitor decode below. Its buses are
    // PRIVATE (see ~sends): \main owns the hardware outs, so this is a feed to
    // record or route, not something the desk plays. To actually listen on it,
    // set ~nOuts = 2 and give this destination bus 0 instead of \main.
    monitor: ( channels: 2, azim: [30, -30] )

    // , house: ( channels: 4, azim: [-135, -45, 45, 135] )      // uneven: VBAP
    // , subs:  ( channels: 2, ad: [-90, 3.5, 90, 3.5] )         // with distance
    // , dome:  ( channels: 4, aed: [0, 30, 2,  90, 30, 2,       // with elevation
    //                               180, 30, 2,  270, 30, 2] )
    // , front: ( channels: 2 )                                  // no geometry
);

// AMBISONIC BUSES are NOT declared here. They are ~sends destinations that
// declare `hoaOrder:` -- see the OUTPUT DESTINATIONS block below. There is no
// separate container, because order fully determines an ambisonic format: any
// order-3 ACN/N3D signal is interchangeable with any other, so a second set of
// names discriminated nothing. (Speaker arrays are different, and that is why
// ~speakers survives: `house` and `subs` can be the same width and utterly
// different things, so the NAME carries information the width does not.)

// DECODERS -- one persistent node per entry, reading a B-format bus and writing
// a ~speakers array. Several may read the same bus.
//
//   ambi/speakers  which ambisonic ~sends destination (by its `name`, and it
//                  must declare hoaOrder) and which ~speakers array, by name
//   kind           \panto      even ring derived from `channels`; needs no positions
//                  \modeMatch  mode matching over the array's positions
//                  \projection projection (sampling) decode
//                  \directions basic per-direction decode
//                  \diametric  Gerzon diametric, for opposing pairs
//   beamShape      \basic (default), \energy, \controlled
//   match          \amp (default), \rms, \energy
//   orientation    \panto only: \flat or \point
//   radius         speaker distance in metres. Adds HoaNFCtrl ahead of the
//                  decode -- the radial half of the panning law, where the
//                  matrix is the angular half. Omitted, no filters are added.
//   matrixFile     INSTEAD of kind: load a matrix designed outside SC, in the
//                  SuperCollider repo's python/ toolkit (spaudiopy). That is
//                  where AllRAD lives -- the standard decoder for irregular and
//                  horizontal-only arrays, which ATK has no equivalent for --
//                  along with the plots for choosing between candidates.
//                  Relative to ~venueDir. Giving both matrixFile and kind is an
//                  error, not a precedence rule. See python/README.md.
//   matrixKey      which decoder, when matrixFile is a --bank holding several
//                  candidates for the same array. Audition them in the room with
//                  ~switchDecoder.(\<name>, \<key>) -- rebuilds that one def and
//                  respawns its node, a ~50ms dip, nothing else touched.
//   id             fixed node ID, for /n_set from Lua
//   def            optional: use this hand-written SynthDef instead of a
//                  generated one (a subs decoder wanting a crossover, say)
//
// ATK's own HOA-2D-Decoding guide uses beamShape: \energy, match: \energy for
// horizontal arrays, and applies HoaNFCtrl. The defaults here are ATK's
// (\basic/\amp); set them per decoder.
//
// Built before the synths compile: the matrix and harmonic count bake in at
// SynthDef build time, so a change here is ~reloadSynths.() at minimum.
~decoders = (
    // \modeMatch rather than a matrixFile so this boots with no generated file
    // to depend on. For the ring, an AllRAD decoder localises noticeably tighter
    // (rE 0.915 against 0.857 at order 3) -- design a bank and switch to it:
    //
    //   cd ~/Documents/SuperCollider/python
    //   uv run python design_decoder.py --from-scd <this file> --array main \
    //       --order 3 --bank
    //   then:  matrixFile: "main_bank.scd", matrixKey: \allrad   (drop `kind`)
    //   and live:  ~switchDecoder.(\mainDec, \epad)
    mainDec: ( ambi: \ambi, speakers: \main, kind: \modeMatch, id: 2010 ),

    // A SECOND decoder on the same B-format bus -- which is the point of
    // decoding per venue rather than per voice: one encode, several renders.
    // This one is a stereo monitor/record feed.
    //
    // Be clear about what it can and cannot do. Two speakers cannot resolve
    // azimuth from B-format -- measured, and the reason ~decoders shipped empty
    // while this was a stereo rig: a swept source comes out at an identical
    // level either side while the bus behind it moves correctly. So this is a
    // DOWNMIX, useful for checking balance, levels and mono compatibility, not
    // for judging placement. Judge placement on \main.
    //
    // \projection over the pair's actual positions rather than \panto, which
    // would derive an even ring from `channels` and put the two speakers at 0
    // and 180 degrees instead of the +/-30 they are declared at.
    //
    // To LISTEN on it, as an alternative to the 8-channel decode:
    //     ~soloDecoder.(\monitorDec)   // stereo downmix on outs 0..1
    //     ~soloDecoder.(\mainDec)      // back to the ring
    // That points the soloed decoder at bus 0 and mutes the others in one go.
    // Repointing without muting would sum two decodes into the same outs.
    monitorDec: ( ambi: \ambi, speakers: \monitor, kind: \projection, id: 2011 )
);

// Group the CVGL app spawns every dynamic voice into. Mirror of
// config.json "osc.voice_group" -- the app clears THIS group on startup, and
// only this one, so the persistent synths below (which live in group 1) survive
// an app restart. Created at the head of group 1 so voices run before the fx
// sitting at its tail.
~voiceGroupID = 1500;

// Which SynthDefs to load, in this order. A def missing from this list is not
// loaded at boot and not watched for edits either.
~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];

// Re-run ~reloadSynths/~writeControls on every save (started at the end of
// ~bootServer). Set false for a show: the cost is not the polling (~80us/s) but
// that saving a SynthDef rewrites synth_controls.lua, which reloads the cue and
// resets cueTime -- fine while building, not something to risk mid-piece.
~autoWatchSynths = true;

// -------------------------- OUTPUT DESTINATIONS --------------------------
// Where a voice's signal can go. Each destination declares the ONE thing it
// ACCEPTS, and ~synthOutputWrapper hands it whatever the voice offered under
// that name:
//
//   \mono / \stereo   an unrendered tap, for an fx input. \stereo prefers a
//                     def's real pair and falls back to duplicating its mono
//                     tap; \mono takes only \mono.
//   \hoa              B-format. The destination declares `hoaOrder:` and its
//                     `chans` is DERIVED -- (order+1)^2, so 1 -> 4, 3 -> 16.
//                     An offer wider than the destination TRUNCATES, because
//                     ACN is order-nested: the first 4 channels of an order-3
//                     signal are exactly the order-1 signal (measured, 0.0
//                     difference). So a first-order effect send reads the same
//                     order-3 encode with no second encoder. Narrower throws --
//                     harmonics cannot be invented.
//   \<array>          a signal rendered for that ~speakers array
//
// ORDER IS THE auxAmpBuf INDEX ORDER -- a cue sets levels by position, so
// append rather than insert. sc_send_map.lua is generated from this every boot.
//
// `chans` is declared for a speaker or source destination and validateSends
// checks it against the array it accepts; an ambisonic destination DERIVES it
// from hoaOrder instead. Either way, no two destinations may overlap.
//
// `bus` is optional: a destination without one starts where the previous ended
// (previous bus + previous chans). An explicit `bus:` anchors that destination
// and re-bases everything after it. The first entry needs one.
//
// `reader` names the SynthDef that does In.ar on this bus, and is how
// validateReaders knows the signal is picked back up. It is only needed for a
// destination fed to an fx: one accepting a ~speakers array is read by the
// HARDWARE, and an ambisonic one is read by whichever ~decoders entry names it
// as its `ambi:` source. A destination with no reader by any of those three routes is
// warned about at boot -- voices can write to it and the signal is dropped.
~sends = [
    ( name: \main,   bus: 0,   accepts: \main,   chans: ~nOuts ), // hardware out
    ( name: \reverb, bus: 100, accepts: \stereo, chans: 2,        // anchors the private
        reader: \reverb ),                                        // block. FreeVerb2 is a
                                                                  // true stereo reverb
    ( name: \delay,            accepts: \mono,   chans: 2 ),      // -> 102, NO READER YET
    ( name: \aux1,             accepts: \mono,   chans: 2 ),      // -> 104, NO READER YET
    ( name: \aux2,             accepts: \mono,   chans: 2 ),      // -> 106, NO READER YET

    // The B-format bus every encoded voice writes to and ~decoders.mainDec
    // reads. No `chans`: it is derived from hoaOrder, so the two cannot
    // disagree. Order 3 over the 8-speaker ring -- a ring resolves order N with
    // 2N+1 sectoral harmonics, so 8 speakers carry 3rd order comfortably. Fewer
    // than three speakers cannot resolve azimuth from B-format at all
    // (measured), which is why this stayed absent on a stereo rig.
    ( name: \ambi,             accepts: \hoa,    hoaOrder: 3 ),   // -> 108..123

    // Where ~decoders.monitorDec writes. A speaker destination may sit in the
    // private range -- validateSends only insists the HARDWARE range holds
    // nothing but speaker feeds, not the reverse -- so this is legal and silent
    // until something reads it.
    ( name: \monitor,          accepts: \monitor, chans: 2 )      // -> 124..125

    // A first-order send, for an effect that wants FOA off the same encode.
    // Note it takes the SAME order-3 offer every voice already makes: a \hoa
    // destination truncates, because ACN is order-nested.
    // , ( name: \ambiVerb,     accepts: \hoa,    hoaOrder: 1 )    // -> 126..129
];

// Fixed node IDs for the persistent processes, so Lua can address them without
// knowing a dynamic ID. Mirrored into sc_send_map.lua on every boot.
//
// The BUSES used to be restated here and are not any more: ~sends above is the
// one place the map lives, and ~bootServer reads a process's in/out from it
// with ~sendNamed. Two statements of the same bus number is how they drift.
~id_bus_defs = (
    reverb: ( id: 2000 ),
    delay:  ( id: 2001 )
);

// What this project adds to the shared ~help.() banner: rows in the table,
// then closing lines. The generic rows live in ServerFramework.printHelp.
~helpExtraRows = [
    ["m.sendMsg(\"/g_freeAll\", ~voiceGroupID)", "panic: free voices, KEEP the fx"]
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
        m.sendMsg("/g_new", ~voiceGroupID, 0, 1);
        m.sync;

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
        ~serverFramework.validateSends(m, ~sends, ~speakers);

        // ...and does anything READ each destination? validateSends checks a
        // bus is writable; this checks the signal is picked back up, which is
        // invisible from the cue side -- `mix{ delay = 0.8 }` succeeds whether
        // or not a delay exists. Warns rather than throws: declaring the send
        // before writing the fx is a normal state while building.
        ~serverFramework.validateReaders(~sends, ~speakers, ~decoders, ~synthList);

        // Does the interface actually have the channels ~nOuts asks for?
        // scsynth boots either way -- measured -- so this warns rather than
        // throwing: working on an 8-channel piece at a stereo desk is normal.
        ~serverFramework.checkOutputChannels(m);

        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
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

        // persistent processes -- fixed Node IDs so Lua can control them blindly
        // without knowing the dynamic ID (see id_bus_defs). Buses come from
        // ~sends: the reverb's input IS the \reverb destination, and its output
        // is wherever the main array lives.
        ~reverb = ~serverFramework.startPersistentSynth(m, \reverb, ~id_bus_defs.reverb.id, [
            \out, ~sendNamed.(\main)[\bus],
            \in, ~sendNamed.(\reverb)[\bus],
            \roomSize, 0.9, // 1.0 can be slightly unstable/metallic in FreeVerb
            \damping, 0.2,
            \mix, 1.0,
            \gain, 2.0 // Boost wet signal
        ]);

        // One decoder node per ~decoders entry, reading the B-format bus every
        // encoded voice writes to and rendering it to that decoder's speaker
        // array. startPersistentSynth adds to the TAIL of group 1, which is
        // what a decoder requires: the voice group (~voiceGroupID) sits at the
        // HEAD of group 1, so everything encoding has already run this block.
        // A decoder added with Synth.tail(nil, ...) would land in the boot
        // script's own default group, which precedes group 1, and read a
        // cleared bus -- silence that looks exactly like a broken encoder.
        ~decoderNodes = ();
        ~decoders.keysValuesDo { |key, cfg|
            ~decoderNodes[key] = ~serverFramework.startPersistentSynth(
                m, cfg[\defName], cfg[\id], [
                    \in,   ~sendNamed.(cfg[\ambi])[\bus],
                    \out,  ~sendFor.(cfg[\speakers])[\bus],
                    \gain, cfg[\gain] ? 1
                ]);
            ("  decoder " ++ key ++ " (node " ++ cfg[\id] ++ ") running").postln;
        };

        // Tell the app to resync LAST, not first. It responds by clearing the
        // voice group and re-registering for /notify, both of which have to
        // land on a server that is already fully built -- sent earlier, the
        // m.freeAll above would wipe the group straight back out again.
        NetAddr("127.0.0.1", sendToPort).sendBundle(0, ["/sc/reset", m.addr.port]);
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

