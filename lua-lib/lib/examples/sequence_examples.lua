-- File: lib/examples/sequence_examples.lua
--
-- Reference examples for lib.Sequence and lib.Tracker. These are plain Lua
-- functions with no dependency on outputBundle/state/OSC -- they print instead
-- of sending control messages, so they can be read (or run) without the engine.
--
-- Run standalone from the repo root:
--   luajit lua-lib/lib/examples/sequence_examples.lua
--
-- Or require a single demo from a cue/REPL to poke at it interactively:
--   local demo = require("lib.examples.sequence_examples")
--   demo.compose_concat()
--
-- Layout:
--   1. Building     -- Sequence.steps, Sequence.times, metadata
--   2. Composing    -- shift/scale/slice/map/mapTimes/filter/concat/merge/...
--   3. Reading      -- seq:at(t): stepped, looping, interpolated, lagging readers
--   4. Phrase lang  -- character-driven generative patterns
--   5. Lookup       -- curves and Bezier
--   6. Tracker      -- note-on / sustain / note-off over a sequence
--
-- Two things to know before reading:
--
--   Keys beginning with "_" are library keys; everything else is your payload
--   and is never touched. `_dur` is how long the table it is written in lasts.
--   With Sequence.steps, durations are primary and times are derived by
--   accumulating them, so every segment carries a _dur and the result loops
--   and concatenates flush -- an 8-step 0.1s pattern ends at 0.8, not 0.7.
--   With Sequence.times, onsets are primary; a _dur is only needed where the
--   length matters (the last segment, which loops and concats use, and any
--   event a tracker should sustain). Both modes appear below.
--
--   A Sequence is data and seq:at(t) is a pure read: the same t always gives
--   the same answer. The only thing with memory is a Tracker (seq:tracker{}),
--   which reports events as they start, sustain and end.

-- Make "lib.*" and bare requires resolve the same way the engine's
-- package_paths do (see servers/lua_core/config.json), so this file also
-- runs standalone from any working directory.
local this_dir = debug.getinfo(1, "S").source:sub(2):match("(.*/)") or "./"
package.path = this_dir .. "../../?.lua;" .. this_dir .. "../?.lua;" .. package.path

local Sequence = require("lib.Sequence")
local Lookup = require("lib.Lookup")
local easing = require("lib.easing")
local PhraseLang = require("lib.PhraseLang")
local lib_table = require("lib.table")

local M = {}

-- lib.table.obj2string already handles recursive/cyclic-safe printing of any
-- value (scalar, array, or nested table), so examples print with it directly
-- instead of a bespoke formatter.
local fmt = lib_table.obj2string

--- Compact "0,0.1,0.2" view of where a sequence's segments sit.
local function timeline(seq)
    local out = {}
    for i, t in ipairs(seq.sortedTimes) do out[i] = string.format("%g", t) end
    return table.concat(out, ",")
end

--- The 8-step pattern used by several examples below.
local function step_pattern(step, base_note)
    step, base_note = step or 0.1, base_note or 60
    local list = {}
    for i = 0, 7 do list[i + 1] = { note = base_note + i } end
    return Sequence.steps(step, list)
end


-- ==========================================================================
-- 1. BUILDING
-- ==========================================================================

-- Sequence.steps lays entries out end to end. `dur` is the *default*
-- duration, not a fixed grid: each entry advances the timeline by its own _dur
-- when it has one, so rhythms can be as uneven as you like. Every segment ends
-- up with a _dur, so the result loops and concatenates flush.

function M.build_from_steps()
    local even = Sequence.steps(0.1, {
        { note = 60, amp = 0.5 },
        false,                      -- rest of one step
        { note = 64, amp = 0.3 },
        { note = 67, amp = 0.4 },
    })
    print("[steps] even times   :", timeline(even), "(the rest leaves a gap at 0.1)")
    print("[steps] even duration:", even:duration(), "(4 steps x 0.1, not 0.3)")
    print("[steps] segment      :", fmt(even.segments[0]))

    -- Non-uniform: a dotted note pushes everything after it, and a bare number
    -- is a rest of that length.
    local uneven = Sequence.steps(0.1, {
        { note = 60 },                  -- 0.0,  lasts 0.1
        { note = 64, _dur = 0.25 },     -- 0.1,  lasts 0.25 (dotted)
        0.05,                           -- a 0.05 rest
        { note = 67 },                  -- 0.4,  lasts 0.1
    })
    print("[steps] uneven times :", timeline(uneven))
    print("[steps] uneven dur   :", uneven:duration())
end

