-- File: servers/tests/lua/test_lookup.lua
--
-- Standalone regression tests for lib.Lookup -- a Lua port of the
-- PhraseLookup UGen's evaluation core (see lua-lib/lib/Lookup.lua header).
-- Ports the numeric assertions of
-- ugens/source/PhraseLookup/PhraseLookup_verify.scd (the SC-side spec,
-- checked against a booted server) into pure-language checks, plus a set of
-- Lua-specific cases the SC file cannot express (mode strings, 1-based
-- stepIndex, result-table reuse, live re-reads). Not wired into the C++
-- cvgl_tests binary -- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_lookup.lua
--
-- Exits non-zero if any assertion fails.
--
-- Step-queue cases (PhraseLookup_verify.scd cases 10-15, plus Lua-only
-- additions for burst mode, ring overflow and :reload()) live in their own
-- section below, after case 10.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path
local Lookup = require("lib.Lookup")

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-64s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local function checkClose(name, got, want, tol)
    tol = tol or 1e-4
    local n = math.max(#got, #want)
    local maxErr = 0
    for i = 1, n do
        local e = math.abs((got[i] or 0) - (want[i] or 0))
        if e > maxErr then maxErr = e end
    end
    local ok = maxErr <= tol
    if not ok then fails = fails + 1 end
    print(string.format("%-64s %s  maxErr=%g (tol=%g)", name, ok and "ok " or "FAIL", maxErr, tol))
end

local function clip(v, lo, hi)
    if v < lo then return lo end
    if v > hi then return hi end
    return v
end

local function sweep(lo, hi, n)
    local pts = {}
    for i = 0, n do
        pts[i + 1] = lo + (hi - lo) * i / n
    end
    return pts
end

-- ===========================================================================
-- Reference XY-mode math, 1-based (mirrors Lookup.lua's own _xyStep, which
-- is itself a 1-based port of PhraseLookup.cpp's XYStep -- this is a SECOND,
-- independent implementation of the same spec, not a call into the module).
-- ===========================================================================

local function searchSeg(xArr, len, phase)
    local lo, hi = 1, len
    while lo < hi - 1 do
        local mid = math.floor((lo + hi) / 2)
        if xArr[mid] <= phase then lo = mid else hi = mid end
    end
    return clip(lo, 1, len - 1)
end

local function evalSeg(xArr, yArr, cVal, interpFlag, i, phase)
    local x0, x1, y0, y1 = xArr[i], xArr[i + 1], yArr[i], yArr[i + 1]
    local delta = x1 - x0
    local u = (delta > 0) and clip((phase - x0) / delta, 0, 1) or 0
    local val
    if interpFlag == 0 then
        val = y0
    elseif cVal == nil or cVal == 0 then
        val = y0 + u * (y1 - y0)
    else
        local gp = (math.exp(cVal * u) - 1) / (math.exp(cVal) - 1)
        val = y0 + gp * (y1 - y0)
    end
    return val, u, i, delta
end

-- -> val, relPhase, stepIndex (1-based), delta
local function xyRef(xArr, yArr, cVal, interpFlag, loopFlag, phase)
    local len = math.min(#xArr, #yArr)
    if len == 0 then return 0, 0, 0, 0 end
    if len == 1 then return yArr[1], 0, 1, 0 end

    local maxPhase = xArr[len]
    local ph = phase
    if loopFlag ~= 0 then
        if maxPhase > 0 then
            ph = math.fmod(ph, maxPhase)
            if ph < 0 then ph = ph + maxPhase end
        end
        local i = searchSeg(xArr, len, ph)
        return evalSeg(xArr, yArr, cVal, interpFlag, i, ph)
    else
        if ph <= xArr[1] then
            return yArr[1], 0, 1, xArr[2] - xArr[1]
        elseif ph >= xArr[len] then
            return yArr[len], 1, len - 1, xArr[len] - xArr[len - 1]
        else
            local i = searchSeg(xArr, len, ph)
            return evalSeg(xArr, yArr, cVal, interpFlag, i, ph)
        end
    end
end

-- Runs `lk` across `phases`, aggregating val/relPhase/stepIndex/delta error
-- against xyRef into ONE checkClose call -- same shape as the SC file's
-- per-case aggregate check.
local function runXYCase(name, lk, xArr, yArr, cVal, interpFlag, loopFlag, phases, tol)
    local got, want = {}, {}
    for _, ph in ipairs(phases) do
        local r = lk:at(ph)
        local wv, wu, wi, wd = xyRef(xArr, yArr, cVal, interpFlag, loopFlag, ph)
        got[#got + 1], want[#want + 1] = r.y, wv
        got[#got + 1], want[#want + 1] = r.relPhase, wu
        got[#got + 1], want[#want + 1] = r.stepIndex, wi
        got[#got + 1], want[#want + 1] = r.delta, wd
    end
    checkClose(name, got, want, tol)
end

-- ===========================================================================
-- 1. Stepped (interp=0), sweeping past both ends (loop=0 hold)
-- ===========================================================================
print("=== 1. stepped ===")
do
    local xArr, yArr = { 0, 1, 2, 3 }, { 10, 20, 30, 40 }
    local lk = Lookup:new{ x = xArr, y = yArr, interp = 0, loop = 0 }
    runXYCase("stepped: val/relPhase/stepIndex/delta match, incl. endpoint hold",
        lk, xArr, yArr, nil, 0, 0, sweep(-0.5, 3.5, 400))
end

-- ===========================================================================
-- 2. Linear (interp=1, no c), sweeping past both ends
-- ===========================================================================
print("=== 2. linear ===")
do
    local xArr, yArr = { 0, 1, 2 }, { 0, 10, -5 }
    local lk = Lookup:new{ x = xArr, y = yArr, interp = 1, loop = 0 }
    runXYCase("linear: val/relPhase/stepIndex/delta match, incl. endpoint hold",
        lk, xArr, yArr, nil, 1, 0, sweep(-0.5, 2.5, 400))
end

-- ===========================================================================
-- 3. Exponential, c broadcast, c = +4 and c = -4
-- ===========================================================================
print("=== 3. exponential ===")
do
    local xArr, yArr = { 0, 1 }, { 0, 1 }
    local lk = Lookup:new{ x = xArr, y = yArr, c = 4, interp = 1, loop = 0 }
    runXYCase("exponential c=+4: val/relPhase/stepIndex/delta match",
        lk, xArr, yArr, 4, 1, 0, sweep(-0.2, 1.2, 400))

    lk:set{ c = -4 }
    runXYCase("exponential c=-4: val/relPhase/stepIndex/delta match",
        lk, xArr, yArr, -4, 1, 0, sweep(-0.2, 1.2, 400))
end

-- ===========================================================================
-- 4. Bezier -- single-segment straight-line cubic, identity: val == phase
-- ===========================================================================
print("=== 4. bezier ===")
do
    local bez = { 1.0, 0, 0, 1 / 3, 1 / 3, 2 / 3, 2 / 3, 1, 1 }
    local lk = Lookup:new{ bezier = bez, loop = 0 }
    local got, want = {}, {}
    for _, ph in ipairs(sweep(0, 1, 300)) do
        local r = lk:at(ph)
        got[#got + 1], want[#want + 1] = r.y, ph
        got[#got + 1], want[#want + 1] = r.relPhase, ph
        got[#got + 1], want[#want + 1] = r.stepIndex, 1
        got[#got + 1], want[#want + 1] = r.delta, 1
    end
    checkClose("Bezier: val==phase (identity cubic); relPhase/stepIndex/delta as expected",
        got, want, 1e-4)
end

-- ===========================================================================
-- 4b. Bezier, path_mode = "xy" -- BezierXY_next: evaluate, never solve
-- ===========================================================================
print("=== 4b. bezier path_mode=xy ===")
do
    -- Closed-form reference: de Casteljau / Bernstein at t, both axes.
    local function bez3(p0, p1, p2, p3, t)
        local mt = 1 - t
        return mt * mt * mt * p0 + 3 * mt * mt * t * p1 + 3 * mt * t * t * p2 + t * t * t * p3
    end

    -- (a) A segment whose x DOUBLES BACK (a loop-the-loop): x1 = 1.5,
    -- x2 = -0.5, so x(t) is non-monotone and no y-from-x solve is
    -- defined. In xy mode t is the phase, so it evaluates exactly.
    local seg = { 1.0, 0, 0, 1.5, 1, -0.5, 1, 1, 0 }
    local lk = Lookup:new{ bezier = seg, path_mode = "xy", loop = 0 }
    local got, want = {}, {}
    for _, ph in ipairs(sweep(0, 1, 300)) do
        local r = lk:at(ph)
        got[#got + 1], want[#want + 1] = r.x, bez3(0, 1.5, -0.5, 1, ph)
        got[#got + 1], want[#want + 1] = r.y, bez3(0, 1, 1, 0, ph)
        got[#got + 1], want[#want + 1] = r.relPhase, ph
        got[#got + 1], want[#want + 1] = r.stepIndex, 1
    end
    checkClose("xy: x(t), y(t) match the Bernstein form on a non-monotone-x segment", got, want, 1e-12)
    check("xy: mode reports bezierxy", lk:at(0.5).mode, "bezierxy")
    check("xy: midpoint x is (p0+3p1+3p2+p3)/8", lk:at(0.5).x, (0 + 4.5 - 1.5 + 1) / 8)

    -- (b) Two segments with UNEQUAL durations (0.25 / 0.75): phase 0.25 is
    -- the seam, and local u inside segment 2 is (phase-0.25)/0.75.
    local two = {
        0.25, 0, 0, 0, 1, 1, 1, 1, 0,   -- an arch from (0,0) to (1,0)
        0.75, 1, 0, 2, 0, 2, 1, 3, 1,   -- an S from (1,0) to (3,1)
    }
    local lk2 = Lookup:new{ bezier = two, path_mode = "xy", loop = 0 }
    got, want = {}, {}
    for _, ph in ipairs(sweep(0, 1, 400)) do
        local r = lk2:at(ph)
        if ph < 0.25 then
            local t = ph / 0.25
            got[#got + 1], want[#want + 1] = r.x, bez3(0, 0, 1, 1, t)
            got[#got + 1], want[#want + 1] = r.y, bez3(0, 1, 1, 0, t)
            got[#got + 1], want[#want + 1] = r.stepIndex, 1
            got[#got + 1], want[#want + 1] = r.delta, 0.25
        else
            local t = (ph - 0.25) / 0.75
            got[#got + 1], want[#want + 1] = r.x, bez3(1, 2, 2, 3, t)
            got[#got + 1], want[#want + 1] = r.y, bez3(0, 0, 1, 1, t)
            got[#got + 1], want[#want + 1] = r.stepIndex, 2
            got[#got + 1], want[#want + 1] = r.delta, 0.75
        end
    end
    checkClose("xy: two segments, unequal durations -> segment/u from the cum table", got, want, 1e-9)
    -- Continuity at the seam from both sides, and the endpoints held.
    check("xy: phase 0 is the first anchor", lk2:at(0).x .. "," .. lk2:at(0).y, "0,0")
    check("xy: phase 1 is the last anchor", lk2:at(1).x .. "," .. lk2:at(1).y, "3,1")
    check("xy: past the end clamps and holds", lk2:at(1.7).x, 3)
    checkClose("xy: seam is continuous", { lk2:at(0.25 - 1e-9).x, lk2:at(0.25 - 1e-9).y },
        { lk2:at(0.25).x, lk2:at(0.25).y }, 1e-6)

    -- (c) Loop wraps into [0,1) like env-mode bezier.
    local lk3 = Lookup:new{ bezier = two, path_mode = "xy", loop = 1 }
    checkClose("xy: loop wraps phase 1.1 to 0.1", { lk3:at(1.1).x, lk3:at(1.1).y },
        { lk3:at(0.1).x, lk3:at(0.1).y }, 1e-9)

    -- (d) The same buffer read as env is a DIFFERENT reading, and env leaves
    -- x nil -- the two modes must not be confusable through the result.
    local lkEnv = Lookup:new{ bezier = two, loop = 0 }
    check("env (default) leaves r.x nil", tostring(lkEnv:at(0.5).x), "nil")
    check("env (default) still reports mode bezier", lkEnv:at(0.5).mode, "bezier")
    check("path_mode defaults to env", lkEnv.path_mode, "env")
    -- Switching mode on a live object via :set flips the reading, and the
    -- reused result table drops x when it goes back.
    lkEnv:set{ path_mode = "xy" }
    check("set{path_mode='xy'} flips a live object", lkEnv:at(0.5).mode, "bezierxy")
    lkEnv:set{ path_mode = "env" }
    check("set{path_mode='env'} clears r.x on the reused result", tostring(lkEnv:at(0.5).x), "nil")
    check("x/y breakpoint table ignores path_mode",
        Lookup:new{ x = { 0, 1 }, y = { 0, 1 }, path_mode = "xy" }:at(0.5).mode, "xy")
    check("invalid path_mode is refused",
        ---@diagnostic disable-next-line: assign-type-mismatch
        (pcall(function() Lookup:new{ bezier = two, path_mode = "trajectory" } end)), false)
end

-- ===========================================================================
-- 5. len == 1 -- no search, constant output
-- ===========================================================================
print("=== 5. len == 1 ===")
do
    local lk = Lookup:new{ x = { 0 }, y = { 42 }, interp = 1, loop = 0 }
    local got, want = {}, {}
    for _, ph in ipairs(sweep(-1, 1, 200)) do
        local r = lk:at(ph)
        got[#got + 1], want[#want + 1] = r.y, 42
        got[#got + 1], want[#want + 1] = r.relPhase, 0
        got[#got + 1], want[#want + 1] = r.stepIndex, 1
        got[#got + 1], want[#want + 1] = r.delta, 0
    end
    checkClose("len == 1: constant [42, 0, 1(1-based), 0]", got, want)
end

-- ===========================================================================
-- 6. Absent-table fallback -- y unset, and separately x/y both empty
-- ===========================================================================
print("=== 6. absent table fallback ===")
do
    local lk = Lookup:new{ x = { 0, 1 } } -- no y at all
    local r = lk:at(0.5)
    check("y absent: mode == none", r.mode, "none")
    check("y absent: val/relPhase/stepIndex/delta == 0",
        string.format("%g,%g,%g,%g", r.y, r.relPhase, r.stepIndex, r.delta), "0,0,0,0")

    local lk2 = Lookup:new{ x = {}, y = {} }
    local r2 = lk2:at(0.5)
    check("empty x/y: mode == none", r2.mode, "none")
end

-- ===========================================================================
-- 7. loop=1, wrapping both below 0 and past the table's end
-- ===========================================================================
print("=== 7. loop wrap ===")
do
    local xArr, yArr = { 0, 1, 2 }, { 0, 10, 20 }
    local lk = Lookup:new{ x = xArr, y = yArr, interp = 1, loop = 1 }
    runXYCase("loop=1 wrap: val/relPhase/stepIndex/delta match",
        lk, xArr, yArr, nil, 1, 1, sweep(-0.5, 2.5, 400))
end

-- ===========================================================================
-- 8. Zero-width leading segment (x[1] == x[2]), reached via the loop=0
-- low clamp -- the only way it's reachable (see PhraseLookup_verify.scd's
-- header comment on this case for why an INTERIOR zero-width segment can
-- never be selected by this search).
-- ===========================================================================
print("=== 8. zero-width leading segment ===")
do
    local lk = Lookup:new{ x = { 0, 0, 1 }, y = { 7, 7, 20 }, interp = 1, loop = 0 }
    local r = lk:at(0)
    check("zero-width leading segment via low clamp: val/relPhase/stepIndex/delta",
        string.format("%g,%g,%g,%g", r.y, r.relPhase, r.stepIndex, r.delta), "7,0,1,0")
end

-- ===========================================================================
-- 9. Non-monotonic x -- must not crash or produce NaN/Inf
-- ===========================================================================
print("=== 9. non-monotonic x ===")
do
    local xArr, yArr = { 0, 2, 1, 3 }, { 0, 20, 10, 30 }
    local lk = Lookup:new{ x = xArr, y = yArr, interp = 1, loop = 0 }
    local allFinite = true
    for _, ph in ipairs(sweep(0, 3, 400)) do
        local r = lk:at(ph)
        for _, v in ipairs({ r.y, r.relPhase, r.stepIndex, r.delta }) do
            if v ~= v or math.abs(v) == math.huge then allFinite = false end
        end
    end
    check("non-monotonic x: renders finite values throughout", allFinite, true)
end

-- ===========================================================================
-- 9b. Bezier env solve is BRACKETED (2026-09-13): a vertical tangent and a
--     fold in x, the two shapes the four-iteration Newton got wrong. The
--     reference is a double-precision bisection on the same cubic -- the
--     measurement svg-parse-to-data's PLAN.md row 3 rested on.
-- ===========================================================================
print("=== 9b. bracketed env solve ===")
do
    local function bez3(p0, p1, p2, p3, t)
        local mt = 1 - t
        return mt * mt * mt * p0 + 3 * mt * mt * t * p1 + 3 * mt * t * t * p2 + t * t * t * p3
    end
    local function bisectY(x0, y0, x1, y1, x2, y2, x3, y3, u)
        local target = x0 + u * (x3 - x0)
        local lo, hi = 0, 1
        if bez3(x0, x1, x2, x3, 0) > target then lo, hi = 1, 0 end
        for _ = 1, 80 do
            local m = 0.5 * (lo + hi)
            if bez3(x0, x1, x2, x3, m) - target < 0 then lo = m else hi = m end
        end
        return bez3(y0, y1, y2, y3, 0.5 * (lo + hi))
    end
    -- (a) Handles pulled straight up at BOTH anchors (x1 == x0, x2 == x3):
    -- x'(0) = x'(1) = 0, which is what Illustrator emits for a vertical
    -- handle. The old solve returned y3 for the first samples of every
    -- such segment.
    local segs = {
        { name = "vertical start handle", cp = { 0, 0, 0, 0.9, 0.9, 1, 1, 1 } },
        { name = "vertical end handle",   cp = { 0, 0, 0.1, 0, 1, 1, 1, 0.3 } },
        { name = "both handles vertical", cp = { 0, 0.2, 0, 1, 1, 1, 1, 0.2 } },
        { name = "descending, both vertical", cp = { 1, 0, 1, 1, 0, 1, 0, 0 } },
    }
    for _, s in ipairs(segs) do
        local c = s.cp
        local lk = Lookup:new{ bezier = { 1.0, c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8] }, loop = 0 }
        local got, want = {}, {}
        for _, ph in ipairs(sweep(0, 1, 401)) do
            got[#got + 1] = lk:at(ph).y
            want[#want + 1] = bisectY(c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], ph)
        end
        checkClose("env solve, " .. s.name .. ": y matches a bisection reference", got, want, 1e-6)
        check("env solve, " .. s.name .. ": phase 1 is y3 exactly", lk:at(1).y, c[8])
        check("env solve, " .. s.name .. ": phase 0 is y0 exactly", lk:at(0).y, c[2])
    end
    -- (b) A FOLD: x1 = 1.2, x2 = -0.2, so x(t) overshoots and doubles
    -- back. Several t reach some targets, so no value is asserted -- but
    -- every returned t must be a genuine root of x(t) = target, and the
    -- solve must not stall (the old one froze for 18-40 samples here).
    local lk = Lookup:new{ bezier = { 1.0, 0, 0, 1.2, 0.2, -0.2, 0.8, 1, 1 }, loop = 0 }
    local rootsOK, longestRun, run, last = true, 0, 0, nil
    for _, ph in ipairs(sweep(0, 1, 1001)) do
        local r = lk:at(ph)
        local t = lk._bezierLastT
        if math.abs(bez3(0, 1.2, -0.2, 1, t) - ph) > 1e-6 then rootsOK = false end
        if r.y == last then run = run + 1 else run = 0 end
        if run > longestRun then longestRun = run end
        last = r.y
    end
    check("env solve on a fold: every returned t is a root of x(t) = target", rootsOK, true)
    check("env solve on a fold: no run of identical samples (no stall)", longestRun, 0)
end

-- ===========================================================================
-- 10. Endpoints exact -- y[1] at/below the start, y[len] at/above the end
-- ===========================================================================
print("=== 10. endpoints exact ===")
do
    local lk = Lookup:new{ x = { 0, 1, 2, 3 }, y = { 10, 20, 30, 40 }, interp = 1, loop = 0 }
    check("endpoint below start: val == y[1] exactly", lk:at(-5).y, 10)
    check("endpoint at start: val == y[1] exactly", lk:at(0).y, 10)
    check("endpoint above end: val == y[len] exactly", lk:at(10).y, 40)
    check("endpoint at end: val == y[len] exactly", lk:at(3).y, 40)
end

-- ===========================================================================
-- Step queue (PhraseLookup_verify.scd cases 10-15, plus Lua-only additions
-- for burst mode, ring overflow and :reload()). A uniform 64-segment table:
-- x[i] = (i-1)/64, y[i] = i-1, i = 1..65 -- so val identifies the segment.
-- ===========================================================================

local xArr64, yArr64 = {}, {}
for i = 1, 65 do
    xArr64[i] = (i - 1) / 64
    yArr64[i] = i - 1
end

-- {0, 1/n, 2/n, ..., 1}
local function phaseSteps(n)
    local pts = {}
    for i = 0, n do pts[i + 1] = i / n end
    return pts
end

local fwdPhases = phaseSteps(8) -- 9 points, ~8 segments skipped per call
local revPhases = {}
for i = #fwdPhases, 1, -1 do revPhases[#revPhases + 1] = fwdPhases[i] end

-- Collapse consecutive equal values -- the order distinct indices were
-- visited in, mirroring PhraseLookup_verify.scd's own `stepSeq`.
local function collapse(seq)
    local out = {}
    for _, v in ipairs(seq) do
        if #out == 0 or out[#out] ~= v then out[#out + 1] = v end
    end
    return out
end

local function rangeStr(a, b)
    local t = {}
    if a <= b then
        for i = a, b do t[#t + 1] = i end
    else
        for i = a, b, -1 do t[#t + 1] = i end
    end
    return table.concat(t, ",")
end

local function isAscending(t)
    for i = 2, #t do if t[i] < t[i - 1] then return false end end
    return true
end

local function isDescending(t)
    for i = 2, #t do if t[i] > t[i - 1] then return false end end
    return true
end

print("=== 11. stepQueue = 0 baseline: a fast sweep skips indices ===")
do
    local lk = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 0 }
    local seq = {}
    for _, p in ipairs(fwdPhases) do seq[#seq + 1] = lk:at(p).stepIndex end
    seq = collapse(seq)
    check("stepQueue 0: sees far fewer than all 64 segments", #seq < 64, true)
    check("stepQueue 0: still ascending, and still ends on the last segment",
        isAscending(seq) and (seq[#seq] == 64), true)
end

print("=== 12. stepQueue = 1 stream: the same sweep sees EVERY segment, in order ===")
do
    local lk = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1 }
    local frames = {}
    for _, p in ipairs(fwdPhases) do
        local r = lk:at(p)
        frames[#frames + 1] = { y = r.y, stepIndex = r.stepIndex, delta = r.delta }
    end
    -- Drain the ring: hold phase at the end and keep calling.
    for _ = 1, 100 do
        local r = lk:at(1)
        frames[#frames + 1] = { y = r.y, stepIndex = r.stepIndex, delta = r.delta }
    end

    local seq = {}
    for _, f in ipairs(frames) do seq[#seq + 1] = f.stepIndex end
    seq = collapse(seq)
    check("stepQueue 1 stream: stepIndex run is exactly 1..64, no gaps",
        table.concat(seq, ","), rangeStr(1, 64))

    local valOK = true
    for _, f in ipairs(frames) do
        local heldOK = (f.stepIndex == 64) and (math.abs(f.y - yArr64[65]) < 1e-6)
        if not (math.abs(f.y - yArr64[f.stepIndex]) < 1e-6 or heldOK) then valOK = false end
    end
    check("stepQueue 1 stream: val == y[stepIndex], bar the held endpoint", valOK, true)

    local deltaOK = true
    for _, f in ipairs(frames) do
        if math.abs(f.delta - (1 / 64)) > 1e-9 then deltaOK = false end
    end
    check("stepQueue 1 stream: delta is constant (1/64) across the whole sweep", deltaOK, true)
end

print("=== 13. stepQueue = -1 stream: a reverse sweep is queued in full ===")
do
    local lk = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = -1 }
    local seq = {}
    for _, p in ipairs(revPhases) do seq[#seq + 1] = lk:at(p).stepIndex end
    for _ = 1, 100 do seq[#seq + 1] = lk:at(0).stepIndex end
    seq = collapse(seq)
    check("stepQueue -1 stream: stepIndex run is exactly 64..1, no gaps",
        table.concat(seq, ","), rangeStr(64, 1))
end

print("=== 14. direction filter: stepQueue admits only its own direction ===")
do
    local lkRev1 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1 }
    local seqRev1 = {}
    for _, p in ipairs(revPhases) do seqRev1[#seqRev1 + 1] = lkRev1:at(p).stepIndex end
    seqRev1 = collapse(seqRev1)
    check("stepQueue 1 ignores a reverse sweep: descending and gappy like the baseline",
        isDescending(seqRev1) and (#seqRev1 < 64), true)

    local lkFwdNeg1 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = -1 }
    local seqFwdNeg1 = {}
    for _, p in ipairs(fwdPhases) do seqFwdNeg1[#seqFwdNeg1 + 1] = lkFwdNeg1:at(p).stepIndex end
    seqFwdNeg1 = collapse(seqFwdNeg1)
    check("stepQueue -1 ignores a forward sweep: ascending and gappy like the baseline",
        isAscending(seqFwdNeg1) and (#seqFwdNeg1 < 64), true)

    local lkFwd2 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 2 }
    local seqFwd2 = {}
    for _, p in ipairs(fwdPhases) do seqFwd2[#seqFwd2 + 1] = lkFwd2:at(p).stepIndex end
    for _ = 1, 100 do seqFwd2[#seqFwd2 + 1] = lkFwd2:at(1).stepIndex end
    seqFwd2 = collapse(seqFwd2)
    check("stepQueue 2 admits a forward sweep: full gapless run",
        table.concat(seqFwd2, ","), rangeStr(1, 64))

    local lkRev2 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 2 }
    local seqRev2 = {}
    for _, p in ipairs(revPhases) do seqRev2[#seqRev2 + 1] = lkRev2:at(p).stepIndex end
    for _ = 1, 100 do seqRev2[#seqRev2 + 1] = lkRev2:at(0).stepIndex end
    seqRev2 = collapse(seqRev2)
    check("stepQueue 2 admits a reverse sweep: full gapless run",
        table.concat(seqRev2, ","), rangeStr(64, 1))
end

print("=== 15. stepQueue is inert in an interpolating mode (interp=1) ===")
do
    local opts = { x = xArr64, y = yArr64, interp = 1, loop = 0, stepQueue = 2 }

    local lkA = Lookup:new(opts)
    local valsForward = {}
    for _, p in ipairs(fwdPhases) do valsForward[#valsForward + 1] = lkA:at(p).y end

    -- Same phases, evaluated by a second lookup in the OPPOSITE call order.
    local lkB = Lookup:new(opts)
    local valsSamePhases = {}
    for i = #fwdPhases, 1, -1 do valsSamePhases[i] = lkB:at(fwdPhases[i]).y end

    checkClose("interp=1 + stepQueue=2: same phase gives the same val regardless of call order",
        valsForward, valsSamePhases, 1e-9)

    -- And directly: re-visiting a phase after other calls is unaffected by
    -- what came between -- the queue never engages when interp ~= 0.
    local lkC = Lookup:new(opts)
    local v1 = lkC:at(0.37).y
    lkC:at(0.9)
    lkC:at(0.02)
    local v2 = lkC:at(0.37).y
    check("interp=1 + stepQueue=2: re-visiting a phase after other calls gives the same val",
        math.abs(v1 - v2) < 1e-9, true)
end

print("=== 16. slow sweep (<= 1 segment/call): stepQueue changes nothing ===")
do
    local phases = phaseSteps(500) -- phase step << 1/64 segment width

    local lk0 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 0 }
    local lk1 = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1 }

    local got, want = {}, {}
    for _, p in ipairs(phases) do
        local r0, r1 = lk0:at(p), lk1:at(p)
        got[#got + 1], want[#want + 1] = r1.y, r0.y
        got[#got + 1], want[#want + 1] = r1.stepIndex, r0.stepIndex
        got[#got + 1], want[#want + 1] = r1.relPhase, r0.relPhase
        got[#got + 1], want[#want + 1] = r1.delta, r0.delta
    end
    checkClose("slow sweep: stepQueue 1 is bit-for-bit identical to stepQueue 0", got, want, 1e-9)
end

print("=== Lua-specific: queueMode = burst ===")
do
    local lk = Lookup:new{
        x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1, queueMode = "burst",
    }
    local union = {}
    for _, p in ipairs(fwdPhases) do
        local r = lk:at(p)
        union[#union + 1] = r.stepIndex
        for _, k in ipairs(r.crossed) do union[#union + 1] = k end
    end
    table.sort(union)
    check("burst mode: union of crossed + live stepIndex covers the full 1..64 run, no dupes",
        table.concat(union, ","), rangeStr(1, 64))

    local lkSlow = Lookup:new{
        x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1, queueMode = "burst",
    }
    local allEmpty = true
    for _, p in ipairs(phaseSteps(500)) do
        if #lkSlow:at(p).crossed ~= 0 then allEmpty = false end
    end
    check("burst mode: crossed is empty on a one-segment (or less) advance", allEmpty, true)

    local lkStream = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1 }
    check("stream mode: crossed is nil", lkStream:at(0.5).crossed, nil)
end

print("=== Lua-specific: ring overflow drops the OLDEST entries ===")
do
    local lk = Lookup:new{
        x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1, maxSegments = 4,
    }
    local seq = {}
    for _, p in ipairs(fwdPhases) do seq[#seq + 1] = lk:at(p).stepIndex end
    for _ = 1, 100 do seq[#seq + 1] = lk:at(1).stepIndex end
    seq = collapse(seq)

    check("ring overflow (maxSegments=4): some segments are dropped (fewer than 64)",
        #seq < 64, true)
    check("ring overflow: survivors are still ordered (not scrambled by the eviction)",
        isAscending(seq), true)
    check("ring overflow: run ends at the newest index (64), not stuck on an old one",
        seq[#seq], 64)
end

print("=== Lua-specific: :reload() clears a pending queue ===")
do
    local lk = Lookup:new{ x = xArr64, y = yArr64, interp = 0, loop = 0, stepQueue = 1 }
    lk:at(0) -- primes at segment 1
    local rLag = lk:at(0.5) -- big jump: queues a long backlog
    check("before reload: a big jump reports the oldest queued (lagging) index, not the live one",
        rLag.stepIndex, 2)

    lk:reload()
    local r1 = lk:at(0.5)
    local r2 = lk:at(0.5)
    check("after :reload(): stepIndex is live (33), not a leftover queued value", r1.stepIndex, 33)
    check("after :reload(): repeated calls at the same phase agree (queue stays empty)",
        r1.stepIndex == r2.stepIndex, true)
end

-- ===========================================================================
-- Lua-specific: mode strings
-- ===========================================================================
print("=== Lua-specific: mode ===")
do
    local bez = { 1.0, 0, 0, 1 / 3, 1 / 3, 2 / 3, 2 / 3, 1, 1 }
    check("bezier table present -> mode bezier", Lookup:new{ bezier = bez }:at(0.5).mode, "bezier")

    -- Empty bezier={} passes the multiple-of-9 assert but yields 0 segments,
    -- so it must fall through to XY, not claim "bezier".
    check("empty bezier={} + valid x/y -> mode xy (falls through)",
        Lookup:new{ bezier = {}, x = { 0, 1 }, y = { 0, 1 } }:at(0.5).mode, "xy")

    check("empty x/y -> mode none", Lookup:new{ x = {}, y = {} }:at(0.5).mode, "none")
    check("nothing set -> mode none", Lookup:new():at(0.5).mode, "none")
    check("x/y present -> mode xy", Lookup:new{ x = { 0, 1 }, y = { 0, 1 } }:at(0.5).mode, "xy")
end

-- ===========================================================================
-- Lua-specific: stepIndex is 1-based
-- ===========================================================================
print("=== Lua-specific: 1-based stepIndex ===")
do
    local lk = Lookup:new{ x = { 0, 1, 2, 3 }, y = { 10, 20, 30, 40 }, interp = 0, loop = 0 }
    check("stepIndex 1-based: phase 1.5 -> segment 2 (between x[2] and x[3])",
        lk:at(1.5).stepIndex, 2)
    check("stepIndex 1-based: phase 0.5 -> segment 1", lk:at(0.5).stepIndex, 1)
end

-- ===========================================================================
-- Lua-specific: the result table is REUSED between at() calls
-- ===========================================================================
print("=== Lua-specific: result table identity ===")
do
    local lk = Lookup:new{ x = { 0, 1 }, y = { 0, 10 }, interp = 1, loop = 0 }
    local r1 = lk:at(0.1)
    local r2 = lk:at(0.2)
    check("result table is the same object across calls", r1 == r2, true)
end

-- ===========================================================================
-- Lua-specific: x/y/c re-read LIVE (no reload needed); Bezier cum table
-- cached (needs new/set/reload to rebuild) even though its control points
-- ARE re-read live.
-- ===========================================================================
print("=== Lua-specific: live re-reads vs. cached Bezier cum table ===")
do
    local lk = Lookup:new{ x = { 0, 1 }, y = { 0, 10 }, interp = 1, loop = 0 }
    check("y live before mutation: at(0.5) == 5", lk:at(0.5).y, 5)
    lk.y[2] = 20
    check("y mutated in place, no reload: at(0.5) reflects it immediately", lk:at(0.5).y, 10)

    -- Bezier control points ARE re-read live (Horner coeffs recomputed
    -- every call)...
    local bez = { 1.0, 0, 0, 1 / 3, 1 / 3, 2 / 3, 2 / 3, 1, 1 }
    local lb = Lookup:new{ bezier = bez, loop = 0 }
    local before = lb:at(0.5).y
    bez[9] = 2.0 -- move the segment's endpoint y3 from 1 to 2, in place
    local after = lb:at(0.5).y
    check("Bezier control points re-read live: endpoint mutation changes val",
        math.abs(after - before) > 1e-3, true)

    -- ...but the cum-duration table (segment boundaries) is cached and only
    -- rebuilt by new/set/reload.
    local bez2 = {
        1, 0, 0, 1 / 6, 1 / 6, 2 / 6, 2 / 6, 0.5, 0.5, -- seg1: duration 1, (0,0)->(0.5,0.5)
        3, 0.5, 0.5, 2 / 3, 2 / 3, 5 / 6, 5 / 6, 1, 1, -- seg2: duration 3, (0.5,0.5)->(1,1)
    }
    local lc = Lookup:new{ bezier = bez2, loop = 0 } -- cum == [0, 0.25, 1.0]
    check("cum boundary at 0.25 before mutation: phase 0.26 selects segment 2",
        lc:at(0.26).stepIndex, 2)
    bez2[1] = 3 -- mutate seg1's duration to match seg2's (equal ratios -> boundary would move to 0.5)
    check("duration mutated in place, no reload: boundary UNCHANGED (cum is cached)",
        lc:at(0.26).stepIndex, 2)
    lc:reload()
    check("after :reload(): boundary now at 0.5, phase 0.26 selects segment 1",
        lc:at(0.26).stepIndex, 1)
end

-- ===========================================================================
-- Lua-specific: Lookup.curveEase(c) matches the exponential mode's shaping
-- ===========================================================================
print("=== Lua-specific: curveEase ===")
do
    local ease0 = Lookup.curveEase(0)
    check("curveEase(0) is identity", ease0(0.37), 0.37)
    local easeNil = Lookup.curveEase(nil)
    check("curveEase(nil) is identity", easeNil(0.62), 0.62)

    local c = 4
    local ease4 = Lookup.curveEase(c)
    local got, want = {}, {}
    for _, u in ipairs(sweep(0, 1, 20)) do
        got[#got + 1] = ease4(u)
        want[#want + 1] = (math.exp(c * u) - 1) / (math.exp(c) - 1)
    end
    checkClose("curveEase(4) matches the exponential formula", got, want, 1e-9)

    -- And cross-checked against the module's own XY exponential mode on a
    -- 0..1 segment, where y0=0/y1=1 makes val == the shaping function of u.
    local lk = Lookup:new{ x = { 0, 1 }, y = { 0, 1 }, c = c, interp = 1, loop = 0 }
    local got2, want2 = {}, {}
    for _, u in ipairs(sweep(0, 1, 20)) do
        got2[#got2 + 1] = lk:at(u).y
        want2[#want2 + 1] = ease4(u)
    end
    checkClose("curveEase(4) matches _xyStep's own exponential val on a 0..1 segment",
        got2, want2, 1e-9)
end

print(fails == 0 and "\nALL PASS" or ("\n" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
