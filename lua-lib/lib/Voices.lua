-- File: lib/Voices.lua
-- Member lifetimes over a Sequencer: 1 = new, 0 = sustaining, -1 = ended.
--
-- WHY A CURSOR IS NOT ENOUGH, AND WHY THIS IS NOT INSIDE Sequencer.lua
--
--   A Sequencer is data, a Cursor is a playhead over it, and this is a third
--   thing: the set of members currently sounding. The Cursor stays underneath
--   and keeps its whole job -- loop, rate, offset, wrap, oneshot/trigger, and
--   the sequence-local time. What it cannot carry is note state:
--
--     An event is a SIMULTANEITY, and its members carry their own durations,
--     independent of the gap to the next event. Measured on a real SVG-score
--     export (52 events, 77 members): 43 members -- 56% -- outlive the gap to
--     the next event, and up to 10 sound at once. So `changed` moving to the
--     next idx is NOT a note-off; deriving -1 from it cuts over half the notes
--     short. `Cursor.delta` is the gap to the next ONSET, a different number
--     again, and a chord's members disagree with each other about it (a tied
--     note beside an untied one), so no single per-event number could be right.
--
--   Lifetime is therefore a MEMBER-level fact. Keeping it here also keeps one
--   exporter's field names (`events`, `duration`, `endTime`) out of
--   Sequencer.lua, which is a general container -- they are options below.
--   Reach it as `seq:voices{}`, the way `seq:cursor{}` already reads.
--
-- THE INVARIANT
--
--   Every voice sees 1 exactly once, then 0 on each tick it sustains, then -1
--   exactly once. No guards needed at the call site, and a node cannot leak.
--   Three consequences, all deliberate:
--
--     * A voice the playhead JUMPS CLEAN OVER in one tick still gets its 1 on
--       that tick and its -1 on the next, rather than vanishing. One tick of
--       latency on a burst, against never leaking a node.
--     * A POINT member (no duration, no endTime -- a dynamic marking) gets
--       1 then -1 with dur == 0. Act on the 1 and ignore the -1; folding it
--       into the invariant beats a second one-shot list to remember.
--     * On a WRAP or a backward seek, everything sounding gets -1 first and
--       then a fresh 1 -- so scrubbing lands you inside the notes actually
--       sounding there. The two are NOT the same case below; see WRAP IS NOT
--       A SEEK.
--
--   Built from a SPAN INDEX rather than from `changed`: a span sweep is exact
--   under a skipped frame, a seek and a wrap, none of which an edge-triggered
--   flag survives. You do not need `stepQueue` for this.
--
--   `catchUp = false` OPTS OUT of the first consequence, and only that one: a
--   span the playhead has ALREADY LEFT (`t1 < lt`) when the window reaches it
--   is dropped outright rather than fired late. What still fires keeps the
--   invariant exactly -- one 1, then 0s, then one -1 -- so no guard appears at
--   the call site; there is simply less of it. Use it while WORKING on a piece,
--   where starting at bar 40 should sound bar 40 and not replay the 39 bars the
--   window walked past to get there, and where a frame hitch should drop the
--   burst rather than fire it a tick late. Notes still SOUNDING at `lt` are
--   admitted either way -- that is what makes it a start and not a mute -- and
--   a point landing exactly on `lt` survives, since it has not been left.
--
-- WRAP IS NOT A SEEK
--
--   A backward SEEK is a discontinuity in intent: the time between where the
--   playhead was and where it now is was never played. So only spans COVERING
--   the new time are admitted, and a point is deliberately skipped -- re-firing
--   every dynamic in the score while scrubbing is noise, not information.
--   `onSeek = false` declines even that and waits for the next real onset.
--
--   A WRAP is continuous playback that happened to cross the modulus: the tick
--   really did traverse (prevT, duration] and then [0, lt]. Treating it as a
--   seek drops both halves of that -- the tail of the cycle, and every POINT
--   sitting at the top of it, which for a looping score means the downbeat's
--   dynamics never fire again after the first pass. So a wrap instead flushes
--   the unreached tail and then restarts the forward window from the top,
--   which admits points like any other onset. Tail spans are admitted already
--   finished (`_expire`): their t1 lies beyond the wrap, so the ordinary
--   `lt >= t1` expiry can never reach them and they would sustain forever.
--
-- NOR IS BEING PARKED OUTSIDE THE SEQUENCE A SEEK
--
--   A tick whose cursor reads nil is the playhead parked OUTSIDE the sequence
--   -- before its first event, or a one-shot waiting to be armed. Nothing was
--   positioned and nothing was skipped, so the next real reading is continuous
--   play resuming from the top, NOT a jump. Conflating the two loses every
--   member that both started and ended between the two ticks: measured on the
--   real score (first event at 0.536) swept from 0 at a 3.0 tick, 4 of 77
--   voices vanished with neither a 1 nor a -1, which breaks the invariant.
--   So a nil reading sets `parked`, and the next reading runs the forward
--   window from index 1 -- ahead of the wrap branch too, since a parked
--   playhead has no unreached tail to flush and flushing one would fire every
--   span in the sequence at once.
--
--   What stays a seek: a genuine backward jump (`lt < prevT`), and the very
--   first tick of a fresh Voices, which may legitimately land mid-score and
--   should resume into the notes sounding there rather than replay the lot.
--
-- REACHING OTHER VOICES FROM INSIDE A HANDLER
--
--   `:at()` sweeps every live voice in one pass before assembling its result,
--   so within a tick every voice sounding at `t` already carries an exact
--   `phase`. What a handler processing ONE voice cannot do on its own is
--   reach the others -- `:live(pred)` is that reach: with no argument, the
--   internal `live` array itself (read-only, valid only until the next
--   `:at()`); with a predicate `(voiceRecord) -> boolean`, a filtered copy
--   into a reused scratch table that is deliberately NOT `self.result` --
--   the caller is typically mid-iteration over `self.result` when it asks.
--   Nothing is recomputed. A span that ends exactly on this tick has already
--   been swept out of `live` by the time a handler could ask, even though it
--   still appears once in `:at()`'s own return with state == -1.
--
--   `Voices.phaseAt(v, t)` is the other half: `v.phase` is only ever exact
--   for the tick `:at()` last read, but a voice found through `:live()` may
--   need its phase at a DIFFERENT time -- typically another voice's own
--   `t0`, since that voice's 1 fires on the tick at time `t` while it may
--   itself have begun earlier (`t0 <= t`). `phaseAt` mirrors `:at()`'s own
--   phase computation exactly, decoupled from the tick. At 60fps the two
--   differ by under a millisecond; on a coarse tick or a catch-up burst they
--   can differ by whole beats -- both readings are legitimate, they just
--   answer different questions ("where is this voice now" vs. "where was it
--   when that other voice began").
--
--   Neither function knows an exporter's field names (`instrument`, `type`,
--   `value`, ...) -- see THIS LAYER TAKES NO POSITION below. A predicate
--   like `liveFor(instrument, type)` belongs at the call site, not here.
--
-- THIS LAYER TAKES NO POSITION ON HOW A VOICE IS PERFORMED
--
--   Some events spawn and then update parameters as they sustain; others are a
--   single send with buffer envelopes performed entirely on the server. That
--   is a per-event decision, so it belongs to the caller's handler and not
--   here. A fire-and-forget voice simply ignores its 0 ticks and sends nothing
--   on -1; a sustaining one reads the 0 ticks it was already getting for free.
--
-- QUICK START
--
--   local voices = seq:voices{ cursor = { loop = true } }
--
--   -- in update():
--   for _, v in ipairs(voices:at(cueTime)) do
--       if     v.state ==  1 then v.data.node = spawn(v.member, v.dur)
--       elseif v.state == -1 then release(v.data.node)
--       else                      drive(v.member, v.phase) end
--   end
--
--   The list is grouped -1, then 0, then 1, so a caller with a fixed voice
--   pool can free a slot and reuse it in one pass.
--
-- LIFETIME RULES, in the order tried (override wholesale with `span`)
--
--   member.duration  a length in the sequence's own units -> [t0, t0+duration]
--   member.endTime   an ABSOLUTE end in those units       -> [t0, endTime]
--   neither          a point: dur == 0 (see the invariant above)
--
-- OPTIONS (:new / seq:voices)
--
--   members  string    key holding the member array on an event ("events")
--   duration string    key holding a member's own length ("duration")
--   endTime  string    key holding a member's absolute end ("endTime")
--   span     function  (member, t0, event) -> t0, t1. Full override; return
--                      nil to drop the member from the index entirely.
--   filter   function  (member, event) -> boolean. Cheaper way to drop members.
--   onSeek   bool      resume mid-note after a backward seek (default true)
--   catchUp  bool      fire spans the playhead has already passed (default
--                      true -- see the invariant above)
--   cursor   table     passed straight to seq:cursor{} -- loop, rate, offset,
--                      clip, oneshot, ... Time handling is the Cursor's job
--                      and is not restated here.

