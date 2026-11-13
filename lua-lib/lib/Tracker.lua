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
--   backward   "reset" | "error" | "reverse" | "onset"   a tick earlier than the last one.
--                "reset" (default): everything sounding ends (-1, in the same
--                list), then the tracker acts as reset(t).
--                "error": raises and changes no state. Equal ticks are not
--                backward. reset(t) itself is explicit, never subject to this.
--                "reverse": time may run either way (scrubbing). An event
--                sounds exactly while t0 <= position < t1, whichever way the
--                position got there: going backward it starts (1) when time
--                drops below t1 and ends (-1) when time drops below t0, its
--                phase falling toward 0. Events sounding at a turnaround stay
--                sounding (same object, same stash). A point is reported when
--                time crosses it, in either direction. catchUp is mirrored: an
--                event jumped over whole is reported if it is no further
--                behind than the limit, and ends on the next tick. In a loop,
--                moving backward past a cycle start enters the previous cycle
--                at its end, below time 0 as well. Every reported event has
--                `dir`: 1 if the last movement of time was forward, -1 if
--                backward. A jump is still reset(t): a big backward tick is
--                played as reverse, like a big forward tick is played forward.
--                "onset": time may run either way, and the onsets stay the
--                attacks. Going backward a note starts (1) when time crosses
--                its t0, as it does going forward, and lasts its duration of
--                travel: it sounds from t0 down to t0 - dur, its phase rising
--                0..1. (With "reverse" the end of a note becomes its start, so
--                the backward rhythm is the rhythm of the note ends; with
--                "onset" it is the rhythm of the onsets, and a note sounds
--                below its written start.) A note belongs to the direction it
--                started in: if time turns around it unwinds (phase falling)
--                and ends when time is back at its onset, where crossing the
--                onset the other way starts it afresh as a new object. Points,
--                catchUp, loops and `dir` are as for "reverse"; "cut" ends a
--                backward note at the cycle start, "lv" lets it ring into the
--                cycle below. After reset(t), notes already under way at t are
--                picked up by a forward or equal tick, not by a backward one.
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
---@param opts? {loop?: boolean|number, catchUp?: boolean|number, span?: function, eventWrap?: "cut"|"lv", backward?: "reset"|"error"|"reverse"|"onset"}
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
    self.backward = opts.backward == nil and "reset" or opts.backward
    if self.backward ~= "reset" and self.backward ~= "error" and self.backward ~= "reverse"
        and self.backward ~= "onset" then
        error("backward must be \"reset\", \"error\", \"reverse\" or \"onset\"")
    end
    self.dir = 1                             -- last movement of time: 1 forward, -1 backward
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
    -- The same entries by end time, for the backward scan.
    local byEnd, maxT1 = {}, -math.huge
    for i, e in ipairs(entries) do
        byEnd[i] = e
        if e.t1 > maxT1 then maxT1 = e.t1 end
    end
    table.sort(byEnd, function(a, b)
        if a.t1 ~= b.t1 then return a.t1 < b.t1 end
        return a.order < b.order
    end)
    self.byEnd, self.maxT1 = byEnd, maxT1
    for _, r in ipairs(self.sounding) do
        local found
        for _, e in ipairs(entries) do
            if rawequal(e.data, r.ev.data) and e.segT == r.segT then found = e; break end
        end
        if found then
            r.t1, r.tEnd = found.t1, found.t1
            if r.s == -1 then r.mEnd = found.t0 - (found.t1 - found.t0) end
            r.ev.t0, r.ev.t1, r.ev.dur = found.t0, found.t1, found.t1 - found.t0
        else
            r.tEnd = -math.huge              -- gone: ends on the next tick
            if r.s == -1 then r.mEnd = math.huge end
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

