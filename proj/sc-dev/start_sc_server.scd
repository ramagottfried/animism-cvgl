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
// This block is the VENUE -- the rooms this project can play in. WHICH of them
// an instrument plays through, and how, is the ~renders block further down: a
// SynthDef no longer names a speaker array, an ambisonic format or a panning
// method, so the same def can be VBAP'd across a house rig in one piece and
// encoded to B-format in another.
//
// The methods a ~renders entry can name (lib/PanLib.scd, wrapped by
// ~serverFramework.renderMethods):
//
//   \linear   a LINE of channels, no wraparound, amplitude-preserving
//   \ring     a RING of EQUIDISTANT speakers, equal-power (PanAz)
//   \vbap     explicit speaker angles -- the only method handling UNEVEN
//             spacing. Needs a ~speakers config with positions (azim etc).
//   \hoa      spherical harmonics. Writes to an ambisonic destination; a
//             decoder turns it into speaker feeds.
//
// POSITIONS ARE DEGREES, for every method -- 0 straight ahead, positive
// counter-clockwise, the same convention ~speakers is written in. They have to
// be method-independent now that this config picks the method: a channel-index
// position would silently change meaning the moment a piece re-routed an
// instrument. \linear and \ring convert internally.
//
// Channel counts and speaker bufnums bake in when a SynthDef compiles, so
// changing anything here is ~reloadSynths.() at minimum.

// SPEAKER ARRAYS, by name. A ~sends destination carries feeds for one of them
// (`speakers: \main`), and a ~renders entry reaches an array by naming that
// destination -- so two instruments can play through different arrays with
// different methods, decided here rather than in their SynthDef files.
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
    mainDec: ( ambi: \ambi, speakers: \main, kind: \modeMatch, id: 2010,
               group: \decode ),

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
    monitorDec: ( ambi: \ambi, speakers: \monitor, kind: \projection, id: 2011,
                  group: \decode )
);

// ------------------------------ EXECUTION ORDER --------------------------
// An ORDERED LIST of group names. It routes nothing -- it decides only what
// runs before what, which is what makes the decoders hear the voices that
// encoded and the reverb's return reach the same block as everything else.
//
//   \name -> id   PINS that group's ID. \source is pinned because the CVGL app
//                 has to agree with it: it clears that group on startup and its
//                 clears that group on startup. It no longer mirrors the ID in
//                 config.json -- ~spawnGroups below sends it with /sc/reset.
//   \name         gets an ID assigned in list order.
//
// Reading a LATER group's bus with In.ar gets SILENCE, not last block's signal
// (measured) -- so post-processing adds a bus rather than reading backwards.
// Spawned fx run after \source, never in it: inside it they are ordered by
// creation time, so one spawned before a voice would read a cleared bus.
//
// Created as children of group 1, in this order. Not at the root, because the
// app still asserts `/g_new 1500 0 1` when it repairs a missing voice group --
// that moves in stage 6 of docs/sc-routing-plan.md.
~groups = [ \hwIn, \source -> 1500, \fx, \decode, \hwOut ];

// Which of those the APP may empty on reset -- the spawnable regions. Named
// rather than derived: "the group with nothing persistent in it" would be a
// rule living in code and invisible here, and it would break the moment a
// spawnable region legitimately held something.
//
// Sent to the app with /sc/reset, so config.json does not mirror these IDs.
~spawnGroups = [ \source ];

// Kept as the name the rest of this file and the app's config use for the
// spawnable group; it is now just \source's pinned ID, stated once.
~voiceGroupID = 1500;

// Which SynthDefs to load, in this order. A def missing from this list is not
// loaded at boot and not watched for edits either.
~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];

// Re-run ~reloadSynths/~writeControls on every save (started at the end of
// ~bootServer). Set false for a show: the cost is not the polling (~80us/s) but
// that saving a SynthDef rewrites synth_controls.lua, which reloads the cue and
// resets cueTime -- fine while building, not something to risk mid-piece.
~autoWatchSynths = true;

