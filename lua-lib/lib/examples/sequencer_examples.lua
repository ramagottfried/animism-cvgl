-- File: lib/examples/sequencer_examples.lua
--
-- Reference examples for lib.Sequencer. These are plain Lua functions with no
-- dependency on outputBundle/state/OSC -- they print instead of sending control
-- messages, so they can be read (or run) without the engine.
--
-- Run standalone from the repo root:
--   luajit lua-lib/lib/examples/sequencer_examples.lua
--
-- Or require a single demo from a cue/REPL to poke at it interactively:
--   local demo = require("lib.examples.sequencer_examples")
--   demo.compose_concat()
--
-- Layout:
--   1. Building     -- fromSteps, static time table, from_array
--   2. Composing    -- shift/scale/slice/map/mapTimes/filter/concat/merge/...
--   3. Playing      -- cursors: step triggers, looping, interpolation, one-shots
--   4. Phrase lang  -- character-driven generative patterns
--   5. Lookup       -- curves, Bezier, and reporting skipped steps
--   6. Voices       -- note-on / sustain / note-off over a sequence
--
-- Two things to know before reading:
--
--   Keys beginning with "_" are sequencer metadata; everything else is your
--   payload and is never touched. What `_dur` means depends on how you built
--   the sequence. With fromSteps, durations are primary and times are derived
--   by accumulating them, so every event carries a _dur and the result loops
--   and concatenates flush -- an 8-step 0.1s pattern ends at 0.8, not 0.7.
--   With from_array or explicit times, onsets are primary and already imply
--   each event's length, so _dur is optional there: an override, plus a
--   terminator on the LAST event, which has nothing after it to measure
--   against. Both modes appear below.
--
--   A Sequencer is data; a Cursor is a playhead over it. Cursors hold all the
--   per-reader state, so one sequence can feed several independent readers
--   (audio and visuals, at different offsets or rates) without interfering.

-- Make "lib.*" and bare requires resolve the same way the engine's
-- package_paths do (see servers/lua_core/config.json), so this file also
-- runs standalone from any working directory.
local this_dir = debug.getinfo(1, "S").source:sub(2):match("(.*/)") or "./"
package.path = this_dir .. "../../?.lua;" .. this_dir .. "../?.lua;" .. package.path

local Sequencer = require("lib.Sequencer")
local easing = require("lib.easing")
local PhraseLang = require("lib.PhraseLang")
local lib_table = require("lib.table")

local M = {}

-- lib.table.obj2string already handles recursive/cyclic-safe printing of any
-- value (scalar, array, or nested table), so examples print with it directly
-- instead of a bespoke formatter.
local fmt = lib_table.obj2string

--- Compact "0,0.1,0.2" view of where a sequence's events sit.
local function timeline(seq)
    local out = {}
    for i, t in ipairs(seq.sortedTimes) do out[i] = string.format("%g", t) end
    return table.concat(out, ",")
end

--- The 8-step pattern used by several examples below.
local function step_pattern(step, base_note)
    step, base_note = step or 0.1, base_note or 60
    local events = {}
    for i = 0, 7 do events[i + 1] = { note = base_note + i } end
    return Sequencer.fromSteps(step, events)
end


-- ==========================================================================
-- 1. BUILDING
-- ==========================================================================

-- fromSteps lays entries out end to end. `step` is the *default* duration, not
-- a fixed grid: each entry advances the timeline by its own _dur when it has
-- one, so rhythms can be as uneven as you like. Every event ends up with a
-- _dur, so the result loops and concatenates flush.

function M.build_from_steps()
    local even = Sequencer.fromSteps(0.1, {
        { note = 60, amp = 0.5 },
        false,                      -- rest of one step
        { note = 64, amp = 0.3 },
        { note = 67, amp = 0.4 },
    })
    print("[fromSteps] even times   :", timeline(even), "(the rest leaves a gap at 0.1)")
    print("[fromSteps] even duration:", even:duration(), "(4 steps x 0.1, not 0.3)")
    print("[fromSteps] event        :", fmt(even.times[0]))

    -- Non-uniform: a dotted note pushes everything after it, and a bare number
    -- is a rest of that length.
    local uneven = Sequencer.fromSteps(0.1, {
        { note = 60 },                  -- 0.0,  lasts 0.1
        { note = 64, _dur = 0.25 },     -- 0.1,  lasts 0.25 (dotted)
        0.05,                           -- a 0.05 rest
        { note = 67 },                  -- 0.4,  lasts 0.1
    })
    print("[fromSteps] uneven times :", timeline(uneven))
    print("[fromSteps] uneven dur   :", uneven:duration())
