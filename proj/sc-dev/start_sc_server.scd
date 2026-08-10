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

~nOuts = 2; // n.b. for now assuming that granubuf outputs the same n chans as main outs

// -------------------------------- PANNING --------------------------------
// This block is the VENUE: how many outputs there are and where the speakers
// physically sit. It does NOT choose a panning method.
//
// Each SynthDef names the method it wants, itself, in its own file --
// ~panLib.linear(...), ~panLib.ring(...), ~panLib.vbap(...) -- because that is
// a musical decision per instrument, not a project-wide setting. One synth can
// be VBAP'd across the room while another stays on a simple stereo line.
// The methods are in lib/PanLib.scd:
//
//   ~panLib.linear(sig, pan, cfg)      a LINE of channels, no wraparound,
//   ~panLib.linearGains(pan, cfg)      amplitude-preserving. CHANNEL-INDEX
//                                      units. Needs only nChans.
//   ~panLib.ring(sig, pan, cfg)        a RING of EQUIDISTANT speakers,
//   ~panLib.ringGains(pan, cfg)        equal-power (PanAz, SC core).
//                                      CHANNEL-INDEX units. Needs only nChans.
//   ~panLib.vbap(sig, azi, cfg)        explicit speaker angles in DEGREES
//   ~panLib.vbapGains(azi, cfg)        (sc3-plugins Pulkki VBAP). The only
//                                      method that handles UNEVENLY spaced
//                                      speakers. Needs a cfg with directions.
//   ~panLib.widen(sigs, poss, f)       a source made of several sub-signals
//
// `cfg` is a speaker array from ~speakers below -- passed explicitly, because
// different instruments can play through different arrays. The *Gains variants
// return a per-channel gain array instead of a panned signal, for UGens that do
// their own mixing: granubuf applies `amps:` per grain inside the granulator,
// where a panner on the output cannot reach. Prefer the signal form otherwise;
// the gains form costs an extra DC UGen and n multiplies for ring/vbap.
//
// Changing anything here is a re-boot (or at least ~reloadSynths.()): channel
// counts and speaker bufnums are baked in when a SynthDef compiles.

// SPEAKER ARRAYS, by name. THIS is the per-venue part, and there can be as
// many as the room has: a main ring, a stereo pair, subs in a different order
// and a different count. A SynthDef picks the one it plays through, so two
// instruments in the same piece can use different arrays *and* different
// methods. Do not collapse these into one global -- that was the old ~nOuts.
//
//   nChans      required by every method: how many channels this array has.
//   directions  VBAP only: azimuths in degrees, one per channel, in CHANNEL
//               order (index 0 = channel 0). ~bootServer turns this into a
//               `buffer` entry via ~panLib.makeVbapBuffer, before the synths
//               compile. Omit it and this array is linear/ring only.
//   dim         VBAP only: 2 = ring (bare azimuths), 3 = dome ([azi, ele]).
//
// A config with no `directions` needs no geometry at all -- `linear` and `ring`
// only ever ask for nChans.
//
// Read these as ~speakers[\name], NOT ~speakers.name: on an Event, `.name` runs a
// real method if one exists and only falls back to the key otherwise, so a venue
// called `pair` or `front` would silently return something else entirely.
~speakers = (
    main: ( nChans: ~nOuts )

    // , house: ( nChans: 4, dim: 2, directions: [-135, -45, 45, 135] )
    // , subs:  ( nChans: 2, dim: 2, directions: [-90, 90] )
    // , front: ( nChans: 2 )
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

// Bus / ID definitions -- mirror in sc_id_bus_defs.lua
// also be sure that the bus numbers take into account the number of channels of the synths
// and that the min bus number is greater than the hardware IO channel count
~id_bus_defs = (
    reverb: (
        id: 2000,
        inBus: 100,
        inChans: 2,
        outBus: 0,
        outChans: 2
    ),
    delay: (
        id: 2001,
        inBus: 102,
        inChans: 2,
        outBus: 0,
        outChans: 2
    )
);

// Send Bus IDs (order matters for lua map): Main Output, FX Returns, Spares
~sendIDs = [
    0,                          // Main Out
    ~id_bus_defs.reverb.inBus,  // 100
    ~id_bus_defs.delay.inBus,   // 102
    104,                        // Spare 1
    106                         // Spare 2
];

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

~serverFramework.setupCmdPeriod(\myServer); // stop server completely with cmd-.

~bootServer = {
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

        ~nullBuffer = ~serverFramework.allocNullBuffer(m);
        ~bAuxBusMap = ~serverFramework.makeSendBusMap(m, ~sendIDs);
        ~envBufs = ~serverFramework.makeEnvBufPool(m, sendToPort);

        // load sample library and create lookup table
        ~sampManager = SampleManager(~samplePath, m, 1);
        ~sampManager.sendOSCMap("127.0.0.1", sendToPort, "/sampleMap");
        m.sync;
        ~sampManager.print();

        // Give every ~speakers config that declares `directions` its VBAP
        // buffer. Must happen BEFORE ~reloadSynths: the bufnum is baked into
        // each SynthDef at build time, like the channel count. A no-op for
        // configs with no directions.
        //
        // Note this uses ~panLib.makeVbapBuffer, NOT VBAPSpeakerArray's own
        // loadToBuffer -- that buffer corrupts scsynth's real-time heap (2D
        // layout bug in sc3-plugins; the whole story is in PanLib.scd).
        ~panLib.buildSpeakerBuffers(m, ~speakers);
        m.sync;

        // No panning wrapper here on purpose: each SynthDef calls the ~panLib
        // method it wants directly, so one instrument can be VBAP'd while
        // another stays on a stereo line. See the PANNING block above.

        // reusable output mapping, out, and busses as per sendIDs
        ~synthOutputWrapper = { |sig|
            ~sendIDs.do { |bus, i|
                var amp = Index.kr(\auxAmpBuf.kr(0), i);
                Out.ar(bus, sig * amp);
            };
        };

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

        // persistent processes -- fixed Node IDs so Lua can control them blindly
        // without knowing the dynamic ID (see id_bus_defs)
        ~reverb = ~serverFramework.startPersistentSynth(m, \reverb, ~id_bus_defs.reverb.id, [
            \out, ~id_bus_defs.reverb.outBus,
            \in, ~id_bus_defs.reverb.inBus,
            \roomSize, 0.9, // 1.0 can be slightly unstable/metallic in FreeVerb
            \damping, 0.2,
            \mix, 1.0,
            \gain, 2.0 // Boost wet signal
        ]);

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

