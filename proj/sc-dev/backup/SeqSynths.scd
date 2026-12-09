~bootServer.();

(

/** Lua Server setup **/
/*

the lua server setup is controlled from lua in another app. this sytem will be used by multiple projects,
as a base framework for handling ids, etc.
but for now just using a monolithic script to see everything together,
abstract later.

*/


var udp_port = 9999; // << make sure this matches the config.json for send to from lua
var send_to_port = 8888; // Port to send OSC messages to i.e. cvgl server

NetAddr.langPort;
// maybe make new udp listener with manually set port, to make clean config with cvgl


// 1. Clean up Language-side Hooks
ServerTree.removeAll;

s.options.maxLogins = 2; // Allow multiple CVGL restarts (ephemeral ports consume logins)

// create server (removing old one if it exists)
if(Server.named.includesKey(\myServer)) {
    m = Server.named[\myServer];
    "Found existing server instance.".postln;
} {
    m = Server(\myServer, 
        NetAddr("127.0.0.1", udp_port),
        s.options,
        1);
    "Created new server instance.".postln;
};
Server.default = m; // <--- This ensures Synth(...) and .add go to 'm'

// Debugging
m.dumpOSC(0);
m.plotTree;

// Increase real-time memory from 8MB to 256MB
m.options.memSize = 8192 * 32; 

// Increase max active synths/groups from 1024 to 16384
m.options.maxNodes = 1024 * 16; 

// Increase wire buffers (needed if synths have complex routing)
m.options.numWireBufs = 1024;

m.options.numBuffers = 2048;

// -------------------------------------------------------------
// Audio Bus Setup
m.options.numAudioBusChannels = 1024; // Ensure enough buses

/*
// Hardware IO
~nOuts = m.options.numOutputBusChannels; // hardware output channels
~nIns = m.options.numInputBusChannels; // hardware input channels
*/
~nOuts = 2; // n.b. for now assuming that granubuf outputs the same n chans as main outs

// stop server completely with cmd-.
CmdPeriod.removeAll;
CmdPeriod.add({
    "Cmd-. pressed. Quitting server instance.".postln;
    
    if(~sampManager.notNil) {
        ~sampManager.freeAll;
    };
    
    if(Server.named.includesKey(\myServer)) {
        Server.named[\myServer].quit;
    }
});




/** Bus and Node ID definitions **/ 

// set persistent node and bus ids for synths
// ***>>> be sure to mirror this in sc_id_bus_defs.lua <<<***
// also be sure that the bus numbers take into account the number of channels of the synths
// and that the min bus number is greater that the hardware IO channel count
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


// Define Send Bus IDs (Order Matters for Lua Map)
// 1. Main Output (0)
// 2. FX Returns (from id_bus_defs)
// 3. Spares (Manual)

~sendIDs = [
    0, // Main Out
    ~id_bus_defs.reverb.inBus, // 100
    ~id_bus_defs.delay.inBus,  // 102
    104, // Spare 1 (102 + 2 chans = 104)
    106  // Spare 2
];

~bootServer = {
m.waitForBoot({
    NetAddr("127.0.0.1", send_to_port).sendBundle(0, ["/sc/reset", m.addr.port]);
    m.sync;

    m.freeAll; 
    m.sync;

    // Load the SeqLib library file
    {
        // scoped for sc var at tope of fn rule
        var libPath = thisProcess.nowExecutingPath.dirname +/+ "SeqLib.scd";
        //var libPath = "~/Documents/SuperCollider/lib/SeqLib.scd".standardizePath;
        if(File.exists(libPath), {
            libPath.load; // Executes the file, populating ~seqLib
        }, {
            "Library file not found!".error;
        });
    }.value;
    m.sync;

    // create perc env buffers
    ~percEnvs = (thisProcess.nowExecutingPath.dirname +/+ "perc_envs.scd").load;
    m.sync;

    // -------------------------------------------------------------
    // PRE-ALLOCATE BUFFER 0 ("Null Buffer")
    // SynthDefs default to bufnum 0 for unused args, so we need safe data here.
    // We explicitly reserve 0 to prevent ~bAuxBusMap from grabbing it.
    // -------------------------------------------------------------
    ~nullBuffer = Buffer.alloc(m, 128, 1, bufnum: 0); 
    ~nullBuffer.zero; // Make sure it's silence
    m.sync;
    "Buffer 0 allocated as Null Buffer.".postln;

    // 4. Global Aux Bus ID Map
    // Defines the destination of the Sends.
    ~bAuxBusMap = Buffer.sendCollection(m, ~sendIDs);
    m.sync;

    // Buffer Setup for Envelopes
    
    // Prepare Buffer Pool (IDs 512-1023) 
    // We allocate them on the server so Lua can fill them on-demand.
    // note: sclang does not know about these buffers,
    // but unless we use > 512 dynamic buffers, it should be safe.
    /*
    (512..1023).do { |id|
        //m.sendMsg(\b_alloc, id, 128, 1);
        Buffer.alloc(m, 128, 1);
        ("allocated buffer with id: " + id).postln;
    };
    m.sync; 
    */

    // new version, allocate consecutive buffers for envelopes, and send the mapping to lua
    ~target = NetAddr("127.0.0.1", send_to_port);
    ~envBufs = Buffer.allocConsecutive(512, m, 128, 1, { |buf, i|
        //("Allocated envelope buffer with ID: " + buf.bufnum).postln;
        ~target.sendMsg("/envBufMap", i, buf.bufnum);
    });
    m.sync; 
    
    //load sample library and create lookup table
    // this is project specfic

    ~tr808SamplePath = "~/Documents/SuperCollider/lib/samps/std_808_wav".standardizePath;
    ~sampManager = SampleManager(~tr808SamplePath, m, 1);

    ~sampManager.sendOSCMap("127.0.0.1", send_to_port, "/sampleMap");
    m.sync;

    ~sampManager.print();





    /** output wrapper is used to route to busses with per channel amp weights. n.b. different than panning **/
    // reusable output mapping, out, and busses as per sendIDs
    // Iterate over the static array at compile time to create static Out.ar nodes in synthdefs.
    ~synthOutputWrapper = { |sig|
        ~sendIDs.do { |bus, i|
            var amp = Index.kr(\auxAmpBuf.kr(0), i);
            Out.ar(bus, sig * amp);
        };
    };

    // Synth Defs
    SynthDef(\sineSlider, {

        var driverGate, freqSig, ampSig, sig;
        # driverGate, freqSig, ampSig = ~seqLib.makePhasorDriverAndParams(
            \dur.kr(1), \loop.kr(0), \t_trig.tr(1), \phraseStart.kr(0), \phraseEnd.kr(1),
            [\freqOffset.kr(0).lag(0.1),   \freqScale.kr(1).lag(0.1), \freqTimeBuf.kr(0), \freqValBuf.kr(0), \freqInterp.kr(1)],
            [\ampOffset.kr(0).lag(0.01),  \ampScale.kr(1).lag(0.01), \ampTimeBuf.kr(0), \ampValBuf.kr(0), \ampInterp.kr(1)]
        );
        
        sig = SinOsc.ar([freqSig, freqSig+1]) * ampSig * driverGate;
        
        ~synthOutputWrapper.value(sig);
        
    }).add;

    SynthDef(\bufPlayer, {
        var trig = Impulse.ar(\reTrigHz.kr(0)); // trigger dur will reset the player to startPos
        var sig = PlayBuf.ar(1, \bufNum.kr(0), 
            rate: \rate.kr(1) * BufRateScale.kr(\bufNum.kr(0)), 
            loop: \loop.kr(0), 
            trigger: trig,
            startPos: \startPos.kr(0),
            doneAction: 2);

        ~synthOutputWrapper.value(sig); // amp is set by auxAmpBuf mapping in the wrapper

    }).add;

    SynthDef(\granubuf, {

        // could add global amp
        var sig, trig, calcDur, playDur, panPos;

        var numChans = ~nOuts; // for now we assume granubuf uses the main outs
        var ampArray;

        // main envelope drivers
        var driverGate, trigRateSig, durSig, overlapSig, rateSig, posSig, bufSig, shapeXSig, shapeYSig, ampSig, panSig;
          # driverGate, trigRateSig, durSig, overlapSig, rateSig, posSig, bufSig, shapeXSig, shapeYSig, ampSig, panSig = ~seqLib.makePhasorDriverAndParams(
            \macroDur.kr(1), \loop.kr(0), \t_trig.tr(1), \phraseStart.kr(0), \phraseEnd.kr(1),
            [\trigRateOffset.kr(0).lag(0.1),\trigRateScale.kr(0).lag(0.1),  \trigRateTimeBuf.kr(0),    \trigRateValBuf.kr(0),  \trigRateInterp.kr(1)],
            [\durOffset.kr(-1).lag(0.1),    \durScale.kr(0).lag(0.1),       \durTimeBuf.kr(0),         \durValBuf.kr(0),       \durInterp.kr(1)],
            [\overlapOffset.kr(0).lag(0.1),  \overlapScale.kr(0).lag(0.1),  \overlapTimeBuf.kr(0),     \overlapValBuf.kr(0),   \overlapInterp.kr(1) ],
            [\rateOffset.kr(1).lag(0.1),    \rateScale.kr(0).lag(0.1),      \rateTimeBuf.kr(0),        \rateValBuf.kr(0),      \rateInterp.kr(1)],
            [\posOffset.kr(0).lag(0.1),     \posScale.kr(0).lag(0.1),       \posTimeBuf.kr(0),         \posValBuf.kr(0),       \posInterp.kr(1)],
            [\bufOffset.kr(0),              \bufScale.kr(0),                \bufTimeBuf.kr(0),         \bufValBuf.kr(0),       \bufInterp.kr(1)],
            [\shapeXOffset.kr(1).lag(0.1),  \shapeXScale.kr(0).lag(0.1),    \shapeXTimeBuf.kr(0),      \shapeXValBuf.kr(0),    \shapeXInterp.kr(1)],
            [\shapeYOffset.kr(1).lag(0.1),  \shapeYScale.kr(0).lag(0.1),    \shapeYTimeBuf.kr(0),      \shapeYValBuf.kr(0),    \shapeYInterp.kr(1)],
            [\ampOffset.kr(1).lag(0.01),    \ampScale.kr(0).lag(0.01),      \ampTimeBuf.kr(0),         \ampValBuf.kr(0),       \ampInterp.kr(1)],
            [\panOffset.kr(0.5).lag(0.01),  \panScale.kr(0).lag(0.01),      \panTimeBuf.kr(0),         \panValBuf.kr(0),       \panInterp.kr(1)]
        );
        
        
        trig = Impulse.ar(1.0 / trigRateSig);
        
        calcDur = overlapSig * trigRateSig;
        playDur = Select.ar(overlapSig > 0, [durSig, calcDur]);

        // Panning Logic
        // for now simple panning... to do make this more modular
        // pan amplitutes * ampSig for panned channel-wise amps
        // reminder that the amparray can also be bus gains for other processes later
        // that might mean that the synthOutputWrapper might not be used for granubuf
        ampArray = Array.fill(numChans, { |i| 
            var dist = (panSig - i).abs;
            (1 - dist).max(0) * ampSig;
        });
        
        // Call GranuBuf
        sig = GranuBuf.ar(
            numChannels: numChans,
            trig: trig,
            dur: playDur,
            sndbuf: bufSig,
            rate: rateSig,
            pos: posSig,
            shapeX: shapeXSig,
            shapeY: shapeYSig,
            envBuf: \envBuf.kr(-1), 
            envMode: \envMode.kr(1), // // 0=buffer/hanning, 1=beta, 2=cos shaper
            loop: \grainLoop.kr(0),  // 0=No Loop (Default), 1=Loop grain read position inside buffer
            maxGrains: \maxGrains.kr(64),
            amps: ampArray
        );
        
        sig = sig * driverGate; // add global amp here also?
        ~synthOutputWrapper.value(sig);

    }).add;


    SynthDef(\reverb, {
        arg out=0, in=100, roomSize=0.85, damping=0.2, mix=1.0, gain=2.0; // Added gain stage
        var sig;
        sig = In.ar(in, 2);
        // FreeVerb2 is a true stereo reverb, making it much wider/more present
        sig = FreeVerb2.ar(sig[0], sig[1], mix, roomSize, damping);
        Out.ar(out, sig * gain);
    }).add;

    m.sync;


    // persistent processes
    // We use a fixed Node IDs so Lua can control it blindly without knowing the dynamic ID.
    // set in id_bus_defs

    ~reverb = Synth.basicNew(\reverb, m, ~id_bus_defs[\reverb][\id]);
    m.sync;

    m.sendBundle(0.2, ~reverb.newMsg(1, [ // Use 'm' directly to target the default group safely
        \out, ~id_bus_defs[\reverb][\outBus],
        \in, ~id_bus_defs[\reverb][\inBus],
        \roomSize, 0.9, // 1.0 can be slightly unstable/metallic in FreeVerb
        \damping, 0.2,
        \mix, 1.0,
        \gain, 2.0 // Boost wet signal
    ], \addToTail));    
    m.sync;

   
    ("Ready -- sclang port: " + NetAddr.langPort + " and scsynth port: " + send_to_port).postln;

}); // end waitForBoot
}; // end ~bootServer function

