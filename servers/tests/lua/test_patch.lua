---@diagnostic disable: undefined-global, undefined-field
-- File: servers/tests/lua/test_patch.lua
--
-- Standalone tests for lib.sc.patch (sc_lib.patch): expressions compile to the
-- stage list sc_lib.chain takes, and that list passes the chain planner.
--
--   luajit servers/tests/lua/test_patch.lua
--
-- `printc` and the send map are stubbed. Exits non-zero if any check fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s",
        name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local printed = {}
function printc(color, msg) printed[#printed + 1] = color .. ": " .. msg end

local sc_sends = require("lib.sc.sends")
sc_sends.set_send_map({
    sends = { { name = "main" } },
    out_widths = { drv = 1, env = 1, mul = 1, div = 1, mod = 1, pow = 1, scaleOffset = 1, osc = 1, lpf = 1 },
    in_widths = { drv = {}, env = { 1 }, mul = { 1, 1 }, div = { 1, 1 }, mod = { 1, 1 }, pow = { 1, 1 }, scaleOffset = { 1 }, osc = { 1 }, lpf = { 1 } },
    def_controls = {
        drv = { "out", "doneOut", "dur" }, env = { "in", "out", "offset" },
        mul = { "in", "in2", "out" }, div = { "in", "in2", "num", "out" },
        mod = { "in", "in2", "num", "den", "out" }, pow = { "in", "in2", "base", "exp", "out" }, scaleOffset = { "in", "out", "scale", "offset", "scaleLag" },
        osc = { "in", "out", "freq", "amp" }, lpf = { "in", "out", "cutoff" },
    },
    link_copy_widths = { 1 }, link_fade_widths = { 1 },
})
local chain = require("lib.sc.chain")
local patch = require("lib.sc.patch")
local d = require("lib.sc.defs")

-- "name: to, to | key: to" for one stage of a list
local function wires(list, name)
    for _, s in ipairs(list) do
        if s.name == name then
            if not s.to then return "-" end
            local out = table.concat(s.to, ", ")
            local keys = {}
            for k in pairs(s.to) do if type(k) == "string" then keys[#keys + 1] = k end end
            table.sort(keys)
            for _, k in ipairs(keys) do out = out .. " | " .. k .. ": " .. table.concat(s.to[k], ", ") end
            return out
        end
    end
    return "no stage '" .. name .. "'"
end
local function names(list)
    local n = {}
    for i, s in ipairs(list) do n[i] = s.name end
    return table.concat(n, " ")
end
local function plans(list)
    printed = {}
    local p = chain._resolve_stage_links(chain._splice_stages(list))
    return p ~= nil and #printed == 0
end
local function fails_with(fn, text)
    local ok, err = pcall(fn)
    return (not ok) and tostring(err):find(text, 1, true) ~= nil
end

-- 1. the FM patch: inlets, maps, arithmetic, a sum onto a control
do
    local p = patch.new()
    local t     = p.drv{ dur = 4 }
    local car   = p.env("car", t, { offset = 110 })
    local index = p.env("index", t)
    local modHz = car * 2
    local mod   = p.osc("mod", { freq = modHz })
    local out   = p.osc("out", { freq = car + mod * (modHz * index), amp = 0.5 })
    local list  = p:stages(out, "main")

    check("fm: stages in creation order", names(list), "drv1 car index scaleOffset1 mod mul1 mul2 out")
    check("fm: driver feeds both inlets", wires(list, "drv1"), "car, index")
    check("fm: car -> scale stage, then the freq sum", wires(list, "car"), "scaleOffset1, out.freq")
    check("fm: signal * number is a scaleOffset", list[4].def .. " " .. list[4].args.scale, "scaleOffset 2")
    check("fm: modHz maps mod.freq and feeds the depth", wires(list, "scaleOffset1"), "mod.freq, mul1")
    check("fm: index is the depth's second inlet", wires(list, "index"), "mul1.in2")
    check("fm: depth is mod's multiplier", wires(list, "mul1"), "mul2.in2")
    check("fm: mod feeds the multiply", wires(list, "mod"), "mul2")
    check("fm: the product is the other half of the sum", wires(list, "mul2"), "out.freq")
    check("fm: target of p:stages", wires(list, "out"), "main")
    check("fm: a mapped control is not also sent", list[8].args.freq, nil)
    check("fm: plain args are kept", list[8].args.amp, 0.5)
    check("fm: the caller's args table is untouched", (function()
        local a = { freq = car, amp = 1 }; p.osc("x", a); return patch.is_signal(a.freq) end)(), true)
    check("fm: the chain planner accepts it", plans(p:stages()), true)
end

-- 2. numbers on either side, minus, divide
do
    local p = patch.new()
    local a = p.env("a")
    local function last() local l = p:stages(); return l[#l] end
    local _ = 3 * a;  check("number * sig", last().args.scale .. " " .. last().args.offset, "3 0")
    _ = a + 5;        check("sig + number", last().args.scale .. " " .. last().args.offset, "1 5")
    _ = 5 + a;        check("number + sig", last().args.scale .. " " .. last().args.offset, "1 5")
    _ = a - 5;        check("sig - number", last().args.scale .. " " .. last().args.offset, "1 -5")
    _ = 5 - a;        check("number - sig", last().args.scale .. " " .. last().args.offset, "-1 5")
    _ = a / 4;        check("sig / number", last().args.scale, 0.25)
    _ = -a;           check("-sig", last().args.scale, -1)
    local b = p.env("b")
    local diff = a - b
    check("sig - sig: a negated stage, then a sum", #diff.terms .. " " .. last().def .. " " .. last().args.scale,
        "2 scaleOffset -1")
    local n = #p:stages()
    local sum = a + b
    check("sig + sig makes no stage", #p:stages() - n, 0)
    local m = p.mul(sum, b)
    check("a sum into an inlet: one cable each", wires(p:stages(), "b"):find(m.name, 1, true) ~= nil
        and wires(p:stages(), "a"):find(m.name, 1, true) ~= nil, true)
end

-- 3. names, prefix, named outputs, channels, mixing with d.*
do
    local p = patch.new("v")
    local t = p.drv()
    local o = p.osc(t)
    check("generated names carry the prefix", t.name .. " " .. o.name, "v_drv1 v_osc1")
    local e = p.env("fade")
    p.osc("o2", { amp = t:out("done") })
    check("named output", wires(p:stages(), "v_drv1"), "v_osc1 | done: o2.amp")
    p.osc("o3", e:ch(0))
    check("channel select", wires(p:stages(), "fade"), "0->o3")
    o:to("flt")
    local list = { p:stages(), d.lpf("flt", {}, { to = "main" }) }
    check("mixed with a d.* stage: planner accepts it", plans(list), true)
    check("a stage with no cables has no `to`", wires(p:stages(), "o3"), "-")
end

-- 3b. division by a signal, and the printout
do
    local p = patch.new()
    local t = p.drv{ dur = 4 }
    local a, b = p.env("a", t), p.env("b", t)
    local q = a / b
    check("signal / signal is a div stage", q.name, "div1")
    check("  numerator to in, denominator to in2", wires(p:stages(), "a") .. " ; " .. wires(p:stages(), "b"),
        "div1 ; div1.in2")
    local r = 1 / a
    check("number / signal: num, and in2 only", r.name .. " num=" .. p:stages()[5].args.num .. " ; " .. wires(p:stages(), "a"),
        "div2 num=1 ; div1, div2.in2")
    local o = p.osc("car", { freq = q + r * 2, amp = t:out("done") })
    o:ch(0):to("main")
    check("planner accepts the divisions", plans(p:stages()), true)
    check("printout", "\n" .. tostring(p), [[

patch: 7 stages
  drv1         = drv{ dur = 4 }
  a            = env(drv1)
  b            = env(drv1)
  div1         = div(a, b)
  div2         = div(_, a){ num = 1 }
  scaleOffset1 = scaleOffset(div2){ offset = 0, scale = 2, scaleLag = 0 }
  car          = osc{ amp = drv1:done, freq = div1 + scaleOffset1 }  -> [0]: main]])
end

-- 3c. % and ^
do
    local p = patch.new()
    local a, b = p.env("a"), p.env("b")
    local m = { a % b, a % 1, 3 % a, a ^ b, a ^ 2, 2 ^ a }
    p.osc("car", { freq = m[1] + m[2] + m[3] + m[4] + m[5] + m[6] }):to("main")
    check("% and ^ plan", plans(p:stages()), true)
    check("% and ^ printout", "\n" .. tostring(p), [[

patch: 9 stages
  a    = env()
  b    = env()
  mod1 = mod(a, b)
  mod2 = mod(a){ den = 1 }
  mod3 = mod(_, a){ num = 3 }
  pow1 = pow(a, b)
  pow2 = pow(a){ exp = 2 }
  pow3 = pow(_, a){ base = 2 }
  car  = osc{ freq = mod1 + mod2 + mod3 + pow1 + pow2 + pow3 }  -> main]])
    check("signal % 0", fails_with(function() return a % 0 end, "modulo the number 0"), true)
end

-- 4. mistakes are errors at the call
do
    local p, q = patch.new(), patch.new()
    local a, b = p.env("a"), q.env("b")
    check("two patches cannot be combined", fails_with(function() return a * b end, "different sc_lib.patch"), true)
    check("signal / 0", fails_with(function() return a / 0 end, "divided by the number 0"), true)
    check("the same cable twice", fails_with(function() return p.mul(a + a) end, "twice"), true)
    check("a nil inlet (a typo'd variable)", fails_with(function() return p.mul(a, nil, {}) end, "argument 2 is nil"), true)
    check("sig:to takes strings", fails_with(function() a:to(a) end, "a target is a string"), true)
    check("p:stages(sig) needs a target", fails_with(function() p:stages(a) end, "say where"), true)
    check("signal * string", fails_with(function() return a * "x" end, "a signal and a string"), true)
    ---@diagnostic disable-next-line: missing-parameter, assign-type-mismatch
    check("p:sum with a dot", fails_with(function() return p.sum{ a } end, "a colon"), true)
    check("p:sum of nothing", fails_with(function() return p:sum{} end, "empty"), true)
    check("p:sum with a hole", fails_with(function() return p:sum{ a, nil, a } end, "entry 2 is nil"), true)
    ---@diagnostic disable-next-line: missing-parameter, assign-type-mismatch
    check("p:sum of a number", fails_with(function() return p:sum{ a, 1 } end, "entry 2 is a number"), true)
    check("p:sum across patches", fails_with(function() return p:sum{ a, b } end, "different sc_lib.patch"), true)
end

-- 5. p:sum is a + b + ... over a list: no stage, one cable per term
do
    local p = patch.new()
    local oscs = {}
    for i = 1, 3 do oscs[i] = p.osc{ freq = 100 * i } end
    local q = patch.new()
    local qo = {}
    for i = 1, 3 do qo[i] = q.osc{ freq = 100 * i } end
    q.lpf(qo[1] + qo[2] + qo[3], { freq = 800 })
    p.lpf(p:sum(oscs), { freq = 800 })
    check("p:sum builds the same stages as a + b + c", tostring(p), tostring(q))
    check("p:sum adds no stage", #p:stages(), 4)
end

if fails > 0 then print(fails .. " FAILED"); os.exit(1) end
print("all passed")
