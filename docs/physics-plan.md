# Physics plan: virtual objects moved by CV movement (`lib/physics.lua`)

Status: **stage 1's module is built (2026-12-04)**: `lua-lib/lib/physics.lua` and
`servers/tests/lua/test_physics.lua`; the example cue is still deferred. Later stages have a
direction (an energy ledger, "Later stages"), not a design. The tracker prerequisite (open item 4)
landed 2026-12-04.
Discussion: 2026-12-04 (a SuperCollider-repo session; its reasoning is summarised here so the
build session does not need it).

## Goal

Sound that moves with the objects on screen. Movement analysed by DenseFlow acts on virtual
objects (masses), whose motion drives sound in two ways: **continuously** (a mass's position
drives a pan body's `pos`, its speed drives a level, and so on) and through **events** (a mass
appears, is untied, comes to rest; later stages add hits and slips). The physics runs at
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
4. **When a tied mass's contour vanishes, the mass is released** (`world:untie`, event `"untie"`)
   and coasts to rest. It is
   never re-tied to another contour.
5. **Physics runs in the analysis frame's coordinates:** 0-1, y UP, as `centroid_x/y` and
   DenseFlow's flow layers are. Conversion to degrees happens only where a position drives a
   pan body, in the cue, not in the module.
   **Revised (user, 2026-12-04, open item 9e): one unit on both axes, the frame WIDTH.** x stays
   0-1 across the width; y, still up, is the height fraction times height/width (0 to 0.5625 at
   16:9). The cue converts on the way in; the module is unit-agnostic.
6. **Module name: `lua-lib/lib/physics.lua`** (`require("lib.physics")`).
7. **Repeatable input comes from looping a video** in the app, so no recorder is built.
8. **The proposed starting values are accepted as a starting point:** `tie = { freq = 2,
   damp = 0.5 }`, `coast = 0.5`, anchor `"lerp"`.
9. **The example cue lives in the user's current project, `~/Documents/tzara-spaces-falling`**
   (`cues/`, already `clock_rate: 1000`).

## Stage 1 design: SETTLED 2026-12-04; the example cue is deferred

Walked through with the user item by item on 2026-12-04, then audited before building (every
field, event, trigger and function); the audit's fixes, agreed the same day, are folded in and
marked "(audit)". The first build is the epoch fix (open item 9c), the three analysis getters
(9a, 9e) and `lib.physics` with its tests. The example cue below is a sketch for a later
session, not part of that build (open items 1, 2 and 10 go with it).

**Structure DECIDED (user, 2026-12-04): `lib.physics` is the core only, and the CV -> physics
mapping lives in the cue.** The module never reads `analysis`; which contours become masses, what
a mass weighs, where it is pulled and when it lets go are the cue's. Contours are the typical
driver but not hard-wired: a cue can as well make a mass per MIDI note or tie one to the mouse.
No helper wrapper for the contour mapping for now (see "Decided against").

### API

```lua
local physics = require("lib.physics")

-- in init:
world = physics.World:new{
    tie    = { freq = 2, damp = 0.5 },  -- Hz, damping ratio (1 = critical, < 1 overshoots)
    anchor = "lerp",                    -- "hold" | "lerp" | "extrapolate" (below)
    coast  = 0.5,                       -- s, velocity time constant of an untied mass
    rest   = { speed = 0.01, time = 0.25 }, -- frame widths/s, s: that slow that long = at rest
    maxDt  = 0.005,                     -- s, longest integration step; longer ticks substep
    maxGap = 0.1,                       -- s, a longer gap between ticks counts as this long
    onEvent = function(m, kind, ctx) end, -- kind: "add" | "untie" | "rest" | "remove"
}

local m = world:add({ x = 0.5, y = 0.5, vx = 0, vy = 0, mass = 1 }, output) -- "add"
world:follow(m, x, y, t, vx, vy)   -- tie m to a target stamped t, or move its target (below)
world:untie(m, output)             -- "untie": stops following, coasts to rest

-- in update:
if source == "timer" then world:tick(cueTime, output) end

-- in close:
world:clear(output)

-- world.masses: the live masses, an array in add order; #world.masses is the count (9f)
```

All motion happens in `world:tick`, from the timer (the user runs it at 1 kHz). With the timer off
nothing moves; `world:follow` warns once if it is called repeatedly with no `tick` in between.

Edges (audit):

- **The first `tick` only sets the clock**; it integrates nothing. A glide or extrapolation
  started by a `follow` before it begins at that first tick.
