-- File: servers/tests/lua/test_voices.lua
--
-- Standalone regression tests for lib.Voices: member lifetimes over a
-- Sequencer, reported as 1 = new / 0 = sustaining / -1 = ended. Not wired
-- into the C++ cvgl_tests binary -- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_voices.lua
--
-- Exits non-zero if any assertion fails. See docs/voice-state-plan.md (SS2,
-- SS5, SS6 item 3) and lib/Voices.lua's own header comment for the design.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path
local Sequencer = require("lib.Sequencer")

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-58s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

-- ===========================================================================
-- Helpers
-- ===========================================================================

--- Validates one voice's state stream is a well-formed 1 (0*) -1 sequence,
--- and permits several such pairs back to back (needed for a looped sweep,
--- where one span fires once per cycle). Returns:
---   ok     boolean  the stream never breaks the 1/0/-1 shape
---   open   boolean  true if the last pair was never closed by a -1
---   ones   number   total 1's seen
---   negs   number   total -1's seen
local function checkVoiceStream(states)
    local open, ones, negs = false, 0, 0
    for _, s in ipairs(states) do
        if s == 1 then
            if open then return false, false, ones, negs end -- two 1's, no -1 between
            open = true; ones = ones + 1
        elseif s == -1 then
            if not open then return false, false, ones, negs end -- -1 with no prior 1
            open = false; negs = negs + 1
        else
            if not open then return false, false, ones, negs end -- 0 outside a span
        end
    end
    return true, open, ones, negs
end