// ---------------------------- CONVERTER PATCH ----------------------------
// The ONLY place hardware channel numbers appear, and the generated wrappers
// are the only synths that touch them. Everything else -- every voice, every
// decoder, every fx -- writes to a private bus and never knows where the room
// is patched, so moving the rig to different converter channels is one number
// here with no ~speakers, ~renders or SynthDef touched.
//
//   from     a ~sends destination, by name. It must be PRIVATE: a wrapper that
//            read a bus inside the hardware range would read the same channels
//            it writes.
//   startCh  the first hardware channel it lands on. Two wrappers may not
//            overlap -- they would sum into the same outputs.
//   id       fixed node ID, so Lua can set `gain` or `mute` on a stream.
//
// Each wrapper gets a lagged `gain` and an instant `mute`, and NO gains buffer:
// an unset buffer reads bufnum 0 and every gain is zero, which on a voice is
// one silent voice and here would be the whole rig, with no error.
~hardware = (
    out: [ ( from: \main, startCh: 0, id: 2100 )       // 64..71 -> outs 0..7

           // The stereo monitor feed, if the interface has channels for it:
           // , ( from: \monitor, startCh: 8, id: 2101 )   // -> outs 8..9
    ],

    // The way in. `to` names the destination the live signal lands on, and
    // its width decides how many channels are taken -- \liveIn is 2 wide, so
    // this is channels 0..1. On the built-in input that is the microphone.
    //
    // HARDWARE INPUTS ARE NOT BUSES 0.. -- they sit above the outputs, and the
    // wrapper does that arithmetic so nothing else has to.
    in:  [ ( to: \liveIn, startCh: 0, id: 2110 ) ]     // ins 0..1 -> 126..127
);

// -------------------------- OUTPUT DESTINATIONS --------------------------
// Every bus a signal can be written to. A destination says what it CARRIES, in
// ONE key, and two of the three answers already contain its width:
//
//   speakers: \main   feeds for that ~speakers array -- as wide as the array is,
//                     and the only kind allowed to sit on the hardware outs
//   hoaOrder: 3       B-format: (order+1)^2 harmonics, so 1 -> 4, 3 -> 16.
//                     Nothing hears it until a ~decoders entry renders it.
//   chans: 2          a plain bus, which has to say how wide it is
//
// `inputMatrix: true` marks the buses EVERY voice's dry tap feeds -- the effect
// sends. Declared once here rather than listed per synth, so adding a rig-wide
// send is one line and no SynthDef edit; a def opts out simply by not offering a
// `dry` tap, which is how the reverb avoids feeding itself. What stays per voice
// is the LEVEL, through auxAmpBuf.
//
// The auxAmpBuf INDEX ORDER is NOT this list any more -- it is the gain slots:
// the inputMatrix destinations here, then every distinct ~renders name. A
// destination that only ever receives placed signals (\main, \ambi) has no slot
// of its own, because the renderings writing to it each have one.
// sc_send_map.lua is generated from that on every boot.
//
// `bus` is optional: a destination without one starts where the previous ended
// (previous bus + previous chans). An explicit `bus:` anchors that destination
// and re-bases everything after it. The first entry needs one.
//
// Nothing here says who READS a destination -- that is derived. A destination
// carrying speaker feeds is read by the HARDWARE, an ambisonic one by whichever
// ~decoders entry names it as its `ambi:` source, and anything else by a
// a def that does In.ar on it -- which routeInput records as the def compiles,
// so nothing has to be annotated here. A destination read by none of those
// three routes is warned about at boot -- voices can write to it and the
// signal is dropped.
~sends = [
    ( name: \main,   bus: 64,  speakers: \main ),                 // -> 64..71, PRIVATE
    ( name: \reverb, bus: 100, chans: 2, inputMatrix: true ),     // anchors the private
                                                                  // block. FreeVerb2 is a
                                                                  // true stereo reverb
    ( name: \delay,            chans: 2, inputMatrix: true ),     // -> 102, NO READER YET
    ( name: \aux1,             chans: 2, inputMatrix: true ),     // -> 104, NO READER YET
    ( name: \aux2,             chans: 2, inputMatrix: true ),     // -> 106, NO READER YET

    // The B-format bus every encoded voice writes to and ~decoders.mainDec
    // reads. No `chans`: it is derived from hoaOrder, so the two cannot
    // disagree. Order 3 over the 8-speaker ring -- a ring resolves order N with
    // 2N+1 sectoral harmonics, so 8 speakers carry 3rd order comfortably. Fewer
    // than three speakers cannot resolve azimuth from B-format at all
    // (measured), which is why this stayed absent on a stereo rig.
    //
    // An effect wanting FIRST order off this same encode does NOT get its own
    // narrower destination: it reads the first 4 channels of this bus. Encoding
    // is linear and buses sum, so those 4 channels already are the whole scene
    // at first order -- no second write per voice, and no gain slot spent. What
    // that costs is per-voice wetness, which makes such an effect an insert
    // rather than a send; one that genuinely needs per-voice wetness gets its
    // own destination and its own ~renders entry encoding at that order.
    ( name: \ambi,             hoaOrder: 3 ),                     // -> 108..123

    // Where ~decoders.monitorDec writes. A speaker destination may sit in the
    // private range -- validateSends only insists the HARDWARE range holds
    // nothing but speaker feeds, not the reverse -- so this is legal and silent
    // until something reads it.
    ( name: \monitor,          speakers: \monitor ),              // -> 124..125

    // Where the converter patch puts the live input. Nothing reads it yet, so
    // validateReaders warns about it -- which is correct: a bus written and
    // never read drops what arrives on it.
    ( name: \liveIn,           chans: 2 )                     // -> 126..127
];

