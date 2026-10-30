-- File: lib/Sequencer.lua
-- Time-based event sequences: build them, compose them, play them.
--
-- MODEL
--
--   A Sequencer is *data*: a map of time -> event, plus a sorted index.
--   A Cursor is a *playhead* over that data, holding all per-reader state.
--
--   One sequence can feed several cursors -- audio and visuals at different
--   offsets or rates -- without them interfering. Sequences are values:
--   every combinator returns a new one and leaves the receiver untouched.
--
-- EVENT METADATA
--
--   Keys beginning with "_" are reserved for the sequencer; everything else is
--   your payload and is never touched. Two metadata keys are understood:
--
--     _dur   How long this event lasts. What it MEANS depends on which way
--            the sequence was built, and the two are worth keeping straight:
--
--            STEPS (Sequencer.fromSteps) -- durations are primary, times are
--            DERIVED by accumulating them. Here _dur is the organizing
--            quantity rather than an extra: every event ends up with one
--            (defaulted from `step`), and that is also what makes the result
--            loop and concatenate flush. An 8-step 0.1s pattern ends at 0.8,
--            not 0.7. Rests are just gaps in the accumulation.
--
--            TIMES (:from_array, or an explicit `times` table) -- onsets are
--            primary, and they already imply how long each event lasts, since
--            a segment runs to the NEXT event's start by default. Here _dur is
--            OPTIONAL and most events don't need one. It is an override when
--            an event should span something other than the gap to its
--            successor -- and, the one place it's genuinely needed, a
--            terminator on the LAST event, which has nothing after it to
--            measure against.
--
--            That terminator is what guarantees the playhead actually REACHES
--            the final event. Without it duration() stops *on* that event, so
--            a looping cursor wraps at its onset and never plays it at all --
--            three events at 0/1/2 with no _dur give duration() == 2, and at
--            t=2 the loop is already back on event 1. Give the last one
--            _dur = 1 and it holds 2..3 as intended. concat() has the same
--            shortfall: without it the next sequence's first event lands on
--            top of the last one and they shallow-merge.
--
--            Either way, think of an event as a spawned object carrying its
--            own duration in its payload (possibly a whole sequence in itself
--            -- an envelope, say). _dur is what the SEQUENCER needs in order
--            to lay events out; it is not necessarily how long the spawned
--            thing runs.
--     _ease  easing function applied to this segment's phase when a cursor is
--            interpolating.
--
--   Use Sequencer.payload(event) (or skip "_" keys yourself) when splatting an
--   event out as OSC.
--
-- QUICK START
--
--   local pat = Sequencer.fromSteps(0.1, {
--       { note = 60 }, { note = 64 }, { note = 67 }, { note = 72 },
--   })
--   local cur = pat:cursor{ loop = true }
--   -- in update():
--   local r = cur:at(cueTime)
--   if r and r.changed then send(r.event.note) end
--
-- THREE WAYS TO BUILD ONE (see each method's own doc comment below for more)
--
--   -- 1. Explicit times, when you already know exactly when things happen:
--   local pat = Sequencer:new{ times = {
--       [0.0] = { note = 60 }, [0.5] = { note = 64 }, [1.0] = { note = 67 },
--   } }
--
--   -- 2. From an array of events that carry their own time field:
--   local pat = Sequencer:new():from_array({
--       { time = 0.0, note = 60 }, { time = 0.5, note = 64 },
--   }, "time")
--
--   -- 3. Laid out end to end by duration, no explicit times at all --
--   --    see QUICK START above for a full example.
--   local pat = Sequencer.fromSteps(0.1, { { note = 60 }, { note = 64 } })

local lib_table = require("lib.table")
local lib_vector = require("lib.vector")
local Lookup = require("lib.Lookup")
local Voices = require("lib.Voices")

---@class Sequencer
---@field times table<number, table>  event at each onset time
---@field sortedTimes number[]
local Sequencer = {}
Sequencer.__index = Sequencer

-- Keys with this prefix are sequencer metadata, not payload.
local META_PREFIX = "_"


-- ===========================================================================
-- Helpers
-- ===========================================================================

--- True if `k` is a reserved metadata key rather than payload.
---@param k any
---@return boolean
function Sequencer.isMeta(k)
    return type(k) == 'string' and k:sub(1, 1) == META_PREFIX
end

--- Copies an event without its metadata keys -- handy when splatting an event
--- out as OSC. Allocates; for hot paths just skip "_" keys in place.
---@param event table
---@return table
function Sequencer.payload(event)
    local out = {}
    if type(event) ~= 'table' then return out end
    for k, v in pairs(event) do
        if not Sequencer.isMeta(k) then out[k] = v end
    end
    return out
end

--- Time keys are floats, so arithmetic in the combinators leaves dust: for an
--- 8-step 0.1 pattern, reversing computes 0.8 - 0.7 - 0.1 = -1.1e-16 rather
--- than 0, and the key no longer matches the time you'd look up. Snapping to
--- nanoseconds keeps keys clean and lets abutting events collide (and so
--- merge) as intended. Well below any musical resolution.
local TIME_SNAP = 1e9
local function snapTime(t)
    return math.floor(t * TIME_SNAP + 0.5) / TIME_SNAP
end

--- Shallow-merges `ev` into whatever already sits at `t` (later keys win).
local function mergeEventInto(out, t, ev)
    t = snapTime(t)
    local existing = out[t]
    if existing == nil then
        out[t] = ev
    elseif type(existing) == 'table' and type(ev) == 'table' then
        for k, v in pairs(ev) do existing[k] = v end
    else
        out[t] = ev
    end
end

--- Sorted array of the numeric keys of `t`.
local function getSortedTimes(t)
    local a = {}
    for n, _ in pairs(t) do
        if type(n) == 'number' then a[#a + 1] = n end
    end
    table.sort(a)
    return a
end

--- Phase (0-1) of `t` between `a` and `b`.
local function getPhase(a, b, t)
    return (t - a) / (b - a)
end

--- Binary search for the index of the event at or just before `t`.
---@return number|nil nil if `t` precedes the first event.
local function findIndex(sortedTimes, t)
    local n = #sortedTimes
    if n == 0 or t < sortedTimes[1] then return nil end

    local lo, hi = 1, n
    while lo < hi do
        local mid = math.floor((lo + hi + 1) / 2)
        if sortedTimes[mid] <= t then lo = mid else hi = mid - 1 end
    end
    return lo
end

--- Recursively calls function-valued fields, replacing them with their return
--- values. Metadata keys (notably `_ease`) are passed through uncalled.
local function callAllFunctions(tab, args)
    local out = {}
    for k, v in pairs(tab) do
        if Sequencer.isMeta(k) then
            out[k] = v
        elseif type(v) == 'function' then
            out[k] = v(args)
        elseif type(v) == 'table' then
            out[k] = callAllFunctions(v, args)
        else
            out[k] = v
        end
    end
    return out
end

--- Raw (unclamped) phase of `t` within the segment starting at index `idx`.
--- Segment length is resolved in three steps, in order: this event's own
--- `_dur` if it has one (an override); otherwise the gap to the next event's
--- start time (the normal case -- onsets alone define interior spacing);
--- otherwise 0, which is the last event with no `_dur` and so nothing to
--- measure against. See EVENT METADATA at the top of this file.
local function phaseAt(seq, idx, t)
    local t0 = seq.sortedTimes[idx]
    local event = seq.times[t0]

    if type(event) == 'table' and type(event._dur) == 'number' and event._dur > 0 then
        return getPhase(t0, t0 + event._dur, t)
    end

    local t1 = seq.sortedTimes[idx + 1]
    if t1 then return getPhase(t0, t1, t) end

    return 0
end

--- Width of segment `idx` in time units -- the `_dur`-or-gap that `phaseAt`
--- already resolves internally, exposed so a Cursor can REPORT it rather
--- than only consume it. 0 when neither is available (a trailing event with
--- no `_dur`).
---@return number
local function segWidth(seq, idx)
    local t0 = seq.sortedTimes[idx]
    if t0 == nil then return 0 end
    local event = seq.times[t0]
    if type(event) == 'table' and type(event._dur) == 'number' and event._dur > 0 then
        return event._dur
    end
    local t1 = seq.sortedTimes[idx + 1]
    if t1 then return t1 - t0 end
    return 0
end

--- Normalizes an `interp` option to a boolean. Accepts booleans as before
--- and additionally 0/1, so the same value works for a Cursor and for
--- `Lookup` (whose `interp` is numeric, matching the UGen's control).
--- Needed rather than nice-to-have: in Lua `0` is TRUTHY, so a bare
--- `if opts.interp` would read `interp = 0` as "interpolate" -- the exact
--- opposite of what it means everywhere else in this system.
---@param v any
---@return boolean
local function normInterp(v)
    if v == nil then return false end
    if type(v) == "number" then return v ~= 0 end
    return not not v
end

-- Curve numbers are converted to easing functions through Lookup.curveEase,
-- memoized because a Cursor resolves this on every tick and curveEase builds
-- a fresh closure per call.
local curveEaseCache = {}
local function easeForCurve(c)
    if type(c) ~= "number" then return nil end
    local fn = curveEaseCache[c]
    if fn == nil then
        fn = Lookup.curveEase(c)
        curveEaseCache[c] = fn
    end
    return fn
end

--- Interpolates between segment `idx` and the following event.
---
--- Shaping precedence, per-event before cursor-wide and `_ease` before
--- `_curve` at each level, because `_ease` is the established key and a
--- function says more than a number:
---   e._ease  >  e._curve  >  fallbackEase (cursor `ease`)  >  fallbackCurve
---@return any event, number phase
local function interpAt(seq, idx, t, fallbackEase, fallbackCurve)
    local t0 = seq.sortedTimes[idx]
    local e0 = seq.times[t0]
    local t1 = seq.sortedTimes[idx + 1]

    if type(e0) ~= 'table' or t1 == nil then
        return lib_table.deepCopy(e0), phaseAt(seq, idx, t)
    end

    local raw = getPhase(t0, t1, t)
    local ph = raw < 0 and 0 or (raw > 1 and 1 or raw)

    local fn = (type(e0._ease) == 'function') and e0._ease
        or easeForCurve(e0._curve)
        or fallbackEase
        or easeForCurve(fallbackCurve)
    local eased = (type(fn) == 'function') and fn(ph) or ph

    -- deepCopy the source so keys absent from the target pass through as
    -- copies rather than as references into the sequence's own tables.
    return lib_vector.interpolate(lib_table.deepCopy(e0), seq.times[t1], eased), raw
end

--- Shared read used by both Sequencer:at and Cursor:at.
---@return any event, number phase
local function readAt(seq, idx, lt, opts)
    local event, phase

    if normInterp(opts.interp) then
        event, phase = interpAt(seq, idx, lt, opts.ease, opts.curve)
    else
        event = seq.times[seq.sortedTimes[idx]]
        phase = phaseAt(seq, idx, lt)
        if opts.copy then event = lib_table.deepCopy(event) end
    end

    if opts.resolve and type(event) == 'table' then
        event = callAllFunctions(event, opts.resolveArgs)
    end

    return event, phase
end


-- ===========================================================================
-- Construction
-- ===========================================================================

--- Creates a sequence. Auto-indexes when constructed with data.
---
---   local pat = Sequencer:new{ times = {
---       [0.0] = { note = 60 }, [0.5] = { note = 64 }, [1.0] = { note = 67 },
---   } }
---
---@param o? table e.g. { times = { [0.0] = {...}, ... } }
---@return Sequencer
function Sequencer:new(o)
    local self = setmetatable(o or {}, Sequencer)

    self.times = self.times or {}
    self.sortedTimes = self.sortedTimes or {}

    if next(self.times) ~= nil then self:init() end

    return self
end

--- Rebuilds the sorted index. Only needed after writing into `times` by hand;
--- `setEvent`/`removeEvent` and the combinators do it for you.
function Sequencer:init()
    self.sortedTimes = getSortedTimes(self.times)
    lib_vector.setMetatable(self.times)
    return self
end

--- Builds a sequence from an array of event tables carrying their own times.
---
---   local pat = Sequencer:new():from_array({
---       { time = 0.0, note = 60 }, { time = 0.5, note = 64 },
---   }, "time")
---
---@param event_array table[] Each entry is an event containing a time value.
---@param time_key_name? string Key holding the time. Defaults to "time".
---@return Sequencer self # for chaining.
function Sequencer:from_array(event_array, time_key_name)
    time_key_name = time_key_name or "time"

    for _, event in ipairs(event_array) do
        local event_copy = {}
        for k, v in pairs(event) do event_copy[k] = v end

        local t = event_copy[time_key_name]
        if type(t) == 'number' then
            event_copy[time_key_name] = nil
            mergeEventInto(self.times, t, event_copy)
        end
    end

    return self:init()
end

--- Lays events out end to end, each advancing the timeline by its own `_dur`
--- and falling back to `step` when it doesn't have one. `step` is a default,
--- not a grid -- rhythms can be as uneven as you like:
---
---   Sequencer.fromSteps(0.1, {
---       { note = 60 },              -- at 0.0,  lasts 0.1
---       { note = 64, _dur = 0.25 }, -- at 0.1,  lasts 0.25
---       0.05,                       -- a 0.05 rest
---       { note = 67 },              -- at 0.4,  lasts 0.1
---   })
---
--- Entries: a table is an event, a number is a rest of that length, and `false`
--- is a rest of one `step`. (Use `false`, not nil -- a nil would end the array.)
--- Because every event ends up with a `_dur`, the result loops and concatenates
--- flush without any extra bookkeeping.
---
--- For events at explicit absolute times, use :from_array instead.
---@param step number Default duration for entries without their own `_dur`.
---@param events (table|number|false)[] Event tables, rest lengths, or `false` for a rest.
---@return Sequencer
function Sequencer.fromSteps(step, events)
    assert(type(step) == 'number' and step > 0,
        "Sequencer.fromSteps expects a positive step, got " .. tostring(step))

    local times = {}
    local t = 0

    for _, entry in ipairs(events) do
        if type(entry) == 'number' then
            t = t + entry                       -- explicit rest
        elseif type(entry) == 'table' then
            local copy = {}
            for k, v in pairs(entry) do copy[k] = v end
            if copy._dur == nil then copy._dur = step end
            mergeEventInto(times, t, copy)
            t = t + copy._dur
        else
            t = t + step                        -- `false`: rest of one step
        end
    end

    return Sequencer:new({ times = times })
end


-- ===========================================================================
-- Editing
-- ===========================================================================

--- Sets (or replaces) the event at time `t` and re-indexes.
---@return Sequencer self # for chaining.
function Sequencer:setEvent(t, event)
    self.times[snapTime(t)] = event
    return self:init()
end

--- Removes the event at time `t` and re-indexes.
---@return Sequencer self # for chaining.
function Sequencer:removeEvent(t)
    self.times[snapTime(t)] = nil
    return self:init()
end


-- ===========================================================================
-- Queries
-- ===========================================================================

--- Number of events.
---@return number
function Sequencer:length()
    return #self.sortedTimes
end

--- Total length: the largest `time + _dur` across all events. An event's `_dur`
--- may extend past the last time key, so this takes the max rather than only
--- inspecting the final event.
---
--- Events with no `_dur` contribute only their `time`. A sequence whose final
--- event has no `_dur` therefore ends *on* that event rather than after it --
--- see EVENT METADATA at the top of this file for why that matters to
--- `concat()` and `loop()`.
---@return number
function Sequencer:duration()
    local n = #self.sortedTimes
    if n == 0 then return 0 end

    local last = self.sortedTimes[n]
    for _, t in ipairs(self.sortedTimes) do
        local event = self.times[t]
        if type(event) == 'table' and type(event._dur) == 'number' then
            local ends = t + event._dur
            if ends > last then last = ends end
        end
    end
    return last
end

--- Stateless lookup at time `t` -- a one-off query with no playhead.
--- For repeated reads use a cursor, which is O(1) amortized instead of
--- O(log n) and additionally tracks `changed`/`wrapped`.
---@param t number  time on the sequence's timeline, in the units of the event times
---@param opts? {interp?: boolean, ease?: EasingFn, resolve?: boolean, resolveArgs?: any, copy?: boolean}
---@return {idx: number, event: any, phase: number, t: number}|nil
function Sequencer:at(t, opts)
    local idx = findIndex(self.sortedTimes, t)
    if idx == nil then return nil end

    local event, phase = readAt(self, idx, t, opts or {})
    return { idx = idx, event = event, phase = phase, t = t }
end


-- ===========================================================================
-- Combinators
--
-- All pure: they deep-copy events and return a NEW Sequencer, leaving the
-- receiver untouched. Build a phrase once, then reuse it as a value in larger
-- forms without the pieces aliasing each other.
-- ===========================================================================

--- Offsets every event in time.
---@param dt number May be negative.
---@return Sequencer A new sequence.
function Sequencer:shift(dt)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        mergeEventInto(out, t + dt, lib_table.deepCopy(self.times[t]))
    end
    return Sequencer:new({ times = out })
end

--- Stretches or compresses in time. Scales `_dur` too.
---@param factor number Positive (2 = half speed, 0.5 = double speed).
---@return Sequencer A new sequence.
function Sequencer:scale(factor)
    assert(type(factor) == 'number' and factor > 0,
        "Sequencer:scale expects a positive number, got " .. tostring(factor))

    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local ev = lib_table.deepCopy(self.times[t])
        if type(ev) == 'table' and type(ev._dur) == 'number' then
            ev._dur = ev._dur * factor
        end
        mergeEventInto(out, t * factor, ev)
    end
    return Sequencer:new({ times = out })
end

--- Transforms each event payload. Return nil from `fn` to drop an event.
---@param fn fun(event: any, t: number): any
---@return Sequencer A new sequence.
function Sequencer:map(fn)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local ev = fn(lib_table.deepCopy(self.times[t]), t)
        if ev ~= nil then mergeEventInto(out, t, ev) end
    end
    return Sequencer:new({ times = out })
end

--- Remaps event times. `fn` returns a new time (or nil to drop). Events landing
--- on the same time are shallow-merged. Use for swing, humanize, warping:
---
---   swung = pat:mapTimes(function(t, ev, i)
---       return (i % 2 == 0) and t + 0.02 or t
---   end)
---
---@param fn fun(t: number, event: any, idx: number): number|nil
---@return Sequencer A new sequence.
function Sequencer:mapTimes(fn)
    local out = {}
    for i, t in ipairs(self.sortedTimes) do
        local ev = self.times[t]
        local nt = fn(t, ev, i)
        if type(nt) == 'number' then
            mergeEventInto(out, nt, lib_table.deepCopy(ev))
        end
    end
    return Sequencer:new({ times = out })
end

--- Keeps only events for which `fn` returns truthy.
---@param fn fun(event: any, t: number): boolean
---@return Sequencer A new sequence.
function Sequencer:filter(fn)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local ev = self.times[t]
        if fn(ev, t) then mergeEventInto(out, t, lib_table.deepCopy(ev)) end
    end
    return Sequencer:new({ times = out })
end

--- Extracts events in the half-open window [t0, t1). Times stay absolute --
--- chain `:shift(-t0)` to rebase to zero.
---@return Sequencer A new sequence.
function Sequencer:slice(t0, t1)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        if t >= t0 and t < t1 then
            mergeEventInto(out, t, lib_table.deepCopy(self.times[t]))
        end
    end
    return Sequencer:new({ times = out })
end

--- Mirrors the sequence in time about its own duration.
---@return Sequencer A new sequence.
function Sequencer:reverse()
    local dur = self:duration()
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local ev = lib_table.deepCopy(self.times[t])
        -- An event occupies [t, t+_dur); mirroring maps that to [D-t-_dur, D-t).
        local d = (type(ev) == 'table' and type(ev._dur) == 'number') and ev._dur or 0
        mergeEventInto(out, dur - t - d, ev)
    end
    return Sequencer:new({ times = out })
end

--- Plays sequences back to back, each offset by the running total duration.
--- Usable as `a:concat(b, c)` or `Sequencer.concat(a, b, c)`.
---
--- Spacing comes from `duration()`, i.e. from the events' `_dur` fields. A step
--- pattern built with `fromSteps` concatenates seamlessly. Without `_dur` a
--- sequence ends *on* its last event, so the next one's first event lands on
--- top of it -- those collide and are shallow-merged.
---@param ... Sequencer  sequences joined in order; each starts where the previous one's `duration()` ends
---@return Sequencer A new sequence.
function Sequencer.concat(...)
    local out = {}
    local offset = 0
    for _, seq in ipairs({ ... }) do
        for _, t in ipairs(seq.sortedTimes) do
            mergeEventInto(out, offset + t, lib_table.deepCopy(seq.times[t]))
        end
        offset = offset + seq:duration()
    end
    return Sequencer:new({ times = out })
end

--- Layers sequences on a shared timeline. Events at identical times are
--- shallow-merged, later arguments winning per key.
--- Usable as `a:merge(b, c)` or `Sequencer.merge(a, b, c)`.
---@param ... Sequencer  sequences to layer; later arguments win per key at identical times
---@return Sequencer A new sequence.
function Sequencer.merge(...)
    local out = {}
    for _, seq in ipairs({ ... }) do
        for _, t in ipairs(seq.sortedTimes) do
            mergeEventInto(out, t, lib_table.deepCopy(seq.times[t]))
        end
    end
    return Sequencer:new({ times = out })
end

--- Repeats the sequence `n` times end to end.
---@param n number Repeat count (>= 1).
---@return Sequencer A new sequence.
function Sequencer:repeatN(n)
    local copies = {}
    for i = 1, n do copies[i] = self end
    return Sequencer.concat(unpack(copies))
end


-- ===========================================================================
-- Cursor (playhead)
--
-- Options, all optional and independent:
--   interp   bool|0|1  interpolate between keyframes (0/1 accepted so the
--                      same value works for Lookup, whose interp is numeric)
--   ease     EasingFn  fallback easing; per-event `_ease` takes precedence
--   curve    number    fallback Env-style curve, converted via
--                      Lookup.curveEase; per-event `_curve` takes
--                      precedence, and `_ease` beats `_curve` on one event
--   stepQueue 0|1|-1|2 report segments skipped between ticks in `crossed`:
--                      0 off, 1 forward, -1 reverse, 2 both. Burst mode --
--                      a tick is a frame and a script wants every note now,
--                      not trickled over later frames (Lookup's "stream"
--                      mode is the lagging alternative, for the UGen)
--   loop     bool      wrap time into [0, duration) forever
--   clip     bool      non-looping: emit one final frame at the end, then nil
--   oneshot  bool      stay silent until :trigger() arms a playthrough
--   resolve  bool      call function-valued payload fields to generate values
--   resolveArgs any    argument handed to those generators
--   rate     number    playback speed multiplier (default 1)
--   offset   number    subtracted from incoming time before lookup
--   copy     bool      deep-copy events out (see aliasing note on :at)
--
-- Bezier is deliberately NOT wired in here. A per-event `_bezier` control
-- point set is speculative and no caller has asked for it; Bezier reaches a
-- sequence through `Lookup:new{ bezier = ... }` directly. The omission is a
-- decision, not an oversight.
-- ===========================================================================

local Cursor = {}
Cursor.__index = Cursor

--- Creates an independent playhead over this sequence.
---@param opts? table See the option list above.
---@return table Cursor
function Sequencer:cursor(opts)
    opts = opts or {}
    local c = setmetatable({
        seq = self,
        interp = normInterp(opts.interp),
        ease = opts.ease,
        curve = opts.curve,
        stepQueue = opts.stepQueue or 0,
        loop = opts.loop or false,
        clip = opts.clip or false,
        oneshot = opts.oneshot or false,
        resolve = opts.resolve or false,
        resolveArgs = opts.resolveArgs,
        rate = opts.rate or 1,
        offset = opts.offset or 0,
        copy = opts.copy or false,
    }, Cursor)
    return c:reset()
end

--- Clears playhead state (index, loop counter, one-shot arming).
---@return table self # for chaining.
function Cursor:reset()
    self.last_idx = 1
    self.emitted_idx = nil
    self.last_cycle = nil
    self.ended = false
    self.armed = false
    self.trigger_t0 = 0
    self.trigger_scalar = 1
    self.result = {}
    -- Drop the crossing tracker too: a reset playhead must not read its
    -- pre-reset index as one enormous crossing on the next tick.
    self._crossTracker = nil
    return self
end

--- Updates options in place (e.g. to change `rate` or `loop` live).
---@param opts table  fields to overwrite on the cursor (e.g. `rate`, `loop`); `interp` is normalised to a boolean and setting `stepQueue` resets crossing tracking
---@return table self # for chaining.
function Cursor:set(opts)
    for k, v in pairs(opts) do self[k] = v end
    if opts.interp ~= nil then self.interp = normInterp(opts.interp) end
    if opts.stepQueue ~= nil then self._crossTracker = nil end
    return self
end

--- Arms a one-shot playthrough starting at time `t`: :at() plays through once,
--- then returns nil until re-triggered.
---@param t number Current time, taken as the start of the playthrough.
---@param opts? {scalar?: number, callback?: fun(seq: Sequencer, opts: table)}
---@return table self # for chaining.
function Cursor:trigger(t, opts)
    self:reset()
    self.armed = true
    self.trigger_t0 = t
    self.trigger_scalar = (opts and opts.scalar) or 1
    if opts and opts.callback then opts.callback(self.seq, opts) end
    return self
end

--- True while a one-shot playthrough armed by :trigger() is still running.
---@return boolean
function Cursor:isPlaying()
    return self.armed
end

--- Reads the sequence at time `t`.
---
--- Returns nil when there is nothing to emit (before the first event, after a
--- clipped or one-shot sequence finished, or `oneshot` with nothing armed),
--- otherwise a result table:
---   idx      number   1-based index of the active event
---   event    any      the event payload, always unwrapped
---   phase    number   position within the segment (raw, may exceed 1 in gaps)
---   changed  boolean  true on the tick the active index changed -- use this
---                     for discrete triggers instead of tracking idx yourself
---   wrapped  boolean  true on the tick a loop wrapped around
---   t        number   the sequence-local time actually used
---   delta    number   width of the active segment in time units (its `_dur`,
---                     else the gap to the next event, else 0)
---   relPhase number   `phase` clamped to 0..1. `phase` itself stays RAW and
---                     may exceed 1 in a gap -- existing callers depend on
---                     that, so it is not clamped in place
---   crossed  array    with `stepQueue` set, the event indices stepped OVER
---                     since the previous tick, in order and excluding `idx`
---                     itself; empty on a one-segment advance. A reused
---                     table -- read it before the next :at()
---
--- Aliasing: the result table is reused between calls, and with the default
--- options `event` is a live reference into the sequence's own data. Read it
--- before the next :at(), and pass `copy = true` (or `interp`/`resolve`, which
--- build fresh tables anyway) if you need to hold onto or mutate it.
---@param t number  wall time; converted to sequence time as `(t - offset) * rate`
---@return table|nil
function Cursor:at(t)
    local seq = self.seq
    local n = #seq.sortedTimes
    if n == 0 then return nil end

    local dur = seq:duration()

    -- Wall time -> sequence-local time.
    local lt
    if self.armed then
        lt = ((t - self.trigger_t0) * self.rate) / self.trigger_scalar
        if lt > dur then
            self.armed = false
            self.emitted_idx = nil
            return nil
        end
    elseif self.oneshot then
        return nil -- armed-only mode: nothing to emit until :trigger() fires
    else
        lt = (t - self.offset) * self.rate
    end

    local wrapped = false
    if self.loop and dur > 0 then
        local cycle = math.floor(lt / dur)
        lt = lt - (cycle * dur)
        if self.last_cycle ~= nil and cycle ~= self.last_cycle then
            wrapped = true
            self.last_idx = 1
            self.emitted_idx = nil
        end
        self.last_cycle = cycle
    elseif self.clip and lt > dur then
        -- Emit one final frame at the end boundary, then stop.
        if self.ended then return nil end
        self.ended = true
        lt = dur
    end

    if lt < seq.sortedTimes[1] then
        self.emitted_idx = nil
        return nil
    end

    -- O(1) amortized walk from wherever we were. Clamped first because the
    -- sequence may have been edited since the last read.
    local idx = self.last_idx
    if idx > n then idx = n elseif idx < 1 then idx = 1 end
    while idx < n and lt >= seq.sortedTimes[idx + 1] do idx = idx + 1 end
    while idx > 1 and lt < seq.sortedTimes[idx] do idx = idx - 1 end
    self.last_idx = idx

    local event, phase = readAt(seq, idx, lt, self)

    local changed = (idx ~= self.emitted_idx) or wrapped
    self.emitted_idx = idx

    local r = self.result
    r.idx = idx
    r.event = event
    r.phase = phase
    r.changed = changed
    r.wrapped = wrapped
    r.t = lt
    r.delta = segWidth(seq, idx)
    r.relPhase = phase < 0 and 0 or (phase > 1 and 1 or phase)
    r.crossed = self:_crossings(idx)
    return r
end

--- Indices stepped over since the previous tick, or nil when `stepQueue` is
--- off. Delegates to a bare `Lookup` in BURST mode -- reusing the UGen's own
--- admission rule (direction filter included) rather than restating it here,
--- which is the whole point of `Lookup` being a standalone module. Burst
--- rather than stream because a cursor tick is a frame: a script wants every
--- skipped note now, not trickled out over later frames.
---@param idx number  index of the event the cursor has landed on
---@return table|nil
function Cursor:_crossings(idx)
    local sq = tonumber(self.stepQueue) or 0
    if sq == 0 then return nil end
    local lk = self._crossTracker
    if lk == nil then
        lk = Lookup:new{ interp = 0, stepQueue = sq, queueMode = "burst" }
        self._crossTracker = lk
    end
    return lk:crossings(idx)
end

--- Creates a voice tracker over this sequence: member lifetimes as
--- 1 = new / 0 = sustaining / -1 = ended, with per-voice phase and a `data`
--- stash. A Cursor reports which EVENT is active; an event is a simultaneity
--- whose members carry their own durations, so lifetime is a member-level
--- fact a Cursor cannot represent. See lib/Voices.lua for the full argument.
---
--- The field names it reads (`events`, `duration`, `endTime`) belong to one
--- exporter, not to this container, so they stay options there rather than
--- becoming Sequencer vocabulary.
---@param opts? VoicesOpts
---@return Voices
function Sequencer:voices(opts)
    return Voices:new(self, opts)
end

Sequencer.Cursor = Cursor
Sequencer.Lookup = Lookup
Sequencer.Voices = Voices


-- ===========================================================================
-- SC bridge
--
-- toXY samples this sequence into the same breakpoint shape sc_lib.phrase{}
-- accepts, so a phrase composed with the combinators above can drive a real
-- envelope: sc_lib.phrase(mySeq:toXY("freq")). See docs/sc-sequencing-plan.md
-- item 5 for the design discussion and what this deliberately does not do
-- (no loop option -- always one cycle; regenerate per trigger for variation).
-- ===========================================================================

-- A pool slot is 128 frames (ServerFramework.scd `makeEnvBufPool`'s bufSize
-- default) and Phrase:expand appends one terminator point whenever the last x
-- is < 1.0 -- which a toXY output always is, ending exactly at phase 1.0.
-- Sequencer.lua takes no dependency on lib.sc (see design doc point 3), so
-- this mirrors that number rather than importing it.
local POOL_SLOT_FRAMES = 128

--- Samples this sequence's `key` field into plain breakpoint arrays ready for
--- `sc_lib.phrase{}` -- e.g. `sc_lib.phrase(mySeq:toXY("freq"))`.
---
--- `n` omitted (the common case): one breakpoint per EVENT, at its own native
--- time -- exact for linear playback, which is PhraseLib's default, since
--- resampling a piecewise-linear curve onto a finer grid only adds points ON
--- the same straight segments. `n` given: `n` evenly-spaced phase points
--- across one full cycle instead, needed only when a per-segment `_ease` (or
--- opts.ease) wants extra points baked in to approximate a curve -- the
--- server only ever interpolates linearly between whatever breakpoints it's
--- given, same as Phrase:resample does for a hand-authored envelope.
---@param key string  The event field to sample. Must be numeric at every
---       point :at() would return non-nil for, or this errors naming the
---       key and the offending phase rather than writing NaN/0 silently.
---@param n? number  Breakpoint count, >= 2, overriding the default of one
---       per event. Kept under the pool buffer's 128-frame ceiling
---       (Phrase:expand adds one terminator point).
---@param opts? {ease?: EasingFn}
---@return {x: number[], y: number[]}
function Sequencer:toXY(key, n, opts)
    assert(type(key) == 'string', "Sequencer:toXY needs a key, got " .. tostring(key))
    local dur = self:duration()
    assert(dur > 0, "Sequencer:toXY: sequence has zero duration, nothing to sample")

    local native = (n == nil)
    if native then n = self:length() end

    assert(type(n) == 'number' and n >= 2, native
        and ("Sequencer:toXY needs at least 2 events to sample without an explicit n, got "
            .. tostring(n) .. " event(s)")
        or ("Sequencer:toXY needs n >= 2, got " .. tostring(n)))
    assert(n + 1 <= POOL_SLOT_FRAMES,
        ("Sequencer:toXY: n=%d (+1 terminator) exceeds the %d-frame pool slot ceiling")
            :format(n, POOL_SLOT_FRAMES))

    local cur = self:cursor{ interp = true, ease = opts and opts.ease }
    local x, y = {}, {}
    for i = 1, n do
        local t = native and self.sortedTimes[i] or (((i - 1) / (n - 1)) * dur)
        local phase = t / dur
        local r = cur:at(t)
        local v = r and r.event and r.event[key]
        assert(type(v) == 'number',
            ("Sequencer:toXY: %q is not a number at phase %.3f (got %s)")
                :format(key, phase, r and r.event and type(r.event[key]) or "nil event"))
        x[i], y[i] = phase, v
    end
    return { x = x, y = y }
end


-- ===========================================================================
-- Phrase language
--
-- Pure functions of (phrase, langDef): a phrase string is read by phase or
-- index, and each character maps to a function generating an event. "Lang"
-- names the langDef these need -- without one this is just a Sequencer, so
-- the qualifier stays even now that "phrase" elsewhere in this codebase
-- (sc_lib.phrase{}, PhraseLib, toXY's output) means a timed envelope instead.
-- Renamed from phraseLangLookup/phraseLangLookupIDX to phraseLookup/
-- phraseLookupIDX on 2026-07-25, then back on 2026-08-26 once that collision
-- with the envelope sense of "phrase" was noticed -- see CHANGELOG.md.
-- ===========================================================================

--- Looks up a character in a phrase by phase (0-1).
---@param phase number  position along `phrase`, 0..1
---@param phrase string
---@param langDef table Map of character -> fun(args): event. `default` catches misses.
---@param args any Passed to the generating function.
---@return {event: any, char: string, phase: number, idx: number} | {err: string}
function Sequencer.phraseLangLookup(phase, phrase, langDef, args)
    local len = string.len(phrase)
    if len == 0 then return { err = "?" } end

    local ph = 1 + (phase * len)
    local char_idx = math.floor(ph)
    -- Clamp so phase == 1.0 lands on the last character rather than past the end.
    if char_idx > len then char_idx = len elseif char_idx < 1 then char_idx = 1 end

    local char = phrase:sub(char_idx, char_idx)
    local case = langDef[char] or langDef.default
    if case then
        return { event = case(args), char = char, phase = ph - char_idx, idx = char_idx }
    end

    return { err = "?" }
end

--- Looks up a character in a phrase by index (1-based, wraps around).
---@param idx number  character index, 1-based, wrapping around the length of `phrase`
---@param phrase string
---@param langDef table  map of character to `fun(args): event`; `default` handles characters with no entry
---@param args any  passed to the generating function
---@return {event: any, char: string, idx: number} | {err: string}
function Sequencer.phraseLangLookupIDX(idx, phrase, langDef, args)
    local len = string.len(phrase)
    if len == 0 then return { err = "?" } end

    local char_idx = 1 + ((idx - 1) % len)
    local char = phrase:sub(char_idx, char_idx)
    local case = langDef[char] or langDef.default
    if case then
        return { event = case(args), char = char, idx = char_idx }
    end

    return { err = "?" }
end


return Sequencer