-- Sequence.times is a table keyed by time. Each segment describes the state
-- the show should be in from that time until the next -- colors, toggles,
-- enable flags.
--
-- Where _dur is and isn't needed here: only the LAST segment needs one,
-- because nothing follows it to measure against -- that's what carries
-- duration() to 1.0 rather than stopping at 0.75, and so what makes this loop
-- and concatenate on the beat. Contrast Sequence.steps above, where every
-- entry's _dur is what advances the timeline, since there are no explicit
-- times at all.

function M.build_from_times()
    local seq = Sequence.times{
        [0.0]  = { gate = 1 },
        [0.25] = { gate = 0 },
        [0.75] = { gate = 1, _dur = 0.25 },  -- closes the sequence at 1.0
    }
    print("[times] times    :", timeline(seq))
    print("[times] duration :", seq:duration())
end

-- Metadata vs payload: "_"-prefixed keys belong to the library. This matters
-- when splatting a segment out as OSC -- a payload key named "dur" is just data.

function M.build_metadata()
    local seg = { ["/gl/hull/width"] = 2.0, dur = 0.9, _dur = 0.1, _ease = easing.linear }
    print("[meta] isMeta('_dur')  :", Sequence.isMeta("_dur"))
    print("[meta] isMeta('dur')   :", Sequence.isMeta("dur"), "(payload -- a synth arg, say)")
    print("[meta] payload(seg)    :", fmt(Sequence.payload(seg)))
end


-- ==========================================================================
-- 2. COMPOSING
--
-- Every combinator is pure: it deep-copies segments and returns a NEW
-- sequence, leaving the receiver untouched. So a phrase can be built once and
-- reused as a value in larger forms without the pieces aliasing each other.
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

    -- filter drops segments; map rewrites payloads (return nil from map to drop).
    -- round rather than floor: 0.3/0.1 is 2.9999... in floating point
    local offbeats = pat:filter(function(_, t) return math.floor(t / 0.1 + 0.5) % 2 == 1 end)
    print("[filter] offbeats only     :", timeline(offbeats))

    local octave_up = pat:map(function(e) e.note = e.note + 12; return e end)
    print("[map]    first note        :", octave_up.segments[0].note, "(was 60)")
end

-- mapTimes remaps *when* segments happen rather than what they contain --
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
-- Both are module functions: Sequence.concat(a, b), Sequence.merge(a, b).

function M.compose_concat()
    local a = step_pattern(0.1, 60)
    local b = step_pattern(0.1, 72):scale(0.5) -- same shape, twice as fast

    local form = Sequence.concat(a, b, a)
    print("[concat] a duration    :", a:duration())
    print("[concat] b duration    :", b:duration())
    print("[concat] a+b+a duration:", form:duration(), "/ segments:", form:length())
    print("[concat] timeline      :", timeline(form))
end

function M.compose_merge()
    -- Two independent layers on one timeline: a bass pulse and a hat pattern.
    local bass = Sequence.steps(0.4, { { bass = 36 }, { bass = 36 } })
    local hats = Sequence.steps(0.2, { { hat = 1 }, { hat = 1 }, { hat = 1 }, { hat = 1 } })

    local both = Sequence.merge(bass, hats)
    print("[merge] timeline :", timeline(both))
    -- Segments at identical times are shallow-merged, so t=0 carries both layers.
    print("[merge] t=0      :", fmt(Sequence.payload(both.segments[0])))
    print("[merge] t=0.2    :", fmt(Sequence.payload(both.segments[0.2])), "(hat only)")
end

function M.compose_repeat_reverse()
    local pat = step_pattern(0.1)
    local looped = pat:repeatN(3)
    print("[repeatN] 3x segments:", looped:length(), "(24 -- _dur makes copies abut cleanly)")
    print("[repeatN] 3x duration:", looped:duration())

    local rev = pat:reverse()
    print("[reverse] first note :", rev.segments[0].note, "(was the last note)")
end


-- ==========================================================================
-- 3. READING (seq:at)
--
-- seq:at(t) is a pure read with no memory:
--   local segment, relPhase, phase = seq:at(t)
--   segment   the segment at t (an interpolated copy when interp is on)
--   relPhase  0..1 through that segment
--   phase     0..1 through the whole sequence (or the loop, if loop is a length)
--
-- Settings live on the sequence -- seq:set{ loop = true, interp = true,
-- ease = fn, curve = n } -- and seq:at(t, opts) takes the same keys for one
-- read, storing nothing. A per-segment _ease wins over the `ease` setting.
-- Outside the sequence it holds the nearest end; nil only for an empty one.
--
-- Discrete triggers ("fire once per step") are a tracker's job: see section 6.
-- ==========================================================================

-- Loop a pattern and read it: time keeps growing, `loop` wraps it, and the
-- cue does no modulo.