end

-- Static time-keyed table. Each event describes the state the show should be
-- in from that time until the next -- colors, toggles, enable flags.
-- Constructing with `times` indexes automatically; :init() is only needed if
-- you write into `seq.times` by hand afterwards (or use :setEvent).

function M.build_static_table()
    local seq = Sequencer:new({
        times = {
            [0.0] = { color = { 1, 0, 0 }, width = 2.0 },  -- red at start
            [1.0] = { color = { 0, 1, 0 }, width = 5.0 },  -- green at 1s
            [2.0] = { color = { 0, 0, 1 }, width = 2.0 },  -- blue at 2s
        }
    })

    local cur = seq:cursor()
    for t = 0, 2.5, 0.5 do
        local r = cur:at(t)
        print(string.format("[static] t=%.1f idx=%d color=%s", t, r.idx, fmt(r.event.color)))
    end
end

-- from_array builds from a flat list of tables that carry their own times.
-- Use it when times are irregular; use fromSteps when they're on a grid.
--
-- Note where _dur is and isn't needed here. The first two events don't carry
-- one: a segment runs to the next event's start by default, so the onsets
-- already say how long each lasts. Only the LAST event needs a _dur, because
-- nothing follows it to measure against -- that's what carries duration() to
-- 1.0 rather than stopping at 0.75, and so what makes this loop and
-- concatenate on the beat. (Giving the first two an explicit _dur of 0.25 and
-- 0.5 would be exactly equivalent, just redundant -- same phases, same
-- duration.) Contrast fromSteps below, where every entry's _dur is what
-- advances the timeline, since there are no explicit times at all.

function M.build_from_array()
    local seq = Sequencer:new():from_array({
        { time = 0.0,  gate = 1 },
        { time = 0.25, gate = 0 },
        { time = 0.75, gate = 1, _dur = 0.25 },  -- closes the sequence at 1.0
    }, "time")
    print("[from_array] times    :", timeline(seq))
    print("[from_array] duration :", seq:duration())
end

-- Metadata vs payload: "_"-prefixed keys belong to the sequencer. This matters
-- when splatting an event out as OSC -- a payload key named "dur" is just data.

function M.build_metadata()
    local ev = { ["/hull/width"] = 2.0, dur = 0.9, _dur = 0.1, _ease = easing.linear }
    print("[meta] isMeta('_dur')  :", Sequencer.isMeta("_dur"))
    print("[meta] isMeta('dur')   :", Sequencer.isMeta("dur"), "(payload -- a synth arg, say)")
    print("[meta] payload(event)  :", fmt(Sequencer.payload(ev)))
end


-- ==========================================================================
-- 2. COMPOSING
--
-- Every combinator is pure: it deep-copies events and returns a NEW sequence,
-- leaving the receiver untouched. So a phrase can be built once and reused as
-- a value in larger forms without the pieces aliasing each other.
-- ==========================================================================

function M.compose_shift_scale()
    local pat = step_pattern(0.1)
    print("[shift/scale] original     :", timeline(pat))
    print("[shift/scale] shift(1.0)   :", timeline(pat:shift(1.0)))
    print("[shift/scale] scale(2)     :", timeline(pat:scale(2)), "(half speed, _dur scales too)")
    print("[shift/scale] original now :", timeline(pat), "(unchanged -- combinators are pure)")
end

function M.compose_slice_filter_map()
    local pat = step_pattern(0.1)

    -- slice keeps absolute times; chain :shift(-t0) to rebase to zero.
    print("[slice]  first half        :", timeline(pat:slice(0, 0.4)))
    print("[slice]  rebased to zero   :", timeline(pat:slice(0.4, 0.8):shift(-0.4)))

    -- filter drops events; map rewrites payloads (return nil from map to drop).
    -- round rather than floor: 0.3/0.1 is 2.9999... in floating point
    local offbeats = pat:filter(function(_, t) return math.floor(t / 0.1 + 0.5) % 2 == 1 end)
    print("[filter] offbeats only     :", timeline(offbeats))

    local octave_up = pat:map(function(e) e.note = e.note + 12; return e end)
    print("[map]    first note        :", octave_up.times[0].note, "(was 60)")
end

-- mapTimes remaps *when* events happen rather than what they contain --
-- swing, humanize, time-warping.