--- Sweeps `makeVoices()` from tStart to tEnd (inclusive) at fixed `step`,
--- accumulating each voice's state stream keyed by its `key`.
---@return table voices, table streams (key -> array of states), table order (keys, first-seen order)
local function sweep(makeVoices, step, tEnd, tStart)
    local voices = makeVoices()
    local streams, order = {}, {}
    local t = tStart or 0
    while t <= tEnd do
        local out = voices:at(t)
        for _, v in ipairs(out) do
            if streams[v.key] == nil then streams[v.key] = {}; order[#order + 1] = v.key end
            local s = streams[v.key]
            s[#s + 1] = v.state
        end
        t = t + step
    end
    return voices, streams, order
end

--- Number of keys whose stream is NOT a single, cleanly closed 1..-1 pair.
local function badSingleLifetimes(streams, order)
    local bad = 0
    for _, k in ipairs(order) do
        local ok, open, ones, negs = checkVoiceStream(streams[k])
        if not (ok and not open and ones == 1 and negs == 1) then bad = bad + 1 end
    end
    return bad
end

--- Number of keys whose stream ever breaks the 1 (0*) -1 shape (allows
--- several pairs, e.g. across loop cycles; does not require closure).
local function badAlternation(streams, order)
    local bad = 0
    for _, k in ipairs(order) do
        local ok = checkVoiceStream(streams[k])
        if not ok then bad = bad + 1 end
    end
    return bad
end

-- ===========================================================================
-- A: lifetime rules
-- ===========================================================================
print("=== A: lifetime rules ===")

do
    local s = Sequencer:new{ times = { [2] = { events = { { duration = 3 } } } } }
    local r = s:voices():at(2)
    check("duration span: t0",                 r[1].t0, 2)
    check("duration span: t1 = t0+duration",   r[1].t1, 5)
    check("duration span: dur",                r[1].dur, 3)
end

do
    local s = Sequencer:new{ times = { [2] = { events = { { endTime = 7 } } } } }
    local r = s:voices():at(2)
    check("endTime span: t0",                  r[1].t0, 2)
    check("endTime span: t1 = endTime (absolute)", r[1].t1, 7)
    check("endTime span: dur",                 r[1].dur, 5)
end

do
    local s = Sequencer:new{ times = { [2] = { events = { {} } } } }
    local r = s:voices():at(2)
    check("neither -> point: dur == 0",        r[1].dur, 0)
    check("neither -> point: t1 == t0",        r[1].t1, 2)
end

do
    local s = Sequencer:new{ times = { [0] = { events = {
        { duration = 1, tag = "keep" }, { duration = 1, tag = "drop" } } } } }
    local v = s:voices{ span = function(m, t0) if m.tag == "drop" then return nil end return t0 + 10, t0 + 20 end }
    check("span option: nil drops the member",     #v.spans, 1)
    check("span option: overrides t0",             v.spans[1].t0, 10)
    check("span option: overrides t1",             v.spans[1].t1, 20)
end

do
    local s = Sequencer:new{ times = { [0] = { events = {
        { duration = 1, keep = true }, { duration = 1, keep = false } } } } }
    local v = s:voices{ filter = function(m) return m.keep end }
    check("filter option: drops the member",       #v.spans, 1)
end

do
    -- An event with no member array is treated as one member.
    local s = Sequencer:new{ times = { [3] = { duration = 4, tag = "flat" } } }
    local v = s:voices()
    check("no member array -> exactly one span",   #v.spans, 1)
    check("no member array -> span uses the event's own duration", v.spans[1].t1, 7)
end

do
    -- Non-default key names, over a fromSteps sequence's own `_dur`.
    local steps = Sequencer.fromSteps(0.25, { { note = 60 }, { note = 64, _dur = 0.5 }, { note = 67 } })
    local v = steps:voices{ duration = "_dur" }
    check("custom duration key: span count",       #v.spans, 3)
    check("custom duration key: span 1",            v.spans[1].t0 .. "," .. v.spans[1].t1, "0,0.25")
    check("custom duration key: span 2 (own _dur)", v.spans[2].t0 .. "," .. v.spans[2].t1, "0.25,0.75")
    check("custom duration key: span 3",            v.spans[3].t0 .. "," .. v.spans[3].t1, "0.75,1")
end

-- ===========================================================================
-- B: THE INVARIANT -- sweep at several tick rates
-- ===========================================================================
print("\n=== B: the invariant, swept at several tick rates ===")

local function buildComplexSeq()
    -- Overlap, a chord of two simultaneous members, a nested short span, a
    -- pair sharing one onset, and a trailing point -- 7 members over 5 events.
    return Sequencer:new{ times = {
        [0]   = { events = { { duration = 0.5 }, {} } },
        [0.6] = { events = { { duration = 2.0 } } },
        [1.0] = { events = { { endTime = 1.2 } } },
        [3.0] = { events = { { duration = 0.1 }, { endTime = 3.05 } } },
        [5.0] = { events = { {} } },
    } }
end

for _, step in ipairs({ 0.1, 0.37, 1.0, 3.0 }) do
    local voices, streams, order = sweep(function() return buildComplexSeq():voices() end, step, 10)
    check(string.format("step=%-4g invariant: every voice 1x1,1x-1,closed", step), badSingleLifetimes(streams, order), 0)
    check(string.format("step=%-4g distinct voices seen == #voices.spans", step), #order, #voices.spans)
end

-- ===========================================================================
-- C: coarse ticks -- a jumped-over note still fires 1 then -1
-- ===========================================================================
print("\n=== C: a tick that jumps clean over a note ===")

do
    local s = Sequencer:new{ times = { [5] = { events = { { duration = 0.1 } } } } } -- span [5, 5.1]
    local v = s:voices()
    check("before the sequence's own first event: nothing yet", #v:at(0), 0)
end

do
    -- No seed event: ticking before the sequence parks the playhead, so the
    -- coarse jump below resumes forward from the top rather than being read
    -- as a seek. See Voices.lua's NOR IS BEING PARKED OUTSIDE THE SEQUENCE.
    local s = Sequencer:new{ times = {
        [5] = { events = { { duration = 0.1 } } },     -- span [5, 5.1] -- to be jumped clean over
    } }
    local v = s:voices()
    v:at(0) -- before the first event: cursor reads nil, playhead parks
    local jumped = v:at(50) -- jumps clean over the whole [5, 5.1] span
    check("coarse jump: note still fires (present)", #jumped, 1)
    check("coarse jump: fires as NEW, not dropped",  jumped[1].state, 1)
    check("coarse jump: it is the jumped-over note", jumped[1].key, "1:1")
    local ended = v:at(51)
    check("coarse jump: ends on the very next tick", #ended, 1)
    check("coarse jump: ends -1",                    ended[1].state, -1)
    check("coarse jump: same voice both times",      ended[1].key, jumped[1].key)
end

do
    -- The same jump with NO prior tick at all is a different case: a fresh
    -- Voices first read mid-score IS a seek, and resumes into what covers
    -- that time rather than replaying the prefix.
    local s = Sequencer:new{ times = {
        [5] = { events = { { duration = 0.1 } } },   -- [5, 5.1] -- ends before the tick
        [8] = { events = { { duration = 10 } } },    -- [8, 18]  -- covers the tick
    } }
    local v = s:voices()
    local first = v:at(9)
    check("fresh Voices mid-score is a seek: one voice", #first, 1)
    check("fresh Voices mid-score: it is the covering one", first[1].key, "2:1")
end

-- ===========================================================================
-- D: ordering and grouping (-1, then 0, then 1)
-- ===========================================================================
print("\n=== D: grouping is -1, then 0, then 1 ===")

do
    local s = Sequencer:new{ times = {
        [0]    = { events = { { duration = 1 } } },   -- "long":  [0, 1]
        [0.1]  = { events = { { duration = 0.3 } } }, -- "mid":   [0.1, 0.4]
        [0.45] = { events = { { duration = 1 } } },   -- "late":  [0.45, 1.45]
    } }
    local v = s:voices()
    v:at(0.2) -- admits long + mid
    local g = v:at(0.5) -- mid ends, long sustains, late begins -- all three in one tick
    check("grouping: all three present in one tick", #g, 3)
    check("grouping: states are -1,0,1 in that order", g[1].state .. "," .. g[2].state .. "," .. g[3].state, "-1,0,1")
    check("grouping: -1 group is the mid voice",     g[1].key, "2:1")
    check("grouping: 0 group is the long voice",     g[2].key, "1:1")
    check("grouping: 1 group is the late voice",     g[3].key, "3:1")
end

-- ===========================================================================
-- E: points
-- ===========================================================================
print("\n=== E: points ===")

do
    local s = Sequencer:new{ times = {
        [0] = { events = { {} } }, -- point A, at the sequence's own start
        [1] = { events = { {} } }, -- point B
    } }
    local v = s:voices()
    local a = v:at(0)
    check("point at t==0 IS admitted on the first tick", #a, 1)
    check("point at start: state 1",                a[1].state, 1)
    check("point at start: dur == 0",                a[1].dur, 0)
    local aEnd = v:at(0.3)
    check("point fires its -1 next",                aEnd[1].state, -1)
    local b = v:at(1.0)
    check("point B fires at its own onset",         b[1].state, 1)
    v:at(1.2) -- ends B
    local seekBack = v:at(0.5) -- backward seek, lands strictly between the two points
    check("backward seek: a point already passed is NOT re-fired", #seekBack, 0)
end

-- ===========================================================================
-- F: seek
-- ===========================================================================
print("\n=== F: backward seek ===")

do
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 10 } } } } } -- span [0,10]
    local v = s:voices()
    v:at(0)
    v:at(5) -- sustaining
    local seek = v:at(3) -- backward seek, still covered by [0,10]
    check("seek: exactly two records (end + resume)", #seek, 2)
    check("seek: ends what was sounding first",     seek[1].state, -1)
    check("seek: resumes the covering voice",        seek[2].state, 1)
    check("seek: resumed phase is NOT forced to 0",  seek[2].phase > 0 and seek[2].phase < 1, true)
    check("seek: resumed phase value",               string.format("%.2f", seek[2].phase), "0.30")
end

do
    -- onSeek=false declines to resume mid-note after a BACKWARD seek, and
    -- nothing else. A parked resume is not a seek, so it needs no dummy
    -- event to keep N1's onset out of the first tick.
    local s = Sequencer:new{ times = {
        [2] = { events = { { duration = 10 } } }, -- N1: span [2,12]
        [8] = { events = { { duration = 1 } } },  -- N2: span [8,9]
    } }
    local v = s:voices{ onSeek = false }
    v:at(0) -- before the first event: parks
    local fwd = v:at(7) -- parked resume: N1 admitted despite onSeek=false
    check("onSeek=false: a parked resume still admits", #fwd, 1)
    check("onSeek=false: the resumed voice is N1",  fwd[1].key, "1:1")
    local seek = v:at(4) -- backward seek, still covered by N1's [2,12]
    check("onSeek=false: only the end, nothing resumed", #seek, 1)
    check("onSeek=false: ended state",              seek[1].state, -1)
    local later = v:at(9)
    check("onSeek=false: next real onset fires normally", later[1].state, 1)
    check("onSeek=false: it is the later voice",    later[1].key, "2:1")
end

-- ===========================================================================
-- G: wrap (loop)
-- ===========================================================================
print("\n=== G: wrap ===")

do
    local function build()
        return Sequencer:new{ times = {
            [0]   = { events = { {} } },                              -- P: point, should refire every loop
            [0.1] = { events = { { duration = 0.7 } } },              -- N1: span [0.1, 0.8]
            [0.9] = { events = { { duration = 0.05 } }, _dur = 0.1 }, -- TAIL: span [0.9,0.95]; sets loop length to 1.0
        } }
    end
    local s = build()
    local v = s:voices{ cursor = { loop = true } }

    local g0  = v:at(0)
    check("wrap setup: point fires at the top",     g0[1].state, 1)
    local g04 = v:at(0.4)
    check("wrap setup: point ends, N1 begins",      g04[1].state .. "," .. g04[2].state, "-1,1")
    local g08 = v:at(0.8)
    check("wrap setup: N1 ends exactly at its t1",  g08[1].state, -1)

    -- The tick before the wrap (t=0.8) never reached TAIL's onset (t=0.9):
    -- a genuine unreached tail exists at the wrap.
    local g12 = v:at(1.2) -- wraps: cycle 0 -> 1
    check("wrap: ends nothing (nothing was sounding), admits 3", #g12, 3)
    check("wrap: all three are fresh 1's",          g12[1].state .. "," .. g12[2].state .. "," .. g12[3].state, "1,1,1")
    check("wrap: the unreached TAIL is flushed first", g12[1].key, "3:1")
    check("wrap: the point fires again (not just once)", g12[2].key, "1:1")
    check("wrap: N1 restarts too",                  g12[3].key, "2:1")

    local g16 = v:at(1.6)
    check("wrap: TAIL's -1 follows on the next tick", g16[1].state .. "," .. g16[2].state, "-1,-1")
    check("wrap: TAIL then point end",              g16[1].key .. "," .. g16[2].key, "3:1,1:1")
    check("wrap: N1 is still sustaining",           g16[3].state .. "," .. g16[3].key, "0,2:1")

    -- The invariant holds across several loops (several 1/-1 pairs per key).
    local s2 = build()
    local voices2, streams2, order2 = sweep(function() return s2:voices{ cursor = { loop = true } } end, 0.13, 6.0)
    check("wrap: invariant (1 (0*) -1)* holds across loops", badAlternation(streams2, order2), 0)
    -- The point fires more than once -- proof loop restarts admit it, not just cycle 1.
    local pointOnes = 0
    for _, st in ipairs(streams2["1:1"]) do if st == 1 then pointOnes = pointOnes + 1 end end
    check("wrap: point fires on more than one loop", pointOnes > 1, true)

    -- Nothing sustains forever: across many loops, live count stays bounded
    -- by the number of spans that exist at all.
    local s3 = build()
    local voices3 = s3:voices{ cursor = { loop = true } }
    local maxCount = 0
    local t = 0
    while t <= 20 do -- 20 cycles of a 1.0-long loop
        voices3:at(t)
        if voices3:count() > maxCount then maxCount = voices3:count() end
        t = t + 0.4
    end
    check("wrap: live count never exceeds total spans", maxCount <= #voices3.spans, true)
end

-- ===========================================================================
-- H: outside the sequence
-- ===========================================================================
print("\n=== H: outside the sequence ===")

do
    -- Before the first event: :at() is an array, never nil.
    local s = Sequencer:new{ times = { [5] = { events = { { duration = 1 } } } } }
    local v = s:voices()
    local r = v:at(-10)
    check(":at() before the sequence returns a table, not nil", type(r), "table")
    check(":at() before the sequence: nothing to report",       #r, 0)
end

do
    -- Past a clipped run: everything sounding gets ended.
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 10 } }, _dur = 5 } } }
    local v = s:voices{ cursor = { clip = true } }
    v:at(0)
    v:at(3) -- sustaining, well short of the clip boundary
    local final = v:at(6)  -- clip's own one last frame (Cursor:at emits at lt>dur, the first such call)
    check("clip: final frame still reports the sustaining voice", final[1].state, 0)
    local past = v:at(7)   -- Cursor:at now returns nil
    check(":at() past a clipped run returns a table, not nil",  type(past), "table")
    check("clip: the tick after clip ends still-sounding voices", past[1].state, -1)
end

do
    -- Parked, then resumed: a member that both started and ended between the
    -- two ticks is still reported. This is the real-score bug in miniature --
    -- routed through the seek branch it vanished with neither a 1 nor a -1.
    local s = Sequencer:new{ times = {
        [1] = { events = { { duration = 0.1 } } },  -- [1, 1.1] -- wholly inside the gap
        [5] = { events = { { duration = 1 } } },    -- [5, 6]   -- covers the resume tick
    } }
    local v = s:voices()
    check("parked: the tick before the sequence reports nothing", #v:at(0), 0)
    local r = v:at(5.5)
    check("parked resume: both members reported",   #r, 2)
    check("parked resume: the skipped-over one fires 1", r[1].state .. "," .. r[1].key, "1,1:1")
    check("parked resume: the covering one fires 1",     r[2].state .. "," .. r[2].key, "1,2:1")
    local nxt = v:at(5.6)
    check("parked resume: the skipped-over one then ends", nxt[1].state .. "," .. nxt[1].key, "-1,1:1")
end

do
    -- A nil tick still advances the Cursor's cycle counter, so a parked
    -- resume under `loop` can arrive with wrapped = true. Parked must win:
    -- the wrap branch's tail flush would fire every span in the sequence at
    -- once, none of which was ever reached.
    local s = Sequencer:new{ times = {
        [0.5] = { events = { { duration = 0.05 } } },              -- [0.5, 0.55]
        [0.8] = { events = { { duration = 0.05 } }, _dur = 0.2 },  -- [0.8, 0.85]; loop length 1.0
    } }
    local v = s:voices{ cursor = { loop = true } }
    check("parked+loop: setup, loop length",        s:duration(), 1)
    check("parked+loop: the early tick parks",      #v:at(0.2), 0)
    local r = v:at(1.6) -- cycle 1, lt = 0.6: wrapped AND parked
    check("parked+loop: only the reached span is admitted", #r, 1)
    check("parked+loop: it is the first span",      r[1].key, "1:1")
    check("parked+loop: admitted as NEW",           r[1].state, 1)
end

do
    -- :reset() clears the parked flag as well, so the next tick is a fresh
    -- Voices' first tick (a seek) and not a forward resume.
    local s = Sequencer:new{ times = {
        [1] = { events = { { duration = 0.1 } } },  -- [1, 1.1] -- passed over
        [5] = { events = { { duration = 1 } } },    -- [5, 6]   -- covers the tick
    } }
    local v = s:voices()
    v:at(0)      -- parks
    v:reset()
    local r = v:at(5.5)
    check(":reset() clears parked: seek semantics", #r, 1)
    check(":reset() clears parked: only the covering voice", r[1].key, "2:1")
end

do
    -- :allOff()
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 1 } } } } }
    local v = s:voices()
    v:at(0)
    v:at(0.5) -- sustaining
    check(":allOff() before: something is live",   v:count() > 0, true)
    local off = v:allOff()
    check(":allOff() returns every live voice, marked -1", off[1].state, -1)
    check(":allOff() leaves none live",             v:count(), 0)
end

do
    -- :reset()
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 1 } } } } }
    local v = s:voices()
    v:at(0)
    v:at(0.5)
    v:reset()
    check(":reset() clears live voices",            v:count(), 0)
    check(":reset() rewinds the scan pointer",       v.scan, 1)
end

-- ===========================================================================
-- I: data stash identity
-- ===========================================================================
print("\n=== I: data stash identity ===")

do
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 1 } } } } } -- span [0,1]
    local v = s:voices()
    local a = v:at(0)     -- state 1
    local dataAtNew = a[1].data
    local b = v:at(0.5)   -- state 0
    local dataAtSustain = b[1].data
    local c = v:at(1.0)   -- state -1
    local dataAtEnd = c[1].data
    check("data: same table at 1 and 0",            dataAtNew == dataAtSustain, true)
    check("data: same table at 0 and -1",           dataAtSustain == dataAtEnd, true)