~osc_getBuffers.free;
~osc_boot.free;

~osc_boot = OSCFunc({ | msg, time, addr, recvPort |
     [msg, time, addr, recvPort].postln; 
     ~bootServer.();
    }, '/bootServer'); // create the OSCFunc

~osc_getBuffers = OSCFunc({ | msg, time, addr, recvPort |
     [msg, time, addr, recvPort].postln; 
     if(~sampManager.notNil) {
        "Received /getBuffers message. Sending sample map to CVGL.".postln;
        ~sampManager.sendOSCMap("127.0.0.1", send_to_port, "/sampleMap");
     };
     if(~envBufs.notNil) {
        "Sending envelope buffer info to CVGL.".postln;
        ~envBufs.do { |buf, i|
            var target = NetAddr("127.0.0.1", 8888);
            ("Sending envelope buffer " + i + " with ID " + buf.bufnum + " to CVGL.").postln;
            target.sendMsg("/envBufMap", i, buf.bufnum);
        };
     };
    }, '/getBuffers');

)

~bootServer.();

m.makeWindow;
m.meter;
m.plotTree;
m.queryAllNodes(true);

m.dumpOSC(0);
m.dumpOSC(1);


~envBufs.size.do{ |i| 
    ("Buffer ID: " + ~envBufs.at(i).bufnum + " | Size: " + ~envBufs.at(i).numFrames + " frames").postln;
};