function M.compose_map_times()
    local pat = step_pattern(0.1)

    local swung = pat:mapTimes(function(t, _, i)
        return (i % 2 == 0) and t + 0.02 or t     -- delay every other step
    end)
    print("[mapTimes] straight :", timeline(pat))
    print("[mapTimes] swung    :", timeline(swung))
end

-- concat plays sequences back to back; merge layers them on a shared timeline.
-- Both work as methods (a:concat(b)) or module functions (Sequencer.concat(a,b)).

function M.compose_concat()
    local a = step_pattern(0.1, 60)
    local b = step_pattern(0.1, 72):scale(0.5) -- same shape, twice as fast

    local form = Sequencer.concat(a, b, a)
    print("[concat] a duration    :", a:duration())
    print("[concat] b duration    :", b:duration())
    print("[concat] a+b+a duration:", form:duration(), "/ events:", form:length())
    print("[concat] timeline      :", timeline(form))
end

function M.compose_merge()
    -- Two independent layers on one timeline: a bass pulse and a hat pattern.
    local bass = Sequencer.fromSteps(0.4, { { bass = 36 }, { bass = 36 } })
    local hats = Sequencer.fromSteps(0.2, { { hat = 1 }, { hat = 1 }, { hat = 1 }, { hat = 1 } })

    local both = bass:merge(hats)
    print("[merge] timeline :", timeline(both))
    -- Events at identical times are shallow-merged, so t=0 carries both layers.
    print("[merge] t=0      :", fmt(both.times[0]))
    print("[merge] t=0.2    :", fmt(both.times[0.2]), "(hat only)")
end

function M.compose_repeat_reverse()
    local pat = step_pattern(0.1)
    local looped = pat:repeatN(3)
    print("[repeatN] 3x events  :", looped:length(), "(24 -- _dur makes copies abut cleanly)")
    print("[repeatN] 3x duration:", looped:duration())

    local rev = pat:reverse()
    print("[reverse] first note :", rev.times[0].note, "(was the last note)")
end


-- ==========================================================================
-- 3. PLAYING (cursors)
--
-- cursor(opts) options, all optional and independent:
--   interp/ease  interpolate between keyframes; per-event _ease wins
--   loop         wrap forever at duration()
--   clip         emit one final frame at the end, then nil
--   oneshot      stay silent until :trigger() arms a playthrough
--   resolve      call function-valued payload fields to generate values
--   rate/offset  playback speed / time offset
--   copy         deep-copy events out (see the aliasing note on :at)
--
-- :at(t) returns nil, or one normalized result:
--   { idx, event, phase, changed, wrapped, t }
-- `changed` is true only on the tick the active step changed -- that's the
-- discrete-trigger primitive, so cues don't track last_idx themselves.
-- ==========================================================================

-- The common rhythmic case: loop a pattern and fire once per step. No manual
-- `cueTime % loopDur`, no manual index tracking. This is what proj/basic-test/
-- cue_3.lua does.

function M.play_stepped_loop()
    local cur = step_pattern(0.1):cursor{ loop = true }

    local fired = 0
    for tick = 0, 159 do             -- 1.6s at 100Hz = exactly 2 cycles
        local r = cur:at(tick * 0.01)
        if r and r.changed then
            fired = fired + 1
            if r.wrapped then print("[loop] --- wrapped ---") end
            print(string.format("[loop] t=%.2f idx=%d note=%d", r.t, r.idx, r.event.note))
        end
    end
    print("[loop] steps fired:", fired, "(16 = 8 steps x 2 cycles)")
end

-- Continuous motion instead of discrete triggers. Each keyframe can carry its
-- own `_ease`, so segments ease differently; the cursor's `ease` option is the
-- fallback for keyframes that don't specify one.

function M.play_interpolated()
    local seq = Sequencer:new({
        times = {
            [0.0] = { pos = { 0, 0 }, scale = 1.0, _ease = easing.inOutSine },
            [2.0] = { pos = { 5, 3 }, scale = 2.0, _ease = easing.outSine },
            [4.0] = { pos = { 0, 0 }, scale = 1.0 },
        }
    })

    local cur = seq:cursor{ interp = true }
    for t = 0, 4, 1.0 do
        local r = cur:at(t)
        print(string.format("[interp] t=%.1f pos=%s scale=%.2f", t, fmt(r.event.pos), r.event.scale))
    end
end

-- One-shot: a flash/animation fired by a live event (MIDI hit, OSC, a cue
-- condition) that plays through once and then stops until re-triggered.
-- `oneshot` keeps it silent until armed; `scalar` stretches the playthrough;
-- `callback` fires once at trigger time, where you'd lock in random values.

