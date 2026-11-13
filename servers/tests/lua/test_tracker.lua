-- File: servers/tests/lua/test_tracker.lua
--
-- Standalone regression tests for lib.Tracker: event lifetimes over a
-- Sequence, reported as 1 = new / 0 = sustaining / -1 = ended. Not wired into
-- the C++ cvgl_tests binary -- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_tracker.lua
--
-- Exits non-zero if any assertion fails. Spec: docs/sequence-redesign-plan.md.
--
-- Ticks are shown as a string: each event as its data.n plus a state mark,
-- "+" new, "=" sustaining, "-" ended, in list order (ended, sustaining, new).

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

local MARK = { [1] = "+", [0] = "=", [-1] = "-" }
local function fmt(list)
    local o = {}
    for _, e in ipairs(list) do o[#o + 1] = tostring(e.data.n) .. MARK[e.state] end
    return table.concat(o, " ")
end
--- Ticks the tracker at each time and returns the formatted list of the last one.
local function tick(tr, t) return fmt(tr:at(t)) end

print("=== first tick ===")
local pt = Sequence.times{ [0] = { n = "a" } }
local tr = pt:tracker{}
check("point at 0 plays on a late first tick", tick(tr, 0.3), "a+")
check("point ends on the next tick",           tick(tr, 0.4), "a-")
check("and is not reported again",             tick(tr, 0.5), "")
check("point at 0 plays on a tick exactly at 0", tick(pt:tracker{}, 0), "a+")
check("event at first segment's time plays (t=2)", tick(Sequence.times{ [2] = { n = "a" } }:tracker{}, 2.5), "a+")
check("empty sequence ticks to nothing",       tick(Sequence.times{}:tracker{}, 1), "")

print("\n=== spans and event fields ===")
local chordSeq = Sequence.times{
    [0] = { _dur = 1, _events = { { n = "x", _dur = 1 }, { n = "y", _dur = 2 }, { n = "z" } } },
}
local ct = chordSeq:tracker{}
check("chord: all start",                      tick(ct, 0), "x+ y+ z+")
check("chord: all sustain",                    tick(ct, 0.5), "x= y= z=")
check("chord: z borrows segment _dur; ended first", tick(ct, 1), "x- z- y=")
check("chord: y lasts its own _dur",           tick(ct, 2), "y-")
local e = Sequence.times{ [1] = { n = "a", _dur = 2 } }:tracker{}:at(2)[1]
check("event t0",                              e.t0, 1)
check("event t1",                              e.t1, 3)
check("event dur = t1 - t0",                   e.dur, 2)
check("event phase part-way",                  e.phase, 0.5)
check("event data is the sequence's own table", rawequal(e.data, Sequence.times{ [1] = e.data }.segments[1]), true)
check("event stash starts empty",              next(e.stash), "nil")
local pe = pt:tracker{}:at(0)[1]
check("point: dur 0",                          pe.dur, 0)
check("point: phase 1",                        pe.phase, 1)
local gapSeq = Sequence.times{ [0] = { n = "a" }, [10] = { n = "b" } }
local gt = gapSeq:tracker{}
check("no _dur: gap to next is NOT the span",  tick(gt, 0) .. "|" .. tick(gt, 1) .. "|" .. tick(gt, 5), "a+|a-|")
local st = Sequence.steps(1, { { n = "a" }, { n = "b" } }):tracker{}
check("steps: segment lasts its step",         tick(st, 0.5), "a+")
check("steps: next step",                      tick(st, 1.5), "a- b+")
local sustain = Sequence.times{ [0] = { n = "a", _dur = 4 } }:tracker{}
sustain:at(0)
check("sustain phase",                         sustain:at(1)[1].phase, 0.25)
check("sustain phase later",                   sustain:at(3)[1].phase, 0.75)
check("ended phase is 1",                      sustain:at(4)[1].phase, 1)

print("\n=== order: ended, sustaining, new ===")
local ord = Sequence.times{ [0] = { n = "a", _dur = 3 }, [1] = { n = "b", _dur = 1 }, [2] = { n = "c" } }:tracker{}
check("tick 0",                                tick(ord, 0), "a+")
check("tick 1.5",                              tick(ord, 1.5), "a= b+")
check("tick 2.5: ended, sustaining, new",      tick(ord, 2.5), "b- a= c+")
check("tick 3.5",                              tick(ord, 3.5), "a- c-")

print("\n=== catchUp ===")
local P = Sequence.times{ [0] = { n = "p0" }, [1] = { n = "p1" }, [2] = { n = "p2" }, [3] = { n = "p3" } }
local ct1 = P:tracker{}
tick(ct1, 0)
check("true (default): a stall fires everything", tick(ct1, 10), "p0- p1+ p2+ p3+")
check("true: they end on the next tick",       tick(ct1, 11), "p1- p2- p3-")
local cf = P:tracker{ catchUp = false }
check("false: point exactly on a tick plays",  tick(cf, 0), "p0+")
check("false: a point between ticks is dropped", tick(cf, 1.5), "p0-")
check("false: later point on a tick plays",    tick(cf, 2), "p2+")
check("false: late first tick drops the start", tick(P:tracker{ catchUp = false }, 0.5), "")
check("false: events still under way are kept", tick(Sequence.times{ [0] = { n = "a", _dur = 2 } }:tracker{ catchUp = false }, 0.5), "a+")
local cn = P:tracker{ catchUp = 1 }
tick(cn, 0)
check("number: keeps recent, drops older",     tick(cn, 2.5), "p0- p2+")
check("number: boundary (ended 1 ago) kept",   tick(P:tracker{ catchUp = 1 }, 1), "p0+ p1+")
local cs = P:tracker{ catchUp = 1 }
tick(cs, 0)
check("number: a stall drops what it skipped", tick(cs, 10), "p0-")

print("\n=== reset ===")
local R = Sequence.times{ [0] = { n = "a", _dur = 4 }, [2] = { n = "b", _dur = 1 } }
local rt = R:tracker{}
rt:at(0)
rt:reset(1)
check("reset reports nothing, nothing sounding", rt:count(), 0)
local l = rt:at(1)
check("reset(t) mid-note: reported as new",    fmt(l), "a+")
check("reset(t) mid-note: phase part-way",     l[1].phase, 0.25)
check("reset(t): then sustains",               tick(rt, 1.5), "a=")
local rt2 = R:tracker{}
rt2:reset(2.5)
l = rt2:at(2.5)
check("reset(2.5): a under way, b under way",  fmt(l), "a+ b+")
check("reset(2.5): b phase",                   l[2].phase, 0.5)
local rt3 = R:tracker{}
rt3:reset(2)
l = rt3:at(2)
check("reset(2): event exactly at t included", fmt(l), "a+ b+")
check("reset(2): starting event phase 0",      l[2].phase, 0)
local rt4 = R:tracker{}
rt4:reset(1)
check("reset(1) tick 3: under way + started after", tick(rt4, 3), "a+ b+")
local rt5 = R:tracker{ catchUp = false }
rt5:reset(1)
check("reset + catchUp false: ended-before-tick dropped", tick(rt5, 5), "")
local rt6 = R:tracker{}
rt6:reset(10)
check("reset past everything: nothing",        tick(rt6, 10), "")
local rt7 = R:tracker{}
rt7:at(0)
rt7:reset()
check("reset() = the start: plays again",      tick(rt7, 0.5), "a+")
check("reset drops without reporting",         (function()
    local t = R:tracker{}; t:at(0); t:reset(0); return t:count() end)(), 0)
local rt8 = R:tracker{}
rt8:reset(1)
rt8:at(1.5)
check("time() is the position at the last tick", rt8:time(), 1.5)

print("\n=== backward tick ===")
local bt = R:tracker{}
bt:at(0)
local oldA = bt:at(1)[1]
l = bt:at(0.5)
check("backward: old ends first, then rejoins", fmt(l), "a- a+")
check("backward: rejoined is a new object",    rawequal(l[1], l[2]), false)
check("backward: rejoin phase part-way",       l[2].phase, 0.125)
check("backward: old object keeps being the old", rawequal(l[1], oldA), true)
check("backward: continues normally",          tick(bt, 1), "a=")
local bt2 = P:tracker{}
bt2:at(2.5)
check("backward onto a point: includes it",    tick(bt2, 1), "p0- p1- p2- p1+")
local bt3 = Sequence.times{ [0] = { n = "a" } }:tracker{}
bt3:at(1)
bt3:at(2)
check("backward to exactly 0 plays point at 0", tick(bt3, 0), "a+")

print("\n=== looping ===")
local LS = Sequence.times{ [0] = { n = "p" }, [3] = { n = "q", _dur = 1 } }   -- duration 4
LS:set{ loop = true }
local lt = LS:tracker{}
check("loop: p plays",                         tick(lt, 0), "p+")
check("loop: p ends",                          tick(lt, 1), "p-")
check("loop: q plays",                         tick(lt, 3.5), "q+")
check("loop: wrap ends q, new cycle p",        tick(lt, 4.25), "q- p+")
check("loop: time() is wrapped",               lt:time(), 0.25)
check("loop: p ends",                          tick(lt, 5), "p-")
check("loop: second cycle q",                  tick(lt, 7.5), "q+")
-- a point at the loop start plays every cycle; every sounding is 1 once, -1 once
local plays = 0
local lt2 = LS:tracker{}
for i = 0, 80 do
    for _, ev in ipairs(lt2:at(i * 0.5)) do
        if ev.data.n == "p" and ev.state == 1 then plays = plays + 1 end
    end
end
check("loop: point at start plays every cycle (11 cycles)", plays, 11)
local lt3 = LS:tracker{}
tick(lt3, 2.5)
check("loop: event near the end is not lost",  tick(lt3, 4.25), "p- q+ p+")
check("loop: both end next tick",              tick(lt3, 5), "q- p-")
local lt4 = LS:tracker{ catchUp = false }
tick(lt4, 2.5)
check("loop catchUp=false: tail and start dropped", tick(lt4, 4.25), "")
local lt5 = LS:tracker{ catchUp = false }
tick(lt5, 2.5)
check("loop catchUp=false: tick on the loop end keeps both", tick(lt5, 4), "q+ p+")
local lt6 = LS:tracker{}
tick(lt6, 0)
check("loop: skipped cycles jump, tail + current", tick(lt6, 100.5), "p- q+ p+")
check("loop: skipped cycles time()",           lt6:time(), 0.5)
local lt7 = LS:tracker{ catchUp = 1 }
tick(lt7, 0)
check("loop + number catchUp: stale tail dropped", tick(lt7, 100.5), "p- p+")
local long = Sequence.times{ [0] = { n = "a", _dur = 10 } }
local lt8 = long:tracker{ loop = 4 }
tick(lt8, 1)
check("loop: event longer than loop is cut at the wrap", tick(lt8, 4.5), "a- a+")
check("loop opt number",                       lt8:time(), 0.5)
local lt9 = LS:tracker{ loop = false }
check("tracker loop=false overrides seq loop", tick(lt9, 4.25) .. "|" .. tick(lt9, 8.5), "p+ q+|p- q-")
local nl = Sequence.times{ [0] = { n = "p" }, [3] = { n = "q", _dur = 1 } }
local lt10 = nl:tracker{ loop = true }
tick(lt10, 0)
check("tracker loop=true on an unlooped seq",  tick(lt10, 4.5), "p- q+ p+")

print("\n=== live loop-length change ===")
local LV = Sequence.times{ [0] = { n = "a", _dur = 1 }, [3] = { n = "b", _dur = 1 } }
LV:set{ loop = true }                           -- length 4
local vt = LV:tracker{}
tick(vt, 0); tick(vt, 1); tick(vt, 3); tick(vt, 3.5)
LV:set{ loop = 6.5 }
check("longer: current cycle still ends at 4", tick(vt, 4.5), "b- a+")
check("longer: new cycle length 6.5, a ends",  tick(vt, 6), "a-")
check("longer: b at 3 into the new cycle",     tick(vt, 7.5), "b+")
check("longer: b ends",                        tick(vt, 8.5), "b-")
check("longer: still in cycle at 10",          tick(vt, 10), "")
check("longer: wraps at 4 + 6.5",              tick(vt, 10.5), "a+")
check("longer: time() restarts",               vt:time(), 0)
local vs = Sequence.times{ [0] = { n = "a", _dur = 1 }, [3] = { n = "b", _dur = 1 } }
vs:set{ loop = true }
local vt2 = vs:tracker{}
tick(vt2, 0); tick(vt2, 1); tick(vt2, 3); tick(vt2, 3.5)
vs:set{ loop = 2 }
check("shorter than position: wraps on next tick", tick(vt2, 3.75), "b- a+")
check("shorter: position is in the new cycle", vt2:time(), 1.75)
local vt3 = LV:tracker{ loop = 4 }
LV:set{ loop = 100 }
tick(vt3, 0)
check("tracker opts.loop ignores seq changes", tick(vt3, 4.5), "a- b+ a+")
-- turning looping on mid-play
local vo = Sequence.times{ [0] = { n = "a", _dur = 1 }, [3] = { n = "b", _dur = 1 } }
local vt4 = vo:tracker{}
tick(vt4, 0)
vo:set{ loop = true }
check("loop turned on: takes over at once",    tick(vt4, 4.5), "a- b+ a+")
vo:set{ loop = false }
tick(vt4, 5)
check("loop turned off: the cycle just continues", tick(vt4, 9), "b+")

print("\n=== identity, stash, allOff ===")
local idt = Sequence.times{ [0] = { n = "a", _dur = 4 } }:tracker{}
local e1 = idt:at(0)[1]
e1.stash.id = 42
local e2 = idt:at(1)[1]
check("same object while sounding",            rawequal(e1, e2), true)
check("stash persists",                        e2.stash.id, 42)
check("stash same table",                      rawequal(e1.stash, idt:at(2)[1].stash), true)
local e3 = idt:at(5)[1]
check("ended: still the same object, stash kept", rawequal(e1, e3) and e3.stash.id == 42, true)
check("ended state",                           e3.state, -1)
local lp = LS:tracker{}
local first = lp:at(0)[1]
lp:at(1)
local nextCycle
for _, ev in ipairs(lp:at(4)) do if ev.state == 1 then nextCycle = ev end end
check("loop: next cycle is a new object, fresh stash",
    rawequal(first, nextCycle) == false and next(nextCycle.stash) == nil, true)

local ao = R:tracker{}
ao:at(0)
ao:at(2.5)
check("count", ao:count(), 2)
local act = ao:active()
check("active returns sounding",               #act, 2)
check("active with pred",                      #ao:active(function(ev) return ev.data.n == "b" end), 1)
local off = ao:allOff()
check("allOff returns them with state -1",     fmt(off), "a- b-")
check("allOff: count 0",                       ao:count(), 0)
check("allOff: not reported again",            tick(ao, 2.6), "")

print("\n=== custom span ===")
local cs2 = Sequence.times{ [0] = { n = "a", len = 2 }, [5] = { n = "b" } }
local ctr = cs2:tracker{ span = function(ev, t0, seg) return t0, t0 + (ev.len or 0) end }
check("span fn: starts",                       tick(ctr, 1), "a+")
check("span fn: sustains",                     tick(ctr, 1.5), "a=")
check("span fn: ends at its own t1",           tick(ctr, 2), "a-")
local seen
local ctr2 = chordSeq:tracker{ span = function(ev, t0, seg) seen = seen or seg; return t0, t0 + 1 end }
check("span fn gets the segment",              rawequal(seen, chordSeq.segments[0]), true)
local ctr3 = Sequence.times{ [0] = { n = "a" } }:tracker{ span = function(ev, t0) return t0 + 1, t0 + 2 end }
check("span fn can shift the start",           tick(ctr3, 0.5) .. "|" .. tick(ctr3, 1.5), "|a+")

print("\n=== rebuild ===")
local rb = Sequence.times{ [0] = { n = "a", _dur = 1 } }
local rbt = rb:tracker{}
rb:setSegment(2, { n = "b", _dur = 1 })
tick(rbt, 0)
check("without rebuild the new segment is unseen", tick(rbt, 2.5), "a-")
rbt:rebuild()
rbt:reset(2)
check("after rebuild it is tracked",           tick(rbt, 2.5), "b+")
local rb2 = Sequence.times{ [0] = { n = "a", _dur = 4 } }
local rbt2 = rb2:tracker{}
rbt2:at(1)
rb2:setSegment(0, { n = "a2", _dur = 4 })
rbt2:rebuild()
check("rebuild: sounding event gone from the sequence ends", tick(rbt2, 2), "a-")
local rb3 = Sequence.times{ [0] = { n = "a", _dur = 4 } }
local rbt3 = rb3:tracker{}
rbt3:at(1)
rb3.segments[0]._dur = 1.5
rbt3:rebuild()
check("rebuild: sounding event gets its new span", tick(rbt3, 2), "a-")
local rb4 = Sequence.times{ [0] = { n = "a", _dur = 4 } }
local rbt4 = rb4:tracker{}
rbt4:at(1)
rbt4:rebuild()
check("rebuild: unchanged sounding event continues", tick(rbt4, 2), "a=")

print("\n=== invariants ===")
-- Every sounding reports 1 once and -1 once, whatever the tick spacing.
local function balanced(seq, opts, step, count)
    local tk = seq:tracker(opts)
    local state = {}
    local bad = 0
    local t = 0
    for _ = 1, count do
        for _, ev in ipairs(tk:at(t)) do
            local s = state[ev]
            if ev.state == 1 then
                if s ~= nil then bad = bad + 1 end
                state[ev] = "open"
            elseif ev.state == 0 then
                if s ~= "open" then bad = bad + 1 end
            else
                if s ~= "open" then bad = bad + 1 end
                state[ev] = "closed"
            end
        end
        t = t + step
    end
    local open = 0
    for _, s in pairs(state) do if s == "open" then open = open + 1 end end
    return bad, open == tk:count()
end
local MIX = Sequence.times{
    [0] = { n = "a", _dur = 1.5 }, [0.5] = { n = "b" },
    [1] = { _dur = 1, _events = { { n = "c", _dur = 3 }, { n = "d" } } },
    [3.25] = { n = "e", _dur = 2 },
}
MIX:set{ loop = 6 }
for _, step in ipairs({ 0.1, 0.37, 1, 2.9, 7.3 }) do
    for _, cu in ipairs({ true, false, 0.5 }) do
        local bad, matches = balanced(MIX, { catchUp = cu }, step, 200)
        check(("invariant step=%g catchUp=%s"):format(step, tostring(cu)), bad == 0 and matches, true)
    end
end
for _, step in ipairs({ 0.1, 0.37, 1, 2.9, 7.3 }) do
    for _, cu in ipairs({ true, false, 0.5 }) do
        local bad, matches = balanced(MIX, { catchUp = cu, eventWrap = "lv" }, step, 200)
        check(("invariant lv step=%g catchUp=%s"):format(step, tostring(cu)), bad == 0 and matches, true)
    end
end
local bad, matches = balanced(Sequence.times{ [0] = { n = "a", _dur = 2 }, [1] = { n = "b" } }, {}, 0.3, 100)
check("invariant: no loop",                    bad == 0 and matches, true)

print("\n=== eventWrap = lv (laissez vibrer) ===")
local function lvSeq()
    local q = Sequence.times{ [0] = { n = "p" }, [3] = { n = "q", _dur = 2 } }   -- duration 3+2 -> set loop 4
    q:set{ loop = 4 }
    return q
end
local lvt = lvSeq():tracker{ eventWrap = "lv" }
tick(lvt, 0.5)
check("lv: q starts",                          tick(lvt, 3.5), "p- q+")
check("lv: q sustains after the wrap, p starts", tick(lvt, 4.5), "q= p+")
check("lv: q still sustaining, p ended",       tick(lvt, 4.9), "p- q=")
local lve = lvt:at(5)
check("lv: q ends at u=5",                     fmt(lve), "q-")
approx("lv: phase 1 at end",                   lve[1].phase, 1)
approx("lv: time() is position in new cycle",  lvt:time(), 1)
local cutt = lvSeq():tracker{}
tick(cutt, 0.5); tick(cutt, 3.5)
check("cut: same setup ends at the wrap",      tick(cutt, 4.5), "q- p+")
-- restart while the previous instance still rings: two objects
local rs = Sequence.times{ [0] = { n = "a", _dur = 3 } }
rs:set{ loop = 2 }
local rt = rs:tracker{ eventWrap = "lv" }
local a1 = rt:at(0.5)[1]
local r2 = rt:at(2.5)
check("lv: restart while ringing, old sustains + new", fmt(r2), "a= a+")
check("lv: two distinct objects",              r2[1] ~= r2[2] and r2[1] == a1, true)
check("lv: count includes ringing",            rt:count(), 2)
check("lv: allOff includes ringing",           #rt:allOff(), 2)
local rt2 = rs:tracker{ eventWrap = "lv" }
tick(rt2, 0.5); tick(rt2, 2.5)
check("lv: old ends at its own span (u=3)",    tick(rt2, 3.2), "a- a=")
check("lv: backward tick ends ringing, then resets",       tick(rt2, 0.1), "a- a+")
local rt3 = rs:tracker{ eventWrap = "lv" }
tick(rt3, 0.5); tick(rt3, 2.5)
rt3:reset(0)
check("lv: reset drops ringing",               rt3:count(), 0)

print("\n=== backward option ===")
local bs = Sequence.times{ [0] = { n = "a", _dur = 5 }, [2] = { n = "b" } }
local bt = bs:tracker{ backward = "error" }
tick(bt, 1)
local okb, errb = pcall(bt.at, bt, 0.5)
check("backward=error raises",                 okb, false)
check("backward=error message",                tostring(errb):find("earlier than the last tick", 1, true) ~= nil, true)
check("backward=error: state unchanged, next tick normal", tick(bt, 2.5), "a= b+")
check("backward=error: equal tick is not backward", tick(bt, 2.5), "b- a=")
bt:reset(0)
check("backward=error: reset(t) still allowed", tick(bt, 0.5), "a+")
local dt = bs:tracker{}
tick(dt, 1)
check("backward default resets",               tick(dt, 0.5), "a- a+")
check("backward=reset explicit",               tick(bs:tracker{ backward = "reset" }, 1), "a+")

print("\n=== invalid options ===")
check("eventWrap ring is not accepted",        (pcall(bs.tracker, bs, { eventWrap = "ring" })), false)
check("eventWrap junk raises",                 (pcall(bs.tracker, bs, { eventWrap = "x" })), false)
check("backward reverse is accepted",        (pcall(bs.tracker, bs, { backward = "reverse" })), true)
check("backward junk raises",                  (pcall(bs.tracker, bs, { backward = 1 })), false)
check("eventWrap=cut ok",                      (pcall(bs.tracker, bs, { eventWrap = "cut" })), true)

print("\n=== backward = reverse ===")
do
    local function rv(seq, o) o = o or {}; o.backward = "reverse"; return seq:tracker(o) end
    local one = Sequence.times{ [1] = { n = "a", _dur = 2 } }

    -- 1. sounding window t0 <= position < t1, backward
    local r1 = rv(one)
    tick(r1, 2)
    check("rev: forward end at t1",                  tick(r1, 3), "a-")
    local l = r1:at(2.9)
    check("rev: backward below t1 starts",           fmt(l), "a+")
    approx("rev: phase falls going backward (2.9)",  l[1].phase, 0.95)
    check("rev: backward inside sustains",           tick(r1, 2), "a=")
    check("rev: landing exactly on t0 still sounds", tick(r1, 1), "a=")
    approx("rev: phase 0 at t0",                     r1:at(1)[1].phase, 0)
    l = r1:at(0.9)
    check("rev: first tick below t0 ends",           fmt(l), "a-")
    approx("rev: phase on backward -1 is 0",         l[1].phase, 0)
    check("rev: nothing after the end",              tick(r1, 0.5), "")

    -- 3/4. turnaround and dir
    local r3 = rv(one)
    local f = r3:at(1.5)[1]
    check("rev: dir after forward tick",             f.dir, 1)
    local g = r3:at(2)[1]
    check("rev: forward->forward same object",       rawequal(f, g), true)
    f.stash.k = 1
    local b = r3:at(1.8)
    check("rev: turnaround forward->backward list",  fmt(b), "a=")
    check("rev: turnaround same object",             rawequal(b[1], f), true)
    check("rev: turnaround same stash",              rawequal(b[1].stash, f.stash) and b[1].stash.k, 1)
    check("rev: dir after backward tick",            b[1].dir, -1)
    local eq = r3:at(1.8)
    check("rev: equal tick keeps dir -1",            eq[1].dir, -1)
    check("rev: equal tick same object",             rawequal(eq[1], f), true)
    local b2 = r3:at(1.6)
    check("rev: backward->backward same object",     rawequal(b2[1], f), true)
    local f2 = r3:at(1.7)
    check("rev: turnaround backward->forward list",  fmt(f2), "a=")
    check("rev: bw->fw same object",                 rawequal(f2[1], f), true)
    check("rev: bw->fw same stash",                  f2[1].stash.k, 1)
    check("rev: dir 1 after forward turn",           f2[1].dir, 1)
    check("rev: equal tick keeps dir 1",             r3:at(1.7)[1].dir, 1)

    -- 5. points
    local qs = Sequence.times{ [3] = { n = "q" } }
    local r5 = rv(qs)
    check("rev: point first tick",                   tick(r5, 3.5), "q+")
    check("rev: point ends",                         tick(r5, 3.6), "q-")
    local l5 = r5:at(2.5)
    check("rev: point reported crossing backward",   fmt(l5), "q+")
    approx("rev: point phase 1 going backward",      l5[1].phase, 1)
    check("rev: point dir -1",                       l5[1].dir, -1)
    check("rev: point ends next tick backward",      tick(r5, 2.4), "q-")
    local r5b = rv(qs)
    check("rev: point landed on going forward",      tick(r5b, 3), "q+")
    check("rev: landed point not re-reported backward", tick(r5b, 2.5), "q-")
    check("rev: ...and stays quiet",                 tick(r5b, 2.4), "")
    local r5c = rv(qs)
    tick(r5c, 3.5); tick(r5c, 3.2)
    check("rev: point landed on going backward",     tick(r5c, 3), "q+")
    check("rev: landed backward, then forward not re-reported", tick(r5c, 3.1), "q-")
    check("rev: ...and stays quiet (fw)",            tick(r5c, 3.2), "")

    -- 6. order of new events on a backward tick
    local os_ = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 2 }, [2] = { n = "c", _dur = 3 } }
    local r6 = rv(os_)
    r6:reset(6)
    check("rev: new events latest end first",        tick(r6, 0.5), "c+ b+ a+")
    local ms = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 2 }, [0.25] = { n = "d", _dur = 10 } }
    local r6b = rv(ms)
    r6b:reset(2.5)
    tick(r6b, 2.5)
    check("rev: list order ended, sustaining, new",  tick(r6b, 0.5), "b- d= a+")

    -- 7. catchUp mirrored
    local xs = Sequence.times{ [1] = { n = "x", _dur = 1 } }
    local r7 = rv(xs)
    r7:reset(5)
    local l7 = r7:at(0.5)
    check("rev: catchUp default reports jumped-over", fmt(l7), "x+")
    approx("rev: caught-up phase 0",                 l7[1].phase, 0)
    check("rev: caught-up ends next tick",           tick(r7, 0.4), "x-")
    local r7b = rv(xs, { catchUp = false })
    r7b:reset(5)
    check("rev: catchUp=false skips jumped-over",    tick(r7b, 0.5), "")
    local r7c = rv(xs, { catchUp = false })
    r7c:reset(5)
    check("rev: catchUp=false reports landed-inside", tick(r7c, 1.5), "x+")
    local r7d = rv(xs, { catchUp = 0.5 })
    r7d:reset(5)
    check("rev: catchUp=0.5 within limit",           tick(r7d, 0.5), "x+")
    local r7e = rv(xs, { catchUp = 0.5 })
    r7e:reset(5)
    check("rev: catchUp=0.5 beyond limit",           tick(r7e, 0.4), "")

    -- 8. loop, eventWrap cut
    local lseq = Sequence.times{ [0] = { n = "a", _dur = 1 }, [3] = { n = "b", _dur = 2 } }
    local r8 = rv(lseq, { loop = 4 })
    tick(r8, 0.5)
    local l8 = r8:at(-0.5)
    check("rev cut: backward past cycle start",      fmt(l8), "a- b+")
    approx("rev cut: time() wraps to 3.5",           r8:time(), 3.5)
    approx("rev cut: b phase 0.25",                  l8[2].phase, 0.25)
    check("rev cut: further back",                   tick(r8, -1.5), "b-")
    approx("rev cut: time() 2.5",                    r8:time(), 2.5)
    check("rev cut: forward again into negative cycle", tick(r8, -0.5), "b+")
    check("rev cut: forward wrap out of negative cycle", tick(r8, 0.5), "b- a+")

    -- 9. loop, eventWrap lv
    local r9 = rv(lseq, { loop = 4, eventWrap = "lv" })
    tick(r9, 3.5); tick(r9, 4.5); tick(r9, 5.5)
    local l9 = r9:at(4.5)
    check("rev lv: ring-over re-entered backward",   fmt(l9), "a+ b+")
    approx("rev lv: b phase 0.75",                   l9[2].phase, 0.75)
    local l9b = r9:at(3.5)
    check("rev lv: b keeps sounding across the wrap", fmt(l9b), "a- b=")
    check("rev lv: same object across the wrap",     rawequal(l9[2], l9b[2]), true)
    check("rev lv: b ends below its t0",             tick(r9, 2.5), "b-")

    -- 10. never-ticked tracker, first tick negative
    local r10 = rv(lseq, { loop = 4 })
    r10:at(-0.5)
    approx("rev: fresh first tick -0.5 wraps",       r10:time(), 3.5)

    -- 11. pre-roll does not wrap
    local r11 = rv(lseq, { loop = 4 })
    r11:reset(-1)
    r11:at(-2)
    approx("rev: pre-roll backward stays negative",  r11:time(), -2)
    r11:at(-1.5)
    approx("rev: pre-roll forward stays negative",   r11:time(), -1.5)

    -- 12. reset is silent
    local r12 = rv(one)
    tick(r12, 2)
    r12:reset(5)
    check("rev: reset reports nothing ended",        tick(r12, 5.5), "")

    -- 13. other modes untouched
    local r13 = one:tracker{ backward = "reset" }
    tick(r13, 2)
    check("backward=reset still gives a- a+ (rev block)", tick(r13, 1.5), "a- a+")
