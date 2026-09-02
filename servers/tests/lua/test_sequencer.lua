-- File: servers/tests/lua/test_sequencer.lua
--
-- Standalone regression tests for lib.Sequencer: construction, combinators,
-- cursors, and the phrase language. Not wired into the C++ cvgl_tests binary --
-- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_sequencer.lua
--
-- Exits non-zero if any assertion fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path
local Sequencer = require("lib.Sequencer")
local easing = require("lib.easing")

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-52s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end
local function times_of(seq)
    local o = {}
    for _, t in ipairs(seq.sortedTimes) do o[#o + 1] = string.format("%g", t) end
    return table.concat(o, ",")
end

print("=== construction ===")
local a = Sequencer:new{ times = { [0] = { n = "a1" }, [1] = { n = "a2" } } }
local b = Sequencer:new{ times = { [0] = { n = "b1" }, [2] = { n = "b2" } } }
check("new auto-indexes (no explicit :init)",  times_of(a), "0,1")
check("from_array",                            times_of(Sequencer:new():from_array(
    { { time = 0, n = 1 }, { time = 1, n = 2 } }, "time")), "0,1")

local steps = Sequencer.fromSteps(0.1, { { note = 60 }, { note = 64 }, { note = 67 }, { note = 72 } })
check("fromSteps spacing",                     times_of(steps), "0,0.1,0.2,0.3")
check("fromSteps sets _dur",                   steps.times[0]._dur, 0.1)
check("fromSteps duration = n*step",           steps:duration(), 0.4)
check("fromSteps keeps payload",               steps.times[0].note, 60)
local rests = Sequencer.fromSteps(0.1, { { note = 60 }, false, { note = 64 } })
check("fromSteps `false` is a one-step rest",  times_of(rests), "0,0.2")
local ovr = Sequencer.fromSteps(0.1, { { note = 60, _dur = 0.05 } })
check("fromSteps honours explicit _dur",       ovr:duration(), 0.05)

-- step is a default, not a grid: entries advance by their own _dur
local uneven = Sequencer.fromSteps(0.1, {
    { note = 60 },              -- 0.0,  lasts 0.1
    { note = 64, _dur = 0.25 }, -- 0.1,  lasts 0.25
    { note = 67 },              -- 0.35, lasts 0.1
})
check("fromSteps non-uniform times",           times_of(uneven), "0,0.1,0.35")
check("fromSteps non-uniform duration",        uneven:duration(), 0.45)
local numeric_rest = Sequencer.fromSteps(0.1, {
    { note = 60 }, 0.05, { note = 64 },
})
check("fromSteps numeric entry is a rest",     times_of(numeric_rest), "0,0.15")
check("numeric rest does not create an event", numeric_rest:length(), 2)
local dotted = Sequencer.fromSteps(0.1, {
    { n = 1 }, { n = 2 }, { n = 3, _dur = 0.15 }, { n = 4 },
})
check("dotted note shifts what follows",       times_of(dotted), "0,0.1,0.2,0.35")
check("uneven pattern still concatenates",     times_of(Sequencer.concat(uneven, uneven)),
    "0,0.1,0.35,0.45,0.55,0.8")

print("\n=== metadata namespace ===")
check("isMeta('_dur')",                        Sequencer.isMeta("_dur"), true)
check("isMeta('dur') is payload now",          Sequencer.isMeta("dur"), false)
check("isMeta('note')",                        Sequencer.isMeta("note"), false)
local pl = Sequencer.payload({ note = 60, amp = 0.5, _dur = 0.1, _ease = print })
check("payload strips _dur",                   pl._dur, "nil")
check("payload keeps note",                    pl.note, 60)
check("payload keeps amp",                     pl.amp, 0.5)
check("payload strips _ease",                  pl._ease, "nil")
-- a payload key literally named "dur" no longer affects sequence length
local synth = Sequencer:new{ times = { [0] = { dur = 2.0 }, [4] = { dur = 1.0 } } }
check("payload 'dur' does not change length",  synth:duration(), 4)

print("\n=== combinators ===")
check("shift(10)",                             times_of(a:shift(10)), "10,11")
check("scale(2)",                              times_of(a:scale(2)), "0,2")
check("scale scales _dur",                     steps:scale(2).times[0]._dur, 0.2)
check("a unchanged (purity)",                  times_of(a), "0,1")
check("slice [0,1)",                           times_of(a:slice(0, 1)), "0")
check("slice+shift rebase",                    times_of(a:slice(1, 9):shift(-1)), "0")
check("filter",                                times_of(a:filter(function(e) return e.n == "a2" end)), "1")
check("map transforms payload",                a:map(function(e) e.n = e.n .. "!"; return e end).times[0].n, "a1!")
check("map returning nil drops",               times_of(a:map(function(e, t) if t == 0 then return nil end return e end)), "1")
check("mapTimes swing",                        times_of(steps:mapTimes(function(t, e, i)
    return (i % 2 == 0) and t + 0.02 or t end)), "0,0.12,0.2,0.32")
check("mapTimes nil drops",                    times_of(steps:mapTimes(function(t, e, i)
    return (i <= 2) and t or nil end)), "0,0.1")
check("merge(a,b)",                            times_of(Sequencer.merge(a, b)), "0,1,2")
check("a:merge(b) method form",                times_of(a:merge(b)), "0,1,2")
check("merge collision -> later wins",         Sequencer.merge(a, b).times[0].n, "b1")
check("concat offsets by duration()",          times_of(Sequencer.concat(a, b)), "0,1,3")
check("concat of fromSteps abuts cleanly",     times_of(Sequencer.concat(steps, steps)), "0,0.1,0.2,0.3,0.4,0.5,0.6,0.7")
check("repeatN(3) with _dur",                  steps:repeatN(3):length(), 12)
check("repeatN(3) duration",                   steps:repeatN(3):duration(), 1.2)
check("reverse",                               times_of(a:reverse()), "0,1")
check("reverse swaps payloads",                a:reverse().times[0].n, "a2")
check("deep-copied, not aliased",              (function()
    local s = a:shift(0); s.times[0].n = "MUT"; return a.times[0].n end)(), "a1")

print("\n=== duration ===")
local d = Sequencer:new{ times = { [0] = { _dur = 10 }, [4] = { _dur = 1 } } }
check("max(t+_dur), not last only",            d:duration(), 10)
check("empty sequence",                        Sequencer:new():duration(), 0)

print("\n=== editing ===")
local e = Sequencer:new{ times = { [0] = { n = 1 } } }
e:setEvent(5, { n = 2 })
check("setEvent re-indexes",                   times_of(e), "0,5")
e:removeEvent(0)
check("removeEvent re-indexes",                times_of(e), "5")

print("\n=== stateless :at ===")
local sa = Sequencer:new{ times = { [0] = { n = 1 }, [1] = { n = 2 }, [2] = { n = 3 } } }
check("before start -> nil",                   sa:at(-1), "nil")
check("at(0)",                                 sa:at(0).event.n, 1)
check("at(1.5) holds previous",                sa:at(1.5).event.n, 2)
check("at(99) holds last",                     sa:at(99).event.n, 3)
check("at idx",                                sa:at(1.5).idx, 2)
check("at phase",                              string.format("%.2f", sa:at(1.5).phase), "0.50")
check("at with interp",                        Sequencer:new{ times = { [0] = { v = 0 }, [2] = { v = 10 } } }
    :at(1, { interp = true }).event.v, 5)

print("\n=== cursor: basics + changed ===")
local cur = sa:cursor()
check("before start -> nil",                   cur:at(-1), "nil")
check("t=0 idx",                               cur:at(0).idx, 1)
check("t=0.5 changed=false",                   cur:at(0.5).changed, false)
check("t=1.0 changed=true",                    cur:at(1.0).changed, true)
check("t=1.0 event",                           cur:at(1.0).event.n, 2)

print("\n=== cursor: independence ===")
local audio  = sa:cursor()
local visual = sa:cursor{ offset = 1.0 }
check("audio t=2",                             audio:at(2.0).event.n, 3)
check("visual t=2 (offset 1)",                 visual:at(2.0).event.n, 2)
check("audio unaffected",                      audio:at(2.0).event.n, 3)
check("audio 'changed' not eaten",             audio:at(2.0).changed, false)

print("\n=== cursor: looping ===")
local lc = sa:cursor{ loop = true }
lc:at(0); lc:at(1.0)
local w = lc:at(2.0)
check("wrap sets wrapped",                     w.wrapped, true)
check("wrap sets changed",                     w.changed, true)
check("wrap returns to idx 1",                 w.idx, 1)
check("loop reports local time",               lc:at(3.0).t, 1)
-- a fromSteps pattern loops on the beat: 4 steps x 3 cycles, no drift
local lsteps = steps:cursor{ loop = true }
local fired, wraps = 0, 0
for tick = 0, 119 do
    local r = lsteps:at(tick * 0.01)
    if r and r.changed then
        fired = fired + 1
        if r.wrapped then wraps = wraps + 1 end
    end
end
check("fromSteps loop: steps fired",           fired, 12)
check("fromSteps loop: wraps",                 wraps, 2)

print("\n=== cursor: rate ===")
check("rate=2 -> t=0.5 acts like t=1",         sa:cursor{ rate = 2 }:at(0.5).idx, 2)

print("\n=== cursor: interp + ease ===")
check("interp midpoint",                       Sequencer:new{ times = { [0] = { v = 0 }, [2] = { v = 10 } } }
    :cursor{ interp = true }:at(1.0).event.v, 5)
check("per-event _ease (inQuad)",              Sequencer:new{ times = {
    [0] = { v = 0, _ease = easing.inQuad }, [2] = { v = 10 } } }
    :cursor{ interp = true }:at(1.0).event.v, 2.5)
check("cursor-wide ease fallback",             Sequencer:new{ times = { [0] = { v = 0 }, [2] = { v = 10 } } }
    :cursor{ interp = true, ease = easing.inQuad }:at(1.0).event.v, 2.5)
check("_ease beats cursor ease",               Sequencer:new{ times = {
    [0] = { v = 0, _ease = easing.linear }, [2] = { v = 10 } } }
    :cursor{ interp = true, ease = easing.inQuad }:at(1.0).event.v, 5)
check("_ease survives resolve uncalled",       Sequencer:new{ times = {
    [0] = { v = 0, _ease = easing.inQuad }, [2] = { v = 10 } } }
    :cursor{ interp = true, resolve = true }:at(1.0).event.v, 2.5)

print("\n=== cursor: clip ===")
local cc = Sequencer:new{ times = { [0] = { v = 0 }, [1] = { v = 1 } } }:cursor{ clip = true }
cc:at(0)
check("clip emits one final frame",            cc:at(5.0) ~= nil, true)
check("clip then stops",                       cc:at(6.0), "nil")

print("\n=== cursor: oneshot + trigger ===")
local osc = Sequencer:new{ times = { [0] = { v = 0 }, [1] = { v = 1 } } }:cursor{ oneshot = true }
check("oneshot silent before trigger",         osc:at(0), "nil")
check("not playing",                           osc:isPlaying(), false)
osc:trigger(5.0)
check("playing after trigger",                 osc:isPlaying(), true)
check("plays from trigger time",               osc:at(5.0).event.v, 0)
check("silent after finishing",                (function() osc:at(7.0); return osc:at(8.0) end)(), "nil")
check("no longer playing",                     osc:isPlaying(), false)

local tc = Sequencer:new{ times = { [0] = { v = 0 }, [1] = { v = 1 } } }:cursor{ interp = true }
local cb = false
tc:trigger(0, { scalar = 2, callback = function() cb = true end })
check("trigger callback fired",                cb, true)
check("scalar=2 stretches",                    tc:at(1.0).event.v, 0.5)

print("\n=== cursor: resolve generators ===")
local gc = Sequencer:new{ times = {
    [0] = { gen = function(x) return "got:" .. tostring(x) end,
            nest = { deep = function(x) return "deep:" .. tostring(x) end } },
    [1] = { gen = "x" },
} }:cursor{ resolve = true, resolveArgs = 42 }
local g = gc:at(0)
check("generator receives args",               g.event.gen, "got:42")
check("nested generator receives args",        g.event.nest.deep, "deep:42")

print("\n=== aliasing ===")
local ac = sa:cursor()
ac:at(0).event.n = 999
check("default: live ref (documented)",        sa.times[0].n, 999)
sa.times[0].n = 1
sa:cursor{ copy = true }:at(0).event.n = 777
check("copy=true protects sequence",           sa.times[0].n, 1)

print("\n=== time snapping ===")
local sp = Sequencer.fromSteps(0.1, (function()
    local t = {} for i = 1, 8 do t[i] = { n = i - 1 } end return t end)())
check("reverse key snaps to exactly 0",        sp:reverse().times[0] ~= nil, true)
check("reverse: last event first",             sp:reverse().times[0].n, 7)
check("shift roundtrip snaps clean",           sp:shift(0.3):shift(-0.3).times[0] ~= nil, true)
check("repeatN keys stay addressable",         sp:repeatN(3).times[1.6] ~= nil, true)

print("\n=== toXY (SC bridge) ===")
local function xy_str(t)
    local ox, oy = {}, {}
    for i, v in ipairs(t.x) do ox[i] = string.format("%.4g", v) end
    for i, v in ipairs(t.y) do oy[i] = string.format("%.4g", v) end
    return "x=" .. table.concat(ox, ",") .. " y=" .. table.concat(oy, ",")
end

local lin = Sequencer:new{ times = { [0] = { freq = 100 }, [1] = { freq = 200 } } }
check("toXY: linear known shape",              xy_str(lin:toXY("freq", 5)),
    "x=0,0.25,0.5,0.75,1 y=100,125,150,175,200")

local eased = Sequencer:new{ times = {
    [0] = { v = 0, _ease = easing.inQuad }, [1] = { v = 10 } } }
check("toXY: per-segment _ease respected",     xy_str(eased:toXY("v", 3)),
    "x=0,0.5,1 y=0,2.5,10")

check("toXY: n < 2 errors",                    select(2, pcall(function() return lin:toXY("freq", 1) end))
    :find("n >= 2") ~= nil, true)
check("toXY: zero duration errors",            select(2, pcall(function()
    return Sequencer:new{ times = { [0] = { v = 1 } } }:toXY("v", 4) end)):find("zero duration") ~= nil, true)
check("toXY: non-numeric key errors",          select(2, pcall(function()
    return Sequencer:new{ times = { [0] = {}, [1] = { v = 5 } } }:toXY("v", 2) end))
    :find("not a number") ~= nil, true)

-- n omitted: one breakpoint per event, at its own native time
check("toXY: no n -> one point per event",     xy_str(lin:toXY("freq")), "x=0,1 y=100,200")
local uneven = Sequencer.fromSteps(0.1, { { v = 0 }, { v = 10, _dur = 0.3 }, { v = 5 } })
check("toXY: no n -> native times, uneven spacing", xy_str(uneven:toXY("v")),
    xy_str{ x = { 0 / 0.5, 0.1 / 0.5, 0.4 / 0.5 }, y = { 0, 10, 5 } })
check("toXY: no n -> _ease doesn't distort the events' own values (ease(0)=0)",
    xy_str(eased:toXY("v")), "x=0,1 y=0,10")
check("toXY: no n, fewer than 2 events errors", select(2, pcall(function()
    return Sequencer:new{ times = { [5] = { v = 1 } } }:toXY("v") end))
    :find("at least 2 events") ~= nil, true)

-- round-trip: a sequence built with a combinator, then bridged
local rt = Sequencer:new{ times = { [0] = { v = 0 }, [1] = { v = 10 } } }:reverse()
check("toXY: survives :reverse()",             xy_str(rt:toXY("v", 3)), "x=0,0.5,1 y=10,5,0")

print("\n=== phrase language ===")
local lang = {
    x = function() return { hit = true, amp = 0.9 } end,
    ["."] = function() return { hit = false } end,
    default = function() return { hit = false } end,
}
check("phraseLangLookup by phase",             Sequencer.phraseLangLookup(0, "x.", lang).char, "x")
check("phrase phase=1.0 clamps",               Sequencer.phraseLangLookup(1.0, "x.", lang).char, ".")
check("phraseLangLookupIDX wraps",             Sequencer.phraseLangLookupIDX(3, "x.", lang).char, "x")
check("phrase generates event",                Sequencer.phraseLangLookupIDX(1, "x.", lang).event.amp, 0.9)
check("phrase empty string -> err",            Sequencer.phraseLangLookup(0, "", lang).err, "?")

print("\n=== cursor: curves, numeric interp, delta/relPhase, crossed ===")
-- All new in the Lookup phase. The suite above passing UNCHANGED is what
-- proves these are additive; these check they actually do something.
local function approx(v) return string.format("%.4f", v) end

local ramp = Sequencer:new{ times = { [0] = { v = 0 }, [1] = { v = 10 } } }

-- interp accepts 0/1 as well as booleans. The 0 case is the one that matters:
-- 0 is TRUTHY in Lua, so an unnormalized `if opts.interp` reads it as "yes".
check("interp = 1 equals interp = true",
    ramp:cursor{ interp = 1 }:at(0.5).event.v,
    ramp:cursor{ interp = true }:at(0.5).event.v)
check("interp = 0 equals interp = false",
    ramp:cursor{ interp = 0 }:at(0.5).event.v,
    ramp:cursor{ interp = false }:at(0.5).event.v)
check("interp = 0 does NOT interpolate",      ramp:cursor{ interp = 0 }:at(0.5).event.v, 0)
check("Cursor:set normalizes interp = 0",
    tostring(ramp:cursor{ interp = true }:set{ interp = 0 }.interp), "false")

-- curve shapes the segment: curveEase(4) at u=0.5 is
-- (exp(2)-1)/(exp(4)-1) = 0.11920, so v = 1.1920 -- well below the linear 5.
check("cursor-wide curve shapes interpolation",
    approx(ramp:cursor{ interp = true, curve = 4 }:at(0.5).event.v), "1.1920")
check("curve = 0 is linear",
    approx(ramp:cursor{ interp = true, curve = 0 }:at(0.5).event.v), "5.0000")

local perEvent = Sequencer:new{ times = { [0] = { v = 0, _curve = 4 }, [1] = { v = 10 } } }
check("per-event _curve overrides cursor curve",
    approx(perEvent:cursor{ interp = true, curve = -4 }:at(0.5).event.v), "1.1920")

local bothKeys = Sequencer:new{
    times = { [0] = { v = 0, _curve = 4, _ease = function(u) return u end }, [1] = { v = 10 } } }
check("_ease beats _curve on one event",
    approx(bothKeys:cursor{ interp = true }:at(0.5).event.v), "5.0000")

-- delta and relPhase are reported, not just consumed. phase stays RAW.
local gap = Sequencer:new{ times = { [0] = { v = 1 }, [0.25] = { v = 2 } } }
check("delta is the gap to the next event",      gap:cursor():at(0).delta, 0.25)

-- A _dur SHORTER than the gap to the next event is the case where phase
-- legitimately exceeds 1: the event is over but the next has not begun.
-- Existing callers rely on seeing that, so `phase` is never clamped in
-- place -- `relPhase` is the clamped companion.
local short = Sequencer:new{ times = { [0] = { v = 1, _dur = 0.1 }, [0.5] = { v = 2 } } }
check("delta prefers _dur over the gap",         short:cursor():at(0).delta, 0.1)
check("phase stays raw (> 1 past a short _dur)", short:cursor():at(0.3).phase > 1, true)
check("relPhase clamps that same tick to 1",     short:cursor():at(0.3).relPhase, 1)
check("relPhase equals phase inside a segment",
    approx(short:cursor():at(0.05).relPhase), approx(short:cursor():at(0.05).phase))

-- crossed: off by default, populated when a tick jumps several events.
local eight = Sequencer:new{ times = {
    [0] = { i = 1 }, [0.1] = { i = 2 }, [0.2] = { i = 3 }, [0.3] = { i = 4 },
    [0.4] = { i = 5 }, [0.5] = { i = 6 }, [0.6] = { i = 7 }, [0.7] = { i = 8 } } }
check("crossed is nil without stepQueue",        eight:cursor():at(0.5).crossed, "nil")

local cq = eight:cursor{ stepQueue = 1 }
cq:at(0)
check("crossed empty on a one-step advance",     #cq:at(0.1).crossed, 0)
check("crossed lists steps jumped over",         table.concat(cq:at(0.5).crossed, ","), "3,4,5")
check("landing idx excluded from crossed",       cq:at(0.7).idx, 8)

local cr = eight:cursor{ stepQueue = 1 }
cr:at(0.5)
check("stepQueue = 1 ignores a backward jump",   #cr:at(0.1).crossed, 0)
local cb = eight:cursor{ stepQueue = 2 }
cb:at(0.5)
check("stepQueue = 2 admits a backward jump",    table.concat(cb:at(0.1).crossed, ","), "5,4,3")

check("Sequencer.Lookup is re-exported",         type(Sequencer.Lookup), "table")

print("\n=== edge cases ===")
check("empty sequence cursor -> nil",          Sequencer:new():cursor():at(0), "nil")
check("empty sequence :at -> nil",             Sequencer:new():at(0), "nil")
check("single event cursor",                   Sequencer:new{ times = { [0] = { n = 1 } } }:cursor():at(5).event.n, 1)
check("scalar event does not crash",           Sequencer:new{ times = { [0] = 5, [1] = 10 } }:at(0.5).event, 5)
check("scalar event with interp",              Sequencer:new{ times = { [0] = 5, [1] = 10 } }
    :at(0.5, { interp = true }).event, 5)

print(fails == 0 and "\nALL PASS" or ("\n" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
