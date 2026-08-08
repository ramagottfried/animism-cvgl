# SynthDef Watcher: Plan

Automate the two commands that currently follow every SynthDef edit — `~reloadSynths.()` and
`~writeControls.()` — by watching `~/Documents/SuperCollider/synths/` from sclang itself.

Written 2026-08-08. **Status: not built.** This is a design, not a description of something that
exists.

Everything marked *verified* was checked against the source on disk. Everything marked *check
first* is reasoning that has not been run.

## Why this is small

The reload does not need a server reboot. `proj/sc-dev/start_sc_server.scd:105-111` states it, and
the mechanism is `.add` re-sending the definition, which scsynth replaces by name:

> Editing a SynthDef does NOT need a server reboot. `.add` re-sends the definition to the running
> server and it replaces the old one by name; voices already playing keep the graph they started
> with, new spawns get the new one.

A reboot is only needed for server *options* (`memSize`, `numBuffers`, `maxNodes`, `numWireBufs`,
`numAudioBusChannels`), a rebuilt `.scx` UGen plugin, or a change to the envelope pool size. So the
watcher only has to run the sequence the boot script already runs at `start_sc_server.scd:189-195`
and that `~help.()` prints on every boot:

```supercollider
~reloadSynths.([\noiseSynth]);  m.sync;  ~writeControls.();
```

The `m.sync` matters: `writeSynthControls` reads `SynthDescLib.global`, which `.add` populates.

Downstream of that, nothing else is needed — writing `proj/<name>/synth_controls.lua` reloads the
cvgl cue by itself, because the manifest lands in the watched cue directory. See `ARCHITECTURE.md`
§9. So the whole chain from "save a `.scd`" to "the app is checking against the new arguments" is
covered by these two calls.

## Why sclang, not Node

*Verified:* `File.mtime(pathName)` exists
(`SCClassLibrary/Common/Files/File.sc:49`), and `SkipJack`
(`SCClassLibrary/Common/Control/SkipJack.sc`) is the SC idiom for a periodic task that survives
Cmd-period — which is exactly the lifetime a dev-loop watcher wants.

Polling five files' mtimes is free, runs in the process that owns the state, needs no second thing
to start or kill, and behaves the same in the IDE and under `sclang-run.sh`.

An external watcher (Node, `fswatch`, `entr`) would additionally need an `OSCFunc` to poke sclang —
the `~serverFramework.registerBootOSC` pattern — so: two processes, one more port, and the watcher
sitting outside the interpreter it is driving. No advantage to offset that.

Polling also turns out to be *more* robust than a real filesystem watcher here. An editor that saves
atomically (write temp, rename over) produces a rename rather than a modify, which is precisely the
event-classification problem that makes the cvgl-side watcher depend on efsw's flag handling. An
mtime comparison does not care how the bytes arrived.

## Latency: poll fast, it costs nothing

The obvious objection to polling is waiting for the tick. It is worth being concrete about the
number, because the instinct to pick a "safe" one-second interval is what creates the problem.

**Poll at 0.1s.** The work per tick is `File.mtime` on the five files in `~synthList` — five `stat`
calls on warm inodes, order of a microsecond each. At 10 Hz that is roughly 50µs of AppClock time
per second, which is not measurable next to anything else sclang is doing. Worst-case latency
becomes 100ms and the average 50ms, which is below the point where it reads as a delay at all —
especially since the hand has to move to the app window regardless.

There is no accuracy argument for a slower interval either. A partially-written file is the only
hazard a fast poll makes more likely, and a parse failure is harmless for the reason in detail 5:
the old def stays loaded and the manifest keeps describing it.

**Nothing downstream adds to it.** The cvgl-side watcher creates its FSEvents stream with a latency
of `0.0` and `kFSEventStreamCreateFlagNoDefer`
(`extern/efsw/src/efsw/WatcherFSEvents.cpp:28-50`), so the first event in a batch is delivered
immediately rather than after a coalescing window; `driveCueTick` then consumes the flag on its next
tick, ~16ms at 60fps. The poll interval is the whole of the delay.

### If even that is too slow

Evaluating the file in the editor already `.add`s the def with no delay at all — that is what
Cmd+Enter does, and it is instant because it skips the filesystem entirely. The only thing missing
from that path is the manifest. So an editor keybinding or snippet that evaluates the buffer *and*
`~writeControls.()` is a zero-latency version of this whole plan that needs no watcher.

The trade is that it is an explicit action rather than an automatic one, and it only reloads the def
you are looking at. The two are not exclusive: a fast watcher covers the automatic case, and the
keybinding is there for when the timing has to be exact. Build the watcher first — if 100ms turns
out to be fine, the keybinding is never needed.

## Sketch

Lives in the SuperCollider repo — `lib/SynthWatcher.scd`, loaded on demand like `MouseTestLib.scd`
rather than from the boot sequence, since it is a dev tool.