- **`add`'s spec:** `x`, `y` required (an error naming the missing one); `vx`, `vy` default 0,
  `mass` 1. `add` sets `speed`, `energy` and `stretch` (0) before firing `"add"`, whose handler
  reads them (the voice's starting level).
- **A mass added and never followed is untied**: if it stays below `rest.speed` it reaches
  `"rest"` and is removed after `rest.time`, like any untied mass.
- **Calls on a removed mass are an error** naming `m.id`: `follow` or `untie` on a mass the world
  has dropped (by rest or `clear`) is a cue bug, and silently re-tying it would leave a mass that
  is never stepped.
- **Not re-entrant:** `tick` and `clear` called from inside `onEvent` raise an error. `add`,
  `follow` and `untie` from a handler are allowed. `tick` walks `world.masses` from the end and
  removes in place, so a mass added from a callback is first stepped on the next tick.

`world:follow(m, x, y, t, vx, vy)` (signature DECIDED, user, 2026-12-04): the first call ties a
free mass, later ones move its target. `t` is the target's timestamp, in any clock, since only
differences are used: the example cue passes `analysis:frame_time()`, a mouse-driven mass could
pass `cueTime`. The world keeps each mass's previous target and stamp, so the frame clock lives in
one place, per mass, right even when different masses follow different sources:

- `"lerp"` glides over `t` minus the previous `t`; a difference <= 0 places the anchor on the
  target, one over `maxGap` glides over `maxGap`.
- `vx, vy` (per second) is the target's own velocity. When nil, it is the change in target over the
  change in `t`, which IS the centroid velocity, so a cue passes it only for a measured one
  (DenseFlow's flow, divided by `frame_interval()`).
- A mass's first `follow` places the anchor on the target with no glide and velocity 0, so a mass
  on a recycled contour id inherits nothing. A `follow` after an `untie` is a first `follow` again:
  the previous target and stamp are forgotten (audit).
- The derived velocity divides by the actual difference in `t`, not one clamped to `maxGap`; a
  difference <= 0 gives velocity 0 (audit).

Rejected: `follow(m, x, y, gap, vx, vy)`, each cue measuring the gap and the centroid velocity.
The module allows following again after an untie; the example cue never does (decided item 4).
`world:untie(m)` on a mass that is not tied returns false and does nothing. (`attach` was
also considered as the name; `follow` reads better for a call repeated every frame.)

Every config value is read on each tick, not copied into masses, so changing `world.tie.freq` live
retunes every mass at once. A mass's own `m.tie` / `m.coast`, when the cue sets them, win over
the world's (open item 7, decided).

### Mass fields: each with its reader

| field | meaning | reader (stage 1 example cue) |
|---|---|---|
| `id` | the mass's own id, from a counter per world, never reused | voice key, `plot(..., m.id)` |
| `x`, `y` | position, in frame widths (9e): x 0-1, y 0 to height/width, up | pan `pos` (via the cue's mapping), drawing |
| `vx`, `vy` | velocity, frame widths per second | direction-dependent mappings |
| `speed` | `sqrt(vx^2 + vy^2)` | brightness / direction-free mappings |
| `energy` | `0.5 * mass * speed^2`, updated every tick with `speed`; mass x (frame widths/s)^2 | level mapping (a big contour is louder than a small one at the same speed); the amount a later stage passes on |
| `stretch` | distance from the mass to its anchor; 0 when not tied | "tension" mapping: how far the sound lags the movement |
| `ax`, `ay` | the anchor, while tied; nil when not (audit) | plotting the anchor beside mass and centroid (latency, 9b) |
| `tied` | true while following: a state, not an event, so a reader arriving late still knows | mapping that changes on untie |
| `mass` | set by `add`; a plain field the cue may rewrite | energy (open items 7, 8) |
| `tie`, `coast` | optional, set by the cue: this mass's own `{ freq, damp }` and coast; nil = the world's | the integrator (a cue coupling response to size) |

Masses are plain tables. The cue may keep its own fields on one (the example cue's `contourId`);
the module never reads or writes a field it does not own. The module's private state (previous
target and stamp, glide, rest timer, membership) lives on the mass as `_`-prefixed fields,
documented in the module as its own; a cue does not name fields with a leading `_` (audit).

### Events

`onEvent(m, kind, ctx)`, with `ctx` the output bundle of the call that fired it: `tick` and
`clear` take one, and so do `add` and `untie`, because they are called from a frame tick and the
latest timer tick's bundle has already been sent by then (anything written to it would be lost):

Two kinds are the mass's lifecycle, each fired exactly once for every mass; the other two are
physical, fired only when the thing happens (DECIDED, open item 9d):

- `"add"`: the mass exists. Reader: start a voice.
- `"untie"`: it stopped following. Fires after the change: `tied` is false and `stretch` 0, and
  the tie's stored energy is gone (item 8). Reader: change the mapping, start the voice's release.
- `"rest"`: a mass not tied stayed below `rest.speed` for `rest.time`; `"remove"` follows at once.
  Reader: anything reacting to settling (the stage-1 example cue has none).
- `"remove"`: the mass leaves `world.masses` right after the callback, whatever the cause.
  Reader: free the voice.

`world:clear(ctx)` sends `"remove"` alone for every mass (no `"untie"`, no `"rest"`: neither
happened) and empties the world, so a cue frees its voices with the same handler. A cue calls it from
`cue.close(output)`, which `CueRunner::loadCue` runs when the cue is left and before a hot reload
loads the new file. It is skipped only on the re-entry after an SC boot, whose `/sc/reset` already
freed the voices (open item 5).

### The anchor between frames

A target moves once per frame (25-60 fps; the user usually runs 25, for a cinema look); ticks run
at 1 kHz. A spring tied to a target that jumps once per frame gets kicked every frame and the
motion picks up a buzz at the frame rate. So the anchor is reconstructed between `follow` calls,
with three modes to compare by eye and ear:

- `"hold"`: the latest target, as is. The baseline that shows the buzz.
- `"lerp"`: glides from where the anchor IS to the latest target over the time between this
  `follow`'s `t` and the previous one's (DECIDED, open item 9b). Smooth, about one frame late.
  **Proposed default.**
- `"extrapolate"`: the latest target plus its velocity times the time since that `follow`, capped
  at 1.5 times that same gap, so a stalled camera does not fling the anchor. No latency; overshoots when the movement
  turns. With flow velocity it uses measured pixel motion, which does not jump when a contour
  changes shape the way centroid differences do.

The anchor's velocity, for the damper term: the glide's while gliding and 0 after (`"lerp"`),
`vx, vy` until the cap and 0 after (`"extrapolate"`), 0 (`"hold"`). A glide or extrapolation starts
at the world's latest tick time (within 1 ms of the `follow` call at 1 kHz).

### Integration

- `dt = t - lastTick`; skip if <= 0; clamp to `maxGap`; split into steps of at most `maxDt`.
- Semi-implicit Euler: `v += a*dt; x += v*dt`.
- Tied: spring/damper toward the anchor from `freq`/`damp` of `m.tie or world.tie`:
  `w = 2*pi*freq; a = -w^2 * (x - anchor) - 2*damp*w * (v - anchorVel)`, independent of `mass`, so
  tuning means "how fast" and "how bouncy" (open item 7: mass is energy only). Stable while
  `w * dt < 2`: at `maxDt` 5 ms that is freq < 63 Hz, far above anything gestural.
- Not tied: `v *= exp(-dt / (m.coast or world.coast))`. Untying changes no velocity: the tie's
  stored energy is not passed on (item 8).
- After each step: `speed`, `stretch`, `energy` and `ax`, `ay` from the new state (`add` sets
  the first values, audit).
- No table allocation in `tick`: plain number fields, no `lib.vector` (it allocates a table per
  operation, at 1000 ticks a second per mass).

**Built (2026-12-04):** the spec left these open; built as:

- `follow` stores parameters (target, its velocity, the gap, the glide start and its time); `tick`
  evaluates the anchor from them under the current `world.anchor`, so switching mode live works.
  A glide started before the first tick begins at that tick.
- `"extrapolate"`'s cap is 1.5 times `min(gap, maxGap)`, the gap `"lerp"` glides over, so a stall
  longer than `maxGap` cannot fling the anchor further.
- The first `follow` (fresh, or after an untie) sets `tied`, `ax, ay` = target and `stretch`, with
  target velocity 0 and no glide; later ones leave `ax, ay, stretch` to the next tick. So `ax` is
  non-nil exactly when `tied`.
- `maxGap` and substeps: `dt = t - lastTick` (skipped if <= 0, clock unchanged), `dtc =
  min(dt, maxGap)`; `[t - dtc, t]` is integrated in `ceil(dtc / maxDt)` equal steps, the anchor
  evaluated at each step's end, then the clock becomes `t`.
- A handler that errors leaves the world consistent: every event goes through one internal call
  that counts handler depth and keeps the first error; the public method (`add`, `untie`, `tick`,
  `clear`) finishes its own work (a "rest" whose handler errored still gets "remove") and then
  raises that error.
- The "follow with no tick" warning fires once per world, on the third follow of one mass with no
  `tick` call between.

### Example cue (stage 1): the CV -> physics mapping

`~/Documents/tzara-spaces-falling/cues/physics-cue.lua`, first in the cue order (both decided). The setup, as a sketch
(the sound is open item 2, the rate the continuous mapping sends at open item 10):

```lua
local physics = require("lib.physics")

local cue = {}
local world, byContour

local USE_FLOW  = true   -- DenseFlow's measured motion; false: follow derives it from centroids
local MASS_AREA = 0.05   -- contour area (fraction of the frame) that weighs 1
local ADD_THRESH = 0.002 -- contour area (fraction of the frame) below which no mass is added
local MAX_MASSES = 16    -- 9f: the cap lives here, not in the module
local function addGate(analysis, i)
  return analysis:contour_area(i) > ADD_THRESH and #world.masses < MAX_MASSES
end

local function layerIndex(analysis, name) -- layers are 1-based, like contours
  for l = 1, analysis:num_layers() do
    if analysis:layer_name(l) == name then return l end
  end
end

function cue.init(output)
  byContour = {}
  world = physics.World:new{
    tie = { freq = 2, damp = 0.5 }, anchor = "lerp", coast = 0.5,
    onEvent = function(m, kind, ctx)
      if kind == "add" then          -- start m's voice, keyed by m.id
      elseif kind == "untie" then    -- change its mapping
      elseif kind == "remove" then   -- free its voice
      end
    end,
  }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  if source == "timer" then
    world:tick(cueTime, output)
    -- continuous mapping per mass (pan pos from m.x, level from m.energy), at the rate of item 10
    return
  end
  if source ~= "frame" then return end

  local t = analysis:frame_time()

  -- 1. note-offs FIRST
  local prev = analysis:prev_id()
  for _, k in ipairs(analysis:noteOff_prev_idx()) do
    local m = byContour[prev[k]]
    if m then
      world:untie(m, output)
      byContour[prev[k]] = nil
    end
  end

  local flowX, flowY, fi
  if USE_FLOW then
    flowX, flowY = layerIndex(analysis, "flow_x"), layerIndex(analysis, "flow_y")
    if not (flowX and flowY) then
      error("physics-cue: USE_FLOW needs the flow_x/flow_y layers (DenseFlow)")
    end
    fi = analysis:frame_interval()
  end

  local ya = 1 / analysis:aspect()   -- 9e: y from height fractions to frame widths

  -- 2. a contour with no mass gets one; 3. every contour with a mass follows it
  for i = 1, analysis:num_contours() do
    local cid, cx, cy = analysis:id(i), analysis:centroid_x(i), analysis:centroid_y(i) * ya
    local m = byContour[cid]
    if not m and addGate(analysis, i) then
      m = world:add({ x = cx, y = cy, mass = analysis:contour_area(i) / MASS_AREA }, output)
      m.contourId = cid
      byContour[cid] = m
    end
    if m then
      local vx, vy
      if USE_FLOW and fi > 0 then
        vx = analysis:layer_stat_mean(flowX, i) / fi
        vy = analysis:layer_stat_mean(flowY, i) / fi * ya
      end
      world:follow(m, cx, cy, t, vx, vy)
    end
  end
  -- drawing and plots here: frame ticks only
end

function cue.close(output)
  world:clear(output)
end

return cue
```

The mapping's rules:

- **Note-offs FIRST.** An id freed by a vanishing contour can be handed to a new contour in the
  same frame: handled after the new contour, the untie would hit the new mass and the old one
  would be orphaned.
- **A contour with no mass gets one**, if `addGate` agrees. This covers a note-on and a contour
  already present when the cue starts or reloads alike, so the cue never reads `noteOn_idx`. A
  contour refused now can get one later, when it grows or room frees. A mass starts still; a cue wanting
  it to start moving passes `vx, vy` to `add`.
- **Use the tracker's note-off list, not a comparison of id sets between frames:** an id freed and
  handed out again in one frame would look like one continuous contour. A mass keeps its own `id`
  (never reused) separate from `contourId` for the same reason: the tracker (`ICVProcessor.cpp`,
  the matching loop) takes the lowest free id from a pool of `m_maxIDs`, so an untied mass
  coasting under contour id 3 would collide with the next contour to get id 3.
- **Units (9e).** `centroid_y` and `flow_y` are fractions of the height; the cue scales both by
  `1 / analysis:aspect()` so a mass moves in frame widths on both axes. Drawing scales back.
- **Velocity.** With `USE_FLOW`, DenseFlow's `flow_x`/`flow_y` means (frame fractions per frame,
  y up) over `frame_interval()` (9a: flow spans the gap since the previous SUBMITTED frame);
  available on a contour's first frame. The layers are found by `layer_name`, and their absence
  throws rather than quietly switching source. Without it, `follow` derives the centroid velocity.
- **What a mass weighs:** `contour_area / MASS_AREA` here, the cue's choice (open item 7); a cue
  wanting heavy contours to lag sets `m.tie` as well.

It also:

- draws each mass, and its contour's centroid, over the video (`/gl/lua_shape` at
  `cameraToScreen(m.x, m.y * analysis:aspect())`): the main way to judge whether a mass moves with its object;
- plots on frame ticks only, not on every timer tick (the plot store's cost at 1000 points a
  second per line is unmeasured): `plot("x", m.x, m.id)`, `plot("stretch", m.stretch, m.id)`, the
  anchor and centroid beside the mass (latency, 9b), and the mass count (9f);
- sound: on `"add"` starts a voice (source chosen by the user) into a pan body, sets its `pos`
  from `x` (`az = (x - 0.5) * 2 * halfWidth`, Spat convention: screen right = positive), sets its
  level from `energy`, frees it on `"remove"`. The SC side follows `lib.sc`'s existing spawn/set calls; nothing new there.

The mapping is not covered by the luajit suite (the cue lives outside the repo); it is checked
live on the looped video, the note-off order first.

**Written (2026-12-04), not yet run live:** tzara `cues/physics-cue.lua`, first in the cue order,
with the decisions of items 1, 2 and 10 and the starting constants at its top (`E_FULL` 0.05,
`AMP_MAX` 0.2, filter 300-6000 Hz over 0-1 widths/s, `Q` 2). Voice keys carry a per-load stamp
(`phys/<ms at init>/<m.id>`), since a reloaded world restarts ids at 1 while the previous load's
chains are still fading. `amp`, `freq` and `pos` each name one node of the chain (checked against
`synth_controls.lua` and `linkFade`), so one keyed `/n_set` per mass sets all three. `lua_shape`
draws one polyline, so the masses are joined by connecting segments. A stubbed headless run
(one chain per add, ~100 Hz sets, one release per remove, untie -> rest -> remove in order) is the
only check so far.

### Tests

`servers/tests/lua/test_physics.lua`, run with `luajit` like the other standalone suites; no
`analysis` stub, since the module never reads one. Cases: a step in the target settles with the
overshoot `damp` predicts; a `follow` arriving mid-glide does not move the anchor discontinuously
(`"lerp"`); an untied mass reaches `"rest"`, then `"remove"`, and leaves `world.masses`; every mass gets
exactly one `"add"` and one `"remove"`, by rest or by clear; `maxGap` and substepping
(one 50 ms tick equals fifty 1 ms ticks within tolerance); with no `vx, vy`, `follow` derives
the velocity from consecutive targets and stamps, 0 on a mass's first `follow`; a `t` not after the
previous one places the anchor on the target; `clear` empties the world with one `"remove"` per mass and no `"rest"`; `untie` of a mass not
tied returns false; a mass with its own `m.tie` settles at its own rate beside one using the world's. `energy` is
`0.5 * mass * speed^2` after a tick; the `"untie"` callback sees `tied` false and `stretch` 0, and
the velocity is the same just before and after the untie. Audit cases: the first `tick`
integrates nothing; `add` without `x` errors, and the `"add"` handler sees `speed`/`energy` set;
`follow` and `untie` on a removed mass error; `tick` or `clear` from a handler errors, and an
`add` from a `"remove"` handler is stepped from the next tick on; a `follow` after an `untie`
places the anchor with no glide; and `tick` allocates nothing, checked with
`collectgarbage("count")` across many ticks that fire no events (with the collector stopped).

### Docs with the build

`CHANGELOG.md` (new module; the three new analysis getters), `CLAUDE.md`'s `lua-lib/lib/` list,
`lua-lib/cvgl_annotations.lua` (`frame_time`, `frame_interval`, `aspect`), this file's status. Unrelated,
noticed while reading: `cvgl_annotations.lua` calls `AnalysisData:id` a "processor ID", but it
returns the tracked contour id.

## Open: settle with the user before building

1. The defaults of `velocity` (proposed `"centroid"`: works with every processor; a DenseFlow cue
   sets `"flow"`) and `spawn` (proposed `"still"`). **No longer a module question** (structure
   decision, 2026-12-04): both are the cue's mapping. Open only as what the example cue does.
   **DECIDED (user, 2026-12-04): masses start still, `USE_FLOW = false`** (works with any
   processor); the flag stays, for comparing anchor modes. Found while building the module: under
   `"lerp"` a velocity passed to `follow` is unused (the anchor's velocity is the glide's); only
   `"extrapolate"` reads it, so flow matters only there or for a moving start.
2. The example cue's sound source. Candidates already in tzara-spaces-falling: the FM voice of
   `fm-patch-cue.lua`, the granular scrub of `scrub-cue.lua`. **Deferred (user, 2026-12-04): the
   example cue is not part of the first build**; with it, item 10 and the cue's name.
   **DECIDED (user, 2026-12-04): a noise swish**, per mass a keyed chain `whiteNoise -> biquadRBJ`
   (bandpass) `-> panStereo -> mainPre`, the blocks of tzara's `noise-filter.lua`: level from
   `energy`, filter frequency from `speed`, pan from `x`. Following the design-chat direction
   (speed -> swish, release speed -> release length): no envelope at the untie, since coasting
   already fades the energy and a faster untie reaches rest later. Rejected for now: the FM voice
   (`patches.fm`, energy -> index), the granular scrub (`patches.granScrub`, speed -> scrub rate).
   Name `cues/physics-cue.lua`, first in `_set-cue-order.lua`.
3. Whether `update` sees every analysis frame. If two frames can arrive between `"frame"` calls,
   the noteOn/noteOff lists of the first are lost and a mass is never untied. Check in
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
     second note-on for a tied id would orphan the first mass: tied, never untied, its voice
     leaking until `world:clear`. DenseFlow's flow is not affected: it is computed in
     `preprocess`, under `m_process_lock`, in frame order.
   - **Fix (decided with the user 2026-12-04): newest wins.** Tracking and the `"frame"` tick run
     one frame at a time, in submit order; when a newer analysis is ready, the tracker jumps to it
     and the older one is dropped, as is one that finishes after a newer was taken. Analysis stays
     parallel. "Newer" is a sequence number taken in `triggerAnalysis` under `m_process_lock`, not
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
     real path (`analyzeContours` -> `colorStats` -> `analysisThread`) from a mask. Frame 1: one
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
7. **What `mass` is and does** (raised 2026-12-04 by the energy direction). Nothing in the
   analysis is a mass: it is what the cue decides a movement weighs, set at `world:add` and
   rewritable while the contour lives (candidates: `contour_area(i)`, a fraction of the frame's
   pixels; `hull_area(i)`; `rotrect_major(i) * rotrect_minor(i)`; a constant). Its reader is the
   energy (item 8). Open: does it also change motion? As specified it does not: the tie is tuned
   by `freq`/`damp`, the same for every mass, and `coast` is world-wide.
   - (a) Energy only: every mass follows and coasts alike.
   - (b) Mass slows motion by the physical rule: `tie.freq` is the frequency at mass 1, a mass
     follows at `freq / sqrt(mass)` (damping ratio kept) and coasts for `coast * mass`. A heavy
     contour lags, swings slowly and glides far; a light one snaps. The cue's mass mapping sets the
     scale (e.g. mass 1 at 5% of the frame).
   - (c) Energy only, and a mass may carry its own `tie`/`coast`, falling back to the world's; the
     cue couples them to size, or to anything else, if it wants.
   **DECIDED (user, 2026-12-04): (c).** Weight and response stay independent axes; coupling them
   is the cue's mapping, like everything else about what a contour is. Rejected: (a), the same but
   with no per-mass tuning at all; (b), which fixes one physical rule into the module.
8. **What `"untie"` and `"rest"` carry** (same day). **DECIDED (user, 2026-12-04): as proposed
   here, with the stage-1 reader and the untie below.** No event payload; a mass gets an
   `energy` field, `0.5 * mass * speed^2`, updated every tick like `speed`. `onEvent` passes the
   mass as it is at that moment, so on `"untie"` `m.energy` is the amount a later stage would
   pass on, and as a field it also serves a reader that arrives late (a level mapping). `"rest"`
   has nothing to carry: below `rest.speed` the energy is near 0 by definition. In ledger terms,
   coasting is a motion -> loss transfer whose amount (energy at the untie) and rate (`1/coast`)
   are both known at `"untie"`. Unit: `mass` x (frame widths per second)^2, so item 9e's
   aspect skew applies to it as to `speed` (settled: both axes in frame widths).
   - **Stage-1 reader:** the example cue's level mapping reads `energy`, not `speed`, so `mass`
     is audible from the start (since item 7 the module itself never reads `mass`), and stage 1 is
     where energy is first heard as a control. Rejected: deferring `energy` to the ledger stage,
     which would leave `mass` carried and unread through stage 1.
   - Rejected for stage 1: an amount in the call, `onEvent(m, kind, ctx, amount)`, the ledger's
     per-transfer shape. The field says the same, and also to a late reader.
   - **Name clash: settled by naming (user, 2026-12-04, with 9d).** The ledger's `release` is a
     transfer, tension -> motion; stage 1's event for the contour letting go is now `"untie"`
     (call `world:untie`), so the word stays the ledger's. The tie's stored energy
     (`0.5 * mass * (2*pi*freq)^2 * stretch^2`) **vanishes at the untie** (DECIDED, same day): a
     cut spring passes nothing to the mass, which keeps its velocity. The slingshot, that energy
     becoming motion toward where the anchor was (the ledger's release at the untie), is recorded
     under "Later stages" as a candidate, not built.
9. **Raised 2026-12-04 from a re-read of the code; unanswered** (proposals, not decisions):
   - a. **Frame interval. DECIDED (user, 2026-12-04): expose `analysis:frame_time()`.** A
     `"frame"` tick's `cueTime` is delivery time (after analysis, so it jitters with load), and
     newest-wins can drop a frame, so one centroid delta can span two camera frames. `frame_time`
     is stamped when the camera hands the frame to the app (`cvgl_lua_MainProcess.cpp`, before
     `cvglCV::processFrame`), so analysis load does not move it. `"lerp"` and centroid velocity use the gap
     between the two tracked frames' `frame_time`. It is `system_clock`, so a clock step gives one
     bad gap, which the `<= 0` / `maxGap` clamp catches. Rejected: smoothing the delivery gaps in
     Lua (cannot see a dropped frame, so a velocity reads double after one); a fixed 1/fps from
     config (wrong whenever the rate differs).
     **Flow's divisor. DECIDED (user, same day): also expose `analysis:frame_interval()`.** Flow
     is not always one camera frame: `cvglCV::processFrame` takes `m_process_lock` with `try_to_lock` and
     drops a frame that arrives while the previous one is still preprocessing, so a flow value
     spans the gap since the previous SUBMITTED frame, which the tracker never sees.
     `frame_interval` is seconds since the previous submitted frame (0 on the first), stamped in
     `cvglCV::processFrame` under that lock and updated by every successful submit, analysed or not
     (preprocess runs either way); it serves any processor that compares consecutive frames (`ProcessorDifference` too).
     Rejected: the camera's typical period from `frame_time` gaps, which reads double after a
     submit drop.
     **Built (2026-12-04, step 2):** `frame_time()` is seconds since the Unix epoch, a double;
     only differences mean anything. `frame_interval` is the difference between the two submitted
     frames' `frame_time` stamps, so it is on the same clock: a step backward gives one value
     `<= 0`, which a reader treats like the first frame's 0. Test `test_cv_frame_stamps`.
   - b. **`"lerp"` glides from the anchor's current position. DECIDED (user, 2026-12-04).** On
     each frame the anchor glides from where it is to the latest centroid over the last gap
     between tracked frames' `frame_time`. As first written (from the previous centroid), a frame
     delivered before the glide ends makes the anchor jump ahead to the previous centroid, the
     per-frame kick the mode exists to remove; with delivery jittering by analysis time that is a
     large share of frames. Accepted cost: about one frame behind, and speed wobbles (an early
     frame cuts a glide short, a late one leaves the anchor waiting). Rejected for now: replaying
     the stamped centroid path a fixed delay `L` behind (a jitter buffer: exact path, even speed,
     but `L` ~2 frames of latency and `frame_time` on the cue's clock). It can be a fourth anchor
     mode later if lerp's wobble is audible.
     **Latency (the user wants the mapping tight):** lerp adds about one frame gap (40 ms at the
     user's usual 25 fps, 17 ms at 60) on top of the pipeline's own capture-to-delivery delay, which every mode
     has. The larger lag is the tie itself, by design: at `freq = 2, damp = 0.5` the mass's
     envelope decays with time constant `1 / (damp * 2*pi*freq)` = 0.16 s. `"extrapolate"` adds
     no latency (overshoots on turns). The example cue plots anchor and mass against the centroid
     so all three can be measured, not guessed. The user accepts lerp's frame for the spring: it
     is a reactor, not the direct mapping (a cue maps straight from the contour where it must be
     tight).
   - c. **Tracking discontinuities. DECIDED (user, 2026-12-04): fix at the source, (a) below;
     lands before stage 1, like the radius fix.** Read in the code (the first version of this item
     wrongly said a new processor's tracker starts empty):
     - A processor switch does not reset tracking. Each processor keeps its tracking history
       (`m_prev_data`, `m_id_used`) for the life of the app, and the `proc->reset()` that
       `cvglCV::preprocess` calls on a switch resets only processor state (DenseFlow's previous
       frame). A processor coming back resumes against its history from when it was last active:
       a contour near an old one is matched to it and arrives as SUSTAIN under the old id (no
       note-on, so no mass; delta and elapsed time measured from then), and the old ones it does
       not match get note-offs. Only a processor's first use starts empty.
     - The processor switched away from stops producing frames, so its open contours never get a
       note-off.
     - `/cv/track/reset` (sent by `proj/sc-dev/sc-1.lua`) empties every processor's history
       mid-stream: every contour note-ons again from id 0, and the old ones never get note-offs.

     This breaks every cue reading the lists, not only physics (masses tied forever, voices running
     until `world:clear`; no mass for a contour matched to stale history). The fix keeps the
     tracker's contract, every note-on gets a note-off, for every cue:
     - **A tracking epoch.** `cvglCV` keeps a counter, bumped by a real processor change (beside
       `m_processor_generation` in `selectProcessor`) and by `/cv/track/reset` (which no longer
       empties histories itself), and stamps it on each analysis at submit, under `m_process_lock`,
       as `AnalysisData::n_tracking_restarts`.
     - **The reset happens in the tracking path.** Where the gate hands a frame to tracking, a frame
       whose epoch differs from the last tracked one first resets the active processor's tracking.
       So the first frame of an epoch is exactly the first tracked against empty history (all
       note-ons), with no race against frames already in flight, which a reset from the parameter
       thread would have.
     - **Open notes are closed where the cue gets the frame.** `CueRunner` keeps the set of contour
       ids open as of the frames it ran `update` with (note-offs, then note-ons, of each). On a
       frame whose epoch differs from the last such frame, it sets that frame's `prev_id` to the
       open ids and `noteOff_prev_idx` to all of them (the frame's own note-off lists are empty,
       since its tracking was reset), then starts the set again from its note-ons. Frames it skips
       as stale (old `n_processor_changes`) do not count; their lists never reached the cue.

     Physics then needs nothing for this. A C++ test drives a switch and a reset through the real
     path and checks that every note-on the cue saw gets a note-off. Rejected: (b) the epoch
     exposed to Lua, each cue releasing on a change itself; (c) `n_processor_changes` alone, which
     misses `/cv/track/reset` and leaves stale history; (d) leaving it to `world:clear`.

     **Built 2026-12-04.** One addition to the design above: a `cvglCV::m_select_lock` makes
     `selectProcessor`, the `/cv/track/reset` trigger and `cvglCV::processFrame`'s read of (generation,
     epoch, processor) one critical section. With three separate atomics no load order makes the
     triple consistent: a frame stamped with an old epoch but a new generation (or the reverse)
     lets a cue see one frame tracked against stale history. Under the lock a new generation
     implies a new epoch and the new processor. Test: `test_cv_track_epoch`
     (`servers/tests/test_main.cpp`; fixture cue `servers/tests/fixtures/epoch/`).
   - d. **Removal is its own event. DECIDED (user, 2026-12-04).** As first specified, `"rest"`
     meant both "settled" and "removed", and `clear` sent it for every mass, so a reader reacting
     to settling fired for every mass at each cue change and hot reload. Now `"remove"` is the one
     end event every mass gets exactly once, by rest or by clear, and the voice is freed there;
     `"rest"` is physical only, fired just before `"remove"` when a mass settles; `clear` sends
     `"remove"` alone. The same contract as 9c (every note-on gets a note-off), with no special
     case a cue must handle to avoid a leak; it also leaves a later stage free to keep a mass at
     rest (to be hit again) without changing it. Cost: two callbacks on a natural end. Names
     settled with it: `"add"` (was `"spawn"`, which sat beside `sc_lib.spawn` in its own handler),
     `"untie"` and `world:untie` (was `"release"`; item 8). Rejected: a separate `"clear"` kind
     (every cue must free on `"rest"` or `"clear"`, and one handling only `"rest"` leaks every
     voice on a cue change); `"rest"` for both (settling and clearing indistinguishable); `"end"`
     for the end event (a Lua keyword: a handler table `{ end = ... }` does not parse);
     `"despawn"`.
   - e. **Aspect skew. DECIDED (user, 2026-12-04): both axes in frame widths.** With x a fraction
     of the width and y of the height, at 16:9 the same physical movement counts 0.56 sideways
     against vertically in `speed` and `stretch`, 0.32 in `energy`, and a sideways mover drops
     below `rest.speed` sooner. The spring is unaffected (axes independent). This piece pans from
     x, so sideways is the main motion and the one undercounted, and anything tuned now
     (`rest.speed`, level mappings) would be retuned if the units changed later. So x stays 0-1,
     and the cue multiplies `centroid_y` and `flow_y` by `1 / analysis:aspect()`; the pan mapping
     is unchanged. The module computes norms of whatever it is given and needs nothing.
     **New getter: `analysis:aspect()`**, width over height of the frame the centroids are
     fractions of. `AnalysisData` has no frame size today (`size_x` is per contour), so it gains a
     field, stamped where the frame is analysed; a uniformly downscaled frame has the same aspect.
     Reader: the cue's unit conversion and drawing. Rejected: keeping 0-1 per axis until stage 2
     (tuning in skewed units, redone later); frame HEIGHTS (y unchanged, x times aspect, which
     moves the pan mapping). Not changed: the C++ tracker's match radius has the same skew (an
     ellipse, 384 x 216 px at 1080p); it is a matching gate, not a mapping, and was left as is.
     **Built (2026-12-04, step 2):** `AnalysisData` did carry a frame size (`halfW`/`halfH`, the
     threshold image's), but only `analyzeContours` sets it, so a passthrough frame has none, and
     masses are still drawn on one (switching the processor off unties every mass, which then
     coasts). So `aspect` is a new field stamped in `cvglCV::processFrame` from the submitted frame, on
     every frame. Processors resample but never crop, so it is the shape the centroids are
     fractions of. 0 when no frame was submitted (no camera).
   - f. **Mass count. DECIDED (user, 2026-12-04): no cap in the module; the cue caps in `addGate`.**
     Every selected contour gets a mass and a voice, living past its untie until it drops below
     `rest.speed`, plus `rest.time`: about 2 s from 0.3 widths/s at the starting values
     (0.5 x ln 30 + 0.25), so a contour flickering at 25 fps could leave ~25 masses. DenseFlow
     flicker is unmeasured. The example cue's `addGate` adds `#world.masses < MAX_MASSES`, and the
     loop's shape gives the retry for free: every contour with no mass is offered to `addGate`
     again every frame, so one refused now gets a mass when room frees. The spec gains `world.masses` as an
     ARRAY in add order, so `#` is the count. The example cue plots the count; a minimum contour
     age in `addGate`, against flicker, waits for a measurement. Rejected: a world `maxMasses`
     with `add` returning nil past it (says what `addGate` already says, and every cue must handle
     a nil `add`); a cap that steals the oldest untied mass (voice stealing belongs with the
     deferred poly~-style voice pool for `lib.sc`).
10. **The rate the continuous mapping sends at** (raised 2026-12-04, not yet discussed). The world
    ticks at 1 kHz, but sending each mass's `pos`/level to SC on every timer tick is 1000 OSC
    messages a second per voice. Candidates: on frame ticks only (25 Hz at the user's rate, smoothed
    by a lag in SC); every Nth timer tick; or a rate the cue sets. Undecided.
    **Deferred with the example cue (user, 2026-12-04).** Not a module question: the cue writes
    into the timer tick's bundle when it chooses. Proposed when the cue is taken up: a cue
    constant `SEND_HZ` (100 to start), timed on `cueTime`; the pan bodies read `\pos.ar(0)` with
    no lag, so each send is a step (0.6 deg at 100 Hz for 60 deg/s). If that zips, raise the rate
    or ask about a lag control on the SC repo's shared pan bodies. Rejected then: frame ticks only
    (the camera's staircase again, smoothing only by an SC lag that adds delay); every timer tick
    (ten times the traffic for nothing audible).
    **DECIDED (user, 2026-12-04): `SEND_HZ = 100`, as proposed.**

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
  - release: tension -> motion. A candidate (item 8): the slingshot, a stage-1 tie's stored
    energy becoming motion toward where its anchor was, at the untie;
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

### Chained masses (user, 2026-12-04): works with stage 1 as built; one limit noted

Hand -> middle -> hem, each mass following the one before, with lower `freq`/`damp` toward the end
for weight, to get loose-fabric motion. No module change is needed: each link sets its own
`m.tie` on the returned mass, and the cue calls `world:follow(mid, hand.x, hand.y, cueTime)` on
every timer tick before `world:tick`, which gives the one tick of lag the user accepted. Two things
the cue must know:

- **At the tick rate, `"lerp"` behaves exactly like `"hold"`**: each glide is one tick long and has
  ended at the step the damper reads it, so the damper acts against the follower's own velocity,
  not against the leader's. A leader at constant speed `V` is trailed by `2 * damp * V /
  (2*pi*freq)` (measured 0.039 frame widths at `V` = 0.5 and the default tie, same in both modes),
  which acts like air drag and may be the weight wanted. `"extrapolate"` damps relative to the
  leader's motion: no steady trail (measured one tick ahead), lag only on turns.
- **`anchor` is world-wide.** A chain wanting a different mode from its contour-driven head
  needs a second world, since a follower can follow any numbers, including another world's mass,
  or a per-mass `m.anchor` beside `m.tie` (not built; small).
- The cue unties a follower when its leader's `"remove"` fires, not on its `"untie"`: a follower
  keeps following an untied leader as it coasts, which is the fabric settling. A mass still tied
  to a leader that has gone never comes to rest.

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
- **Re-tying an untied mass to a new contour nearby** (user): untie only.
- **A separate `"clear"` event, and `"rest"` doubling as removal** (user, 2026-12-04): open
  item 9d. `"remove"` is the one end event.
- **Physics in degrees or screen coordinates** (user): frame coordinates, degrees at the pan
  mapping only.
- **0-1 on each axis; frame heights** (user, 2026-12-04): open item 9e. Both axes in frame widths.
- **A world `maxMasses`; stealing the oldest mass** (user, 2026-12-04): open item 9f. The cue caps.
- **Deferring `energy`; an event `amount` argument; the slingshot in stage 1** (user, 2026-12-04):
  open item 8.
- **A contour-binding helper in the module** (`physics.Contours`, user, 2026-12-04): proposed to
  hold the contour -> mass rules (`select`, velocity source, spawn velocity) beside the core. The
  user chose to keep the CV -> physics mapping in the cue for now, rather than wrap it.
- **Masses created only on a tracker note-on** (same day): it hard-wires contours as the driver,
  and a cue that starts or hot-reloads mid-stream would get no mass for a contour already present.
  The cue's mapping gives a mass to any contour that has none. Also rejected with it: `CueRunner`
  reporting every contour as a note-on on a cue's first frame, which would change every existing
  cue's behaviour on entry and save.
