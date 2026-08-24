# SynthDef Watcher: Plan

Automate the two commands that currently follow every SynthDef edit — `~reloadSynths.()` and
`~writeControls.()` — by watching `~/Documents/SuperCollider/synths/` from sclang itself.

Written 2026-08-08. **Status: built 2026-08-09**, as `~/Documents/SuperCollider/lib/SynthWatcher.scd`
(`~watchSynths.()` from the boot script; `~synthWatcher.unwatch` to stop), with
`test/SynthWatcher_test.scd` alongside it — 15 checks, headless, no server, exits 0/1.

> **SUPERSEDED 2026-08-23 by `docs/synth-templates-plan.md`.** The file is now
> `lib/BodyWatcher.scd` / `~bodyWatcher`, tested by `test/BodyWatcher_test.scd` (18 checks, 18
> passing — including the "bufPlayer in lib" case that failed on a clean tree here, which turned
> out to be the test setting `~synthOutputWrapper` *before* `ServerFramework.scd` overwrote it).
> **What changed is the UNIT: it watches BODIES, not defs.** One `synths/*.scd` file can back
> several `~synths` entries at several widths, so one save rebuilds every def compiled from that
> file; a def-keyed watcher would have rebuilt one instance and left the other on its old graph,
> silently. `~synthList` below is `~synths`, and `~reloadSynths` is `~rebuildSynths`. Everything
> else in this document — the content-hash-not-mtime argument, the no-`m.sync` argument, the
> per-file try, the "watch the list, not the directory" decision — carried over unchanged and is
> still the reasoning behind the current file. Kept as written; do not edit it to match.

The design below is kept as written, with a **[BUILT]** note wherever the implementation diverged.
Three of the "check first" items came back the opposite way from the guess, and two hazards the plan
did not anticipate at all were what actually broke the first working version; both are recorded in
"What the build changed" at the end. Everything marked *verified* was checked against the source on
disk before building.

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

> **[BUILT] The `m.sync` does not matter, and the watcher omits it.** `SynthDef:add` calls
> `asSynthDesc` *first*, which builds the SynthDesc and puts it in `SynthDescLib.global`
> synchronously in the language, and only then sends `/d_recv` to the servers. Measured: with zero
> booted servers, `SynthDescLib.global[\probeDef]` is populated the instant `.add` returns. So
> `writeSynthControls` never needed a server round trip. Leaving `m.sync` out also removes a failure
> mode — with it, an unbooted or wedged server hangs the watcher forever waiting on `/done`.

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

> **[BUILT] Not mtime — a hash of the file contents.** `File.mtime` has whole-second resolution
> (measured: two writes 200µs apart return the same integer), so a second save inside the same
> second is indistinguishable from the first and would be missed *permanently*, not just delayed.
> Reading and hashing the five files costs 80µs per tick against 8µs for five `stat`s — 0.08% of a
> core at 10Hz, i.e. still nothing — and it is exact. Two further wins fall out of it: a save that
> changes no bytes triggers no reload at all (so an editor autosave is free), and a file caught
> mid-write hashes to its partial contents, so when the write lands the hash changes *again* and the
> reload retries. An mtime scan would have recorded the final mtime on that same torn read and never
> looked at the file again.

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

> **[BUILT] The shape survived; the body did not.** The sketch below is what was written before
> anything was run. Read the built file for what it actually does — the differences are `stamps`
> holding content hashes rather than mtimes, no `fork` and no `m.sync`, `watch`/`unwatch` instead of
> `start`/`stop`, and a `try` per def. The last two are the ones that were not foreseen at all; see
> "What the build changed".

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

### [BUILT] How those five came out

1. **Wrong, in the useful direction — no `fork`, and no `m.sync` either.** `SkipJack`'s task *is* a
   Routine (`SkipJack.sc:21-25`: `task = Routine { while { dt.value.wait; ... } { updateFunc.value } }`),
   so `updateFunc` runs inside one and a `Condition` resumes correctly — confirmed by waiting on one
   inside a live tick. So `fork` was never needed. And then `m.sync` turned out not to be needed
   either (see the note under "Why this is small"), so the body is just the two calls. This was the
   right thing to check first, but not for the reason given: it removed code rather than shaping it.
