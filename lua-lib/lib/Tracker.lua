-- File: lib/Tracker.lua
-- The one object with memory: follows a Sequence and reports each event as it
-- starts, sustains and ends. Made with seq:tracker{}; see
-- docs/sequence-redesign-plan.md for the agreed behaviour.
--
--   local tracker = seq:tracker{ catchUp = 0.5 }
--   -- in update(), with a time that keeps growing (loops need no modulo):
--   for _, e in ipairs(tracker:at(cueTime)) do
--       if e.state == 1 then e.stash.id = play(e.data, e.dur)
--       elseif e.state == -1 then stop(e.stash.id) end
--   end
--
-- Each event: state (1 new, 0 sustaining, -1 ended), t0, t1, dur (= t1 - t0),
-- phase (0..1 through the event; a point has phase 1), data (the event's own
-- table in the sequence), stash (a fresh {} at the start, the same table for
-- the event's whole life). One event object lives for one sounding: the same
-- object on every tick of it, a new object for the next loop cycle.
--
-- Options (seq:tracker{...}):
--   loop       true | number | false  loop length (default: the sequence's own)
--   catchUp    true | false | number  how late a missed event is still reported
--   span       function               custom span, (event, t0, segment) -> t0, t1
--   eventWrap  "cut" | "lv"         what a loop wrap does to sounding events.
--                "cut" (default): every sounding event gets -1 at the wrap and an
--                event running past the loop length is clipped to it.
--                "lv" (laissez vibrer): an event keeps its written span across the wrap and ends
--                partway into the next cycle by the ordinary rule; nothing is
--                clipped. If it starts again while the old one rings, they are
--                two separate event objects.
--   backward   "reset" | "error"      a tick earlier than the last one.
--                "reset" (default): everything sounding ends (-1, in the same
--                list), then the tracker acts as reset(t).
--                "error": raises and changes no state. Equal ticks are not
--                backward. reset(t) itself is explicit, never subject to this.
--                ("reverse" is planned as a later step; for now it is an error.)
--
-- Spans are computed once, at creation and in :rebuild(); a tick never reads
-- `_dur`. Time is sequence time: the tracker does no rate or offset conversion.

local Tracker = {}
Tracker.__index = Tracker

local function clamp01(x)
    if x < 0 then return 0 end
    if x > 1 then return 1 end
    return x
end

local function phaseOf(t0, t1, p)
    if t1 <= t0 then return 1 end
    return clamp01((p - t0) / (t1 - t0))
end

--- Default span: the event's own written `_dur`, else its segment's written
--- `_dur`, else a point. Never the gap to the next segment.
local function defaultSpan(event, t0, segment)
    local d
    if type(event) == 'table' and type(event._dur) == 'number' then
        d = event._dur
    elseif type(segment) == 'table' and type(segment._dur) == 'number' then
        d = segment._dur
    end
    return t0, t0 + (d or 0)
end

--- Creates a tracker. Use seq:tracker(opts).
---@param seq table a Sequence
---@param opts? {loop?: boolean|number, catchUp?: boolean|number, span?: function, eventWrap?: "cut"|"lv", backward?: "reset"|"error"}
function Tracker.new(seq, opts)
    opts = opts or {}
    local self = setmetatable({}, Tracker)
    self.seq = seq
    self.loopOpt = opts.loop                 -- nil: follow the sequence's loop, read live
    self.span = opts.span or defaultSpan
    self.eventWrap = opts.eventWrap == nil and "cut" or opts.eventWrap
    if self.eventWrap ~= "cut" and self.eventWrap ~= "lv" then
        error("eventWrap must be \"cut\" or \"lv\"")
    end
    -- "reverse" is planned (a later step); not implemented, so it is an error now.
    self.backward = opts.backward == nil and "reset" or opts.backward
    if self.backward ~= "reset" and self.backward ~= "error" then
        error("backward must be \"reset\" or \"error\"")
    end
    local c = opts.catchUp
    if c == nil or c == true then self.limit = math.huge
    elseif c == false then self.limit = 0
    else self.limit = c end
    self.sounding = {}                       -- records, in the order they started
    self:rebuild()
    self:reset()
    return self
end

-- ---------------------------------------------------------------------------
-- Build
-- ---------------------------------------------------------------------------

local function buildEntries(self)
    local seq = self.seq
    local entries, n = {}, 0
    for _, st in ipairs(seq.sortedTimes) do
        local segment = seq.segments[st]
        local list = (type(segment) == 'table' and type(segment._events) == 'table')
            and segment._events or { segment }
        for _, event in ipairs(list) do
            local t0, t1 = self.span(event, st, segment)
            t0 = t0 or st
            if t1 == nil or t1 < t0 then t1 = t0 end
            n = n + 1
            entries[n] = { t0 = t0, t1 = t1, data = event, segT = st, order = n }
        end
    end
    table.sort(entries, function(a, b)
        if a.t0 ~= b.t0 then return a.t0 < b.t0 end
        return a.order < b.order
    end)
    return entries
end

--- Recomputes every span after the sequence was edited. Events sounding now
--- stay sounding with their spans recomputed if their data is still in the
--- sequence (same table, same segment time); the rest are ended on the next
--- tick (state -1), so a cue still gets the -1 it needs to free them.
function Tracker:rebuild()
    local entries = buildEntries(self)
    self.entries = entries
    for _, r in ipairs(self.sounding) do
        local found
        for _, e in ipairs(entries) do
            if rawequal(e.data, r.ev.data) and e.segT == r.segT then found = e; break end
        end
        if found then
            r.t1, r.tEnd = found.t1, found.t1
            r.ev.t0, r.ev.t1, r.ev.dur = found.t0, found.t1, found.t1 - found.t0
        else
            r.tEnd = -math.huge              -- gone: ends on the next tick
        end
    end
    return self
end

-- ---------------------------------------------------------------------------
-- Position
-- ---------------------------------------------------------------------------

--- Loop length now, or nil. Read live so seq:set{ loop = 6.5 } takes effect.
function Tracker:_liveLength()
    local lv = self.loopOpt
    if lv == nil then lv = self.seq.loop end
    local len
    if lv == true then len = self.seq:duration()
    elseif type(lv) == 'number' then len = lv end
    if len and len > 0 then return len end
    return nil
end

--- Puts the tracker at unwrapped time `t`: nothing is reported or dropped here.
function Tracker:_setPosition(t)
    local L = self:_liveLength()
    local cs = 0
    if L and t >= L then cs = math.floor(t / L) * L end
    self.length = L
    self.cycleStart = cs
    self.lastU = t
    self.pos = t - cs
    self.prev = t - cs
    self.incl = true                         -- the reset point itself is included
    self.underway = true                     -- and so are events already under way
end

--- Now at `t` (default: the start of the sequence), nothing sounding, nothing
--- reported. Call allOff() first if the dropped events need their -1.
function Tracker:reset(t)
    self.sounding = {}
    if t == nil then
        local first = self.seq.sortedTimes[1]
        t = (first ~= nil and first < 0) and first or 0
    end
    self:_setPosition(t)
    return self
end

-- ---------------------------------------------------------------------------
-- Tick
-- ---------------------------------------------------------------------------

local function newRecord(self, e, base, u, clip)
    local tEnd = (clip and clip < e.t1) and clip or e.t1
    local p = u - base
    local ev = {
        state = 1, t0 = e.t0, t1 = e.t1, dur = e.t1 - e.t0,
        phase = phaseOf(e.t0, e.t1, p), data = e.data, stash = {},
    }
    return { ev = ev, base = base, t1 = e.t1, tEnd = tEnd, segT = e.segT }
end

--- Collects events starting in the window from `a` to `b` (position space, one
--- cycle whose start is `base`) into `out`. `incl`: include t0 == a. `underway`:
--- also events with t0 < a < t1. `exclHi`: b itself is outside the window
--- (a tail ending at the loop point). `clip`: events end no later than this.
--- An event is reported iff (position - end) <= limit, where position is this
--- tick's time in that cycle: events not yet ended always, ended ones per catchUp.
function Tracker:_scan(a, b, incl, underway, exclHi, base, clip, u, out)
    local es = self.entries
    local limit = self.limit
    local p = u - base
    local function consider(e)
        local tEnd = (clip and clip < e.t1) and clip or e.t1
        if p - tEnd <= limit then out[#out + 1] = newRecord(self, e, base, u, clip) end
    end
    if underway then
        for i = 1, #es do
            local e = es[i]
            if e.t0 >= a then break end
            if e.t1 > a then consider(e) end
        end
    end
    -- first entry with t0 > a (or >= a when inclusive)
    local lo, hi = 1, #es + 1
    while lo < hi do
        local mid = math.floor((lo + hi) / 2)
        local t0 = es[mid].t0
        if t0 > a or (incl and t0 == a) then hi = mid else lo = mid + 1 end
    end
    for i = lo, #es do
        local e = es[i]
        if e.t0 > b or (exclHi and e.t0 >= b) then break end
        consider(e)
    end
end

--- One tick. `t` is sequence time (growing, if the tracker loops).
---@param t number
---@return table[] events: ended (-1), then sustaining (0), then new (1)
function Tracker:at(t)
    local ended, sustaining, new = {}, {}, {}
    local old = self.sounding
    local u = t

    -- A tick earlier than the last one is a reset to that time (or an error).
    if self.lastU ~= nil and u < self.lastU then
        if self.backward == "error" then
            error(("Tracker: tick %g is earlier than the last tick %g (backward = \"error\")")
                :format(u, self.lastU))
        end
        for _, r in ipairs(old) do
            r.ev.state = -1
            ended[#ended + 1] = r.ev
        end
        old = {}
        self:_setPosition(u)
    end

    local cs = self.cycleStart
    local pos = u - cs

    -- Loop length: a change waits for the next cycle boundary, unless looping
    -- starts or stops, or the new length is already behind the position.
    local live = self:_liveLength()
    if self.length == nil or live == nil or live < pos then self.length = live end

    local wrapped, wrapLen = false, nil
    local lv = self.eventWrap == "lv"
    local L = self.length
    if L and pos >= L then
        wrapped, wrapLen = true, L
        -- tail of the cycle that held the previous tick, up to the loop end
        self:_scan(self.prev, L, self.incl, self.underway, true, cs,
            (not lv) and L or nil, u, new)
        -- jump to the current cycle (skipped whole cycles are not replayed)
        cs = cs + math.floor(pos / L) * L
        self.length = live                   -- boundary: the new length takes over
        L = live
        while L and u - cs >= L do cs = cs + math.floor((u - cs) / L) * L end
        pos = u - cs
        if pos < 0 then pos = 0 end
        self.cycleStart = cs
        self.prev, self.incl, self.underway = 0, true, false
    end

    -- Ended and sustaining: the events already sounding.
    for _, r in ipairs(old) do
        local ev = r.ev
        local cut = wrapped and not lv
        if cut or (u - r.base) >= r.tEnd then
            local p = cut and wrapLen or (u - r.base)
            if p > r.t1 then p = r.t1 end
            ev.phase = phaseOf(ev.t0, ev.t1, p)
            ev.state = -1
            ended[#ended + 1] = ev
        else
            ev.state = 0
            ev.phase = phaseOf(ev.t0, ev.t1, u - r.base)
            sustaining[#sustaining + 1] = r
        end
    end

    -- New: events that started since the last tick.
    self:_scan(self.prev, pos, self.incl, self.underway, false, cs, nil, u, new)

    local sounding = {}
    local out = ended
    for _, r in ipairs(sustaining) do
        sounding[#sounding + 1] = r
    end
    for _, r in ipairs(sustaining) do out[#out + 1] = r.ev end
    for _, r in ipairs(new) do
        sounding[#sounding + 1] = r
        out[#out + 1] = r.ev
    end

    self.sounding = sounding
    self.lastU = u
    self.pos = pos
    self.prev, self.incl, self.underway = pos, false, false
    return out
end

-- ---------------------------------------------------------------------------
-- Queries
-- ---------------------------------------------------------------------------

--- The events sounding now (as of the last tick), filtered by `pred` if given.
---@param pred? fun(event: table): boolean
---@return table[]
function Tracker:active(pred)
    local out = {}
    for _, r in ipairs(self.sounding) do
        if pred == nil or pred(r.ev) then out[#out + 1] = r.ev end
    end
    return out
end

--- Ends everything sounding and returns it, each with state -1. They are not
--- reported again.
---@return table[]
function Tracker:allOff()
    local out = {}
    for _, r in ipairs(self.sounding) do
        r.ev.state = -1
        out[#out + 1] = r.ev
    end
    self.sounding = {}
    return out
end

--- How many events are sounding.
---@return number
function Tracker:count()
    return #self.sounding
end

--- Position in sequence time at the last tick (wrapped when looping).
---@return number
function Tracker:time()
    return self.pos
end

return Tracker