function M.play_one_shot()
    local flash = Sequencer:new({
        times = {
            [0.0] = { brightness = 1.0, _ease = easing.outQuad },
            [0.3] = { brightness = 0.0 },
        }
    })
    local cur = flash:cursor{ interp = true, oneshot = true }

    for i = 0, 16 do
        local t = i * 0.05
        if i == 4 then                        -- simulate a MIDI hit at t=0.2
            cur:trigger(t, { callback = function() print("[one_shot] triggered") end })
        end
        local r = cur:at(t)
        if r then
            print(string.format("[one_shot] t=%.2f brightness=%.2f", t, r.event.brightness))
        end
    end
    print("[one_shot] still playing:", cur:isPlaying())
end

-- One sequence, several independent playheads. This is what cursors buy you:
-- each reader keeps its own position, and none consumes another's `changed`.

function M.play_multiple_cursors()
    local pat = step_pattern(0.1)

    local audio  = pat:cursor{ loop = true }
    local visual = pat:cursor{ loop = true, offset = 0.35 }  -- lagging behind
    local half   = pat:cursor{ loop = true, rate = 0.5 }     -- half speed

    for tick = 0, 5 do
        local t = tick * 0.1
        print(string.format("[multi] t=%.2f  audio=%d  visual=%d  half=%d",
            t, audio:at(t).event.note, visual:at(t).event.note, half:at(t).event.note))
    end
end

-- Generative events: function-valued payload fields are called on every read,
-- so a pattern re-randomizes as it loops. `_ease` is metadata and is never
-- called as a generator.

function M.play_generative()
    math.randomseed(1)  -- deterministic output for this demo

    local seq = Sequencer.fromSteps(0.1, {
        { note = 60, amp = function(ctx) return ctx.floor + math.random() end },
        { note = 67, amp = function(ctx) return ctx.floor + math.random() end },
    })
    local ctx = { floor = 0.2 }
    local cur = seq:cursor{ loop = true, resolve = true, resolveArgs = ctx }

    for tick = 0, 39 do
        local r = cur:at(tick * 0.01)
        if r and r.changed then
            print(string.format("[generative] t=%.2f note=%d amp=%.2f", r.t, r.event.note, r.event.amp))
        end
    end
end

-- A one-off query with no playhead. Handy for "what should be showing at time
-- X" without keeping a cursor around; O(log n) rather than the cursor's
-- amortized O(1), and no `changed`/`wrapped` since those need state.

function M.play_stateless_lookup()
    local seq = Sequencer:new({ times = { [0.0] = { v = 0 }, [2.0] = { v = 10 } } })

    for _, t in ipairs({ -1, 0, 1, 3 }) do
        local r = seq:at(t, { interp = true })
        if r then
            print(string.format("[stateless] t=%2d v=%.1f phase=%.2f", t, r.event.v, r.phase))
        else
            print(string.format("[stateless] t=%2d -> nil (before the first event)", t))
        end
    end
end


-- ==========================================================================
-- 4. PHRASE LANGUAGE (lib.PhraseLang)
--
-- A phrase string is read by phase or index, and each character maps to a
-- function generating an event. Pure module functions -- no sequence involved.
-- ==========================================================================

function M.phrase_language()
    local lang = {
        x = function() return { hit = true, amp = 0.9 } end,
        o = function() return { hit = true, amp = 0.4 } end,
        ["."] = function() return { hit = false } end,
        default = function() return { hit = false } end,
    }
    local phrase = "x..o.x.o"

    for step = 0, 7 do
        local r = PhraseLang.atIndex(step + 1, phrase, lang)
        print(string.format("[phrase] step=%d char=%s hit=%s amp=%s",
            step, r.char, tostring(r.event.hit), fmt(r.event.amp)))
    end
end


function M.run_all()
    local demos = {
        "build_from_steps", "build_static_table", "build_from_array", "build_metadata",
        "compose_shift_scale", "compose_slice_filter_map", "compose_map_times",
        "compose_concat", "compose_merge", "compose_repeat_reverse",
        "play_stepped_loop", "play_interpolated", "play_one_shot",
        "play_multiple_cursors", "play_generative", "play_stateless_lookup",
        "phrase_language",
        "lookup_modes", "lookup_from_sequence", "lookup_cursor_steps",
        "voices_lifetimes", "voices_pool",
    }
    for _, name in ipairs(demos) do
        print("\n-- " .. name .. " --")
        M[name]()
    end
