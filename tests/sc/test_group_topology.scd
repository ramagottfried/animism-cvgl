/*
============================================================================
Where do our nodes actually live, and what does /g_freeAll 1 destroy?

Background: proj/sc-dev/start_sc_server.scd creates its server with
clientID 1 (ServerFramework.makeOrReuseServer -> Server(name, addr, opts, 1)),
so sclang's own default group is group 2. But:

  - the persistent reverb is created with newMsg(1, args, \addToTail)
    -- target 1, i.e. GROUP 1, not sclang's group 2;
  - lib/sc.lua used to spawn every voice with `params.group_id or 1`
    -- also group 1;
  - SuperColliderManager::reset() used to send /g_freeAll 1 at app startup.

So the /g_freeAll meant to clear leftover voices from a previous app run also
killed the reverb the boot script installed, leaving a running-but-silent
server until it was rebooted by hand.

Fixed by giving the app its own voice group (config.json osc.voice_group,
default 1500) at the head of group 1: the boot script creates it, lib/sc.lua
spawns into it via sc:voiceGroup(), and reset() clears only that.

Sections 1-3 measure the topology the bug came from; 4-5 measure the
properties the fix relies on.
============================================================================
*/

(("SC_ROOT".getenv ? "~/Documents/SuperCollider".standardizePath) +/+ "test/lib/harness.scd").load;

// Replicate the project's server: a named server asking for clientID 1.
//
// maxLogins matters -- with the default of 1 the server hands the client back
// clientID 0 regardless of what was asked for, and the clientID-1 topology this
// test is about never happens. start_sc_server.scd sets it to 2 before
// makeOrReuseServer, so the requested clientID sticks there.
Server.default.options.maxLogins = 2;
~m = Server(\grouptest, NetAddr("127.0.0.1", 57999), Server.default.options, 1);

~ended = List.new;

// Answers "/n_query <id>" with the /n_info reply, or nil when scsynth replies
// "/fail /n_query Node not found". Must be called from inside a Routine.
~queryInfo = { |id, timeout = 0.5|
    var result = nil, done = false, okResp, failResp;
    okResp = OSCFunc({ |msg| if(msg[1] == id) { result = msg; done = true } },
        '/n_info', ~m.addr);
    failResp = OSCFunc({ |msg| done = true }, '/fail', ~m.addr);
    ~m.sendMsg("/n_query", id);
    (timeout / 0.02).asInteger.do { if(done.not) { 0.02.wait } };
    okResp.free; failResp.free;
    result
};

~nodeExists = { |id| ~queryInfo.(id).notNil };

