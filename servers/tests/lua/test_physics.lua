-- File: servers/tests/lua/test_physics.lua
--
-- Standalone regression tests for lib.physics: the tied spring and its
-- overshoot, the three anchor modes, substepping and maxGap, events, rest,
-- membership, handler errors and the no-allocation tick. Not wired into the
-- C++ cvgl_tests binary -- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_physics.lua
--
-- Exits non-zero if any assertion fails. Spec: docs/physics-plan.md.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path
local physics = require("lib.physics")

local fails, total = 0, 0
local function check(name, got, want)
    total = total + 1
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end
local function approx(name, got, want, tol)
    total = total + 1
    tol = tol or 1e-9
    local ok = type(got) == 'number' and math.abs(got - want) < tol
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s tol=%g", name, ok and "ok " or "FAIL", tostring(got), tostring(want), tol))
end
-- the call must raise an error whose text contains `needle`
local function raises(name, needle, fn, ...)
    total = total + 1
    local ok, err = pcall(fn, ...)
    local good = (not ok) and tostring(err):find(needle, 1, true) ~= nil
    if not good then fails = fails + 1 end
    print(string.format("%-62s %s  %s", name, good and "ok " or "FAIL", good and "" or ("err=" .. tostring(err))))
end

local function newWorld(cfg) return physics.World:new(cfg) end
-- tick a world at 1 ms from clock step i0 to i1 (integers: no float drift)
local function run(w, i0, i1, per)
    per = per or 0.001
    for i = i0, i1 do w:tick(i * per) end
end

print("=== config ===")
local d = newWorld{ tie = { freq = 3 } }
check("per-key default inside tie (damp)", d.tie.damp, 0.5)
check("tie.freq kept", d.tie.freq, 3)
check("defaults", d.anchor .. d.coast .. d.maxDt .. d.maxGap .. d.rest.speed .. d.rest.time, "lerp0.50.0050.10.010.25")
raises("bad anchor names the key", "anchor", newWorld, { anchor = "bogus" })
raises("tie.freq <= 0", "tie.freq", newWorld, { tie = { freq = 0 } })
raises("tie.damp < 0", "tie.damp", newWorld, { tie = { damp = -1 } })
raises("coast <= 0", "coast", newWorld, { coast = 0 })
raises("maxDt <= 0", "maxDt", newWorld, { maxDt = 0 })
raises("maxGap <= 0", "maxGap", newWorld, { maxGap = 0 })
raises("rest.speed < 0", "rest.speed", newWorld, { rest = { speed = -1 } })
raises("rest.time < 0", "rest.time", newWorld, { rest = { time = -1 } })