end

print("\n=== loop shortened under a backward tick ===")
do
    -- At pos 5.2 of a 6 loop, the loop becomes 4: the tick wraps at once (pos 1.1).
    -- The tick moved backward, but nothing between 1.1 and 5.2 was crossed.
    local function shrunk(mode)
        local s = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 1.5 },
            [3] = { n = "c", _dur = 0.75 }, [5] = { n = "d", _dur = 0.75 } }
        s:set{ loop = 6 }
        local t = s:tracker{ backward = mode }
        t:reset(5.2); t:at(5.2)
        s:set{ loop = 4 }
        return t
    end
    local so = shrunk("onset")
    check("shrink, onset: only the old note ends",    tick(so, 5.1), "d-")
    approx("shrink, onset: position wrapped",         so:time(), 1.1)
    check("shrink, onset: then onsets as usual",      tick(so, 4.9), "b+")
    local sr = shrunk("reverse")
    check("shrink, reverse: note under the position starts", tick(sr, 5.1), "d- b+")
    check("shrink, reverse: and sustains",            tick(sr, 5.05), "b=")
end

print("\n=== backward = onset ===")
do
    local function on(seq, o) o = o or {}; o.backward = "onset"; return seq:tracker(o) end
    local function newOf(list, n)
        for _, e in ipairs(list) do if e.state == 1 and e.data.n == n then return e end end
    end

    -- 1. forward ticks as in the default mode
    local one = Sequence.times{ [1] = { n = "a", _dur = 2 } }
    local o1 = on(one)
    check("onset: forward start at t0",              tick(o1, 1), "a+")
    check("onset: forward sustain",                  tick(o1, 2), "a=")
    check("onset: forward end at t1",                tick(o1, 3), "a-")

    -- 2/3. backward note sounds from t0 down to t0 - dur
    local s3 = Sequence.times{ [3] = { n = "a", _dur = 2 } }
    local o2 = on(s3)
    o2:reset(5)
    check("onset: tick above the note",              tick(o2, 5), "")
    check("onset: coming down through written span does not start", tick(o2, 4.5), "")
    local l = o2:at(2.5)
    check("onset: crossing t0 downward starts",      fmt(l), "a+")
    approx("onset: phase 0.25 at 2.5",               l[1].phase, 0.25)
    check("onset: dir -1",                           l[1].dir, -1)
    l = o2:at(2)
    check("onset: sustains",                         fmt(l), "a=")
    approx("onset: phase 0.5 at 2",                  l[1].phase, 0.5)
    l = o2:at(1)
    check("onset: ends at t0 - dur",                 fmt(l), "a-")
    approx("onset: phase 1 on backward end",         l[1].phase, 1)
    check("onset: quiet afterwards",                 tick(o2, 0.5), "")
    local o2b = on(s3)
    o2b:reset(5)
    local lb = o2b:at(3)
    check("onset: landing exactly on t0 starts",     fmt(lb), "a+")
    approx("onset: phase 0 landing on t0",           lb[1].phase, 0)
    check("onset: still sounding above t0 - dur",      tick(o2b, 1.5), "a=")

    -- 4. turnaround of a forward note
    local o4 = on(one)
    tick(o4, 0.5)
    local f = o4:at(2)[1]
    check("onset: forward start",                    fmt({ f }), "a+")
    local b = o4:at(1.5)
    check("onset: turnaround fw->bw list",           fmt(b), "a=")
    check("onset: turnaround same object",           rawequal(b[1], f), true)
    approx("onset: turnaround phase falls (1.5)",    b[1].phase, 0.25)
    check("onset: turnaround dir -1",                b[1].dir, -1)
    b = o4:at(0.8)
    check("onset: passing t0 ends and restarts",     fmt(b), "a- a+")
    check("onset: ended is the old object",          rawequal(b[1], f), true)
    check("onset: new one is a different object",    rawequal(b[2], f), false)
    check("onset: new one has a fresh stash",        rawequal(b[2].stash, f.stash), false)

    -- 4b. a forward note exactly reaching t0 on the way back
    local o4b = on(one)
    tick(o4b, 2)
    check("onset: backward tick landing on t0 ends+starts", tick(o4b, 1), "a- a+")

    -- 5. turnaround of a backward note
    local o5 = on(s3)
    o5:reset(3.5)
    local g = o5:at(2.5)[1]
    local h = o5:at(2.8)
    check("onset: turnaround bw->fw list",           fmt(h), "a=")
    check("onset: bw->fw same object",               rawequal(h[1], g), true)
    approx("onset: bw->fw phase falls (2.8)",        h[1].phase, 0.1)
    check("onset: bw->fw dir 1",                     h[1].dir, 1)
    h = o5:at(3.2)
    check("onset: forward past t0 ends and restarts", fmt(h), "a- a+")
    check("onset: old backward object ends",         rawequal(h[1], g), true)
    check("onset: new forward object differs",       rawequal(h[2], g), false)
    check("onset: forward note then runs its span",  tick(o5, 4), "a=")

    -- 6. dir
    local o6 = on(one)
    check("onset: dir after forward tick",           o6:at(1.5)[1].dir, 1)
    check("onset: equal tick keeps dir 1",           o6:at(1.5)[1].dir, 1)
    o6:at(1.2)
    check("onset: dir after backward tick",          o6:at(1.1)[1].dir, -1)
    check("onset: equal tick keeps dir -1",          o6:at(1.1)[1].dir, -1)

    -- 7. points
    local qs = Sequence.times{ [3] = { n = "q" } }
    local o7 = on(qs)
    tick(o7, 3.5)
    check("onset: point ends",                       tick(o7, 3.6), "q-")
    local l7 = o7:at(2.5)
    check("onset: point reported crossing backward", fmt(l7), "q+")
    approx("onset: point phase 1",                   l7[1].phase, 1)
    check("onset: point ends next tick",             tick(o7, 2.4), "q-")
    local o7b = on(qs)
    check("onset: point landed on going forward",    tick(o7b, 3), "q+")
    check("onset: landed point not re-reported backward", tick(o7b, 2.5), "q-")
    check("onset: ...and stays quiet",               tick(o7b, 2.4), "")
    local o7c = on(qs)
    tick(o7c, 3.5); tick(o7c, 3.2)
    check("onset: point landed on going backward",   tick(o7c, 3), "q+")
    check("onset: landed backward, not re-reported forward", tick(o7c, 3.1), "q-")
    check("onset: ...and stays quiet (fw)",          tick(o7c, 3.2), "")

    -- 8. order of new events on a backward tick
    local os_ = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 2 }, [2] = { n = "c", _dur = 3 } }
    local o8 = on(os_)
    o8:reset(6)
    check("onset: new events latest onset first",    tick(o8, -0.5), "c+ b+ a+")
    local ms = Sequence.times{ [0] = { n = "a", _dur = 1 }, [1] = { n = "b", _dur = 2 }, [0.25] = { n = "d", _dur = 10 } }
    local o8b = on(ms)
    o8b:reset(2.5)
    tick(o8b, 2.5)
    check("onset: list order ended, sustaining, new", tick(o8b, 0.5), "b- d= b+")

    -- 9. catchUp
    local xs = Sequence.times{ [1] = { n = "x", _dur = 1 } }
    local o9 = on(xs)
    o9:reset(5)
    check("onset: catchUp default reports jumped-over", tick(o9, -0.5), "x+")
    check("onset: caught-up ends next tick",         tick(o9, -0.6), "x-")
    local o9b = on(xs, { catchUp = false })
    o9b:reset(5)
    check("onset: catchUp=false skips jumped-over",  tick(o9b, -0.5), "")
    local o9c = on(xs, { catchUp = false })
    o9c:reset(5)
    check("onset: catchUp=false reports landed-inside", tick(o9c, 0.5), "x+")

    -- 10. loop, eventWrap cut
    local lseq = Sequence.times{ [0] = { n = "a", _dur = 1 }, [3] = { n = "b", _dur = 2 } }
    local o10 = on(lseq, { loop = 4 })
    check("onset cut: forward start",                tick(o10, 0.5), "a+")
    local l10 = o10:at(-1.5)
    approx("onset cut: time() 2.5",                  o10:time(), 2.5)
    local nb = newOf(l10, "b")
    check("onset cut: b is a new event",             nb ~= nil, true)
    if nb then approx("onset cut: b phase 0.25",     nb.phase, 0.25) end
    local l10b = o10:at(-0.5)
    -- the backward a (onset 0 crossed on the way down, caught up) also ends here
    local bs = {}
    for _, e in ipairs(l10b) do if e.data.n == "b" then bs[#bs + 1] = e end end
    check("onset cut: forward turn gives b- b+",     fmt(bs), "b- b+")
    check("onset cut: backward b and forward b differ", rawequal(bs[1], bs[2]), false)
    approx("onset cut: time() 3.5",                  o10:time(), 3.5)

    -- 11. loop, eventWrap lv
    local o11 = on(lseq, { loop = 4, eventWrap = "lv" })
    tick(o11, 5.5)
    local l11 = o11:at(3.5)
    local na = newOf(l11, "a")
    check("onset lv: a started rings into the cycle below", na ~= nil, true)
    if na then approx("onset lv: a phase 0.5",       na.phase, 0.5) end
    check("onset lv: next tick gives a- b+",         tick(o11, 2.5), "a- b+")

    -- 12. reset
    local o12 = on(one)
    o12:reset(2)
    check("onset: equal tick after reset picks up",  tick(o12, 2), "a+")
    local o12b = on(one)
    o12b:reset(2)
    check("onset: backward tick after reset does not", tick(o12b, 1.5), "")
    check("onset: ...until the onset is crossed",    tick(o12b, 0.9), "a+")

    -- 13. random walk: every start gets exactly one end
    math.randomseed(3)
    local rs = Sequence.times{
        [0] = { n = "a", _dur = 3 }, [1] = { n = "b", _dur = 2 }, [2.5] = { n = "c", _dur = 4 },
        [4] = { n = "d", _dur = 1.5 }, [5] = { n = "e", _dur = 3 }, [3] = { n = "p" },
    }
    local o13 = on(rs)
    local live, seen, viol = {}, {}, 0
    local function account(list)
        for _, e in ipairs(list) do
            if e.state == 1 then
                if seen[e] then viol = viol + 1 end
                seen[e] = true; live[e] = true
            elseif e.state == 0 then
                if not live[e] then viol = viol + 1 end
            else
                if not live[e] then viol = viol + 1 end
                live[e] = nil
            end
        end
    end
    local pos = 3
    for _ = 1, 2000 do
        local r = math.random()
        if r < 0.1 then
            -- hold
        else
            pos = pos + (math.random() * 2 - 1) * 0.3
            if math.random() < 0.3 then pos = math.floor(pos * 2 + 0.5) / 2 end
        end
        if pos < -1 then pos = -1 elseif pos > 10 then pos = 10 end
        account(o13:at(pos))
    end
    account(o13:allOff())
    local left = 0
    for _ in pairs(live) do left = left + 1 end
    check("onset: random walk start/end pairing violations", viol + left, 0)
end

print(string.format("\n%d checks, %d failed", total, fails))
print(fails == 0 and "ALL PASS" or ("" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