(
        ~env_test_x = Buffer.sendCollection(m, [0.0, 0.0841751,  0.481481,   0.653199,  0.673401, 0.73064,  0.855219,   0.996633]);
        ~env_test_y = Buffer.sendCollection(m, [0.0, 0.1875,     0.25,       1.0,       0.265625, 0.0,      0.0,        0.0]);
// issue, slide buf is essentially a lag on the param change, but i wanted a curve, maybe easier to have a flag for interpolation or nots
// and then have a real curve later
        {
            var driverGate, envSig;
            # driverGate, envSig = ~seqLib.makePhasorDriverAndParams(
                \macroDur.kr(1), \loop.kr(1), \t_trig.tr(1), \phraseStart.kr(0), \phraseEnd.kr(1),
                [\envOffset.kr(0).lag(0.1), \envScale.kr(1).lag(0.1),  \envTimeBuf.kr(~env_test_x),    \envValBuf.kr(~env_test_y),  \envInterp.kr(1)]
            );
            
            envSig
            
        }.plot(1).plotMode_(\dlines);

)

~testEnv.free;

// =========================================================================
// PERC ENVELOPES TEST
// =========================================================================
(
~changePercEnv = { |synth, index|
    synth.set(
        \t_trig, 1, // Re-trigger envelope phasor
        
        \rateTimeBuf, ~percEnvBufs[index][\rate].x,
        \rateValBuf,  ~percEnvBufs[index][\rate].y,
        
        \ampTimeBuf,  ~percEnvBufs[index][\amp].x,
        \ampValBuf,   ~percEnvBufs[index][\amp].y,
        
        \durTimeBuf,  ~percEnvBufs[index][\dur].x,
        \durValBuf,   ~percEnvBufs[index][\dur].y,
        
        \trigRateTimeBuf, ~percEnvBufs[index][\motor].x,
        \trigRateValBuf,  ~percEnvBufs[index][\motor].y
    );
};

fork {
    // 1. Create routing buffer (Main output only)
    ~percTestRoute = Buffer.sendCollection(m, [1.0, 0.0, 0.0, 0.0, 0.0]);
    m.sync;

    // 2. Start the GranuBuf Synth with perc envs (index 0)
    ~percTestGranu = Synth(\granubuf, [
        \bufOffset, ~sampManager.atIndex(0).bufnum,
        \auxAmpBuf, ~percTestRoute.bufnum,
        \loop, 1, 
        \macroDur, 2, 
        \t_trig, 1,
        
        // Usable ranges for normalized envelopes
        \rateOffset, 0.5,  \rateScale, 1.5,         // 0.5 to 2.0
        \ampOffset, 0.0,   \ampScale, 0.8,          // 0.0 to 0.8
        \durOffset, 0.02,  \durScale, 0.2,          // 20ms to 220ms
        \trigRateOffset, 0.01, \trigRateScale, 0.1, // 10ms to 110ms period
        
        // Map perc envs to granubuf parameters
        \rateTimeBuf, ~percEnvBufs[0][\rate].x,
        \rateValBuf,  ~percEnvBufs[0][\rate].y,
        
        \ampTimeBuf,  ~percEnvBufs[0][\amp].x,
        \ampValBuf,   ~percEnvBufs[0][\amp].y,
        
        \durTimeBuf,  ~percEnvBufs[0][\dur].x,
        \durValBuf,   ~percEnvBufs[0][\dur].y,
        
        \trigRateTimeBuf, ~percEnvBufs[0][\motor].x,
        \trigRateValBuf,  ~percEnvBufs[0][\motor].y
    ]);

    "Perc Envelopes Test running!".postln;
};
)