end

do
    local s = Sequencer:new{ times = { [0] = { events = { { duration = 10 } } } } } -- span [0,10]
    local v = s:voices()
    v:at(0)
    v:at(5)
    local before
    for _, live in ipairs(v:live()) do before = live end
    before.data.tag = "old" -- stash something in the pre-seek voice's data
    local seek = v:at(3)    -- backward seek, resumes into the same span afresh
    check("data: a voice readmitted after a seek gets a fresh table", seek[2].data == before.data, false)
    check("data: the fresh table is empty",         next(seek[2].data), "nil")
end

-- ===========================================================================
-- J: the real score
-- ===========================================================================
print("\n=== J: the real score (exported-score-sequence.lua) ===")

do
    local ok, data = pcall(dofile, "proj/svg-score-player/exported-score-sequence.lua")
    if not ok then
        print("SKIP: could not load proj/svg-score-player/exported-score-sequence.lua: " .. tostring(data))
    else
        local seq = Sequencer:new():from_array(data, "time")
        -- The copy is svg-parse-to-data's system-test_dynamics score (both
        -- pages). 144 events / 190 members are its sidecar's own `stream`
        -- counts (exported-score-info.lua), so they check the read against the
        -- export, not against this code.
        check("real score: event count",            #seq.sortedTimes, 144)

        local voices = seq:voices{}
        check("real score: member/span count",       #voices.spans, 190)

        local maxMembers = 0
        for _, t in ipairs(seq.sortedTimes) do
            local ev = seq.times[t]
            local n = (type(ev.events) == "table") and #ev.events or 1
            if n > maxMembers then maxMembers = n end
        end
        check("real score: max members in one event", maxMembers, 4)

        -- Max concurrent voices, swept finely enough to catch every overlap.
        local maxLive = 0
        local sweepVoices = seq:voices{}
        local t = 0
        local dur = seq:duration()
        while t <= dur + 1 do
            sweepVoices:at(t)
            if sweepVoices:count() > maxLive then maxLive = sweepVoices:count() end
            t = t + 0.01
        end
        -- Measured off this code on 2026-10-30, not derived independently.
        check("real score: max voices sounding at once", maxLive, 6)

        -- The invariant, swept at a couple of tick rates fine enough to
        -- reach the score's own first event (0.474s) before it, so no early
        -- short member is skipped over before the playhead ever starts.
        -- step=3.0 is far coarser than the score's shortest member and
        -- starts well before its first event (0.474) -- the case that lost
        -- 4 of 77 voices (on the older system-test copy) while a parked resume was read as a seek.
        for _, step in ipairs({ 0.05, 0.37, 3.0 }) do
            local sq = Sequencer:new():from_array(data, "time")
            local vv, streams, order = sweep(function() return sq:voices{} end, step, dur + 2 + 2 * step)
            check(string.format("real score: step=%-4g invariant holds for every voice", step),
                badSingleLifetimes(streams, order), 0)
            check(string.format("real score: step=%-4g distinct voices == #spans", step),
                #order, #vv.spans)
        end
    end
end

-- ===========================================================================
-- K: catchUp = false -- declining spans the playhead has already left
-- ===========================================================================
print("\n=== K: catchUp = false ===")

do
    -- Parked, then a resume well into the piece. With catchUp the forward
    -- window fires everything it walked past; without it, only what is
    -- actually sounding at the resume tick.
    local function build()
        return Sequencer:new{ times = {
            [1] = { events = { { duration = 0.1 } } },  -- [1, 1.1]  -- long over
            [2] = { events = { {} } },                  -- point at 2 -- long over
            [3] = { events = { { duration = 5 } } },    -- [3, 8]    -- still sounding
            [9] = { events = { { duration = 1 } } },    -- [9, 10]   -- not reached yet
        } }
    end

    local a = build():voices{}
    a:at(0)                       -- parks
    local ra = a:at(5)
    check("catchUp default: the whole passed burst fires", #ra, 3)

    local b = build():voices{ catchUp = false }
    b:at(0)                       -- parks
    local rb = b:at(5)
    check("catchUp=false: only what is sounding",   #rb, 1)
    check("catchUp=false: it is the covering span", rb[1].key, "3:1")
    check("catchUp=false: admitted as NEW",         rb[1].state, 1)
    check("catchUp=false: phase is where it really is",
        string.format("%.1f", rb[1].phase), "0.4")
    -- The declined spans are consumed, not deferred: the pointer moved past
    -- them, so a later tick must not fire them after the fact.
    local nxt = b:at(5.5)
    check("catchUp=false: declined spans do not fire later", #nxt, 1)
    check("catchUp=false: that one is the sustain", nxt[1].state, 0)
    -- What DID fire still obeys the invariant, and later onsets are normal.
    local later = b:at(9.5)
    check("catchUp=false: the sounding voice still ends", later[1].state, -1)
    check("catchUp=false: a later onset fires normally",  later[2].state .. "," .. later[2].key, "1,4:1")
end

do
    -- A point exactly on the tick has not been left, so it survives; one the
    -- playhead is past has, so it does not.
    local s = Sequencer:new{ times = {
        [1] = { events = { {} } },   -- passed
        [2] = { events = { {} } },   -- lands exactly on the tick
    } }
    local v = s:voices{ catchUp = false }
    v:at(0)                        -- parks
    local r = v:at(2)
    check("catchUp=false: a point exactly on the tick survives", #r, 1)
    check("catchUp=false: it is the one at t=2",    r[1].key, "2:1")
end

do
    -- The wrap tail is by definition already over, so catchUp=false declines
    -- all of it -- and nothing is left sustaining forever as a result.
    local s = Sequencer:new{ times = {
        [0]   = { events = { { duration = 0.05 } } },
        [0.9] = { events = { { duration = 0.05 } }, _dur = 0.1 },  -- unreached tail
    } }
    local v = s:voices{ cursor = { loop = true }, catchUp = false }
    v:at(0)
    v:at(0.5)
    local wrapped = v:at(1.2)      -- wraps; TAIL at 0.9 was never reached
    check("catchUp=false: the wrap tail is declined", #wrapped, 0)
    check("catchUp=false: nothing left sounding after the wrap", v:count(), 0)
    local top = v:at(1.5)          -- lt = 0.5: cycle 1's own [0,0.05] is over too
    check("catchUp=false: the new cycle declines its passed onset", #top, 0)
end

do
    -- On the real score: starting mid-piece admits only the notes actually
    -- sounding there, and the invariant still holds for every one that fires.
    local ok, data = pcall(dofile, "proj/svg-score-player/exported-score-sequence.lua")
    if not ok then
        print("SKIP: exported-score-sequence.lua unavailable")
    else
        local seq = Sequencer:new():from_array(data, "time")
        local ref = seq:voices{}                       -- fine sweep, for the truth
        local t, sounding = 0, 0
        while t <= 15 do ref:at(t); t = t + 0.01 end
        sounding = ref:count()

        local v = seq:voices{ catchUp = false }
        v:at(0)                                        -- parks
        local r = v:at(15)
        check("real score: mid-piece start admits only what sounds there",
            #r, sounding)
        check("real score: mid-piece start is far short of the 190 spans",
            #r < 10, true)

        -- Every voice that fires from here on still gets exactly one 1 and
        -- one -1: catchUp drops spans, it does not break the shape.
        local streams, order = {}, {}
        for _, rec in ipairs(r) do streams[rec.key] = { rec.state }; order[#order + 1] = rec.key end
        t = 15.05
        while t <= seq:duration() + 2 do
            for _, rec in ipairs(v:at(t)) do
                if streams[rec.key] == nil then streams[rec.key] = {}; order[#order + 1] = rec.key end
                local st = streams[rec.key]; st[#st + 1] = rec.state
            end
            t = t + 0.05
        end
        check("real score: catchUp=false still obeys the invariant",
            badSingleLifetimes(streams, order), 0)
    end
end

print(fails == 0 and "\nALL PASS" or ("\n" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