--- `s` = -1 (backward = "onset" only): a note started by a backward crossing of
--- its onset. It sounds from t0 down to `mEnd` = t0 - dur (no lower than `clipLo`).
local function newRecord(self, e, base, u, clip, s, clipLo)
    local tEnd = (clip and clip < e.t1) and clip or e.t1
    local p = u - base
    if s == -1 then
        local dur = e.t1 - e.t0
        local mEnd = e.t0 - dur
        if clipLo and clipLo > mEnd then mEnd = clipLo end
        local ev = {
            state = 1, t0 = e.t0, t1 = e.t1, dur = dur,
            phase = dur > 0 and clamp01((e.t0 - p) / dur) or 1,
            data = e.data, stash = {}, dir = self.dir,
        }
        return { ev = ev, base = base, t1 = e.t1, tEnd = tEnd, segT = e.segT, s = -1,
                 mEnd = mEnd, late = not (mEnd < p and p <= e.t0) }
    end
    local ev = {
        state = 1, t0 = e.t0, t1 = e.t1, dur = e.t1 - e.t0,
        phase = phaseOf(e.t0, e.t1, p), data = e.data, stash = {}, dir = self.dir,
    }
    -- late: reported while the position is outside its span (a point, or an
    -- event jumped over). With backward = "reverse" it ends on the next tick.
    local late = not (e.t0 <= p and p < tEnd)
    return { ev = ev, base = base, t1 = e.t1, tEnd = tEnd, segT = e.segT, late = late }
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