// ------------------------------- RENDERS ---------------------------------
// How each SynthDef's source reaches a bus. This is the block that used to live
// inside the SynthDef files, and moving it here is the point: a def offers a
// source and a position, and this says how that source is placed and where it
// lands. The same def now follows the piece rather than the piece following it.
//
//   name      what this rendering is called. It IS the mix{} gain slot, so
//             `mix{ main = 1.0 }` in a cue sets the level of every rendering
//             called \main. Two renderings to one destination get two names and
//             so CROSSFADE rather than sum.
//   method    \linear | \ring | \vbap | \hoa. Omitted, the def's signal is
//             written through unchanged, which needs it to already be the
//             destination's width.
//   to        a ~sends destination by name. It supplies the geometry: a \hoa
//             render needs a destination declaring hoaOrder, the others need
//             one carrying a ~speakers array. Nothing is restated here, so
//             nothing here can disagree with it.
//
// A def missing from this map places nothing -- it can still feed the matrix
// sends with its dry tap, and validateRenders warns about the reverse (an entry
// for a def ~synthList never loads).
~renders = (
    // All four voices encode, and ~decoders.mainDec renders the result onto the
    // ring. To hear one of them panned STRAIGHT to the speakers instead, with no
    // decoder in between, point it at \main and give it a method with geometry:
    //     noiseSynth: [ ( name: \main, method: \vbap, to: \main ) ]
    // One or the other, never both at once: \main and a decoded \ambi land on
    // the same speakers, so a def rendering to both is heard twice.
    noiseSynth: [ ( name: \main, method: \hoa, to: \ambi ) ],
    sineSlider: [ ( name: \main, method: \hoa, to: \ambi ) ],
    bufPlayer:  [ ( name: \main, method: \hoa, to: \ambi ) ],
    granubuf:   [ ( name: \main, method: \hoa, to: \ambi ) ],

    // The reverb RETURN. \ring rather than \linear because a return at -90 has
    // to wrap around the circle, and linear has no wraparound -- it would land
    // on nothing. Still a placeholder musically: a stereo reverb spread to two
    // points of a ring is not a multichannel reverb, and that question is open
    // (docs/sc-library-contract-plan.md item 5).
    reverb:     [ ( name: \verbOut, method: \ring, to: \main ) ]
);


// ---------------------------- PERSISTENT INSTANCES -----------------------
// The long-lived synths -- the fx, anything that is not a spawned voice. Each
// says which ~groups group it runs in and what its gain vectors hold.
//
//   group  a ~groups name. Required -- "where does this run" has no default
//          worth guessing, and it is what decides what this node can hear.
//   out    levels for this node's RENDERINGS, by gain-slot name (a ~renders
//          name, or an inputMatrix destination). WITHOUT THIS THE NODE IS
//          SILENT: auxAmpBuf defaults to bufnum 0, the zeroed null buffer, so
//          every render gain reads 0. Measured -- the reverb's return was
//          silent exactly this way before ~nodes existed.
//   in     levels for what it READS, by ~sends name. Optional: inAmpBuf already
//          defaults to all ones, so a reader hears what it is pointed at.
//   id     a fixed node ID, so Lua can address it without knowing a dynamic
//          one. Assigned in name order if absent, and exported either way.
//
// The BUSES are not here and never were: ~sends owns those, ~receives-side
// lookups resolve them, and two statements of one bus number is how they drift.
~nodes = (
    reverb: ( group: \fx, id: 2000, out: ( verbOut: 1.0 ) ),

    // Reserved: an ID and a place in the order, for a delay that does not
    // exist yet. Nothing starts it -- there is no \delay SynthDef.
    delay:  ( group: \fx, id: 2001 )
);

// What this project adds to the shared ~help.() banner: rows in the table,
// then closing lines. The generic rows live in ServerFramework.printHelp.
~helpExtraRows = [
    ["m.sendMsg(\"/g_deepFree\", ~voiceGroupID)", "panic: free voices, KEEP the fx"]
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
        ~serverFramework.packSends(~sends, ~speakers);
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
        ~serverFramework.validateReaders(~sends, ~decoders, ~synthList);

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
                    \in,   ~sendNamed.(cfg[\ambi])[\bus],
                    \out,  ~sendForSpeakers.(cfg[\speakers])[\bus],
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

