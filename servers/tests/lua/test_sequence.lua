-- File: servers/tests/lua/test_sequence.lua
--
-- Standalone regression tests for lib.Sequence: construction, the pure read
-- seq:at, combinators, resolve/payload, toXY. Not wired into the C++
-- cvgl_tests binary -- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_sequence.lua
--
-- Exits non-zero if any assertion fails. Spec: docs/sequence-redesign-plan.md.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path
local Sequence = require("lib.Sequence")

local fails, total = 0, 0
local function check(name, got, want)
    total = total + 1
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-56s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end
local function approx(name, got, want)
    total = total + 1
    local ok = type(got) == 'number' and math.abs(got - want) < 1e-9
    if not ok then fails = fails + 1 end
    print(string.format("%-56s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end
local function times_of(seq)
    local o = {}
    for _, t in ipairs(seq.sortedTimes) do o[#o + 1] = string.format("%g", t) end
    return table.concat(o, ",")
end

print("=== construction ===")
local a = Sequence.times{ [0] = { n = "a1" }, [1] = { n = "a2" } }
check("times indexes",                       times_of(a), "0,1")
check("times keeps data in segments field",  a.segments[1].n, "a2")
check("length",                              a:length(), 2)

local steps = Sequence.steps(0.1, { { note = 60 }, { note = 64 }, { note = 67 }, { note = 72 } })
check("steps spacing",                       times_of(steps), "0,0.1,0.2,0.3")
check("steps writes _dur",                   steps.segments[0]._dur, 0.1)
approx("steps duration = n*dur",             steps:duration(), 0.4)
check("steps keeps payload",                 steps.segments[0].note, 60)

local rests = Sequence.steps(0.1, { { note = 60 }, false, { note = 64 } })
check("steps false = rest of dur",           times_of(rests), "0,0.2")
local numrest = Sequence.steps(0.1, { { note = 60 }, 0.25, { note = 64 } })
check("steps number = rest of that length",  times_of(numrest), "0,0.35")
local own = Sequence.steps(0.1, { { note = 60, _dur = 0.3 }, { note = 64 } })
check("steps: own _dur sets spacing",        times_of(own), "0,0.3")
check("steps: own _dur kept",                own.segments[0]._dur, 0.3)
local src = { note = 1 }
Sequence.steps(0.5, { src })
check("steps does not mutate its input",     src._dur, "nil")
check("steps bad dur asserts",               pcall(Sequence.steps, 0, {}), false)
check("empty times",                         Sequence.times{}:length(), 0)

print("\n=== at: stepped, phases ===")
local s = Sequence.times{ [1] = { n = "a", _dur = 1 }, [2] = { n = "b" }, [4] = { n = "c", _dur = 2 } }
-- a lasts 1..2 (gap = dur), b lasts 2..4 (gap), c lasts 4..6 (_dur). duration = 6.
check("duration",                            s:duration(), 6)
local seg, rel, ph = s:at(0)
check("before first: first segment",         seg.n, "a")
check("before first: relPhase 0",            rel, 0)
check("before first: phase 0",               ph, 0)
seg, rel, ph = s:at(1.5)
check("inside a: segment",                   seg.n, "a")
check("inside a: relPhase",                  rel, 0.5)
approx("inside a: phase through whole",      ph, 1.5 / 6)
check("at a's start relPhase 0",             select(2, s:at(1)), 0)
seg, rel = s:at(3)
check("inside b: segment",                   seg.n, "b")
check("inside b: relPhase",                  rel, 0.5)
seg, rel = s:at(5)
check("inside c: segment",                   seg.n, "c")
check("inside c: relPhase",                  rel, 0.5)
local gapSeq = Sequence.times{ [0] = { n = "a", _dur = 0.5 }, [2] = { n = "b", _dur = 1 } }
seg, rel = gapSeq:at(1)
check("gap: segment still a",                seg.n, "a")
check("gap: relPhase holds at 1",            rel, 1)
check("shorter gap than _dur: gap wins",
    select(2, Sequence.times{ [0] = { _dur = 4 }, [1] = {} }:at(0.5)), 0.5)
seg, rel, ph = s:at(100)
check("after end: last segment",             seg.n, "c")
check("after end: relPhase 1",               rel, 1)
check("after end: phase 1",                  ph, 1)
check("returns own table (reference)",       rawequal(s:at(1.5), s.segments[1]), true)

local pts = Sequence.times{ [0] = { n = 1 }, [1] = { n = 2 } }
seg, rel, ph = pts:at(1)
check("last point (no _dur): relPhase 1",    rel, 1)
check("point sequence: duration = last time", pts:duration(), 1)
check("empty sequence: at -> nil",           Sequence.times{}:at(0), "nil")
check("empty sequence: duration 0",          Sequence.times{}:duration(), 0)
check("single segment before",               Sequence.times{ [2] = { n = 9 } }:at(0).n, 9)

print("\n=== at: loop ===")
local lp = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 1 } }
lp:set{ loop = true }
seg, rel, ph = lp:at(2.5)
check("loop true wraps by duration",         seg.n, "a")
check("loop true relPhase",                  rel, 0.5)
check("loop true phase",                     ph, 0.25)
check("loop true wraps twice",               lp:at(3.5).n, "b")
check("loop negative time wraps",            lp:at(-0.5).n, "b")
lp:set{ loop = 1.5 }
seg, rel, ph = lp:at(1.75)
check("loop number wraps by it",             seg.n, "a")
check("loop number phase through the loop",  ph, 0.25 / 1.5 * 1)
check("loop false by opts, no wrap",         lp:at(5, { loop = false }).n, "b")
check("opts loop does not store",            lp.loop, 1.5)
local zero = Sequence.times{ [0] = { n = 1 } }
zero:set{ loop = true }
check("loop with duration 0 does not wrap",  zero:at(5).n, 1)
check("set returns seq",                     zero:set{} == zero, true)

print("\n=== at: interpolation, ease, curve ===")
local ip = Sequence.times{ [0] = { v = 0, w = 10 }, [1] = { v = 10 } }
ip:set{ interp = true }
seg, rel = ip:at(0.25)
check("interp value",                        seg.v, 2.5)
check("interp key absent in target passes",  seg.w, 10)
check("interp returns fresh table",          rawequal(seg, ip.segments[0]), false)
check("interp doesn't touch the source",     ip.segments[0].v, 0)
check("interp relPhase",                     rel, 0.25)
check("interp last segment = copy of it",    ip:at(5).v, 10)
check("interp off by opts",                  ip:at(0.25, { interp = false }).v, 0)
check("interp 0 is off",                     Sequence.times{ [0] = { v = 0 }, [1] = { v = 10 } }:at(0.5, { interp = 0 }).v, 0)
local sq = function(p) return p * p end
check("ease via opts (one read)",            ip:at(0.5, { ease = sq }).v, 2.5)
ip:set{ ease = sq }
check("ease via set",                        ip:at(0.5).v, 2.5)
check("opts ease=false overrides set ease",  ip:at(0.5, { ease = false }).v, 5)
local ip2 = Sequence.times{ [0] = { v = 0, _ease = function(p) return 1 end }, [1] = { v = 10 } }
ip2:set{ interp = true, ease = sq }
check("segment _ease beats seq ease",        ip2:at(0.5).v, 10)
check("interp keeps _ease from source",      type(ip2:at(0.5)._ease), "function")
local ip3 = Sequence.times{ [0] = { v = 0, _curve = 4 }, [1] = { v = 10 } }
ip3:set{ interp = true }
local cv = ip3:at(0.5).v
check("segment _curve bends the line",       cv ~= 5 and cv > 0 and cv < 10, true)
local ip4 = Sequence.times{ [0] = { v = 0 }, [1] = { v = 10 } }
ip4:set{ interp = true, curve = 4 }
check("seq curve = same as segment _curve",  ip4:at(0.5).v, cv)
check("opts curve override",                 ip4:at(0.5, { curve = false }).v, 5)
local ip5 = Sequence.times{ [0] = { v = 0, _ease = function() return 1 end, _curve = 4 }, [1] = { v = 10 } }
check("_ease beats _curve",                  ip5:at(0.5, { interp = true }).v, 10)

print("\n=== editing ===")
local ed = Sequence.times{ [0] = { n = 1 } }
ed:setSegment(2, { n = 2 })
check("setSegment reindexes",                times_of(ed), "0,2")
check("setSegment returns seq",              ed:setSegment(1, { n = 3 }) == ed, true)
ed:removeSegment(0)
check("removeSegment",                       times_of(ed), "1,2")

print("\n=== combinators ===")
local base = Sequence.steps(0.1, { { note = 60 }, { note = 64 } })
local sh = base:shift(1)
check("shift times",                         times_of(sh), "1,1.1")
check("shift leaves receiver",               times_of(base), "0,0.1")
check("shift copies segments",               rawequal(sh.segments[1], base.segments[0]), false)
local sc = base:scale(2)
check("scale times",                         times_of(sc), "0,0.2")
check("scale _dur",                          sc.segments[0]._dur, 0.2)
local chord = Sequence.times{ [0] = { _dur = 1, _events = { { n = 1, _dur = 2 }, { n = 2 } } } }
check("scale scales _events _dur",           chord:scale(2).segments[0]._events[1]._dur, 4)
check("scale bad factor asserts",            pcall(base.scale, base, 0), false)
check("map",                                 base:map(function(e) return { note = e.note + 1, _dur = e._dur } end).segments[0].note, 61)
check("map nil drops",                       base:map(function(e, t) return t == 0 and e or nil end):length(), 1)
check("mapTimes",                            times_of(base:mapTimes(function(t, e, i) return t + i end)), "1,2.1")
check("mapTimes nil drops",                  base:mapTimes(function(t) return nil end):length(), 0)
check("filter",                              base:filter(function(e) return e.note > 60 end):length(), 1)
local sl = Sequence.steps(1, { { n = 1 }, { n = 2 }, { n = 3 } }):slice(1, 3)
check("slice half-open, absolute times",     times_of(sl), "1,2")
local rv = Sequence.steps(1, { { n = 1 }, { n = 2 }, { n = 3 } }):reverse()
check("reverse order",                       rv.segments[0].n .. rv.segments[1].n .. rv.segments[2].n, "321")
local rv2 = Sequence.times{ [0] = { n = 1, _dur = 0.5 }, [1] = { n = 2, _dur = 1 } }:reverse()
check("reverse mirrors [t,t+_dur)",          times_of(rv2), "0,1.5")
local cc = Sequence.concat(Sequence.steps(0.5, { { n = 1 } }), Sequence.steps(0.5, { { n = 2 } }))
check("concat offsets by duration",          times_of(cc), "0,0.5")
check("repeatN",                             times_of(base:repeatN(3)), "0,0.1,0.2,0.3,0.4,0.5")
local mg = Sequence.merge(Sequence.times{ [0] = { a = 1 } }, Sequence.times{ [0] = { b = 2 }, [1] = { c = 3 } })
check("merge shallow-merges same time",      mg.segments[0].a .. mg.segments[0].b, "12")
check("merge keeps later times",             times_of(mg), "0,1")

local cfg = Sequence.times{ [0] = { n = 1, _dur = 1 }, [1] = { n = 2, _dur = 1 } }
cfg:set{ loop = 5, interp = true, ease = sq, curve = 2 }
local function carries(x, name)
    check(name .. " carries settings",
        tostring(x.loop) .. tostring(x.interp) .. tostring(x.ease == sq) .. tostring(x.curve), "5truetrue2")
end
carries(cfg:shift(1), "shift"); carries(cfg:scale(2), "scale")
carries(cfg:map(function(e) return e end), "map"); carries(cfg:mapTimes(function(t) return t end), "mapTimes")
carries(cfg:filter(function() return true end), "filter"); carries(cfg:slice(0, 2), "slice")
carries(cfg:reverse(), "reverse"); carries(cfg:repeatN(2), "repeatN")
local other = Sequence.times{ [0] = { n = 3 } }
other:set{ loop = true }
carries(Sequence.concat(cfg, other), "concat (first wins)")
carries(Sequence.merge(cfg, other), "merge (first wins)")
check("concat: first has no settings -> none", Sequence.concat(other, cfg).loop, true)
check("new sequence has no settings",        Sequence.times{}.loop, "nil")

print("\n=== resolve / payload / isMeta ===")
local gen = { note = function(x) return x * 2 end, vel = 5, _ease = function() return 0 end,
              nest = { f = function(x) return x + 1 end }, _dur = 3 }
local r = Sequence.resolve(gen, 10)
check("resolve calls function fields",       r.note, 20)
check("resolve leaves plain fields",         r.vel, 5)
check("resolve leaves underscore functions", type(r._ease), "function")
check("resolve copies _dur",                 r._dur, 3)
check("resolve recurses",                    r.nest.f, 11)
check("resolve does not mutate",             type(gen.note), "function")
local p = Sequence.payload({ note = 1, _dur = 2, _events = {}, _ease = 1 })
check("payload drops underscore keys",       tostring(p._dur) .. tostring(p._events) .. tostring(p._ease), "nilnilnil")
check("payload keeps the rest",              p.note, 1)
check("isMeta _dur",                         Sequence.isMeta("_dur"), true)
check("isMeta note",                         Sequence.isMeta("note"), false)
check("isMeta non-string",                   Sequence.isMeta(3), false)
check("plain duration/endTime are payload",  Sequence.payload({ duration = 1, endTime = 2 }).duration, 1)
check("library ignores `duration` key",      Sequence.times{ [0] = { duration = 5 } }:duration(), 0)

print("\n=== toXY ===")
local xy = Sequence.times{ [0] = { f = 100, _dur = 1 }, [1] = { f = 200, _dur = 1 } }:toXY("f")
check("toXY native x",                       table.concat(xy.x, ","), "0,0.5")
check("toXY native y",                       table.concat(xy.y, ","), "100,200")
local xy3 = Sequence.times{ [0] = { f = 0, _dur = 1 }, [1] = { f = 10, _dur = 1 } }:toXY("f", 5)
check("toXY n x",                            table.concat(xy3.x, ","), "0,0.25,0.5,0.75,1")
check("toXY n y interpolates",               table.concat(xy3.y, ","), "0,5,10,10,10")
local xyl = Sequence.times{ [0] = { f = 0, _dur = 1 }, [1] = { f = 10, _dur = 1 } }
xyl:set{ loop = true, interp = false }
check("toXY n ignores loop/interp settings", table.concat(xyl:toXY("f", 5).y, ","), "0,5,10,10,10")
local xye = Sequence.times{ [0] = { f = 0, _dur = 1 }, [1] = { f = 10, _dur = 1 } }:toXY("f", 5, { ease = sq })
approx("toXY n ease",                         xye.y[2], 2.5)
check("toXY missing key asserts",            pcall(Sequence.toXY, Sequence.times{ [0] = { _dur = 1 }, [1] = { _dur = 1 } }, "f"), false)
check("toXY zero duration asserts",          pcall(Sequence.toXY, Sequence.times{}, "f"), false)

print(string.format("\n%d checks, %d failed", total, fails))
print(fails == 0 and "ALL PASS" or ("" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