end

-- ==========================================================================
-- 5. LOOKUP (curves, Bezier, step queue)
--
-- lib.Lookup is a port of the PhraseLookup UGen's evaluation core, so the
-- same phrase/curve maths runs client-side in Lua instead of only on the
-- server. It takes flat breakpoint arrays rather than Sequencer's event map:
--   Lookup:new{ x = {...}, y = {...}, c = , bezier = , interp = , loop = }
--   lk:at(phase) -> { val, relPhase, stepIndex, delta, mode, crossed }
--
-- `stepIndex` is 1-BASED here, unlike the UGen's 0-based output, so
-- `y[r.stepIndex]` works directly.
-- ==========================================================================

-- The four XY modes over one table. `c` is indexed BY SEGMENT and follows
-- SC's Env convention: positive bends slow-then-fast, negative the reverse.

function M.lookup_modes()
    local Lookup = Sequencer.Lookup
    local x = { 0.0, 0.5, 1.0 }
    local y = { 0.0, 1.0, 0.0 }

    local modes = {
        { name = "stepped", opts = { x = x, y = y, interp = 0 } },
        { name = "linear ", opts = { x = x, y = y, interp = 1 } },
        { name = "exp +4 ", opts = { x = x, y = y, interp = 1, c = 4 } },
        { name = "exp -4 ", opts = { x = x, y = y, interp = 1, c = -4 } },
    }

    for _, m in ipairs(modes) do
        local lk = Lookup:new(m.opts)
        local out = {}
        for i = 0, 4 do
            local r = lk:at(i / 8) -- 0 .. 0.5, the first segment
            out[#out + 1] = string.format("%.3f", r.y)
        end
        print(string.format("[lookup] %s  %s", m.name, table.concat(out, "  ")))
    end

    -- Bezier wins over x/y when present, and wraps into [0,1) because its
    -- duration table is normalized -- so its `delta` is a RATIO, not a span.
    local bez = Lookup:new{ bezier = { 1, 0, 0, 0.1, 0.9, 0.9, 0.1, 1, 1 } }
    local out = {}
    for i = 0, 4 do out[#out + 1] = string.format("%.3f", bez:at(i / 4).y) end
    print(string.format("[lookup] bezier   %s (mode=%s)",
        table.concat(out, "  "), bez:at(0).mode))
end

-- toXY is already the bridge from a sequence's event map to flat arrays, so
-- a composed phrase can drive a Lookup with no extra translation step.

function M.lookup_from_sequence()
    local Lookup = Sequencer.Lookup
    local seq = Sequencer:new({ times = {
        [0.0] = { freq = 200 }, [0.5] = { freq = 800 }, [1.0] = { freq = 300 },
    } })

    local xy = seq:toXY("freq")
    local lk = Lookup:new{ x = xy.x, y = xy.y, interp = 1, c = -3 }

    for i = 0, 4 do
        local ph = i / 4
        local r = lk:at(ph)
        print(string.format("[toXY] phase=%.2f freq=%7.2f seg=%d relPhase=%.2f",
            ph, r.y, r.stepIndex, r.relPhase))
    end
end

-- A cursor with `curve` shaping its interpolation, and `stepQueue` reporting
-- the steps a coarse tick jumped over. Without stepQueue those events are
-- silently dropped -- the cursor only ever reports where it LANDED.

function M.lookup_cursor_steps()
    local seq = step_pattern(0.1) -- 8 steps, 0.1s apart
    local cur = seq:cursor{ loop = true, stepQueue = 1 }

    -- Tick coarsely: 0.35s per frame crosses 3-4 steps each time.
    for i = 0, 3 do
        local t = i * 0.35
        local r = cur:at(t)
        local skipped = (r.crossed and #r.crossed > 0)
            and table.concat(r.crossed, ",") or "-"
        print(string.format("[steps] t=%.2f idx=%d delta=%.2f crossed=%s%s",
            t, r.idx, r.delta, skipped,
            r.wrapped and "   <- the loop wrapped" or ""))
    end
    print("[steps] note: a wrap is one large REVERSE crossing, so stepQueue=1")
    print("[steps]       ignores it by design. Use stepQueue=2 to hear it too.")

    -- The same curve number is reusable as a plain easing function.
    local cur2 = seq:cursor{ interp = 1, curve = 4 }
    local ease = Sequencer.Lookup.curveEase(4)
    print(string.format("[curve] curveEase(4) at u=0.5 -> %.4f (linear would be 0.5000)",
        ease(0.5)))
    print(string.format("[curve] cursor interp=1 accepts 0/1 as well as booleans: interp=%s",
        tostring(cur2.interp)))
end


-- ==========================================================================
-- 6. VOICES (note-on / sustain / note-off)
--
-- A Sequencer is data and a Cursor is a playhead over it; lib.Voices is a
-- third thing -- the set of events currently SOUNDING. Reach it the way you
-- reach a cursor:  seq:voices{ cursor = { loop = true } }
--
-- :at(t) always returns an array (never nil) of voice records:
--   state  1 new | 0 sustaining | -1 ended
--   event  the event table; onset, t0/t1, dur, phase, age, index
--   data   an empty table made at the 1, handed back untouched on every tick,
--          and dropped after the -1 -- stash node ids and prebuilt Lookups here
--
-- Every voice sees 1 exactly once, then 0 while it sustains, then -1 exactly
-- once, so a handler needs no guards and cannot leak a node. The array is
-- grouped -1, then 0, then 1, so a fixed pool can free a slot and reuse it in
-- one pass. See lib/Voices.lua's header for the wrap/seek/parked rules.
-- ==========================================================================

-- Why `changed` is not a note-off. An onset's events carry their own
-- durations, independent of the gap to the next onset -- so notes overlap, and
-- the next onset arriving says nothing about the previous note ending. Voices
-- reports each event's own lifetime instead.

function M.voices_lifetimes()
    local seq = Sequencer:new{ times = {
        [0.0] = { events = { { note = 60, duration = 0.9 },    -- outlives the next 2 events
                             { dynamic = "mf" } } },           -- a POINT: no duration
        [0.3] = { events = { { note = 64, duration = 0.3 } } },
        [0.6] = { events = { { note = 67, duration = 0.5 } } },
    } }
    local voices = seq:voices{}

    local label = { [1] = "on ", [0] = "   ", [-1] = "off" }
    for t = 0, 1.2, 0.15 do
        local line = {}
        for _, v in ipairs(voices:at(t)) do
            local what = v.event.note or ("dyn:" .. tostring(v.event.dynamic))
            line[#line + 1] = string.format("%s %s(%.2f)", label[v.state], tostring(what), v.phase)
        end
        print(string.format("[voices] t=%.2f  %s", t, table.concat(line, "  ")))
    end
    print("[voices] the mf point gets on then off with dur=0; act on the on, ignore the off")
    print("[voices] note 60 is still sounding while 64 and 67 begin -- `changed` would have")
    print("[voices] cut it off at t=0.3, which is why lifetimes are a MEMBER-level fact")
end

-- The dispatch shape a cue actually writes: one loop, three branches, and the
-- per-voice `data` table standing in for whatever the handler allocated. The
-- grouping (-1 first) is what lets a fixed pool free and reuse in one pass.

function M.voices_pool()
    local seq = Sequencer:new{ times = {
        [0.0] = { events = { { note = 60, duration = 0.35 } } },
        [0.2] = { events = { { note = 64, duration = 0.35 } } },
        [0.4] = { events = { { note = 67, duration = 0.3 } }, _dur = 0.2 },   -- crosses the wrap
    } }  -- _dur on the LAST event is the loop's terminator: 0.6, not 0.4
    local voices = seq:voices{ cursor = { loop = true } }

    local nextId, freed = 1, 0
    for t = 0, 1.19, 0.1 do
        for _, v in ipairs(voices:at(t)) do
            if v.state == 1 then
                v.data.node = nextId; nextId = nextId + 1
                print(string.format("[pool] t=%.2f spawn node=%d note=%d dur=%.2f",
                    t, v.data.node, v.event.note, v.dur))
            elseif v.state == -1 then
                freed = freed + 1
                print(string.format("[pool] t=%.2f free  node=%d", t, v.data.node))
            else
                -- A sustaining voice: drive it, or ignore it if the server
                -- performs the whole envelope itself. Nothing is required here.
            end
        end
    end
    print(string.format("[pool] spawned %d, freed %d, still sounding %d",
        nextId - 1, freed, voices:count()))
    print("[pool] a note held across the wrap gets its -1 there and a fresh 1 on the new")
    print("[pool] cycle, so a pool never leaks a slot across a loop boundary")
end


-- Only auto-run when executed directly (e.g. `luajit sequencer_examples.lua`),
-- not when required as a module from a cue.
if arg then
    M.run_all()
end

return M
