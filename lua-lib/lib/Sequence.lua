-- File: lib/Sequence.lua
-- Time-keyed segments: build them, compose them, read them.
--
-- MODEL
--
--   A Sequence is *data*: segments stored by time, plus a sorted index, plus a
--   few reader settings (loop, interp, ease, curve). seq:at(t) is a pure read:
--   the same t always gives the same answer. The only object with memory is the
--   Tracker (lib/Tracker.lua, made with seq:tracker{}), which reports events as
--   they start, sustain and end. See docs/sequence-redesign-plan.md.
--
-- KEYS THE LIBRARY READS (inside a segment, or an event inside `_events`)
--
--   _dur     how long the table it is written in lasts
--   _ease    segment: easing function of the interpolation to the next segment
--   _curve   segment: Env-style curve number for the same (_ease wins)
--   _events  segment: list of events when a segment holds more than one
--
--   Every other key is yours. Sequence.payload(t) copies a table without the
--   underscore keys.
--
-- QUICK START
--
--   local pat = Sequence.steps(0.1, { { note = 60 }, 0.1, { note = 67 }, false })
--   pat:set{ loop = true }
--   local seg, relPhase, phase = pat:at(cueTime)
--   local tracker = pat:tracker{}
--   for _, e in ipairs(tracker:at(cueTime)) do
--       if e.state == 1 then play(e.data.note, e.dur) end
--   end

local lib_table = require("lib.table")
local lib_vector = require("lib.vector")
local Lookup = require("lib.Lookup")

---@class Sequence
---@field segments table<number, any>  segment at each time
---@field sortedTimes number[]
---@field loop boolean|number|nil
---@field interp boolean|number|nil
---@field ease fun(p: number): number|nil
---@field curve number|nil
local Sequence = {}
Sequence.__index = Sequence

local META_PREFIX = "_"
local SETTING_KEYS = { "loop", "interp", "ease", "curve" }


-- ===========================================================================
-- Helpers
-- ===========================================================================

--- True if `k` is a library key (starts with "_") rather than payload.
---@param k any
---@return boolean
function Sequence.isMeta(k)
    return type(k) == 'string' and k:sub(1, 1) == META_PREFIX
end

--- Copies a table without its underscore keys (e.g. to splat out as OSC).
---@param t table
---@return table
function Sequence.payload(t)
    local out = {}
    if type(t) ~= 'table' then return out end
    for k, v in pairs(t) do
        if not Sequence.isMeta(k) then out[k] = v end
    end
    return out
end

--- Copy of `tbl` with each function-valued non-underscore field replaced by
--- fn(args). Underscore keys are copied as they are, never called. Nested
--- tables are resolved recursively.
---@param tbl table
---@param args any
---@return table
function Sequence.resolve(tbl, args)
    local out = {}
    for k, v in pairs(tbl) do
        if Sequence.isMeta(k) then
            out[k] = v
        elseif type(v) == 'function' then
            out[k] = v(args)
        elseif type(v) == 'table' then
            out[k] = Sequence.resolve(v, args)
        else
            out[k] = v
        end
    end
    return out
end

--- Time keys are floats, so combinator arithmetic leaves dust (0.8 - 0.7 - 0.1
--- is -1.1e-16, not 0). Snapping to nanoseconds keeps keys clean and lets
--- abutting segments collide (and merge) as intended.
local TIME_SNAP = 1e9
local function snapTime(t)
    return math.floor(t * TIME_SNAP + 0.5) / TIME_SNAP
end

--- Shallow-merges `seg` into whatever already sits at `t` (later keys win).
local function mergeInto(out, t, seg)
    t = snapTime(t)
    local existing = out[t]
    if existing == nil then
        out[t] = seg
    elseif type(existing) == 'table' and type(seg) == 'table' then
        for k, v in pairs(seg) do existing[k] = v end
    else
        out[t] = seg
    end
end