function M.read_stepped_loop()
    local pat = step_pattern(0.1):set{ loop = true }

    for tick = 0, 19, 3 do
        local seg, relPhase, phase = pat:at(tick * 0.1)   -- 0 .. 1.9s: wraps at 0.8
        print(string.format("[loop] t=%.1f note=%d relPhase=%.2f phase=%.2f",
            tick * 0.1, seg.note, relPhase, phase))
    end
end

-- Continuous motion instead of discrete triggers. Each keyframe can carry its
-- own `_ease`, so segments ease differently; the `ease` setting is the
-- fallback for keyframes that don't specify one.

function M.read_interpolated()
    local seq = Sequence.times{
        [0.0] = { pos = { 0, 0 }, scale = 1.0, _ease = easing.inOutSine },
        [2.0] = { pos = { 5, 3 }, scale = 2.0, _ease = easing.outSine },
        [4.0] = { pos = { 0, 0 }, scale = 1.0 },
    }
    seq:set{ interp = true }

    for t = 0, 4, 1.0 do
        local seg = seq:at(t)
        print(string.format("[interp] t=%.1f pos=%s scale=%.2f", t, fmt(seg.pos), seg.scale))
    end
end

-- One sequence, several readers. Reads need no reader object, so a second
-- reader is just another time: do the arithmetic in the cue.

function M.read_multiple()
    local pat = step_pattern(0.1):set{ loop = true }

    for tick = 0, 5 do
        local t = tick * 0.1
        print(string.format("[multi] t=%.2f  audio=%d  visual=%d  half=%d",
            t, pat:at(t).note, pat:at(t - 0.35).note, pat:at(t * 0.5).note))
    end
end

-- A one-off read with different settings, nothing stored: "what should be
-- showing at time X, interpolated" whatever the sequence's own settings are.

function M.read_with_options()
    local seq = Sequence.times{ [0.0] = { v = 0 }, [2.0] = { v = 10 } }

    for _, t in ipairs({ -1, 0, 1, 3 }) do
        local seg, _, phase = seq:at(t, { interp = true })
        print(string.format("[opts] t=%2d v=%.1f phase=%.2f", t, seg.v, phase))
    end
    print("[opts] before the first segment it holds the first; after the end, the last")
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
        "build_from_steps", "build_from_times", "build_metadata",
        "compose_shift_scale", "compose_slice_filter_map", "compose_map_times",
        "compose_concat", "compose_merge", "compose_repeat_reverse",
        "read_stepped_loop", "read_interpolated", "read_multiple", "read_with_options",
        "phrase_language",
        "lookup_modes", "lookup_from_sequence",
        "tracker_lifetimes", "tracker_pool", "tracker_generative",
    }
    for _, name in ipairs(demos) do
        print("\n-- " .. name .. " --")
        M[name]()
    end
end

-- ==========================================================================
-- 5. LOOKUP (curves, Bezier)
--
-- lib.Lookup is a port of the PhraseLookup UGen's evaluation core, so the
-- same phrase/curve maths runs client-side in Lua instead of only on the
-- server. It takes flat breakpoint arrays rather than a Sequence's segments:
--   Lookup:new{ x = {...}, y = {...}, c = , bezier = , interp = , loop = }
--   lk:at(phase) -> { val, relPhase, stepIndex, delta, mode, crossed }
--
-- `stepIndex` is 1-BASED here, unlike the UGen's 0-based output, so
-- `y[r.stepIndex]` works directly.
-- ==========================================================================

-- The four XY modes over one table. `c` is indexed BY SEGMENT and follows
-- SC's Env convention: positive bends slow-then-fast, negative the reverse.

function M.lookup_modes()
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

-- toXY is the bridge from a sequence's segments to flat arrays, so a composed
-- phrase can drive a Lookup with no extra translation step.

function M.lookup_from_sequence()
    local seq = Sequence.times{
        [0.0] = { freq = 200 }, [0.5] = { freq = 800 }, [1.0] = { freq = 300 },
    }

    local xy = seq:toXY("freq")
    local lk = Lookup:new{ x = xy.x, y = xy.y, interp = 1, c = -3 }

    for i = 0, 4 do
        local ph = i / 4
        local r = lk:at(ph)
        print(string.format("[toXY] phase=%.2f freq=%7.2f seg=%d relPhase=%.2f",
            ph, r.y, r.stepIndex, r.relPhase))
    end
end


