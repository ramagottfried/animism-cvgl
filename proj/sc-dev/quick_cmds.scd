// Scratch commands -- evaluate a line (or a parenthesised block) at a time.
// `~help.()` in the boot window lists the ~ server functions (boot, reload,
// write controls); it is printed automatically at the end of every boot.

~bootServer.();   // full rebuild: buffers, samples, synths, voice group, reverb

m.makeWindow;
m.meter;
m.plotTree;
m.queryAllNodes(true);


// ---------------------------------------------------------------------------
// Panic / clear
// ---------------------------------------------------------------------------
// A bare m.freeAll takes the reverb AND the app's voice group with it, and the
// app will not notice: it only re-creates the group on /sc/reset or its own
// startup. Every /s_new it sends afterwards fails with "Group N not found" --
// silence, with the reason visible only here in the post window.
//
// So free voices only, leaving the group and the fx chain standing:
m.sendMsg("/g_freeAll", ~voiceGroupID);

// If you do run a full m.freeAll, follow it with ~bootServer.() rather than
// leaving the server half-built.
m.freeAll;


// ---------------------------------------------------------------------------
// Talking to the running voices
// ---------------------------------------------------------------------------
// The app's voice group -- where every dynamic synth actually is.
// NOT m.defaultGroups[0]: with clientID 1 that is node (1 << 26) + 1, which
// stays empty, so setting controls on it does nothing.
g = Group.basicNew(m, ~voiceGroupID);

g.set(\reTrigHz, 12);
g.set(\reTrigHz, 0);
