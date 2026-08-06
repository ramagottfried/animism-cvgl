~bootServer.();

m.makeWindow;
m.meter;
m.plotTree;
m.queryAllNodes(true);

m.freeAll;


// The app's voice group -- where every dynamic synth actually is.
// NOT m.defaultGroups[0]: with clientID 1 that is node (1 << 26) + 1, which
// stays empty, so setting controls on it does nothing.
g = Group.basicNew(m, ~voiceGroupID);

g.set(\reTrigHz, 12);
g.set(\reTrigHz, 0);