---@class VoicesOpts
---@field members? string  key holding the member array on an event (default "events")
---@field duration? string  key holding a member's own length (default "duration")
---@field endTime? string  key holding a member's absolute end (default "endTime")
---@field span? fun(member: table, t0: number, event: table): number?, number?  full lifetime override; return nil to drop the member
---@field filter? fun(member: table, event: table): boolean  false drops the member
---@field onSeek? boolean  resume mid-note after a backward seek (default true)
---@field catchUp? boolean  fire spans the playhead has already passed (default true)
---@field cursor? table  passed to seq:cursor{} (loop, rate, offset, clip, oneshot, ...)
--- One sounding member, as returned by :at / :live / :allOff.
---@class VoiceRecord
---@field key string  "<evIdx>:<memIdx>"
---@field member table  live reference into the sequence
---@field event table  the simultaneity it came from
---@field t0 number  absolute span start, sequence units
---@field t1 number  absolute span end
---@field dur number  t1 - t0; 0 for a point member
---@field evIdx integer
---@field memIdx integer
---@field state 1|0|-1  new | sustaining | ended
---@field phase number  0..1 within this voice's own span
---@field age number  t - t0, unclamped
---@field data table  caller's stash, kept until the voice's -1
---@class Voices
---@field seq Sequencer
---@field cursor table  the underlying Cursor
---@field spans table[]  span index, sorted by onset
---@field result VoiceRecord[]  reused array returned by :at
---@field keys {members: string, duration: string, endTime: string}
---@field spanFn? function
---@field filter? function
---@field onSeek boolean
---@field catchUp boolean
---@field liveResult VoiceRecord[]  scratch for :live(pred)
---@field scan integer  index of the next span to consider
---@field prevT number?
---@field parked boolean  the last reading was outside the sequence
---@field t number  local time of the last tick
---@field wrapped boolean  the last tick crossed a loop wrap
---@field NEW 1
---@field SUSTAIN 0
---@field END -1
local Voices = {}
Voices.__index = Voices

