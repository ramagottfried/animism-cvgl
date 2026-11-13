# Sequence redesign plan

Status: design agreed 2026-11-13. No code has changed yet; implementation is the next step.
This file is the record of what was agreed. The "Full API" section is the spec.

## Why

`lib/Sequencer.lua` and `lib/Voices.lua` work, but the design is harder to read than it needs to be:

- The names contradict the model. `Sequencer` is only data, and the thing that reads it is called
  a `Cursor`.
- The cursor does three jobs at once: it converts time (offset, rate, loop), it reads the sequence
  as a curve (segment, phase, interpolation), and it tracks events (`changed`, `wrapped`,
  `crossed`). `Voices` then tracks events a second time, using the cursor only as a clock.
- There are three differently shaped ways to build a sequence.
- The cursor has 12 options and three tangled time modes, most used only by tests and examples.
- A cursor read can return nil and reuses its result table, so every call site needs a guard.

## Vocabulary (agreed)

| Word | Meaning |
|---|---|
| sequence | The data: segments stored by time. |
| segment | The table stored at one time. For `seq:at(t)` it lasts its `_dur`, or until the next segment. |
| event | A thing in a segment. A segment is a list of events under `_events`; a segment holding a single event may omit the list and be that event. |
| span | An event's own start and end, which may differ from its segment's length. Set by `_dur` (see Event length). |
| tracker | The object with memory that follows a sequence and reports each event's state. |

Words deliberately not used: cursor, playhead, voice, onset, step (for a segment), record.

## Structure (agreed)

Two things, replacing Sequencer + Cursor + Voices:

1. **Sequence**: data, plus a pure read. `seq:at(t)` has no memory: the same `t` always gives the
   same answer. It returns the segment and the phase within it.
2. **Tracker**: the only thing with memory. `seq:tracker{}` reports events as they start, sustain
   and end.

The cursor is removed. Where its features go:

| Cursor feature | Goes to |
|---|---|
| `event`, `phase`, interpolation | `seq:at(t)` |
| `changed` | `e.state == 1` on the tracker |
| `wrapped`, skipped events (`stepQueue`, `crossed`) | handled by the tracker |
| `oneshot`, `trigger`, `scalar`, `callback` | `tracker:reset(t)` |
| `clip` | removed |

Several readers of one sequence still work: pure reads need no reader object, and each tracker has
its own memory.

## Sequence API (agreed)

- Module is named `Sequence`. The data field `seq.times` becomes `seq.segments`.
- Constructors are plain functions named by the shape of their input, as SuperCollider does
  (`Env.perc`):
  - `Sequence.steps(dur, list)`: a list laid end to end. A table is a segment, a number is a rest
    of that length, `false` is a rest of `dur`.
  - `Sequence.times{ [t] = segment, ... }`: a table keyed by time.
- No public `new`. An empty sequence is `Sequence.times{}`.
- No constructor that guesses the format: a times table keyed 1, 2, 3 is the same Lua table as a
  list, so a wrong guess would give wrong timing with no error.
- No list-with-a-time-field constructor (`from_array` is dropped), so that no field name inside a
  segment is reserved for the time.
- Settings live on the sequence, as `Lookup` does: `seq:set{ loop = true, interp = true }`, then
  `seq:at(t)` uses them.
- `seq:at(t, opts)` takes the same keys and replaces those settings for that one read; nothing is
  stored. Kept (confirmed 2026-11-13) for cases like trying another easing function on one read.
  `toXY` uses it to read interpolated and unlooped whatever the sequence's settings are.
- Combinators (`reverse`, `slice`, `concat`, ...) carry the settings over to the sequence they
  return. For `concat` and `merge`, the first sequence's settings win.
- `loop` keeps its name, matching `Lookup` and the SC defs: off holds the end, on wraps. It takes
  `true` (the whole sequence) or a number (a loop length in sequence time), and can be changed
  while playing: `seq:set{ loop = 6.5 }`.

## Tracker API (agreed)