```supercollider
~synthWatcher = (
    interval: 0.1,   // see "Latency" above -- five stats per tick, so poll fast
    stamps: (),
    job: nil,

    // Returns the names whose mtime moved since the last scan. Files seen for
    // the first time are recorded but NOT reported, so starting the watcher
    // does not reload everything.
    scan: { |self|
        var changed = [];
        ~synthList.do { |name|
            var path = ~synthPath +/+ (name.asString ++ ".scd");
            if (File.exists(path)) {
                var t = File.mtime(path);
                if (self.stamps[name].notNil and: { self.stamps[name] != t }) {
                    changed = changed.add(name);
                };
                self.stamps[name] = t;
            };
        };
        changed
    },

    start: { |self|
        self.scan;                       // prime
        self.job = SkipJack({
            var changed = self.scan;
            if (changed.notEmpty) {
                // fork: m.sync needs a Routine context, and SkipJack calls its
                // function from the clock, not from one. CHECK THIS FIRST.
                {
                    ("synthWatcher: reloading " ++ changed).postln;
                    ~reloadSynths.(changed);
                    m.sync;
                    ~writeControls.();
                }.fork(AppClock);
            };
        }, self.interval, name: "synthWatcher");
        "synthWatcher: started".postln;
    },

    stop: { |self| self.job.stop; self.job = nil }
);
```

### Open details, in the order they will bite

1. **`m.sync` inside `SkipJack`.** `Server:sync` waits on a `Condition`, which requires a Routine.
   `SkipJack` calls its function from a clock. The `fork` above is the fix, but *check this first* —
   it decides the shape of the whole body, and the symptom if wrong is an error posted from a
   background task, which is easy to miss.
2. **`File.mtime` on a missing file.** Guarded with `File.exists` above rather than assuming a
   return value. Confirm what it actually does before trusting the guard to be the only one needed.
3. **`SkipJack` stop API.** Sketched as an instance `.stop` on a stored job. There is also
   `SkipJack.stopAll`. Keeping the instance avoids depending on name-based lookup.
4. **New SynthDef files are invisible.** The scan walks `~synthList`, which is hardcoded at
   `start_sc_server.scd:112`, so a brand-new `.scd` is not watched until it is added there. That is
   arguably correct — a def not in `~synthList` is not loaded at boot either, so watching it would
   make the watcher and the boot disagree. The alternative is scanning the directory; decide which,
   do not do both.
5. **A parse error is harmless, and worth knowing why.** A `.scd` saved mid-edit fails to compile,
   so the *old* SynthDef stays in `SynthDescLib` and on the server — and `writeSynthControls` reads
   `SynthDescLib`, so it writes the old controls. Manifest and server stay consistent; the change
   simply does not advance, and the parse error is in the post window. There is no "broken manifest
   reaches the app" hazard to defend against.

## The idempotent-write refinement

Every `~writeControls.()` rewrites `proj/<name>/synth_controls.lua`, and that write reloads the
cvgl cue: `cueTime` resets and `cue.init` re-runs. On a save-triggered watcher that means **every
`.scd` save restarts the cue clock in the running app**, and with editor autosave, often.

The fix is to render the manifest to a string, compare it against the file already on disk, and
only write when they differ. Then editing a UGen graph — the common case, and the one that changes
no argument names — touches nothing and the app carries on undisturbed. Only adding, renaming or
removing an argument writes, which is exactly when the app needs to know. About five lines in
`ServerFramework.writeSynthControls`, and it makes the manual `~writeControls.()` idempotent too.

**How much this matters today: not much, and that is measured rather than assumed.** The cost of a
cue reload is whatever `cue.init` does, and in `proj/sc-dev` all three of `sc-1`, `sc-2` and `sc-3`
only `printc` a line (`sc-3` also re-requests the buffer map). Nothing is spawned, so a reload today
costs a reset clock and a printed line.

It stops being negligible the moment a cue's `init` spawns a persistent voice — the `loop = 1`
mouse-driven voice pattern, say. Nothing is freed on a cue change by design, so each reload would
spawn another one and they would accumulate. **That is the trigger to implement this refinement**,
not the watcher itself. Build the watcher without it; add it when an `init` starts spawning.

## Order of work

| | item | status |
|---|---|---|
| 1 | Verify `m.sync` needs `fork` inside `SkipJack` | do first, decides the shape |
| 2 | `lib/SynthWatcher.scd`, loaded on demand, `interval: 0.1` | the actual work |
| 3 | Decide `~synthList` vs. directory scan (detail 4) | pick one |
| 4 | Confirm 100ms actually feels immediate in use | cheap, decides whether 5 is needed |
| 5 | Editor keybinding: evaluate + `~writeControls.()` | only if 4 says the poll is noticeable |
| 6 | Idempotent `writeSynthControls` | defer until a cue `init` spawns |

Items 5 and 6 are both conditional and neither blocks the others. 6 is independently useful and can
be done at any time; it is listed last because nothing currently needs it.