Voices.NEW     =  1
Voices.SUSTAIN =  0
Voices.END     = -1

--- Default lifetime rule. See LIFETIME RULES above.
---@return number t0, number t1
local function defaultSpan(member, t0, keys)
    local d = member[keys.duration]
    if type(d) == "number" then return t0, t0 + d end
    local e = member[keys.endTime]
    if type(e) == "number" then return t0, e end
    return t0, t0
end

--- Index of the first span with `t0 > t`. The scan pointer after a seek:
--- everything before it has already been considered.
local function firstAfter(spans, t)
    local lo, hi = 1, #spans + 1
    while lo < hi do
        local mid = math.floor((lo + hi) / 2)
        if spans[mid].t0 <= t then lo = mid + 1 else hi = mid end
    end
    return lo
end

--- Builds the span index over a sequence.
---@param seq Sequencer
---@param opts? VoicesOpts  field names to read from the sequence (`members` defaults to "events", `duration` to "duration")
---@return Voices
function Voices:new(seq, opts)
    opts = opts or {}
    local v = setmetatable({
        seq    = seq,
        keys   = {
            members  = opts.members  or "events",
            duration = opts.duration or "duration",
            endTime  = opts.endTime  or "endTime",
        },
        spanFn = opts.span,
        filter = opts.filter,
        onSeek = (opts.onSeek ~= false),
        catchUp = (opts.catchUp ~= false),
        cursor = seq:cursor(opts.cursor or {}),
        spans  = {},
        -- The result ARRAY is reused between calls, like Cursor.result. The
        -- voice RECORDS inside it are stable across ticks and safe to hold on
        -- to until their -1 -- which is what makes `data` a usable stash.
        result = {},
        -- Scratch for the filtered form of :live(pred) -- reused the same way
        -- as `result`, but kept SEPARATE from it: a handler calling :live()
        -- is typically mid-iteration over `result` already, and reusing that
        -- table out from under the loop would corrupt it.
        liveResult = {},
        _live  = {},   -- voices being tracked, admission-ordered
        scan   = 1,
        prevT  = nil,
        parked = false,  -- last reading was nil; see NOR IS BEING PARKED ...
        t      = 0,
        wrapped = false,
    }, Voices)
    return v:build()
