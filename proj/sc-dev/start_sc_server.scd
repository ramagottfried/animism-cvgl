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

var udpPort = 9999;    // << make sure this matches the config.json for send to from lua
var sendToPort = 8888; // Port to send OSC messages to i.e. cvgl server

~libPath = "/Users/rgottfri/Documents/SuperCollider/lib";
~synthPath = "/Users/rgottfri/Documents/SuperCollider/synths";

~samplePath = "/Users/rgottfri/Documents/Supercollider/lib/samps/std_808_wav";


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

~nOuts = 2; // n.b. for now assuming that granubuf outputs the same n chans as main outs

~serverFramework.setupCmdPeriod(\myServer); // stop server completely with cmd-.

// Group the CVGL app spawns every dynamic voice into. Mirror of
// config.json "osc.voice_group" -- the app clears THIS group on startup, and
// only this one, so the persistent synths below (which live in group 1) survive
// an app restart. Created at the head of group 1 so voices run before the fx
// sitting at its tail.
~voiceGroupID = 1500;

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


// Synths to load, and a one-word reload for the REPL:
//
//     ~reloadSynths.()             // all of them
//     ~reloadSynths.([\granubuf])  // just one
//
// Editing a SynthDef does NOT need a server reboot. `.add` re-sends the
// definition to the running server and it replaces the old one by name; voices
// already playing keep the graph they started with, new spawns get the new one.
// A reboot is only needed for server *options* (memSize, numBuffers, maxNodes,
// numWireBufs, numAudioBusChannels), a rebuilt .scx UGen plugin, or a change to
// the envelope pool size. Editing a .sc CLASS file needs sclang restarted, not
// the server.
~synthList = [\reverb, \sineSlider, \bufPlayer, \granubuf, \noiseSynth];
~reloadSynths = { |names| ~serverFramework.loadSynths(~synthPath, names ? ~synthList) };

// Where this project lives, for writing the synth control manifest below.
// Captured at FILE scope on purpose: thisProcess.nowExecutingPath is nil when
// you evaluate a selection in the IDE, so computing it inside ~bootServer would
// work headless and silently fail interactively.
~projDir = thisProcess.nowExecutingPath !? { |p| p.dirname }
    ?? { "/Users/rgottfri/Documents/dev/animism-cvgl/proj/sc-dev" };

// Regenerate whenever SynthDefs change, without a full boot:
//     ~reloadSynths.(); ~writeControls.();
~writeControls = {
    ~serverFramework.writeSynthControls(~projDir +/+ "synth_controls.lua", ~synthList)
};

// Printed at the end of every boot, and callable any time with ~help.().
// These are all environment variables, so nothing completes them for you, and
// the ones you want are the ones you reach for least often.
~help = {
    var rows = [
        ["~bootServer.()",           "full rebuild: samples, synths, group, fx"],
        ["~reloadSynths.()",         "re-send every SynthDef -- no reboot"],
        ["~reloadSynths.([\\granubuf])", "...or only the ones you name"],
        ["~writeControls.()",        "regenerate synth_controls.lua"],
        ["m.plotTree  /  m.meter",   "node tree window / level meters"],
        ["m.queryAllNodes(true)",    "dump the node tree here"],
        ["m.sendMsg(\"/g_freeAll\", ~voiceGroupID)", "panic: free voices, KEEP the fx"],
        ["~help.()",                 "print this again"]
    ];
    "".postln;
    "  ---- server helpers -----------------------------------------------".postln;
    rows.do { |r| ("   " ++ r[0].padRight(40) ++ r[1]).postln };
    "".postln;
    ("   synths:  " ++ ~synthList.join(", ")).postln;
    "   edited a SynthDef?   ~reloadSynths.(); ~writeControls.();".postln;
    "   more, incl. panic notes:  quick_cmds.scd".postln;
    "  -------------------------------------------------------------------".postln;
    "".postln;
};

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

        // reusable output mapping, out, and busses as per sendIDs
        ~synthOutputWrapper = { |sig|
            ~sendIDs.do { |bus, i|
                var amp = Index.kr(\auxAmpBuf.kr(0), i);
                Out.ar(bus, sig * amp);
            };
        };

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

        ("Ready -- sclang port: " + NetAddr.langPort + " and scsynth port: " + sendToPort).postln;
        ~help.();
    });
};

~serverFramework.registerBootOSC(sendToPort, ~bootServer);

~bootServer.();

)