- Made with `seq:tracker{}`. It takes the sequence's `loop` unless told otherwise.
- Methods: `at(t)`, `active(pred)`, `allOff()`, `reset(t)`, `count()`, `rebuild()`, `time()`.
- The tracker works out every event's span once, when it is made, and keeps a list sorted by start
  time. A tick only does arithmetic on the events sounding now; it never reads `_dur`. A cue that
  edits the sequence afterwards calls `tracker:rebuild()` (today's `voices:build()`).
- `at(t)` returns a list of events, ended first, then sustaining, then new. Each has:

| Field | Meaning |
|---|---|
| `state` | 1 new, 0 sustaining, -1 ended; each event reports 1 once and -1 once |
| `t0`, `t1`, `dur`, `phase` | its own span, its length (`t1 - t0`) and how far through it. A cue reads the length here, not from `data._dur`, which an event borrowing its segment's `_dur` does not have |
| `data` | the event's own table in the sequence (what the cue wrote) |
| `stash` | a table belonging to the cue, created at the start and dropped after the end; for node ids and similar |

- There is no link from an event back to its segment. `active(pred)` reaches other sounding events.

## Event length (agreed 2026-11-13)

One word at two levels: **`_dur` is how long the table it is written in lasts.** The library no
longer reads `duration` or `endTime`, so no plain (non-underscore) key in a segment or event is
reserved.

| Where `_dur` is written | Meaning |
|---|---|
| On a segment | How long the segment lasts: the spacing in `Sequence.steps`, the end of the last segment in `Sequence.times`. |
| On an event inside `_events` | How long that event lasts. It moves nothing. |
| Nowhere | The event is a point. |

- An event with no `_dur` of its own takes its segment's written `_dur`. A segment that is itself
  the event has one `_dur` doing both jobs.
- The tracker uses only a written `_dur`. It never uses the gap to the next segment, so a times
  table with no `_dur` is a list of points. (`seq:at(t)` still holds a segment until the next.)
- `_dur` is not a cache: it is data the times cannot give (the last segment's end, a rest, and
  every length in `Sequence.steps`).
- In `Sequence.steps`, staccato is a short segment followed by a rest (`{note=60, _dur=0.2}, 0.8`).
  A sound longer than its spacing, or a chord of different lengths, uses the `_events` form.
- The tracker keeps a `span` option (a function giving an event's start and end) so that a caller
  with its own length fields can supply its own rule. SvgScore needs this.

## Late events: `catchUp` (agreed 2026-11-13)

An event can start and end between two ticks. `catchUp` says whether the tracker still reports it
(1 on the next tick, -1 on the one after) or drops it.

- `catchUp = true` (default): always report it. Every event is reported, at most one tick late.
  After a long stall this fires everything missed at once.
- `catchUp = false`: never report it. This drops nearly every point, any note shorter than a
  tick, and the events just before a loop point. `SvgScore:player` passes this explicitly.
- `catchUp = <number>`: report it unless it ended more than that long ago, in the sequence's time
  units. This keeps points on ordinary ticks and drops what a stall skipped.
- All three are one test, `lt - t1 <= limit`, with `true` as no limit and `false` as 0.

## The first tick, `reset` and jumps (agreed 2026-11-13)

`reset(t)` means: the tracker is now at `t`, with nothing sounding. The next tick reports

1. every event that starts between `t` and that tick, as on any ordinary tick (subject to
   `catchUp`), and
2. every event that began before `t` and is still under way at `t`; it reports 1 with its `phase`
   already part-way.

- A new tracker, or `reset()` with no time, is at the start of the sequence, so an event at the
  very start always plays. Today the first tick is treated as a jump, which skips a point at the
  start unless the tick lands exactly on it.
- A tick earlier than the last one is treated as `reset` to that tick's time: sounding events end
  first, then the rule above applies. This is today's behaviour.
- Behaviour change: a cue that first ticks a new tracker at a late time without `reset(t)` gets
  everything from the start up to that time (subject to `catchUp`), where today it would join in
  the middle.
- `reset` does not report the events it drops; call `allOff()` first if they need their -1.
- The `onSeek` option is removed (only the tests used it).

## Time: no `rate`, no `offset` (agreed 2026-11-13)

The time passed to `seq:at(t)` and `tracker:at(t)` is the sequence's own time. Neither converts
time; the cue does the arithmetic.

| Need | Written in the cue |
|---|---|
| Tempo | `tracker:at(cueTime * BPM / 60)` |
| Count from a moment `t0` | `tracker:at(cueTime - t0)` |
| A second reader lagging behind | `seq:at(t - 0.35)` |
| Start from beat 8 of the sequence | `tracker:reset(8)`, then tick with times from 8 onward |

- `offset` (subtract from the incoming time) is replaced by the cue's own subtraction. `reset(t)`
  covers a different need: starting somewhere other than the beginning.
- `rate` is dropped because `(t - offset) * rate` jumps the position when `rate` changes. A smooth
  tempo change needs a running position (`pos = pos + dt * rate`), which the cue keeps.
- Looping needs no arithmetic in the cue. With `loop` set, `seq:at(t)` and the tracker wrap `t`
  themselves at `seq:duration()`; the cue passes a time that keeps growing. The tracker tells a
  wrap (time grew past the end) from a jump back (time shrank) by itself. At a wrap, with the
  default `eventWrap = "cut"`, sounding events get -1 and, if they start again, a fresh 1; with
  `eventWrap = "lv"` they keep their written span and end partway into the next cycle.
- The loop length is `seq:duration()`: the largest time plus its `_dur`. In a times table the last
  segment needs a `_dur`, or the loop wraps on its onset. With `loop = <number>` it is that number.
- A loop length that changes while playing: the tracker remembers when the current cycle began, so
  a new length only changes when that cycle ends and nothing moves. A length shorter than the
  current position wraps on the next tick. `seq:at(t)` has no memory and wraps by plain modulo; for
  a smooth curve read through a changing loop the cue passes its own position.
- A cue must not loop a tracker with its own modulo: the tracker sees a jump back, not a wrap, and
  loses the events just before the loop end and a point at the loop start.

## What `seq:at(t)` returns (agreed 2026-11-13)

Three plain values, no table:

```lua
local segment, relPhase, phase = seq:at(t)
```

| Value | Meaning |
|---|---|
| `segment` | the segment at `t` (an interpolated copy when `interp` is on) |
| `relPhase` | 0..1 through that segment |
| `phase` | 0..1 through the whole sequence, or through the loop when `loop` is a length |

- Naming rule: a thing's phase runs 0..1 through that thing. The tracker's `e.phase` runs through
  the event. This reverses today's cursor, where `phase` is within the segment.
- Both phases are clamped to 0..1. The raw segment phase that exceeds 1 in a gap is dropped, as
  are `idx`, `delta` and `t` (nothing outside the tests reads them).
- Outside the sequence it holds the nearest end: before the first segment, the first segment with
  both phases 0; after the end with `loop` off, the last segment with both phases 1.
- An empty sequence gives `nil, 0, 0`: the segment is nil, the phases stay numbers.

## Two readers of one sequence (agreed 2026-11-13)

`seq:at(t)` and the tracker do not interact. They share only the time they are given.

- `seq:at(t)` with `interp` is the breakpoint-function read (what `o.lookup` did): the value at a
  time. A line through successive segments is read this way.
- The tracker reports events. On a breakpoint line its events are the moments a breakpoint is
  reached (this replaces the cursor's `changed`). A line inside one event (a glissando in a note)
  is read with `e.phase` on the `state == 0` ticks.
- A cue using both passes both the same time. With a loop length that changes while playing, it
  reads the line at the tracker's position: `seq:at(tracker:time())`.

## Other decisions (agreed 2026-11-13)

- `toXY(key, n, opts)` keeps its arguments and output. With no `n` it writes one breakpoint per
  segment and does no interpolation (SC interpolates). With `n` it bakes extra points through
  `seq:at(t, { interp = true, loop = false, ease = opts.ease })`. It no longer makes a cursor.
- `lib/Sequencer.lua` and `lib/Voices.lua` are removed with no stand-in. New files:
  `lib/Sequence.lua` and `lib/Tracker.lua`.

## Full API (written out and checked by the user 2026-11-13)

### Keys the library reads inside a segment or event

| Key | Where | Meaning |
|---|---|---|
| `_dur` | segment, or event in `_events` | how long that table lasts |
| `_ease`, `_curve` | segment | shape of the interpolation from this segment to the next |
| `_events` | segment | the list of events, when a segment holds more than one |

Every other key is the cue's. `Sequence.payload(t)` returns a copy without the underscore keys.

### Sequence

```lua
local Sequence = require("lib.Sequence")

Sequence.steps(dur, list)          -- laid end to end; table = segment, number = rest, false = rest of dur
Sequence.times{ [t] = segment }    -- keyed by time

seq:set{ loop = true|number, interp = bool, ease = fn, curve = number }   -- returns seq
seq:at(t)            --> segment, relPhase, phase
seq:at(t, opts)      -- same keys as set, for this one read
seq:tracker(opts)    --> Tracker
seq:duration()       -- largest time + its _dur
seq:length()         -- number of segments
seq:toXY(key, n, opts)

seq:setSegment(t, segment)   seq:removeSegment(t)            -- edit in place (were setEvent/removeEvent)
seq:shift(dt)  seq:scale(f)  seq:map(fn)  seq:mapTimes(fn)   -- each returns a new sequence
seq:filter(fn) seq:slice(t0, t1)  seq:reverse()  seq:repeatN(n)
Sequence.concat(a, b, ...)   Sequence.merge(a, b, ...)
Sequence.payload(t)          Sequence.isMeta(key)          Sequence.resolve(t, args)
```

### Tracker

```lua
local tracker = seq:tracker{
  loop    = true|number,     -- default: the sequence's loop
  catchUp = true|false|number,   -- default true
  span    = function(event, t0, segment) return t0, t1 end,   -- default: the _dur rule
  eventWrap = "cut"|"lv",        -- default "cut"; lv = laissez vibrer (events ring across a loop wrap)
  backward  = "reset"|"error"|"reverse"|"onset",   -- default "reset"; a tick earlier than the last one
}

tracker:at(t)        --> list of events: ended, then sustaining, then new
tracker:active(pred) --> the events sounding now (filtered by pred if given)
tracker:allOff()     --> ends everything sounding and returns it, each with state -1
tracker:reset(t)     -- now at t (default: the start), nothing sounding, nothing reported
tracker:count()      --> how many are sounding
tracker:time()       --> position in the sequence at the last tick
tracker:rebuild()    -- after editing the sequence
```

Each event: `state` (1, 0, -1), `t0`, `t1`, `dur`, `phase`, `data`, `stash`.

### Left out (in today's code, not discussed; nothing outside tests and examples uses them)

- Cursor options `copy`, `resolve`, `resolveArgs`, `stepQueue`, `clip`.
- Tracker options `filter` and the renamable key names (`events`, `duration`, `endTime`); `filter` confirmed dropped, the cue can skip events itself.
- Tracker event fields `key`, `onset`, `index`, `age`, and `Voices.phaseAt`.

### Settled after the write-up (2026-11-13)

- Tracker options `eventWrap` and `backward` (2026-11-13). `eventWrap = "cut"|"lv"` (default
  "cut"; replaces the earlier rule that a wrap always ends sounding events): "cut" ends every
  sounding event at a wrap and clips spans to the loop length; "lv" (laissez vibrer) lets an event
  keep its written span and end partway into the next cycle, as a separate object from any restart.
  `backward = "reset"|"error"` (default "reset"): a tick earlier than the last resets, or raises
  with state unchanged. `reset(t)` is never subject to it.

- Tracker `backward = "reverse"` (2026-11-13): time may run either way, for scrubbing. Without it
  a tracker cannot be scrubbed backward: "reset" stops and restarts every held event on each tick.
  - An event sounds exactly while `t0 <= position < t1`, whichever way the position got there.
    Going backward it starts (1) when time drops below `t1` and ends (-1) when time drops below
    `t0`; its phase falls toward 0.
  - Events sounding at a turnaround stay sounding: same object, same stash, no -1.
  - A point is reported when time crosses it, in either direction, and ends on the next tick.
  - `e.dir` is 1 or -1: the direction of the last movement of time. The tracker derives it from
    the ticks; the cue does not set it. Equal ticks keep the direction.
  - `catchUp` is mirrored: an event jumped over whole in one backward tick is reported if it is
    no further behind than the limit, and ends on the next tick.
  - Loops: moving backward past a cycle start enters the previous cycle at its end, below time 0
    as well (the loop is endless both ways). "cut" ends everything sounding there and enters
    events clipped at the loop end; "lv" lets an event ringing over from the previous cycle be
    entered partway into the cycle and keep sounding back across the wrap.
  - Negative time reached by `reset(t)` (pre-roll) does not wrap; only crossing a cycle start
    backward does.
  - A jump is still `reset(t)`. A big backward tick is played as reverse, the same way a big
    forward tick is played forward.
- Tracker `backward = "onset"` (2026-11-13): the second scrubbing mode. With "reverse" a note is
  entered through its end going backward, so the backward rhythm is the rhythm of the note ends.
  With "onset" the onsets stay the attacks in both directions.
  - Going backward a note starts when time crosses its `t0` and lasts its duration of travel: it
    sounds from `t0` down to `t0 - dur`, phase rising 0..1. It sounds below its written start, so
    what sounds at a position depends on the direction.
  - A note belongs to the direction it started in. If time turns around it unwinds (phase
    falling) and ends when time is back at its onset; crossing the onset the other way starts it
    afresh as a new object.
  - Points, `catchUp`, `dir` and the loop wrap below 0 are as for "reverse". "cut" ends a backward
    note at the cycle start; "lv" lets it ring into the cycle below.
  - After `reset(t)`, notes under way at `t` are picked up by a forward or equal tick only.

- "reverse" with "lv", decided 2026-11-13 (kept as is, may be revisited): scrubbing backward into
  the first cycle can start an event ringing over from "the cycle before 0", which forward
  playback from 0 never sounds. It follows from the loop being endless both ways; suppressing it
  would be a special case for cycles below 0. Example: tzara-spaces-falling `scrub-loop-cue.lua`.
- A backward tick on which the loop is shortened to below the position wraps at once and counts
  as a jump: nothing is reported as crossed ("reverse" picks up the notes under the new position).

- The event list is `_events`, not `events`, so the library reads only underscore keys. With
  `events`, a single-event segment with its own payload list called `events` would be misread.
  An event inside `_events` may have any keys; the tracker does not look inside events.
  The SVG export writes `events`; the Svg conversion step puts that same list under `_events`.
- A stepped `seq:at(t)` returns the sequence's own segment table (a reference, not a copy). With
  `interp` on it returns a fresh table.

- Underscores stay (confirmed): library fields and payload share one table in the single-event
  shorthand and for an event's own `_dur` in a chord. The alternative (library fields only in the
  parent table, no underscores) costs a level of braces on every segment.
- Generated values: `Sequence.resolve(table, args)` returns a copy with each function field
  replaced by what it returned when called with `args`. Underscore keys are not called. The cue
  calls it when an event starts (`e.state == 1`), so a looping pattern gets fresh values each time
  round and they hold while the note sounds; it keeps them in `e.stash` if sustain ticks need
  them. No `resolve` setting on the sequence or tracker (today it runs on every read, which is
  every tick). A function in `_dur` is not called: lengths are read once at build.
  The name `resolve` is confirmed (kept over `eval`, `value`, `realize`).

## Implementation order

1. `lib/Sequence.lua` and `lib/Tracker.lua`, written new beside the old files, with new tests
   (`test_sequence.lua`, `test_tracker.lua`). The old tests pin behaviour that changes (first
   tick, `catchUp`, phase names, nil returns), so port their cases, do not copy their expectations.
2. `lib/SvgScore.lua` and `lib/SvgModules.lua` onto the new API (stream to times table with
   `_events`, a `span` rule for `duration`/`endTime`, `catchUp = false` passed explicitly), with
   `test_svgmodules.lua`, `test_svgscore.lua` and the `proj/svg-score-player/drive.lua` run.
   Tests run standalone: `luajit servers/tests/lua/<name>.lua` from the repo root.
3. Cues and examples, then `poly-cue.lua` in the tzara project.
4. Remove `lib/Sequencer.lua`, `lib/Voices.lua` and their tests; update the docs listed below.

## Work this will require

- `lib/Sequencer.lua` and `lib/Voices.lua`: the redesign itself.
- **`lib/SvgScore.lua` must be updated.** It is the only real caller of `from_array`
  (`SvgScore.lua:623`) and will have to turn its own `stream` into a times table. Check first that
  the svg exporter never writes two groups with the same time: `from_array` merges them, a plain
  loop would overwrite the first. It also uses `voices`, `v.event`, `v.data` and `v.onset`-era
  names, which change to `tracker`, `e.data` and `e.stash`. Its events carry `duration` and
  `endTime` (and some carry neither, `SvgScore.lua:240`); since the tracker no longer reads those,
  SvgScore passes its own `span` rule.
- **`lib/SvgModules.lua` is a second caller of `from_array`** (`SvgModules.lua:107`, over
  `M.loopable(stream)`), with `servers/tests/lua/test_svgmodules.lua`. Both Svg modules need the
  same list-to-times-table step, so write it once in the Svg code, not in `Sequence`.
- `proj/sc-dev/sc-1.lua` requires `Sequencer`.
- `lib/Lookup.lua`: comments that mention `Cursor`.
- Tests: `servers/tests/lua/test_sequencer.lua`, `test_voices.lua`. The tracker changes in point 3
  need new tests, since the existing ones pin the current first-tick and `catchUp` behaviour.
- `lib/examples/sequencer_examples.lua`.
- Cues on the old API: `proj/basic-test/cue_3.lua`, `proj/basic-test/cue_seq_test.lua`,
  `proj/sc-dev/seq-toxy-test.lua`, and `poly-cue.lua` in the tzara project.
- `ARCHITECTURE.md`, `CLAUDE.md`, `CHANGELOG.md`, `docs/sc-sequencing-plan.md`,
  `docs/voice-state-plan.md`: references to cursor and voices.

## What has and has not been checked

Everything here about current behaviour comes from reading the code; nothing was run. One
assumption is unverified: that the exporter writes one group per time. SvgScore writes no `_dur`
(checked by grep), so the event-length rule does not change its events.