end

--- (Re)builds the span index from the sequence's current contents. Call it
--- after editing the sequence; :new does it for you. Resets the playhead
--- without reporting the voices it drops -- :allOff first if that matters.
---@return Voices self # for chaining.
function Voices:build()
    local seq, keys = self.seq, self.keys
    local spans = {}

    for i = 1, #seq.sortedTimes do
        local t0 = seq.sortedTimes[i]
        local event = seq.times[t0]
        local members = event and event[keys.members]

        -- An event with no member array is treated as one member: a sequence
        -- from fromSteps or built by hand is a flat event per time and should
        -- get lifetimes too, rather than silently indexing nothing.
        if type(members) ~= "table" or #members == 0 then members = { event } end

        for j = 1, #members do
            local m = members[j]
            if type(m) == "table" and (self.filter == nil or self.filter(m, event)) then
                local a, b
                if self.spanFn then a, b = self.spanFn(m, t0, event)
                else                a, b = defaultSpan(m, t0, keys) end
                if a ~= nil then
                    if b == nil or b < a then b = a end
                    spans[#spans + 1] = {
                        t0 = a, t1 = b, member = m, event = event,
                        evIdx = i, memIdx = j, key = i .. ":" .. j,
                    }
                end
            end
        end
    end

    -- `a` may differ from the event time when `span` overrides it, so sort
    -- rather than trusting sortedTimes to have ordered the result.
    table.sort(spans, function(p, q)
        if p.t0 == q.t0 then return p.key < q.key end
        return p.t0 < q.t0
    end)

    self.spans = spans
    return self:reset()
end

--- Clears playhead state. Does NOT report the voices it drops.
---@return Voices self # for chaining.
function Voices:reset()
    self.cursor:reset()
    self._live = {}
    self.scan = 1
    self.prevT = nil
    self.parked = false
    return self
end

--- Number of voices currently sounding.
---@return number
function Voices:count() return #self._live end