~m.waitForBoot({
    fork {
        var endResp, reverbID = 2000, voiceID = 4000, voiceGroup = 1500;

        ~m.sync;
        ~note.("clientID granted:" + ~m.clientID
            ++ ", sclang default group:" + ~m.defaultGroup.nodeID);

        endResp = OSCFunc({ |msg| ~ended.add(msg[1]) }, '/n_end', ~m.addr);
        ~m.sendMsg("/notify", 1);
        0.2.wait;

        SynthDef(\grouptest_silent, { Out.ar(0, Silent.ar(2)) }).send(~m);
        ~m.sync;
        0.3.wait;

        // ------------------------------------------------------------------
        // 1. Which groups exist after a clientID-1 boot?
        // ------------------------------------------------------------------
        ~eq.("clientID 1 was actually granted", ~m.clientID, 1);

        ~ok.("group 1 exists (scsynth's own default group)", ~nodeExists.(1));

        ~ok.("group 2 exists too (scsynth makes one default group per login)",
            ~nodeExists.(2));

        ~note.("that is the extra group in plotTree -- and nothing we create "
            ++ "ever goes into it");

        // sclang's own idea of "the default group" for a non-zero clientID is
        // NOT group 2 -- it is (clientID << 26) + 1, from the node-ID
        // partitioning scheme. Anything addressed through m.defaultGroups[0]
        // (quick_cmds.scd does exactly this) therefore targets a group that
        // holds none of our synths.
        ~eq.("sclang's defaultGroup for clientID 1 is (1 << 26) + 1",
            ~m.defaultGroup.nodeID, 67108865);

        // /n_info is: nodeID parent prev next isGroup [head tail]; head == -1
        // means the group is empty.
        ~ok.("...and that group is empty (or absent)",
            ~nodeExists.(~m.defaultGroup.nodeID).not
                or: { ~queryInfo.(~m.defaultGroup.nodeID)[6] == -1 },
            "n_info:" + ~queryInfo.(~m.defaultGroup.nodeID));

        // ------------------------------------------------------------------
        // 2. A synth targeted at 1 lands in group 1, not sclang's group 2
        // ------------------------------------------------------------------
        ~m.sendMsg("/s_new", \grouptest_silent, reverbID, 1, 1);   // addToTail of 1
        ~m.sendMsg("/s_new", \grouptest_silent, voiceID, 0, 1);    // addToHead of 1
        ~m.sync;
        0.2.wait;

        ~eq.("persistent synth (target 1, addToTail) has parent group 1",
            ~queryInfo.(reverbID)[2], 1);

        ~eq.("lua-spawned voice (group_id = 1) has parent group 1",
            ~queryInfo.(voiceID)[2], 1);

        ~note.("so the boot script's persistent synths and every lua voice "
            ++ "share one group, and sclang's group 2 stays empty");

        // ------------------------------------------------------------------
        // 3. /g_freeAll 1 takes the persistent synth with it
        // ------------------------------------------------------------------
        ~ended.clear;
        ~m.sendMsg("/g_freeAll", 1);
        ~m.sync;
        0.3.wait;

        // Not a defect in scsynth -- this is what /g_freeAll means. It is the
        // constraint the fix is built around: the app must never aim it at a
        // group it does not exclusively own.
        ~ok.("/g_freeAll 1 frees the persistent synth along with everything else",
            ~ended.includes(reverbID),
            "n_end ids:" + ~ended.asArray);

        ~ok.("/g_freeAll 1 frees the dynamic voice (its actual purpose)",
            ~ended.includes(voiceID));

        ~ok.("group 1 itself survives /g_freeAll (children only)", ~nodeExists.(1));

        ~note.("this is why reset() clears the voice group and not group 1 -- "
            ++ "aimed at 1 it strips the fx chain on every app launch");

        // ------------------------------------------------------------------
        // 4. A dedicated voice group isolates the two
        // ------------------------------------------------------------------
        ~m.sendMsg("/s_new", \grouptest_silent, reverbID, 1, 1);  // reverb back at tail of 1
        ~m.sendMsg("/g_new", voiceGroup, 0, 1);                   // voice group at head of 1
        ~m.sync;
        0.2.wait;

        ~ok.("voice group can be created at the head of group 1",
            ~nodeExists.(voiceGroup));

        ~m.sendMsg("/s_new", \grouptest_silent, voiceID, 0, voiceGroup);
        ~m.sync;
        0.2.wait;

        ~eq.("voice spawned with group_id = " ++ voiceGroup ++ " has that parent",
            ~queryInfo.(voiceID)[2], voiceGroup);

        ~ended.clear;
        ~m.sendMsg("/g_freeAll", voiceGroup);
        ~m.sync;
        0.3.wait;

        ~ok.("/g_freeAll on the voice group frees the voice",
            ~ended.includes(voiceID));

        ~ok.("/g_freeAll on the voice group leaves the persistent synth alone",
            ~ended.includes(reverbID).not and: { ~nodeExists.(reverbID) },
            "n_end ids:" + ~ended.asArray);

        // ------------------------------------------------------------------
        // 5. Re-creating the group over an existing one
        // ------------------------------------------------------------------
        // The boot script owns creation, but it re-runs on every server boot
        // and SuperColliderManager::ensureVoiceGroup() can also send /g_new
        // when scsynth answers reset()'s /g_freeAll with /fail. So a duplicate
        // /g_new has to be harmless rather than destructive.
        ~m.sendMsg("/s_new", \grouptest_silent, voiceID, 0, voiceGroup);
        ~m.sync;
        0.2.wait;

        ~ended.clear;
        ~m.sendMsg("/g_new", voiceGroup, 0, 1);
        ~m.sync;
        0.3.wait;

        ~ok.("duplicate /g_new leaves the existing group in place",
            ~nodeExists.(voiceGroup));

        ~ok.("duplicate /g_new does NOT clear the group's children",
            ~ended.includes(voiceID).not and: { ~nodeExists.(voiceID) },
            "n_end ids:" + ~ended.asArray);

        ~ok.("duplicate /g_new does not disturb the persistent synth",
            ~nodeExists.(reverbID));

        // ------------------------------------------------------------------
        // 6. /g_freeAll on a missing group reports /fail
        // ------------------------------------------------------------------
        // This is the ONLY signal the app gets that the group it expects is
        // not there -- it cannot query synchronously during startup. It is
        // what SuperColliderManager::ensureVoiceGroup() hangs off, so if
        // scsynth ever stopped naming the failed command in /fail the repair
        // path would go quiet and every /s_new would fail instead.
        ~failMsg = nil;
        ~failResp = OSCFunc({ |msg| ~failMsg = msg }, '/fail', ~m.addr);

        ~m.sendMsg("/n_free", voiceGroup);
        ~m.sync;
        0.2.wait;

        ~ok.("group is gone", ~nodeExists.(voiceGroup).not);

        ~m.sendMsg("/g_freeAll", voiceGroup);
        0.3.wait;
        ~failResp.free;

        ~ok.("/g_freeAll on a missing group replies /fail", ~failMsg.notNil,
            "no /fail received");

        ~eq.("/fail names the command that failed, as ensureVoiceGroup expects",
            (~failMsg.notNil and: { ~failMsg[1].asString == "/g_freeAll" }).binaryValue, 1);

        ~note.("/fail was:" + ~failMsg);

        // ------------------------------------------------------------------
        // 7. A spawn into a missing group is reported, not silently dropped
        // ------------------------------------------------------------------
        // The app deliberately does NOT repair this one: a group that vanished
        // mid-session (a hand-run m.freeAll) means something removed it after
        // boot, and re-creating it would hide that. It reports instead, which
        // depends on scsynth naming both the command and the missing group.
        ~failMsg = nil;
        ~failResp = OSCFunc({ |msg| ~failMsg = msg }, '/fail', ~m.addr);

        ~m.sendMsg("/s_new", \grouptest_silent, voiceID, 0, voiceGroup);
        0.4.wait;
        ~failResp.free;

        ~ok.("/s_new into a missing group replies /fail", ~failMsg.notNil,
            "no /fail received");

        ~eq.("...naming /s_new and the group, which is what the report matches on",
            (~failMsg.notNil
                and: { ~failMsg[1].asString == "/s_new" }
                and: { ~failMsg[2].asString.contains(voiceGroup.asString) }).binaryValue, 1);

        ~note.("/fail was:" + ~failMsg);

        endResp.free;
        ~m.sendMsg("/notify", 0);
        0.1.wait;
        ~m.quit;
        0.3.wait;
        ~report.("group topology");
    };
});