print("=== add ===")
do
    local w = newWorld()
    raises("add without x errors naming x", "spec.x", w.add, w, { y = 0 })
    raises("add without y errors naming y", "spec.y", w.add, w, { x = 0 })
    raises("unknown spec key errors naming it", "colour", w.add, w, { x = 0, y = 0, colour = 1 })
    local seen
    w.onEvent = function(m, kind) if kind == "add" then seen = { m.speed, m.energy, m.stretch, m.tied } end end
    local m = w:add({ x = 0, y = 0, vx = 3, vy = 4, mass = 2 })
    check("add handler sees speed", seen[1], 5)
    check("add handler sees energy", seen[2], 25)
    check("add handler sees stretch 0, untied", seen[3] .. tostring(seen[4]), "0false")
    check("ids count from 1, never reused", m.id, 1)
    check("second id", w:add({ x = 0, y = 0 }).id, 2)
    check("in world.masses", #w.masses, 2)
end

print("=== overshoot of a step (hold, 1 ms ticks) ===")
do
    local w = newWorld{ anchor = "hold" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:tick(0.001); w:follow(m, 1, 0, 0.001)
    local peak = 0
    for i = 2, 4000 do
        w:tick(i * 0.001)
        if m.x > peak then peak = m.x end
    end
    local d_ = 0.5
    local predicted = math.exp(-math.pi * d_ / math.sqrt(1 - d_ * d_))
    print(string.format("  overshoot measured %.5f, predicted %.5f", peak - 1, predicted))
    approx("peak overshoot fraction vs exp(-pi d/sqrt(1-d^2))", peak - 1, predicted, 0.003)
    approx("settles on the target", m.x, 1, 1e-6)
    approx("stretch ~ 0 at settle", m.stretch, 0, 1e-6)
end

print("=== lerp: follow mid-glide does not jump the anchor ===")
do
    local w = newWorld{ anchor = "lerp" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:follow(m, 1, 0, 0.04)             -- gap 0.04: glide 0 -> 1 from the next tick on
    run(w, 1, 20)                       -- 20 ms in
    local before = m.ax
    approx("halfway along the glide", before, 0.5, 1e-9)
    w:follow(m, 2, 0, 0.08)             -- arrives mid-glide; prior target was 1
    w:tick(0.021)
    check("anchor change is small (< 0.05)", math.abs(m.ax - before) < 0.05, true)
    check("and not ahead at the old target", m.ax < 0.6, true)
    run(w, 22, 200)
    approx("ends on the new target", m.ax, 2, 1e-9)
end

print("=== rest then remove, one add and one remove per mass ===")
do
    local w = newWorld()
    local log = {}
    w.onEvent = function(m, kind) log[#log + 1] = m.id .. kind end
    local a = w:add({ x = 0, y = 0, vx = 1, vy = 0 })
    local b = w:add({ x = 0, y = 0, vx = 0, vy = 0 })   -- never followed, below rest.speed
    run(w, 0, 6000)
    check("events", table.concat(log, ","), "1add,2add,2rest,2remove,1rest,1remove")
    check("masses empty", #w.masses, 0)
    check("removed mass has no world", a._world, nil)
    local c = w:add({ x = 0, y = 0 })
    local e = w:add({ x = 0, y = 0 })
    log = {}
    w:clear()
    check("clear: one remove per mass, no rest/untie", table.concat(log, ","), "4remove,3remove")
    check("clear empties", #w.masses, 0)
    raises("follow on a removed mass errors naming id", tostring(c.id), w.follow, w, c, 0, 0, 0)
    raises("untie on a removed mass errors", tostring(c.id), w.untie, w, c)
    local other = newWorld()
    raises("follow on a foreign mass errors", "not in this world", w.follow, w, other:add({ x = 0, y = 0 }), 0, 0, 0)
end

print("=== substepping and maxGap ===")
do
    local function stepWorld()
        local w = newWorld{ anchor = "hold" }
        local m = w:add({ x = 0, y = 0 })
        w:tick(0); w:follow(m, 0, 0, 0)
        w:follow(m, 1, 0.5, 0.001)
        return w, m
    end
    local a, ma = stepWorld()
    a:tick(0.05)
    local b, mb = stepWorld()
    for i = 1, 50 do b:tick(i * 0.001) end
    print(string.format("  50 ms tick vs 50 x 1 ms: dx %.3g dy %.3g dvx %.3g", ma.x - mb.x, ma.y - mb.y, ma.vx - mb.vx))
    -- semi-implicit Euler is first order: at maxDt 5 ms vs 1 ms the early transient differs by
    -- ~9% (position error ~ a*h*t/2), so the tolerance is that of the method, not rounding
    approx("one 50 ms tick ~ fifty 1 ms ticks (x, 5 ms vs 1 ms steps)", ma.x, mb.x, 0.02)
    approx("one 50 ms tick ~ fifty 1 ms ticks (y)", ma.y, mb.y, 0.01)
    approx("one 50 ms tick ~ fifty 1 ms ticks (vx)", ma.vx, mb.vx, 0.15)
    -- with the same step size the equivalence is exact
    local function fine()
        local w = newWorld{ anchor = "hold", maxDt = 0.001 }
        local m = w:add({ x = 0, y = 0 })
        w:tick(0); w:follow(m, 0, 0, 0); w:follow(m, 1, 0.5, 0.001)
        return w, m
    end
    local fa, mfa = fine(); fa:tick(0.05)
    local fb, mfb = fine(); for i = 1, 50 do fb:tick(i * 0.001) end
    approx("same maxDt: 50 ms tick = fifty 1 ms ticks (x)", mfa.x, mfb.x, 1e-9)
    approx("same maxDt: (vx)", mfa.vx, mfb.vx, 1e-9)

    local g1, m1 = stepWorld()
    g1:tick(1.0)
    local g2, m2 = stepWorld()
    g2:tick(0.1)
    approx("a 1 s tick integrates like a 0.1 s one (x)", m1.x, m2.x, 1e-12)
    approx("a 1 s tick integrates like a 0.1 s one (vx)", m1.vx, m2.vx, 1e-12)
    g1:tick(1.0)  -- dt 0: nothing, clock unchanged
    check("a tick with dt <= 0 changes nothing", g1._last, 1.0)
    g1:tick(0.5)
    approx("an earlier tick changes nothing", m1.x, m2.x, 1e-12)
end

print("=== first tick integrates nothing ===")
do
    local w = newWorld()
    local m = w:add({ x = 0, y = 0, vx = 1, vy = 0 })
    w:tick(5)
    approx("x after the first tick", m.x, 0)
    w:tick(5.001)
    check("x moves on the second", m.x > 0, true)
end

print("=== follow: derived velocity, stamps ===")
do
    local w = newWorld{ anchor = "extrapolate" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0)
    w:follow(m, 0, 0, 10)
    w:tick(0.05)
    approx("first follow: velocity 0 (anchor stays)", m.ax, 0)
    w:follow(m, 1, 0, 10.1)            -- derived v = 10 /s
    w:tick(0.10)
    approx("derived velocity: anchor = target + v*elapsed", m.ax, 1 + 10 * 0.05, 1e-9)
    w:follow(m, 2, 0, 10.2, 4, 0)      -- given velocity wins
    w:tick(0.15)
    approx("given velocity used", m.ax, 2 + 4 * 0.05, 1e-9)
    raises("vx without vy errors", "both vx and vy", w.follow, w, m, 0, 0, 11, 1, nil)
    w:follow(m, 3, 0, 10.2)            -- t not after the previous: on the target, v 0
    w:tick(0.16)
    approx("t not after previous: anchor on the target", m.ax, 3)
end

print("=== extrapolate stops at its cap ===")
do
    local w = newWorld{ anchor = "extrapolate" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:follow(m, 1, 0, 0.1)             -- v = 10, gap 0.1, cap 0.15 s
    run(w, 1, 4000)
    approx("anchor parked at target + v * 1.5 gap", m.ax, 1 + 10 * 0.15, 1e-9)
    approx("mass settles there", m.x, 2.5, 1e-3)
end

print("=== changing world.anchor live ===")
do
    local w = newWorld{ anchor = "lerp" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:follow(m, 1, 0, 0.1)
    w:tick(0.05)
    approx("lerp: halfway", m.ax, 0.5)
    w.anchor = "hold"
    w:tick(0.051)
    approx("hold: on the target next tick", m.ax, 1)
    w.anchor = "nonsense"
    raises("unknown world.anchor errors in tick", "anchor", w.tick, w, 0.1)
    w.anchor = "lerp"
    w.tie.freq = 4
    check("live config change keeps ticking", pcall(w.tick, w, 0.2), true)
end

print("=== mid-flight anchor is evaluated under the current mode ===")
do
    local w = newWorld{ anchor = "hold" }
    local m = w:add({ x = 0, y = 0 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:follow(m, 1, 0, 0.1)
    w.anchor = "lerp"                  -- switched after the follow: the stored glide applies
    w:tick(0.05)
    approx("follow stored parameters, tick evaluated lerp", m.ax, 0.5)
end

print("=== per-mass tuning ===")
do
    local w = newWorld{ anchor = "hold" }
    local a, b = w:add({ x = 0, y = 0 }), w:add({ x = 0, y = 0 })
    b.tie = { freq = 6 }               -- damp falls back to the world's
    w:tick(0)
    w:follow(a, 0, 0, 0); w:follow(b, 0, 0, 0)
    w:follow(a, 1, 0, 0.001); w:follow(b, 1, 0, 0.001)
    local ta, tb
    for i = 1, 2000 do
        w:tick(i * 0.001)
        if not ta and a.x >= 1 then ta = i end
        if not tb and b.x >= 1 then tb = i end
    end
    print(string.format("  first crossing of the target: world tie %d ms, own tie %d ms", ta, tb))
    check("own freq 6 crosses sooner than world freq 2", tb < ta, true)
    approx("ratio of crossing times ~ 3", ta / tb, 3, 0.15)
    local c = newWorld{ coast = 10 }
    local x, y = c:add({ x = 0, y = 0, vx = 1, vy = 0 }), c:add({ x = 0, y = 0, vx = 1, vy = 0 })
    y.coast = 0.1
    c:tick(0); run(c, 1, 100)
    check("own coast brakes sooner", y.speed < x.speed, true)
    approx("own coast: exp(-0.1/0.1)", y.speed, math.exp(-1), 1e-6)
end

print("=== energy, untie ===")
do
    local w = newWorld()
    local seen
    w.onEvent = function(m, kind) if kind == "untie" then seen = { m.tied, m.stretch, m.ax, m.vx, m.vy } end end
    local m = w:add({ x = 0, y = 0, mass = 3 })
    w:tick(0); w:follow(m, 0, 0, 0)
    w:follow(m, 1, 1, 0.04)
    run(w, 1, 30)
    approx("energy = 0.5 * mass * speed^2", m.energy, 0.5 * 3 * m.speed ^ 2)
    check("stretch > 0 while tied", m.stretch > 0, true)
    check("ax set while tied", m.ax ~= nil, true)
    local vx, vy = m.vx, m.vy
    check("untie returns true", w:untie(m), true)
    check("untie handler: tied false", seen[1], false)
    check("untie handler: stretch 0", seen[2], 0)
    check("untie handler: anchor nil", seen[3], nil)
    check("velocity same just before and after (handler)", seen[4] == vx and seen[5] == vy, true)
    check("velocity same after", m.vx == vx and m.vy == vy, true)
    check("untie of an untied mass returns false", w:untie(m), false)
    local n = 0
    w.onEvent = function() n = n + 1 end
    w:untie(m)
    check("and fires no event", n, 0)

    -- a follow after an untie is a first follow: anchor on the target, no glide
    w.anchor = "lerp"
    w:follow(m, 5, 5, 100)
    check("re-follow: tied again", m.tied, true)
    check("re-follow: anchor on target at once", m.ax .. "," .. m.ay, "5,5")
    w:tick(0.05); w:tick(0.06)
    check("and stays there (no glide)", m.ax .. "," .. m.ay, "5,5")
end

print("=== reentrancy ===")
do
    local w = newWorld()
    local res = {}
    w.onEvent = function(m, kind)
        if kind == "add" and not res.tick then
            res.tick = { pcall(w.tick, w, 1) }
            res.clear = { pcall(w.clear, w) }
        end
    end
    w:add({ x = 0, y = 0 })
    check("tick from a handler errors", res.tick[1], false)
    check("tick error says re-entrant", tostring(res.tick[2]):find("re-entrant", 1, true) ~= nil, true)
    check("clear from a handler errors", res.clear[1], false)

    -- add from a "remove" handler: stepped from the next tick on
    local w2 = newWorld{ rest = { speed = 0.01, time = 0 } }
    local added
    w2.onEvent = function(m, kind)
        if kind == "remove" and not added then added = w2:add({ x = 0, y = 0, vx = 1, vy = 0 }) end
    end
    w2:add({ x = 0, y = 0 })
    w2:tick(0); w2:tick(0.001)
    check("handler-added mass exists", added ~= nil and #w2.masses == 1, true)
    approx("not stepped on the tick that created it", added.x, 0)
    w2:tick(0.002)
    check("stepped from the next tick", added.x > 0, true)
end

print("=== handler errors leave the world consistent ===")
do
    local w = newWorld()
    local log = {}
    w.onEvent = function(m, kind)
        log[#log + 1] = kind
        if kind == "rest" then error("boom in rest") end
    end
    local m = w:add({ x = 0, y = 0 })
    local other = w:add({ x = 0, y = 0 })
    w:tick(0)
    local ok, err
    for i = 1, 400 do
        ok, err = pcall(w.tick, w, i * 0.001)
        if not ok then break end
    end
    check("rest-handler error raised from tick", ok, false)
    check("with the handler's message", tostring(err):find("boom in rest", 1, true) ~= nil, true)
    local removes = 0
    for _, k in ipairs(log) do if k == "remove" then removes = removes + 1 end end
    check("both masses got rest, remove (error raised once, walk continued)", table.concat(log, ","),
        "add,add,rest,remove,rest,remove")
    check("masses left world.masses", #w.masses, 0)
    check("removed mass dropped", m._world == nil and other._world == nil, true)
    w.onEvent = nil
    local n = w:add({ x = 0, y = 0, vx = 1, vy = 0 })
    check("next tick works normally", pcall(w.tick, w, 1), true)
    check("and moves", n.x > 0, true)

    local w2 = newWorld{ rest = { speed = 0.01, time = 0 } }
    w2.onEvent = function(m, kind) if kind == "remove" then error("boom in remove") end end
    local m2 = w2:add({ x = 0, y = 0 })
    w2:tick(0)
    local ok2, err2 = pcall(w2.tick, w2, 0.001)
    check("remove-handler error raised", ok2, false)
    check("with its message", tostring(err2):find("boom in remove", 1, true) ~= nil, true)
    check("mass still left world.masses", #w2.masses, 0)
    check("next tick works", pcall(w2.tick, w2, 0.002), true)

    local w3 = newWorld()
    w3.onEvent = function(m, kind) if kind == "add" then error("boom in add") end end
    local ok3 = pcall(w3.add, w3, { x = 0, y = 0 })
    check("add-handler error raised, mass kept", ok3 == false and #w3.masses == 1, true)
    check("error is not raised twice", pcall(w3.tick, w3, 0), true)
end

print("=== follow with no tick warns once ===")
do
    local w = newWorld()
    local m = w:add({ x = 0, y = 0 })
    local lines = {}
    local realPrint = print
    print = function(s) lines[#lines + 1] = s end
    for i = 1, 6 do w:follow(m, 0, 0, i) end
    w:tick(0); w:tick(0.001)
    for i = 7, 12 do w:follow(m, 0, 0, i) end
    print = realPrint
    check("one warning for twelve follows", #lines, 1)
    check("it names the timer", tostring(lines[1]):find("timer", 1, true) ~= nil, true)
    local w2 = newWorld()
    local m2 = w2:add({ x = 0, y = 0 })
    print = function(s) lines[#lines + 1] = s end
    lines = {}
    for i = 1, 20 do w2:follow(m2, 0, 0, i); w2:tick(i * 0.001) end
    print = realPrint
    check("no warning when ticks run", #lines, 0)
end

print("=== tick allocates nothing ===")
do
    local w = newWorld{ coast = 1e9, rest = { speed = 0, time = 1e9 } }
    local ms = {}
    for i = 1, 6 do ms[i] = w:add({ x = 0, y = 0, vx = 0.1 * i, vy = 0 }) end
    for i = 1, 3 do w:follow(ms[i], 0.5, 0.5, 0) end
    for i = 1, 3 do w:follow(ms[i], 0.6, 0.5, 0.04) end
    w.onEvent = function() end
    local t = 0
    -- the same loop (one function) warms up and measures: a new loop is a new trace root, and
    -- LuaJIT's trace compiler allocates GC objects (traces) that count in the heap
    local function spin(n) for _ = 1, n do t = t + 0.001; w:tick(t) end end
    spin(100000)
    collectgarbage("collect")
    collectgarbage("stop")
    local before = collectgarbage("count")
    spin(50000)
    local after = collectgarbage("count")
    collectgarbage("restart")
    print(string.format("  heap delta over 50000 ticks of 6 masses: %g KB", after - before))
    check("heap unchanged across 50000 ticks", after - before, 0)
    w.anchor = "extrapolate"
    spin(100000)
    collectgarbage("stop")
    before = collectgarbage("count")
    spin(50000)
    after = collectgarbage("count")
    collectgarbage("restart")
    check("heap unchanged (extrapolate)", after - before, 0)
end

print(string.format("\n%d checks, %d failed", total, fails))
print(fails == 0 and "ALL PASS" or ("" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
