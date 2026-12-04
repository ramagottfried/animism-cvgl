# Physics plan: virtual objects moved by CV movement (`lib/physics.lua`)

Status: **design, not built.** Stage 1 is specified below; later stages have a direction (an
energy ledger, "Later stages"), not a design. The tracker prerequisite (open item 4) landed
2026-12-04.
Discussion: 2026-12-04 (a SuperCollider-repo session; its reasoning is summarised here so the
build session does not need it).

## Goal

Sound that moves with the objects on screen. Movement analysed by DenseFlow acts on virtual
objects (masses), whose motion drives sound in two ways: **continuously** (a mass's position
drives a pan body's `pos`, its speed drives a level, and so on) and through **events** (a mass
appears, is released, comes to rest; later stages add hits and slips). The physics runs at
control rate in Lua; anything with a millisecond shape (an impact) is an envelope in SC whose
settings come from the physics at that moment.

DenseFlow contours are regions of moving pixels: one exists only while something moves faster
than `/cv/thresh`, and it can flicker, split or merge. That is the case for a physics layer: a
mass keeps moving after its contour vanishes, so the sound keeps moving with it instead of
snapping off.

Three behaviours are wanted, all on one core: **inertia** (a mass follows a contour, lags,
overshoots, settles), **impacts** (contours push masses into walls and each other: events),
**friction** (a pushed mass sticks and slips on a surface: events from steady motion).
Stage 1 is inertia only.

**Direction (user, 2026-12-04): the module is for composing sequences of actions and reactions,
not accurate physical models; what matters is the transformation of energy.** Stage 1 is the
energy source. Stages 2-4 are to be redesigned around an energy ledger, in which impacts and
friction become ways a transfer is triggered rather than the core. See "Later stages".

## Decided with the user (2026-12-04)

1. **Build in Lua directly, in this repo.** No Python prototype. See "Decided against".
2. **Input is DenseFlow, or a more basic analysis without flow layers**, whose movement is the
   frame-to-frame difference of the centroid. So where a contour's velocity comes from is
   **settable**, and so is whether a new mass starts with it.
3. **Stage 1 coupling is "tied":** each contour gets a mass on a spring to the contour's
   centroid. ("Pushed", where flow drags masses it passes over, is stage 2.)
4. **When a tied mass's contour vanishes, the mass is released** and coasts to rest. It is
   never re-tied to another contour.
5. **Physics runs in the analysis frame's coordinates:** 0-1, y UP, as `centroid_x/y` and
   DenseFlow's flow layers are. Conversion to degrees happens only where a position drives a
   pan body, in the cue, not in the module.
6. **Module name: `lua-lib/lib/physics.lua`** (`require("lib.physics")`).
7. **Repeatable input comes from looping a video** in the app, so no recorder is built.
8. **The proposed starting values are accepted as a starting point:** `tie = { freq = 2,
   damp = 0.5 }`, `coast = 0.5`, anchor `"lerp"`.
9. **The example cue lives in the user's current project, `~/Documents/tzara-spaces-falling`**
   (`cues/`, already `clock_rate: 1000`).

## Stage 1 design: PROPOSED, confirm before building

Everything in this section came from the assistant, grounded in the code cited, and has not
been agreed item by item. The build session confirms it with the user first.

### API

```lua
local physics = require("lib.physics")

-- in init:
world = physics.World:new{
    tie    = { freq = 2, damp = 0.5 },  -- Hz, damping ratio (1 = critical, < 1 overshoots)
    anchor = "lerp",                    -- "hold" | "lerp" | "extrapolate" (below)
    velocity = "centroid",              -- "flow" | "centroid" | "none": a contour's velocity
    spawn  = "still",                   -- "still" | "moving": a new mass's starting velocity
    coast  = 0.5,                       -- s, velocity time constant of a released mass
    rest   = { speed = 0.01, time = 0.25 }, -- frames/s, s: below that speed that long = at rest
    mass   = 1,                         -- what reads it: open item 7
    maxDt  = 0.005,                     -- s, longest integration step; longer ticks substep
    maxGap = 0.1,                       -- s, a longer gap between ticks counts as this long
    onEvent = function(m, kind, ctx) end, -- kind: "spawn" | "release" | "rest"
}

-- in update:
if source == "frame" then world:frame(analysis, cueTime, output) end
if source == "timer" then world:tick(cueTime, output) end

for _, m in ipairs(world.masses) do ... end
```