// Examples for dynamic switching:
// ~changePercEnv.value(~percTestGranu, 1);
// ~changePercEnv.value(~percTestGranu, 2);

// To stop the test:
// ~percTestGranu.free;













// =========================================================================
// GRANUBUF MOUSE CONTROL TEST
// =========================================================================
(
fork {
    // 1. Load a sound file

    ~path = "~/Documents/SuperCollider/lib/samps/std_808_wav".standardizePath;
    // Platform.resourceDir +/+ "sounds";
    
    ~manager = SampleManager(~path, m, 1);
    m.sync;

    //~testBuf = Buffer.read(m, Platform.resourceDir +/+ "sounds/a11wlk01.wav");
    
    // 2. Create a routing buffer so we can actually hear the output!
    // ~sendIDs has 5 destinations. Keep the dry signal at 1.0, push reverb send to 0.8!
    ~testRoute = Buffer.sendCollection(m, [1.0, 0.0, 0, 0, 0]);
    m.sync;

    // 3. Start the GranuBuf Synth
    ~testGranu = Synth(\granubuf, [

        \bufOffset, ~manager.atIndex(0).bufnum, // Default to first buffer, will be mapped to mouse
        \auxAmpBuf, ~testRoute.bufnum, // Send to main outputs!
        \loop, 1, 
        \macroDur, 1, 
        \t_trig, 1,
        
        
        // Use offsets for our static or mapped parameters
        \ampOffset, 0.5,
        // Initial parameter values (will be mapped below)
        \trigRateOffset, 0.25 // Fixed grain density since MouseY will control buffer index
    ]);

    // 4. Create control buses for Mouse/LFO mapping
    ~busMouseX = Bus.control(m, 1);
    ~busMouseY = Bus.control(m, 1);
    ~busLFO = Bus.control(m, 1);
    m.sync;

    // 5. Run a control Synth to read Mouse/LFO and write to the buses
    ~mouseSynth = { 
        var sampleIndex = MouseY.kr(0, ~manager.array.size - 0.01);
        var bufNum = Index.kr(~manager.lookupBufNum, sampleIndex);
        Out.kr(~busMouseX, MouseX.kr(0.0, 1.0)); // X controls file position
        Out.kr(~busMouseY, bufNum); // Y controls the buffer index via lookup table!
        Out.kr(~busLFO, LFNoise1.kr(0.2).range(0.0, 1.0)); // Slow LFO for sample-accurate panning
    }.play(m, addAction: \addBefore);
    m.sync;

    // 6. Map the GranuBuf synth parameters to our control buses
    ~testGranu.map(\posOffset, ~busMouseX);
    ~testGranu.map(\bufOffset, ~busMouseY);
    ~testGranu.map(\panOffset, ~busLFO);

    "GranuBuf test with Mouse Control is now running!".postln;
};
)