-- ==========================================================================
-- 6. TRACKER (note-on / sustain / note-off)
--
-- A Sequence is data; lib.Tracker is the set of events currently SOUNDING.
-- Reach it from a sequence:  seq:tracker{ loop = true }
--
-- :at(t) always returns an array (never nil) of event records:
--   state  1 new | 0 sustaining | -1 ended
--   data   the event's own table in the sequence
--   t0/t1/dur/phase  its span, its length, and how far through it (0..1)
--   stash  an empty table made at the 1, handed back untouched on every tick,
--          and dropped after the -1 -- keep node ids and the like here
--
-- Every event sees 1 exactly once, then 0 while it sustains, then -1 exactly
-- once, so a handler needs no guards and cannot leak a node. The array is
-- grouped -1, then 0, then 1, so a fixed pool can free a slot and reuse it in
-- one pass. A new tracker starts at the sequence start. See lib/Tracker.lua's
-- header for the wrap/jump rules.
-- ==========================================================================

-- An event's own length is `_dur`, independent of the gap to the next onset --
-- so notes overlap, and the next onset arriving says nothing about the
-- previous note ending. The tracker reports each event's own lifetime.

function M.tracker_lifetimes()
    local seq = Sequence.times{
        [0.0] = { _events = { { note = 60, _dur = 0.9 },    -- outlives the next 2 events
                              { dynamic = "mf" } } },       -- a POINT: no _dur
        [0.3] = { _events = { { note = 64, _dur = 0.3 } } },
        [0.6] = { _events = { { note = 67, _dur = 0.5 } } },
    }
    local tracker = seq:tracker{}

    local label = { [1] = "on ", [0] = "   ", [-1] = "off" }
    for t = 0, 1.2, 0.15 do
        local line = {}
        for _, e in ipairs(tracker:at(t)) do
            local what = e.data.note or ("dyn:" .. tostring(e.data.dynamic))
            line[#line + 1] = string.format("%s %s(%.2f)", label[e.state], tostring(what), e.phase)
        end
        print(string.format("[tracker] t=%.2f  %s", t, table.concat(line, "  ")))
    end
    print("[tracker] the mf point gets on then off with dur=0; act on the on, ignore the off")
    print("[tracker] note 60 is still sounding while 64 and 67 begin: a lifetime belongs")
    print("[tracker] to the event, not to the gap before the next onset")
end

-- The dispatch shape a cue actually writes: one loop, three branches, and the
-- per-event `stash` table standing in for whatever the handler allocated. The
-- grouping (-1 first) is what lets a fixed pool free and reuse in one pass.

function M.tracker_pool()
    local seq = Sequence.times{
        [0.0] = { _events = { { note = 60, _dur = 0.35 } } },
        [0.2] = { _events = { { note = 64, _dur = 0.35 } } },
        [0.4] = { _events = { { note = 67, _dur = 0.3 } }, _dur = 0.2 },   -- crosses the wrap
    }  -- _dur on the LAST segment is the loop's terminator: 0.6, not 0.4
    local tracker = seq:tracker{ loop = true }

    local nextId, freed = 1, 0
    for i = 0, 11 do
        local t = i * 0.1     -- not accumulated, so a tick lands exactly on a wrap
        for _, e in ipairs(tracker:at(t)) do
            if e.state == 1 then
                e.stash.node = nextId; nextId = nextId + 1
                print(string.format("[pool] t=%.2f spawn node=%d note=%d dur=%.2f",
                    t, e.stash.node, e.data.note, e.dur))
            elseif e.state == -1 then
                freed = freed + 1
                print(string.format("[pool] t=%.2f free  node=%d", t, e.stash.node))
            else
                -- A sustaining event: drive it, or ignore it if the server
                -- performs the whole envelope itself. Nothing is required here.
            end
        end
    end
    print(string.format("[pool] spawned %d, freed %d, still sounding %d",
        nextId - 1, freed, tracker:count()))
    print("[pool] a note held across the wrap gets its -1 there and a fresh 1 on the new")
    print("[pool] cycle, so a pool never leaks a slot across a loop boundary")
end

-- Generative events: function-valued payload fields are turned into values by
-- Sequence.resolve when the event starts, so a looping pattern gets fresh
-- values each time round and they hold while the note sounds.

function M.tracker_generative()
    math.randomseed(1)  -- deterministic output for this demo

    local seq = Sequence.steps(0.1, {
        { note = 60, amp = function(ctx) return ctx.floor + math.random() end },
        { note = 67, amp = function(ctx) return ctx.floor + math.random() end },
    })
    local ctx = { floor = 0.2 }
    local tracker = seq:set{ loop = true }:tracker{}

    for tick = 0, 39 do
        for _, e in ipairs(tracker:at(tick * 0.01)) do
            if e.state == 1 then
                local ev = Sequence.resolve(e.data, ctx)
                print(string.format("[generative] t=%.2f note=%d amp=%.2f", tick * 0.01, ev.note, ev.amp))
            end
        end
    end
end


-- Only auto-run when executed directly (e.g. `luajit sequence_examples.lua`),
-- not when required as a module from a cue.
if arg then
    M.run_all()
end

return M