--- The backward counterpart of _scan: time moved down from `hi` to `lo`
--- (position space, one cycle whose start is `base`). Collects, latest end
--- first, the events whose end was passed (end in (lo, hi]) and the points
--- crossed (t0 in [lo, hi)). `incl`: include a point at hi. `underway`: also
--- events sounding at hi. `clip`: events end no later than this. `maxT0`:
--- events starting at or after it are outside the loop. An event is reported
--- iff it sounds at this tick's position or is at most `limit` behind it.
function Tracker:_scanBack(lo, hi, incl, underway, base, clip, maxT0, u, out)
    local es = self.byEnd
    local limit = self.limit
    local p = u - base
    local start = #es
    if not underway and not (clip and clip <= hi) then
        local a, b = 0, #es                  -- last entry with t1 <= hi
        while a < b do
            local mid = math.floor((a + b + 1) / 2)
            if es[mid].t1 <= hi then a = mid else b = mid - 1 end
        end
        start = a
    end
    for i = start, 1, -1 do
        local e = es[i]
        if e.t1 < lo then break end
        if not (maxT0 and e.t0 >= maxT0) then
            local tEnd = (clip and clip < e.t1) and clip or e.t1
            local hit
            if e.t1 > e.t0 then
                hit = tEnd > lo and (tEnd <= hi or (underway and e.t0 <= hi))
            else
                hit = e.t0 >= lo and (e.t0 < hi or (incl and e.t0 == hi))
            end
            if hit and (p >= e.t0 or e.t0 - p <= limit) then
                out[#out + 1] = newRecord(self, e, base, u, clip)
            end
        end
    end
end

--- backward = "onset": time moved down from `hi` to `lo`. Collects, latest
--- onset first, the events whose onset was crossed (t0 in [lo, hi), or
--- [lo, hi] with `incl`) as backward notes. `clipLo`: they end no lower than
--- this. An event is reported iff it still sounds at this tick's position or
--- its end is at most `limit` behind it.
function Tracker:_scanOnsetsBack(lo, hi, incl, base, clipLo, maxT0, u, out)
    local es = self.entries
    local limit = self.limit
    local p = u - base
    local a, b = 0, #es                      -- last entry with t0 < hi (<= hi when inclusive)
    while a < b do
        local mid = math.floor((a + b + 1) / 2)
        local t0 = es[mid].t0
        if t0 < hi or (incl and t0 == hi) then a = mid else b = mid - 1 end
    end
    for i = a, 1, -1 do
        local e = es[i]
        if e.t0 < lo then break end
        if not (maxT0 and e.t0 >= maxT0) then
            local mEnd = e.t0 - (e.t1 - e.t0)
            if clipLo and clipLo > mEnd then mEnd = clipLo end
            if p > mEnd or mEnd - p <= limit then
                out[#out + 1] = newRecord(self, e, base, u, nil, -1, clipLo)
            end
        end
    end
end

--- _scanBack for the cycle starting at `base`, plus (eventWrap = "lv") the
--- events of earlier cycles that ring past the loop length `L` into this one.
function Tracker:_scanBackAll(lo, hi, incl, underway, base, L, u, out)
    local lv = self.eventWrap == "lv"
    self:_scanBack(lo, hi, incl, underway, base, (L and not lv) and L or nil, L, u, out)
    if lv and L then
        local j = 1
        while j * L < self.maxT1 do
            self:_scanBack(lo + j * L, hi + j * L, false, false, base - j * L, nil, L, u, out)
            j = j + 1
        end
    end
end

--- One tick. `t` is sequence time (growing, if the tracker loops).
---@param t number
---@return table[] events: ended (-1), then sustaining (0), then new (1)
function Tracker:at(t)
    local ended, sustaining, new = {}, {}, {}
    local old = self.sounding
    local u = t

    -- A tick earlier than the last one is a reset to that time, an error, or
    -- (backward = "reverse") time running backward.
    local onset = self.backward == "onset"
    local rmode = self.backward == "reverse" or onset
    local rev, fwd = false, false
    if rmode and self.lastU ~= nil and u ~= self.lastU then
        rev = u < self.lastU
        fwd = not rev
        self.dir = rev and -1 or 1
    end
    if not rev and self.lastU ~= nil and u < self.lastU then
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
    local hi, hiIncl, hiUnderway = self.prev, self.incl, self.underway
    if rev and L and pos < 0 and hi >= 0 then
        -- Backward past the cycle start: into the previous cycle, from its end.
        wrapped, wrapLen = true, 0
        -- head of the cycle that held the previous tick, down to its start
        if onset then
            self:_scanOnsetsBack(0, hi, hiIncl, cs, (not lv) and 0 or nil, L, u, new)
        else
            self:_scanBackAll(0, hi, hiIncl, hiUnderway, cs, L, u, new)
        end
        self.length = live                   -- boundary: the new length takes over
        L = live
        cs = cs + math.floor(pos / L) * L    -- skipped whole cycles are not replayed
        pos = u - cs
        self.cycleStart = cs
        hi, hiIncl, hiUnderway = L, false, false
    elseif L and pos >= L then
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
        -- A backward tick wraps forward only when the loop was shortened to
        -- below the position. That is a jump, not travel: nothing was crossed.
        -- ("reverse" still picks up the notes the new position lies inside.)
        if rev then hi, hiIncl, hiUnderway = pos, false, true end
    end

    -- Ended and sustaining: the events already sounding.
    for _, r in ipairs(old) do
        local ev = r.ev
        local cut = wrapped and not lv
        local rp = u - r.base
        ev.dir = self.dir
        local back = r.s == -1               -- a backward note (backward = "onset")
        local over
        if back then
            -- ran out below, unwound past its onset, or a forward tick reached the onset
            over = r.late or rp <= r.mEnd or rp > ev.t0 or (fwd and rp == ev.t0)
        else
            over = rp >= r.tEnd or (rmode and (r.late or rp < ev.t0))
                or (onset and rev and rp == ev.t0)  -- a backward tick reached the onset
        end
        if cut or over then
            if not (rmode and r.late) then   -- a late event keeps the phase it was reported with
                local p = cut and wrapLen or rp
                if back then
                    ev.phase = ev.dur > 0 and clamp01((ev.t0 - p) / ev.dur) or 1
                else
                    if p > r.t1 then p = r.t1 end
                    ev.phase = phaseOf(ev.t0, ev.t1, p)
                end
            end
            ev.state = -1
            ended[#ended + 1] = ev
        elseif back then
            ev.state = 0
            ev.phase = clamp01((ev.t0 - rp) / ev.dur)
            sustaining[#sustaining + 1] = r
        else
            ev.state = 0
            ev.phase = phaseOf(ev.t0, ev.t1, u - r.base)
            sustaining[#sustaining + 1] = r
        end
    end

    -- New: events that started since the last tick.
    if rev and onset then
        self:_scanOnsetsBack(pos, hi, hiIncl, cs, nil, L, u, new)
    elseif rev then
        self:_scanBackAll(pos, hi, hiIncl, hiUnderway, cs, L, u, new)
    else
        self:_scan(self.prev, pos, self.incl, self.underway, false, cs, nil, u, new)
    end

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