2. **The guard is required, and `File.exists` is not enough.** `File.mtime` on a missing path throws
   `PrimitiveFailedError` rather than returning nil; so do `File.fileSize` and `File.readAllString`.
   And `File.exists` followed by a read is a race an atomic save can lose — a rename-over makes the
   path briefly absent. The built version wraps the read in `try` and treats an unreadable file as
   "no change", so the stamp stays at its last known value instead of being lost.
3. **Instance `.stop` on the stored job, as sketched** — but reached through `~synthWatcher.unwatch`,
   not `.stop`; see the shadowing hazard below.
4. **`~synthList`, as argued, plus a one-line warning.** The reasoning held: a def the boot does not
   load is not a def the watcher should load. But "decide which, do not do both" left the trap in
   place, so `watch` additionally globs the directory once at startup and posts any `.scd` that is
   *not* in `~synthList`. Directory state is used to explain the omission, never to act on it.
5. **Correct, and now reported.** A failed compile does leave the old desc in place and the manifest
   consistent. What the plan missed is that this is silent — the def you just edited is simply not
   the one running. Because `.add` installs a *new* `SynthDesc` instance on every success, comparing
   the instance across the reload detects it exactly, and the watcher posts `NOT reloaded: [name]`.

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

> **[BUILT] Still deferred, and content hashing took some of the pressure off.** The watcher does
> not fire at all on a save that changes no bytes, so editor autosave no longer costs a cue reload.
> A real edit to a UGen graph still rewrites the manifest and still reloads the cue, so the argument
> is unchanged for the case it was written about — and the trigger is unchanged too: the first cue
> `init` that spawns anything.

## What the build changed

Two hazards the plan did not anticipate, both silent, and both found by the test rather than by
reading. They are the reason `test/SynthWatcher_test.scd` exists at all.

**An error inside the tick kills the watcher.** A def that fails to compile throws out of `.load`,
and an uncaught error inside `SkipJack`'s function propagates to the Routine and terminates it. So
the *first* time you saved a half-finished file — the normal case while editing — the watcher would
stop watching, with nothing to say so, and every later save would be ignored. The failure looks
exactly like "the watcher is slow". Fixed with one `try` per def, per-def rather than one around the
batch so a broken file does not block the others saved with it.

**`Event:stop` shadows a `stop:` key.** These libraries are Events of Functions, dispatched through
`doesNotUnderstand` — which only runs when the selector is *not* a real method. `Object`/`Event`
already define `stop`, `free`, `play` and `halt`, so `~synthWatcher.stop` quietly returned the Event
and never ran the function. Hence `watch`/`unwatch`. Check any new key with
`Event.findRespondingMethodFor(\name)`.

Two smaller ones: `^` early-returns inside these Functions are non-local returns that terminate the
*caller's* Routine, silently, so the file uses none; and SC block comments **nest**, so a `/*`
inside a header comment swallows the rest of the file — the same silent-discard class as the `var`
trap. Both are now in the SuperCollider repo's `CLAUDE.md`.

## Order of work

| | item | status |
|---|---|---|
| 1 | Verify `m.sync` needs `fork` inside `SkipJack` | **done** — it needs neither |
| 2 | `lib/SynthWatcher.scd`, loaded on demand, `interval: 0.1` | **done**, + `test/SynthWatcher_test.scd` |
| 3 | Decide `~synthList` vs. directory scan (detail 4) | **done** — `~synthList`, warn about the rest |
| 4 | Confirm 100ms actually feels immediate in use | open — needs a real editing session |
| 5 | Editor keybinding: evaluate + `~writeControls.()` | only if 4 says the poll is noticeable |
| 6 | Idempotent `writeSynthControls` | defer until a cue `init` spawns |

Items 5 and 6 are both conditional and neither blocks the others. 6 is independently useful and can
be done at any time; it is listed last because nothing currently needs it.