local function sortedKeys(t)
    local a = {}
    for n in pairs(t) do
        if type(n) == 'number' then a[#a + 1] = n end
    end
    table.sort(a)
    return a
end

--- Index of the segment at or just before `t`; nil if `t` precedes the first.
local function findIndex(sorted, t)
    local n = #sorted
    if n == 0 or t < sorted[1] then return nil end
    local lo, hi = 1, n
    while lo < hi do
        local mid = math.floor((lo + hi + 1) / 2)
        if sorted[mid] <= t then lo = mid else hi = mid - 1 end
    end
    return lo
end

local function clamp01(x)
    if x < 0 then return 0 end
    if x > 1 then return 1 end
    return x
end

--- `interp` accepts booleans and 0/1 (Lookup's interp is numeric). 0 is truthy
--- in Lua, so a bare `if interp` would read 0 as "interpolate".
local function normInterp(v)
    if v == nil then return false end
    if type(v) == "number" then return v ~= 0 end
    return not not v
end

-- Curve numbers become easing functions through Lookup.curveEase; memoized
-- because curveEase builds a fresh closure per call.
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

local function segDur(seg)
    if type(seg) == 'table' and type(seg._dur) == 'number' then return seg._dur end
    return nil
end

local function reindex(seq)
    seq.sortedTimes = sortedKeys(seq.segments)
    lib_vector.setMetatable(seq.segments)
    return seq
end

--- Internal constructor. `segments` is used as given (not copied).
local function build(segments, settings)
    local seq = setmetatable({ segments = segments or {}, sortedTimes = {} }, Sequence)
    if settings then
        for _, k in ipairs(SETTING_KEYS) do seq[k] = settings[k] end
    end
    return reindex(seq)
end

--- A new sequence over `segments` carrying `src`'s settings.
local function derive(src, segments) return build(segments, src) end


-- ===========================================================================
-- Construction
-- ===========================================================================

--- Lays segments end to end. A table is a segment (it lasts its own `_dur` if
--- written, else `dur`; the result carries that `_dur`), a number is a rest of
--- that length, `false` is a rest of `dur`. Use `false`, not nil (nil ends the list).
---
---   Sequence.steps(0.25, { { note = 60 }, { note = 64, _dur = 0.5 }, 0.125, false })
---@param dur number default length, positive
---@param list (table|number|false)[]
---@return Sequence
function Sequence.steps(dur, list)
    assert(type(dur) == 'number' and dur > 0,
        "Sequence.steps expects a positive dur, got " .. tostring(dur))
    local segments = {}
    local t = 0
    for _, entry in ipairs(list) do
        if type(entry) == 'number' then
            t = t + entry
        elseif type(entry) == 'table' then
            local copy = {}
            for k, v in pairs(entry) do copy[k] = v end
            if type(copy._dur) ~= 'number' then copy._dur = dur end
            mergeInto(segments, t, copy)
            t = t + copy._dur
        else
            t = t + dur
        end
    end
    return build(segments)
end

--- A sequence from a table keyed by time: `{ [0] = segA, [0.5] = segB }`.
--- The segment tables are kept as given; the keys are copied.
---@param tbl table<number, any>
---@return Sequence
function Sequence.times(tbl)
    local segments = {}
    for t, seg in pairs(tbl or {}) do
        if type(t) == 'number' then mergeInto(segments, t, seg) end
    end
    return build(segments)
end


-- ===========================================================================
-- Settings, editing, queries
-- ===========================================================================

--- Sets reader settings: loop (true | number | false), interp, ease, curve.
--- Keys not present in `opts` are left alone.
---@return Sequence self
function Sequence:set(opts)
    for _, k in ipairs(SETTING_KEYS) do
        if opts[k] ~= nil then self[k] = opts[k] end
    end
    return self
end

--- Sets (or replaces) the segment at `t`. A tracker needs :rebuild() after.
---@return Sequence self
function Sequence:setSegment(t, segment)
    self.segments[snapTime(t)] = segment
    return reindex(self)
end

---@return Sequence self
function Sequence:removeSegment(t)
    self.segments[snapTime(t)] = nil
    return reindex(self)
end

--- Number of segments.
---@return number
function Sequence:length()
    return #self.sortedTimes
end

--- Largest segment time plus that segment's `_dur`; 0 for an empty sequence.
---@return number
function Sequence:duration()
    local n = #self.sortedTimes
    if n == 0 then return 0 end
    local t = self.sortedTimes[n]
    return t + (segDur(self.segments[t]) or 0)
end

--- A Tracker over this sequence. See lib/Tracker.lua.
---@param opts? {loop?: boolean|number, catchUp?: boolean|number, span?: function}
function Sequence:tracker(opts)
    return require("lib.Tracker").new(self, opts)
end


-- ===========================================================================
-- Reading
-- ===========================================================================

--- Pure read at time `t`.
---
--- Returns segment, relPhase, phase:
---   segment   the segment at t (a fresh interpolated table when interp is on;
---             otherwise the sequence's own table, not a copy)
---   relPhase  0..1 through that segment. A segment lasts until the next one,
---             or its `_dur` if that is shorter (it holds 1 in a gap). A last
---             segment with no `_dur` is a point: 1 at and after its time.
---   phase     0..1 through the whole sequence (through the loop length when
---             loop is a number)
--- Before the first segment: first segment, 0, 0. Past the end (loop off):
--- last segment, 1, 1. An empty sequence gives nil, 0, 0.
---
--- `opts` takes the keys of :set and replaces those settings for this read only.
---@param t number
---@param opts? {loop?: boolean|number, interp?: boolean|number, ease?: function|false, curve?: number|false}
---@return any segment, number relPhase, number phase
function Sequence:at(t, opts)
    local sorted = self.sortedTimes
    local n = #sorted
    if n == 0 then return nil, 0, 0 end

    local function setting(k)
        if opts and opts[k] ~= nil then return opts[k] end
        return self[k]
    end

    -- Loop: wrap t by plain modulo.
    local loop = setting("loop")
    local span = self:duration()
    if loop then
        local len = (type(loop) == 'number') and loop or span
        if len > 0 then
            t = t - math.floor(t / len) * len
            span = len
        end
    end

    local phase
    if span > 0 then
        phase = clamp01(t / span)
    else
        phase = (t >= sorted[1]) and 1 or 0
    end

    local idx = findIndex(sorted, t) or 1
    local t0 = sorted[idx]
    local seg = self.segments[t0]
    local nextT = sorted[idx + 1]

    local width = segDur(seg)
    if nextT and (width == nil or nextT - t0 < width) then width = nextT - t0 end

    local relPhase
    if t < t0 then
        relPhase = 0
    elseif width == nil or width <= 0 then
        relPhase = 1
    else
        relPhase = clamp01((t - t0) / width)
    end

    if not normInterp(setting("interp")) or type(seg) ~= 'table' or nextT == nil then
        if normInterp(setting("interp")) and type(seg) == 'table' then
            return lib_table.deepCopy(seg), relPhase, phase
        end
        return seg, relPhase, phase
    end

    -- Interpolate from this segment to the next across the gap between them.
    local ph = clamp01((t - t0) / (nextT - t0))
    local ease = setting("ease")
    local curve = setting("curve")
    local fn = (type(seg._ease) == 'function') and seg._ease
        or easeForCurve(seg._curve)
        or (type(ease) == 'function' and ease)
        or easeForCurve(curve)
    local eased = fn and fn(ph) or ph

    local out = lib_vector.interpolate(lib_table.deepCopy(seg), self.segments[nextT], eased)
    for k, v in pairs(seg) do          -- library keys come from this segment, not a blend
        if Sequence.isMeta(k) then out[k] = v end
    end
    return out, relPhase, phase
end


-- ===========================================================================
-- Combinators
--
-- All pure: they deep-copy segments and return a NEW Sequence carrying this
-- one's settings, leaving the receiver untouched.
-- ===========================================================================

--- Offsets every segment in time. dt may be negative.
function Sequence:shift(dt)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        mergeInto(out, t + dt, lib_table.deepCopy(self.segments[t]))
    end
    return derive(self, out)
end

--- Stretches (>1) or compresses (<1) time. Scales `_dur` too, including on
--- events inside `_events`.
function Sequence:scale(factor)
    assert(type(factor) == 'number' and factor > 0,
        "Sequence:scale expects a positive number, got " .. tostring(factor))
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local seg = lib_table.deepCopy(self.segments[t])
        if type(seg) == 'table' then
            if type(seg._dur) == 'number' then seg._dur = seg._dur * factor end
            if type(seg._events) == 'table' then
                for _, ev in ipairs(seg._events) do
                    if type(ev) == 'table' and type(ev._dur) == 'number' then
                        ev._dur = ev._dur * factor
                    end
                end
            end
        end
        mergeInto(out, t * factor, seg)
    end
    return derive(self, out)
end

--- Transforms each segment. Return nil from `fn` to drop it.
---@param fn fun(segment: any, t: number): any
function Sequence:map(fn)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local seg = fn(lib_table.deepCopy(self.segments[t]), t)
        if seg ~= nil then mergeInto(out, t, seg) end
    end
    return derive(self, out)
end

--- Remaps times. `fn` returns a new time (nil drops it). Segments landing on
--- the same time are shallow-merged.
---@param fn fun(t: number, segment: any, idx: number): number|nil
function Sequence:mapTimes(fn)
    local out = {}
    for i, t in ipairs(self.sortedTimes) do
        local seg = self.segments[t]
        local nt = fn(t, seg, i)
        if type(nt) == 'number' then mergeInto(out, nt, lib_table.deepCopy(seg)) end
    end
    return derive(self, out)
end

--- Keeps only segments for which `fn` is truthy.
---@param fn fun(segment: any, t: number): boolean
function Sequence:filter(fn)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local seg = self.segments[t]
        if fn(seg, t) then mergeInto(out, t, lib_table.deepCopy(seg)) end
    end
    return derive(self, out)
end

--- Segments in the half-open window [t0, t1). Times stay absolute; chain
--- :shift(-t0) to rebase to zero.
function Sequence:slice(t0, t1)
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        if t >= t0 and t < t1 then mergeInto(out, t, lib_table.deepCopy(self.segments[t])) end
    end
    return derive(self, out)
end

--- Mirrors the sequence in time about its duration. A segment occupying
--- [t, t+_dur) lands at [D-t-_dur, D-t).
function Sequence:reverse()
    local dur = self:duration()
    local out = {}
    for _, t in ipairs(self.sortedTimes) do
        local seg = lib_table.deepCopy(self.segments[t])
        mergeInto(out, dur - t - (segDur(seg) or 0), seg)
    end
    return derive(self, out)
end

--- Back to back, each offset by the running total duration(). The first
--- sequence's settings win. Without `_dur` a sequence ends on its last segment,
--- so the next one's first segment lands on top of it and they merge.
---@param ... Sequence
function Sequence.concat(...)
    local seqs = { ... }
    local out, offset = {}, 0
    for _, seq in ipairs(seqs) do
        for _, t in ipairs(seq.sortedTimes) do
            mergeInto(out, offset + t, lib_table.deepCopy(seq.segments[t]))
        end
        offset = offset + seq:duration()
    end
    return derive(seqs[1], out)
end

--- Layers sequences on a shared timeline. Segments at identical times are
--- shallow-merged, later arguments winning per key. The first sequence's
--- settings win.
---@param ... Sequence
function Sequence.merge(...)
    local seqs = { ... }
    local out = {}
    for _, seq in ipairs(seqs) do
        for _, t in ipairs(seq.sortedTimes) do
            mergeInto(out, t, lib_table.deepCopy(seq.segments[t]))
        end
    end
    return derive(seqs[1], out)
end

--- Repeats the sequence `n` times end to end.
function Sequence:repeatN(n)
    local copies = {}
    for i = 1, n do copies[i] = self end
    ---@diagnostic disable-next-line: deprecated -- LuaJIT: unpack is the global
    return Sequence.concat(unpack(copies))
end


-- ===========================================================================
-- SC bridge
-- ===========================================================================

-- A pool slot is 128 frames (ServerFramework.scd `makeEnvBufPool`) and
-- Phrase:expand appends one terminator point; mirrored here rather than
-- importing lib.sc.
local POOL_SLOT_FRAMES = 128

--- Samples this sequence's `key` field into breakpoint arrays for
--- `sc_lib.phrase{}`: `sc_lib.phrase(mySeq:toXY("freq"))`.
---
--- `n` omitted: one breakpoint per segment at its own time, no interpolation
--- (the server interpolates). `n` given: `n` evenly spaced points over one
--- cycle, read through seq:at(t, { interp = true, loop = false, ease = opts.ease }).
---@param key string
---@param n? number >= 2
---@param opts? {ease?: function}
---@return {x: number[], y: number[]}
function Sequence:toXY(key, n, opts)
    assert(type(key) == 'string', "Sequence:toXY needs a key, got " .. tostring(key))
    local dur = self:duration()
    assert(dur > 0, "Sequence:toXY: sequence has zero duration, nothing to sample")

    local native = (n == nil)
    if native then n = self:length() end

    assert(type(n) == 'number' and n >= 2, native
        and ("Sequence:toXY needs at least 2 segments to sample without an explicit n, got "
            .. tostring(n) .. " segment(s)")
        or ("Sequence:toXY needs n >= 2, got " .. tostring(n)))
    assert(n + 1 <= POOL_SLOT_FRAMES,
        ("Sequence:toXY: n=%d (+1 terminator) exceeds the %d-frame pool slot ceiling")
            :format(n, POOL_SLOT_FRAMES))

    local readOpts = { interp = true, loop = false, ease = (opts and opts.ease) or false, curve = false }
    local x, y = {}, {}
    for i = 1, n do
        local t = native and self.sortedTimes[i] or (((i - 1) / (n - 1)) * dur)
        local seg
        if native then seg = self.segments[t] else seg = self:at(t, readOpts) end
        local v = type(seg) == 'table' and seg[key] or nil
        assert(type(v) == 'number',
            ("Sequence:toXY: %q is not a number at phase %.3f (got %s)")
                :format(key, t / dur, type(seg) == 'table' and type(seg[key]) or "non-table segment"))
        x[i], y[i] = t / dur, v
    end
    return { x = x, y = y }
end


return Sequence