--- Ends every sounding voice and returns them, each already marked -1, so a
--- cue can note-off on teardown without waiting for a tick:
---   for _, v in ipairs(voices:allOff()) do release(v.data.node) end
---@return VoiceRecord[]
function Voices:allOff()
    local out = {}
    for i = 1, #self._live do
        local v = self._live[i]
        v.state = Voices.END
        v._new = false
        out[#out + 1] = v
    end
    self._live = {}
    return out
end

--- Internal: admits span `s` at local time `t`. `expire` marks a voice whose
--- span the playhead has already left in a way `lt >= t1` cannot detect --
--- the wrap tail; see WRAP IS NOT A SEEK.
local function admit(self, s, t, expire)
    local rec = {
        key = s.key, member = s.member, event = s.event,
        t0 = s.t0, t1 = s.t1, dur = s.t1 - s.t0,
        evIdx = s.evIdx, memIdx = s.memIdx,
        state = Voices.NEW,
        phase = 0, age = t - s.t0,
        _new = true,               -- admitted on THIS tick; see the sweep
        _expire = expire or false,
        data = {},                 -- caller's stash, lives until this voice's -1
    }
    self._live[#self._live + 1] = rec
    return rec
end

--- Internal: admits every span from the scan pointer whose onset is at or
--- before `lt`, advancing the pointer past them. The pointer discipline means
--- each span is considered exactly once, so a skipped frame cannot lose an
--- onset -- a span jumped clean over is admitted here and expires next tick.
local function forwardWindow(self, lt, admitted)
    local spans, n = self.spans, #self.spans
    while self.scan <= n and spans[self.scan].t0 <= lt do
        local s = spans[self.scan]
        -- The pointer advances either way: a span declined here has been
        -- considered, and must not be reconsidered on the next tick.
        if self.catchUp or s.t1 >= lt then
            admitted[#admitted + 1] = admit(self, s, lt)
        end
        self.scan = self.scan + 1
    end
end

--- Phase 0..1 within a voice's OWN span, at an arbitrary absolute time --
--- not necessarily the tick :at() last read. Mirrors :at()'s own sweep
--- exactly: `(t - v.t0) / v.dur`, clamped to [0, 1], and 0 when `v.dur == 0`
--- (a point member). `v.phase` (set by :at()) answers "where is this voice
--- NOW"; `Voices.phaseAt(v, someOtherT)` answers "where WAS/WILL it be at
--- someOtherT" -- typically another voice's own `t0`, since a voice's 1
--- fires on the tick at time `t` while the voice itself may have begun at or
--- before it. See REACHING OTHER VOICES in the module header.
---@param v VoiceRecord (from :at, :live, or :allOff)
---@param t number an absolute time in the sequence's own units
---@return number phase # 0..1, clamped
function Voices.phaseAt(v, t)
    if v.dur <= 0 then return 0 end
    local p = (t - v.t0) / v.dur
    if p < 0 then return 0 elseif p > 1 then return 1 else return p end
end

--- Reads the sequence at time `t` and returns every voice that changed or is
--- sounding, as one array.
---
--- Always returns an array (never nil, unlike Cursor:at) -- a tick that falls
--- outside the sequence still has to report the voices it ends, and a caller
--- handed nil there would leak every sounding node.
---
--- A voice record:
---   state   1 new | 0 sustaining | -1 ended (see THE INVARIANT above)
---   member  the member table, a live reference into the sequence
---   event   the simultaneity it came from
---   t0/t1   absolute span in the sequence's own time units
---   dur     t1 - t0. 0 for a point member
---   phase   0..1 within this voice's OWN span -- not the Cursor's segment.
---           NOT forced to 0 on the 1: a voice resumed mid-note by a seek
---           reports where it actually is, which is the whole point of
---           resuming there. An ordinary onset reports \~0 by itself.
---   age     t - t0, unclamped
---   evIdx   1-based index of the event; memIdx, its index within that event
---   data    an empty table made at 1, handed back untouched every tick, and
---           dropped after -1. Stash node ids and prebuilt Lookups here.
---
--- Grouped -1, then 0, then 1, so a fixed voice pool can free and reuse in one
--- pass. `voices.t` and `voices.wrapped` carry the tick's own time and wrap.
---
--- To read a voice OTHER than the one a handler is currently processing, see
--- `:live(pred)` below; to read that voice's phase at a time other than this
--- tick's, see `Voices.phaseAt(v, t)` just above.
---@param t number  time on the sequence's timeline (SvgScore passes beats)
---@return VoiceRecord[]
function Voices:at(t)
    local out = self.result
    for i = #out, 1, -1 do out[i] = nil end

    local cr = self.cursor:at(t)

    -- Outside the sequence (before the first event, or a clipped/one-shot run
    -- that finished): everything sounding has to stop.
    if cr == nil then
        for _, v in ipairs(self:allOff()) do out[#out + 1] = v end
        self.scan, self.prevT, self.wrapped = 1, nil, false
        self.parked = true
        return out
    end

    local lt = cr.t
    local spans, n = self.spans, #self.spans
    local admitted = {}

    if self.parked then
        -- Resuming from outside the sequence. The playhead was never placed,
        -- so no time was skipped and nothing is live: run the forward window
        -- from the top. Checked BEFORE `wrapped`, which can also be set here
        -- (the nil tick still advanced the cursor's cycle counter) and whose
        -- tail flush would fire every span in the sequence at once.
        forwardWindow(self, lt, admitted)
    elseif cr.wrapped then
        -- Continuous playback across the modulus. End what was sounding (a
        -- note held across a wrap gets its -1 and then a fresh 1, which is
        -- what a loop means), flush the tail this cycle never reached, then
        -- run the forward window again from the top. See WRAP IS NOT A SEEK.
        for _, v in ipairs(self:allOff()) do out[#out + 1] = v end
        while self.scan <= n do
            -- The tail is by definition already over, so `catchUp = false`
            -- declines all of it.
            if self.catchUp then
                admitted[#admitted + 1] = admit(self, spans[self.scan], lt, true)
            end
            self.scan = self.scan + 1
        end
        self.scan = 1
        forwardWindow(self, lt, admitted)
    elseif self.prevT == nil or lt < self.prevT then
        -- A backward seek, or the first tick after a reset. The skipped time
        -- was never played, so only spans COVERING `lt` are resumed.
        for _, v in ipairs(self:allOff()) do out[#out + 1] = v end
        if self.onSeek then
            local i = 1
            while i <= n and spans[i].t0 <= lt do
                -- `t1 > lt` skips a point deliberately -- see WRAP IS NOT A
                -- SEEK. `t0 == lt` is not a re-fire but an onset landing on
                -- this very tick, which is how a point at the sequence's own
                -- start reaches the first tick at all.
                if spans[i].t1 > lt or spans[i].t0 == lt then
                    admitted[#admitted + 1] = admit(self, spans[i], lt)
                end
                i = i + 1
            end
        end
        self.scan = firstAfter(spans, lt)
    else
        forwardWindow(self, lt, admitted)
    end

    -- Sweep. Admission wins over expiry on the tick a voice is admitted, which
    -- is what gives a jumped-over note its 1 now and its -1 next tick instead
    -- of dropping it.
    local live, w = self._live, 0
    for i = 1, #live do
        local v = live[i]
        v.age = lt - v.t0
        if v.dur > 0 then
            local p = v.age / v.dur
            v.phase = (p < 0) and 0 or ((p > 1) and 1 or p)
        else
            v.phase = 0
        end
        if v._new then
            v._new = false
            v.state = Voices.NEW
            w = w + 1; live[w] = v
        elseif v._expire or lt >= v.t1 then
            v.state = Voices.END
            v.phase = 1
            out[#out + 1] = v                      -- -1 group, emitted first
        else
            v.state = Voices.SUSTAIN
            w = w + 1; live[w] = v
        end
    end
    for i = #live, w + 1, -1 do live[i] = nil end

    -- 0 group, then 1 group.
    for i = 1, #live do if live[i].state == Voices.SUSTAIN then out[#out + 1] = live[i] end end
    for i = 1, #admitted do out[#out + 1] = admitted[i] end

    self.prevT, self.t, self.wrapped, self.parked = lt, lt, cr.wrapped or false, false
    return out
end

--- The voices sounding as of the tick :at() just read -- how a handler
--- processing one voice reaches another. See REACHING OTHER VOICES in the
--- module header.
---
--- With no predicate, returns the internal `live` array itself: READ-ONLY,
--- and valid only until the next :at() call. With a predicate
--- `(voiceRecord) -> boolean`, returns a filtered copy built into a reused
--- scratch table (`self.liveResult`) that is deliberately NOT `self.result`
--- -- the caller is typically mid-iteration over `self.result` (from :at())
--- when it asks, and reusing that table would corrupt the loop. Nothing is
--- recomputed: every record's `phase`/`age` is already exact for this tick.
---
--- A span that ends exactly on this tick has already been swept out of
--- `live` (see THE INVARIANT above) and so is NOT included here, even
--- though it still appears once in :at()'s own return array with state == -1.
---
--- No `liveFor(instrument, type)` convenience is offered: field names belong
--- to the exporter, not this module -- write the predicate at the call site.
---@param pred? fun(v: VoiceRecord): boolean
---@return VoiceRecord[]
function Voices:live(pred)
    if pred == nil then return self._live end
    local out = self.liveResult
    for i = #out, 1, -1 do out[i] = nil end
    local live = self._live
    for i = 1, #live do
        if pred(live[i]) then out[#out + 1] = live[i] end
    end
    return out
end

return Voices