`world:frame` only takes in a new analysis and updates anchors and the tied/released state. All
motion happens in `world:tick`, from the timer (the user runs it at 1 kHz). With the timer off,
nothing moves; the build should warn once if `frame` is called repeatedly with no `tick`.

Every config value is read on each tick, not copied into masses at spawn, so changing
`world.tie.freq` live retunes every mass at once.

### Mass fields: each with its reader

| field | meaning | reader (stage 1 example cue) |
|---|---|---|
| `id` | the mass's own id, from a counter, never reused | voice key, `plot(..., m.id)` |
| `contourId` | `analysis:id(i)` of the contour it is tied to; nil once released, since the id may already belong to a new contour | lining up with the analysis plots (`plot()` doc) |
| `x`, `y` | position, frame coordinates | pan `pos` (via the cue's mapping), drawing |
| `vx`, `vy` | velocity, frame fractions per second | direction-dependent mappings |
| `speed` | `sqrt(vx^2 + vy^2)` | level / brightness mapping |
| `stretch` | distance from the mass to its anchor; 0 once released | "tension" mapping: how far the sound lags the movement |
| `tied` | true until release: a state, not an event, so a reader arriving late still knows | mapping that changes on release |

`id` is separate from `contourId` because **contour ids are recycled**: the tracker
(`ICVProcessor.cpp`, the matching loop around line 580) takes the lowest free id from a pool of
`m_maxIDs`, and frees an id on note-off before assigning new ones in the same frame. A released
mass coasting under contour id 3 would otherwise collide with the next contour to get id 3, which
may be in the very next frame.

### Events

`onEvent(m, kind, ctx)`, with `ctx` whatever `frame`/`tick` was given (the output bundle):

- `"spawn"`: a contour appeared; the mass exists, tied, at the contour's centroid. Reader: start a
  voice.
- `"release"`: its contour vanished. Reader: change the mapping, start a release.
- `"rest"`: a released mass stayed below `rest.speed` for `rest.time`. It is removed from
  `world.masses` right after the callback. Reader: free the voice.

`world:clear(ctx)` sends `"rest"` for every mass and empties the world, so a cue can free its
voices. A cue calls it from `cue.close(output)`, which `CueRunner::loadCue` runs when the cue is
left and before a hot reload loads the new file. It is skipped only on the re-entry after an SC
boot, whose `/sc/reset` already freed the voices (open item 5).

### Contour lifecycle

Use the tracker's own lists, **not** a comparison of id sets between frames: because an id freed
by a vanishing contour can be handed to a new one in the same frame, comparing ids would see one
continuous contour where there are two.

- `analysis:noteOn_idx()`: spawn a mass per index, tied, at the centroid. Velocity 0 with
  `spawn = "still"`; the contour's velocity (below) with `"moving"`.
- `analysis:sustain_idx()`: update that mass's anchor target.
- `analysis:noteOff_prev_idx()` + `analysis:prev_id()`: release the mass tied to that contour id.

The module keeps a `contourId -> mass` map for tied masses only; a release removes the entry.

### A contour's velocity

Used by `spawn = "moving"` and by the `"extrapolate"` anchor. Both sources are per frame in the
analysis, converted to per second with the measured frame interval.

- `"flow"`: DenseFlow's `flow_x`/`flow_y` layers (`layer_stat_mean(layer, i)`), the mean motion
  of the contour's moving pixels (`ProcessorDenseFlow.hpp`). Available on a contour's first frame,
  so a `"moving"` spawn really starts moving.
- `"centroid"`: `delta_centroid_x/y`, which any processor provides. **Treated as 0 on a contour's
  note-on frame**, so a `"moving"` spawn starts still with this source. The tracker sets it to 0
  for a new contour, except in the recycled-id case: a new contour given an id freed in the same
  frame gets the jump from the vanished contour to itself (`ICVProcessor.cpp`, the "Delta /
  Tracking Stats" loop looks the id up in the previous frame, and finds the vanished contour). The
  module must not trust it there. See open item 4.
- `"none"`: no velocity. `spawn = "moving"` spawns still; `"extrapolate"` throws.

### The anchor between frames

Frames arrive at ~60 fps; ticks at 1 kHz. A spring tied to a centroid that jumps once per frame
gets kicked every frame and the motion picks up a buzz at the frame rate. So the anchor is
reconstructed between frames, with three modes to compare by eye and ear:

- `"hold"`: the latest centroid, as is. The baseline that shows the buzz.
- `"lerp"`: glides from the previous centroid to the latest over one frame interval (measured
  from the last two frame times). Smooth, one frame late. **Proposed default.**
- `"extrapolate"`: the latest centroid plus the contour's velocity (per `velocity`) times the time
  since that frame, capped at 1.5 frame intervals so a stalled camera does not fling the anchor.
  No latency; overshoots when the movement turns. With `"flow"` it uses measured pixel motion,
  which does not jump when a contour changes shape the way centroid differences do.

Find the flow layers by `layer_name`, not by index (1/2 is DenseFlow's numbering; other processors
differ), and throw, naming the missing layers, if `velocity = "flow"` and they are absent.

### Integration

- `dt = t - lastTick`; skip if <= 0; clamp to `maxGap`; split into steps of at most `maxDt`.
- Semi-implicit Euler: `v += a*dt; x += v*dt`.
- Tied: spring/damper toward the anchor from `tie.freq`/`tie.damp`:
  `w = 2*pi*freq; a = -w^2 * (x - anchor) - 2*damp*w * (v - anchorVel)`, independent of `mass`, so
  tuning means "how fast" and "how bouncy". Stable while `w * dt < 2`: at `maxDt` 5 ms that is
  freq < 63 Hz, far above anything gestural.
- Released: `v *= exp(-dt / coast)`.
- No table allocation in `tick`: plain number fields, no `lib.vector` (it allocates a table per
  operation, at 1000 ticks a second per mass).

### Example cue (stage 1)

`~/Documents/tzara-spaces-falling/cues/physics-cue.lua` (name to confirm). It:

- creates the world in `init`; `frame` on `"frame"`, `tick` on `"timer"`;
- draws each mass, and its contour's centroid, over the video (`/gl/lua_shape` at
  `cameraToScreen(x, y)`): the main way to judge whether a mass moves with its object;
- plots on frame ticks only, not on every timer tick (the plot store's cost at 1000 points a
  second per line is unmeasured): `plot("x", m.x, m.id)`, `plot("stretch", m.stretch, m.id)`;
- sound: on `"spawn"` starts a voice (source chosen by the user) into a pan body, sets its `pos`
  from `x` (`az = (x - 0.5) * 2 * halfWidth`, Spat convention: screen right = positive), frees it
  on `"rest"`. The SC side follows `lib.sc`'s existing spawn/set calls; nothing new there.

### Tests

`servers/tests/lua/test_physics.lua`, run with `luajit` like the other standalone suites, with
a stub `analysis` exposing the accessors used. Cases: a step in the anchor settles with the
overshoot `damp` predicts; the same contour id released and reused in one frame gives a release
and a spawn of two different masses; a released mass reaches `"rest"` and leaves `world.masses`;
`maxGap` and substepping (one 50 ms tick equals fifty 1 ms ticks within tolerance);
`velocity = "flow"` without flow layers throws; with `velocity = "centroid"`, a note-on contour
whose stub `delta_centroid` is nonzero (the recycled-id case) still spawns still.

### Docs with the build

`CHANGELOG.md` (new module), `CLAUDE.md`'s `lua-lib/lib/` list, this file's status. No new globals,
so no annotation change. Unrelated, noticed while reading: `cvgl_annotations.lua` calls
`AnalysisData:id` a "processor ID", but it returns the tracked contour id.

## Open: settle with the user before building

1. The defaults of `velocity` (proposed `"centroid"`: works with every processor; a DenseFlow cue
   sets `"flow"`) and `spawn` (proposed `"still"`).
2. The example cue's sound source. Candidates already in tzara-spaces-falling: the FM voice of
   `fm-patch-cue.lua`, the granular scrub of `scrub-cue.lua`.
3. Whether `update` sees every analysis frame. If two frames can arrive between `"frame"` calls,
   the noteOn/noteOff lists of the first are lost and a mass is never released. Check in
   `CueRunner` before relying on the lists.
   - **Answered 2026-12-04, by reading (not measured): no tracked frame is lost on the way to the
     cue, but the tracker can take frames out of order, or two at once.** `cvglCV::triggerAnalysis`
     runs each frame's contour analysis on a 4-thread pool, and a finished analysis enqueues one
     task: `analysisThread` (tracking), then the mapping callback (`CueRunner::frameDataToLua`,
     the `"frame"` tick). So every tracked frame gives exactly one `"frame"` tick carrying its own
     lists; a frame dropped because the queue is full is dropped before tracking, which the
     tracker sees as a bigger step. But:
     - analyses finish in any order, so frame N+1 can be tracked before frame N;
     - `analysisThread` copies `m_prev_data` and `m_id_used` under `m_track_lock`, works outside
       it and writes back, so two overlapping tracking tasks both track against the same
       predecessor, hand out ids from the same free list, and the last to finish wins;
     - `frameDataToLua`'s `m_luaLock` serializes the ticks but does not order them.
     Effect on any cue reading the lists, not only physics: a contour can get two note-ons, a
     note-off can name a contour the cue already saw end, an id can step back in time. Here, a
     second note-on for a tied id would orphan the first mass: tied, never released, its voice
     leaking until `world:clear`. DenseFlow's flow is not affected: it is computed in
     `preprocess`, under `m_submit_lock`, in frame order.
   - **Fix (decided with the user 2026-12-04): newest wins.** Tracking and the `"frame"` tick run
     one frame at a time, in submit order; when a newer analysis is ready, the tracker jumps to it
     and the older one is dropped, as is one that finishes after a newer was taken. Analysis stays
     parallel. "Newer" is a sequence number taken in `triggerAnalysis` under `m_submit_lock`, not
     `frame_time`: that is `system_clock`, which can step backward, and it is taken before the
     submit lock, so two cameras' stamps can disagree with their submit order. A small header-only
     `NewestAnalysisGate<T>` does it without blocking pool threads: a thread that offers a frame
     while another is tracking leaves it and returns, and the tracking thread picks up the newest
     waiting frame when it finishes. Pass-through frames (no processor) go through it too, so
     every `"frame"` tick is ordered. (`SwapBuffer` was considered: it keeps the last value
     published rather than the newest, and needs one dedicated consumer thread.)
   - **Landed 2026-12-04** as decided: `include/NewestAnalysisGate.hpp`, `cvglCV::m_tracking`,
     `test_newest_analysis_gate` in `cvgl_tests`. Not yet watched on a live camera or video.
4. **The tracker's recycled-id bug: the user decided to FIX it (2026-12-04), in its own
   session, before stage 1.** A contour that appears in the frame another vanishes, and gets its
   freed id, inherits the vanished one's `delta_centroid_*`, `start_centroid_*`, `start_time` and
   `elapsed_contour`. Cause, in `ICVProcessor::analysisThread`: the matching loop frees a vanished
   contour's id before the "Assign new IDs" loop hands out the lowest free id, and the "Delta /
   Tracking Stats" loop then decides "continuing or new" by `prev_data_local.id_idx.find(data.id[i])`,
   an id lookup, which finds the vanished contour.
   - **Fix (proposed):** record the actual match. A local `std::vector<int> prev_match(
     data.centroids.size(), -1)` before the tracker branch; `prev_match[closest_idx] = j` where a
     contour is matched (next to `sustain_idx.emplace_back`); the delta loop uses `prev_match[i]`
     (guarded against `i` out of range) instead of the id lookup. Note-on contours, from either
     branch, have no match and take the existing "new contour" path.
   - **Test (C++, `servers/tests/test_main.cpp`):** `FocusTestProcessor::run` already drives the
     real path (`analyzeContour` -> `colorStats` -> `analysisThread`) from a mask. Frame 1: one
     blob at the left. Frame 2: no left blob, one blob at the right, farther than
     `m_track_radius` (0.2) x the source height. Frame 2's contour gets id 0 again and is in
     `noteOn_idx`; assert `delta_centroid_x/y` == 0, `elapsed_contour` == 0, `start_centroid_*`
     == its own centroid. It must fail before the fix. Control: a blob moved within the radius
     keeps its id, is in `sustain_idx`, and has a nonzero delta.
   - **Docs:** `CHANGELOG.md` (cues reading these fields on such frames now see 0 and fresh start
     values). Once it lands, `"centroid"` velocity needs no special case in `physics.lua`: drop
     the note-on workaround above and its Lua test case.
   - **Landed 2026-12-04**, as proposed, with a second fix the test exposed (user's decision): the
     track radius had no effect. `radius_max` was `m_track_radius * src_height` (pixels) against
     centroids in fractions of the frame, so every contour matched its nearest predecessor at any
     distance, and the recycled-id case above could not occur. What occurred instead was one
     object stopping while another started elsewhere being read as one contour jumping across the
     frame, which would have pulled a tied mass across the screen rather than releasing it. The
     radius is now in frame fractions (0.2 = a fifth of the frame). The test fails on checks 3
     and 4 (inherited 0.75 delta and start) with only the radius fixed, and passes with both.
     The note-on workaround is now unneeded.
5. The cue-reload hook question under "Events". **Answered 2026-12-04:** `cue.close`, see there.
6. tzara-spaces-falling's camera has `"flip": "x"`. Check that analysis x increases toward screen
   right under it before trusting the pan mapping's sign. **Answered 2026-12-04, by reading:** the
   flip is applied in the camera driver (`cvglCameraBase::applyFlip`, from the CV, DeckLink and
   video-player drivers) before the frame goes anywhere, so analysis and display see the same
   mirrored image, and `centroid_x` is pixel x over width: it increases toward screen right as
   displayed (`centroid_y` is `1 - y/height`, up). tzara's one view has no flip of its own.
   Whether screen right is the room's right is a question about the venue, not the code. A looped
   video source takes its own `flip`, so match it to how the video was recorded.
7. **What reads `mass`** (raised 2026-12-04 by the energy direction). As specified, nothing in
   stage 1 does: the tie's acceleration is independent of it by design. Under the direction its
   reader is a mass's kinetic energy, `0.5 * mass * speed^2` (item 8). A world-wide constant is
   then only a gain on every mass's energy, which a mapping could apply as well; `mass` means
   something only once masses differ, or once energy passes between them.
   - (a) Keep the world-wide `mass = 1`: a gain on energy.
   - (b) Each mass its own `mass`, from its contour: config `mass` is a number or a function
     `(analysis, i) -> number`, e.g. `analysis:contour_area(i)` (a fraction of the frame's pixels),
     so a large moving region carries more energy than a small one at the same speed. Sub-question:
     fixed at spawn (the note-on frame's area, which for a DenseFlow contour may be its smallest),
     or followed while tied and frozen at release (energy then moves with area flicker).
   - (c) Drop `mass` from stage 1 (energy per unit mass); add it with the first transfer between
     masses.
   Proposed: (b), default 1. Undecided.
8. **What `"release"` and `"rest"` carry** (same day). Proposed: no event payload; a mass gets an
   `energy` field, `0.5 * mass * speed^2`, updated every tick like `speed`. `onEvent` passes the
   mass as it is at that moment, so on `"release"` `m.energy` is the amount a later stage would
   pass on, and as a field it also serves a reader that arrives late (a level mapping). `"rest"`
   has nothing to carry: below `rest.speed` the energy is near 0 by definition. In ledger terms,
   coasting is a motion -> loss transfer whose amount (energy at release) and rate (`1/coast`)
   are both known at `"release"`. Unit: `mass` x (frame fractions per second)^2, so item 9e's
   aspect skew applies to it as to `speed`.
   - Alternative: an amount in the call, `onEvent(m, kind, ctx, amount)`, the ledger's
     per-transfer shape. Not proposed for stage 1, where the field says the same.
   - **Name clash:** the ledger's `release` is a transfer, tension -> motion; stage 1's
     `"release"` is the contour letting go, at which the tie's stored energy
     (`0.5 * mass * (2*pi*freq)^2 * stretch^2`) simply vanishes. Either rename stage 1's event
     (e.g. `"untie"`), or make it the ledger's release: that energy becomes motion at that moment,
     speeding the mass toward where its anchor was. Undecided, as is the `energy` field.
9. **Raised 2026-12-04 from a re-read of the code; unanswered** (proposals, not decisions):
   - a. **Frame interval.** A `"frame"` tick's `cueTime` is delivery time (after analysis, so it
     jitters with load), and newest-wins can drop a frame, so one centroid delta can span two
     camera frames. Proposed: expose `analysis:frame_time()` (capture time); centroid velocity
     divides by the time between the two tracked frames, flow by the camera's frame period (flow
     always spans one submitted frame, `ProcessorDenseFlow::preprocess`). Alternative: smooth the
     delivery intervals in Lua, which cannot see a drop, so a velocity reads double after one.
   - b. **`"lerp"` glides from the anchor's current position**, not from the previous centroid:
     otherwise a frame that arrives before the glide ends snaps the anchor back, the per-frame kick
     the mode exists to remove.
   - c. **A processor switch leaves masses tied forever.** The new processor's tracker starts
     empty, so the old contours get no note-off, and it hands out their ids again.
     `processor_generation` is on every analysis but not exposed. Proposed: expose
     `analysis:generation()`; the world releases every tied mass when it changes. Alternatives: a
     note-on for an already-tied id releases the old mass (misses ids never reused); leave it to
     `world:clear` on a cue change.
   - d. **`world:clear` sends `"rest"` for masses not at rest**, so a reader acting on coming to
     rest fires for every mass at a cue change. Proposed: a separate kind, `"clear"`.
   - e. **Aspect skew.** x is a fraction of the width and y of the height, so at 16:9 horizontal
     motion counts 0.56 of vertical in `speed`, `rest.speed` and `energy`. The stage-1 spring is
     unaffected (axes independent, same tuning). Proposed: keep 0-1 (decided item 5) and settle it
     with stage 2's distances. Alternative: x in frame heights (0 to the aspect ratio) now.
   - f. **Mass count.** Every contour gets a mass and a voice, living at least `coast` + `rest.time`
     past release; DenseFlow flicker is unmeasured. Proposed: no cap in stage 1, the example cue
     plots the count. Alternative: `maxMasses`, spawns refused past it, which lets flicker take the
     slots from a steady contour.

## Later stages

### Direction (user, 2026-12-04): an energy ledger. To settle with the user; not designed.

The module is for composing sequences of actions and reactions, not accurate physical models. The
important part is the transformation of energy.

- **Stage 1 is the energy SOURCE:** CV movement becomes kinetic energy in a mass. It stays as
  designed above; open items 7 and 8 are what the direction asks of it (a real reader for `mass`,
  and a unit later stages can pass on).
- **Stages 2-4 are redesigned around an energy LEDGER rather than mechanics.** Objects hold
  **stores**: motion, tension, vibration (the audible one), loss. Events are **transfers** between
  stores:
  - impact: instant;
  - release: tension -> motion;
  - friction: sustained, at the drive's rate;
  - split: one -> many (splash, shatter);
  - coupling: vibration -> vibration;
  - damping: vibration -> loss.

  Each transfer emits an event with an **amount** (-> level, brightness) and a **rate** (->
  envelope shape). Collisions and stick-slip become ways a transfer is **triggered**, not the
  core of the module.
- **Conservation is a compositional tool, not a law.** The handles are split ratios, loss per step
  and delays between steps; CV movement injects energy.
- **Worked example, a rock into a stream:** release -> motion -> impact (surface), which splits
  into slap + splash (many small bubbles) + cavity (one big bubble); then drag loss; then impact
  (bed rock) -> muffled click + ring -> rest.
- **Suggested first stage-2 transfers:** impact and split.

### The earlier outline (mechanics first)

Written before the direction above, which would replace it as the core of stages 2-4. If the
direction is settled, its contact, wall, restitution and stick-slip mechanisms become triggers for
transfers, and stage 4 becomes the amount/rate mapping.

- **Stage 2, pushed + impacts:** free masses in the frame; a contour overlapping a mass (ellipse
  from `center_x/y`, `rotrect_major/minor`, `angle`) drags it toward the contour's flow velocity.
  Walls at the frame edges and mass-to-mass collisions, as instant bounces with a restitution
  factor (a hard hit lasts 1-3 ms, too short to simulate at 1 kHz), each a `"hit"` event with
  impact speed and the masses involved.
- **Stage 3, friction:** a pushed mass on a surface with static/kinetic friction; stick-slip
  gives `"slip"` events whose rate follows the drive.
- **Stage 4, events to SC envelopes:** impact speed to level and brightness, hardness to attack.
- **Representation:** masses, springs and contacts drawn in SVG via `svg-parse-to-data`, once the
  stages have settled what the parts and their parameters are. That would be a new kind of export
  in that repo, beyond a `Sequence` and a WAV.

## Decided against

- **Prototyping in Python first** (user, 2026-12-04). It was proposed for parameter sweeps and
  plots. In the app the CV parameters can be tuned live, `plot()` (ImPlot, 33c0b9c) covers the
  plotting, masses can be drawn over the video, and a looped video gives repeatable input.
- **A CV recorder and replayer** (same day): looping a video gives repeatable input.
- **Re-tying a released mass to a new contour nearby** (user): release only.
- **Physics in degrees or screen coordinates** (user): frame coordinates, degrees at the pan
  mapping only.