(
    SynthDef(\noiseSynth, { arg out=0;
        var noise = HenonC.ar(MouseX.kr(10, 20000)); 
        var down = Latch.ar(noise, Impulse.ar(MouseY.kr(100, 10000)));
        //var down = Decimator.ar(noise, MouseY.kr(0, 10000), 24);
        var filter = MoogFF.ar(down, MouseX.kr(10, 20000)) * 0.2;
        Out.ar(out, filter!2);
    }).add;
 
    ~x = Synth("noiseSynth");
)
~x.free;












~bSlideTime = Buffer.sendCollection(m, [0.5, 0.5]); 
~bTimeTri = Buffer.sendCollection(m, [0.0, 1.0]);
~bFreqTri = Buffer.sendCollection(m, [200, 800]);
~bAmpTri  = Buffer.sendCollection(m, [0.25, 0.5]);

// Routing Presets (Just Amps) matches sendIDs.size (5)
~sw_dry  = Buffer.sendCollection(m, 0!sendIDs.size);     // No Sends
~sw_verb = Buffer.sendCollection(m, [1.0, 0.5, 0, 0, 0]); // Main + Reverb


x = Synth(\phasorSynth, [
    \freqTimeBuf, ~bTimeTri, \freqValBuf, ~bFreqTri, \freqInterp, ~bSlideTime,
    \ampTimeBuf, ~bTimeTri, \ampValBuf, ~bAmpTri, \ampInterp, ~bSlideTime,
    \dur, 0.25, \loop, 0,
    \out, 0,
    \auxBusBuf, ~bAuxBusMap, // Global Bus Map
    \auxAmpBuf, ~sw_dry      // Per-voice Send Levels
]);






// 2. Looping (Siren - 0.5 seconds)
x = Synth(\phasorSynth, [
    \freqTimeBuf, ~bTimeTri, \freqValBuf, ~bFreqTri, \freqInterp, ~bSlideTime,
    \ampTimeBuf, ~bTimeTri, \ampValBuf, ~bAmpTri, \ampInterp, ~bSlideTime,
    \dur, 0.5, \loop, 1
]);


x.set(\fScale, 0.01, \fOffset, 330, \aScale, 0, \aOffset, 0.125 );

x = Synth(\phasorSynth, [
    \dur, 1,
    \fScale, 0.0, \fOffset, 440, \aScale, 0, \aOffset, 0.125
]);
