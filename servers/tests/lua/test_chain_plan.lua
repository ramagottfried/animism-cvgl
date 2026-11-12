---@diagnostic disable: undefined-global, undefined-field
-- File: servers/tests/lua/test_chain_plan.lua
--
-- Standalone tests for the planner behind sc_lib.chain (resolve_stage_links):
-- a dangling `to` is warned about once and dropped, the rest of the chain is
-- planned; structural mistakes still refuse (the planner returns nil). Tests the
-- planner directly, not M.chain end to end (that needs a live OSC bundle).
--
--   luajit servers/tests/lua/test_chain_plan.lua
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
function printc(color, msg) printed[#printed + 1] = { color = color, msg = msg } end
local function count(color)
    local n = 0
    for _, p in ipairs(printed) do if p.color == color then n = n + 1 end end
    return n
end
local function reset() printed = {} end

local sc_sends = require("lib.sc.sends")
sc_sends.set_send_map({
    sends = { { name = "main" } },
    out_widths = { sine = 1, lpf = 1, drv = 1 },
    in_widths = { sine = {}, lpf = { 1 }, drv = {} },
    def_controls = { sine = { "out", "freq", "amp" }, lpf = { "in", "out", "cutoff" },
                     drv = { "out", "doneOut", "rate" } },
    link_copy_widths = { 1 }, link_fade_widths = { 1 },
})
local plan = require("lib.sc.chain")._resolve_stage_links

-- 1. undeclared target dropped, sibling kept
reset()
local p = plan({
    { name = "a", def = "sine", to = { "nope", "b" } },
    { name = "b", def = "lpf", to = "main" },
})
check("undeclared: plan built", p ~= nil, true)
check("undeclared: sibling wired", p and p.ins[2] and #p.ins[2] or 0, 1)
check("undeclared: yellow warning", count("yellow"), 1)
check("undeclared: no red", count("red"), 0)

-- warning once across two calls
plan({
    { name = "a", def = "sine", to = { "nope", "b" } },
    { name = "b", def = "lpf", to = "main" },
})
check("undeclared: warned once across calls", count("yellow"), 1)

-- 2. writer whose only target is dropped == no `to`
reset()
p = plan({
    { name = "a", def = "sine", to = "ghost" },
    { name = "b", def = "sine", to = "ghost.freq" },
})
check("only target dropped: plan built", p ~= nil, true)
check("only target dropped: out nil", p and p.out[1], nil)
check("only target dropped: no send_to", p and p.send_to[1], nil)
check("only target dropped: no buses", p and #p.keys, 0)
check("only target dropped: no copies", p and #p.copies, 0)

-- 3. unknown control mapping dropped
reset()
p = plan({
    { name = "a", def = "sine", to = { "b.nothere", "b.cutoff" } },
    { name = "b", def = "lpf", to = "main" },
})
check("unknown control: plan built", p ~= nil, true)
check("unknown control: valid map kept", p and p.maps[2] and #p.maps[2] or 0, 1)
check("unknown control: warned", count("yellow"), 1)

-- 4. unknown named output dropped
reset()
p = plan({
    { name = "a", def = "drv", to = { "b", bogus = "b.cutoff" } },
    { name = "b", def = "lpf", to = "main" },
})
check("unknown output: plan built", p ~= nil, true)
check("unknown output: main out kept", p and p.ins[2] and #p.ins[2] or 0, 1)
check("unknown output: warned", count("yellow"), 1)
reset()
p = plan({
    { name = "a", def = "drv", to = { "b", done = "b.cutoff" } },
    { name = "b", def = "lpf", to = "main" },
})
check("known output: plan built, no warning", (p ~= nil) and count("yellow") == 0, true)

-- 5. bus with no `to` dropped, writers' targets dropped
reset()
p = plan({
    { name = "a", def = "sine", to = { "bus1", "b" } },
    { bus = "bus1" },
    { name = "b", def = "lpf", to = "main" },
})
check("bus no to: plan built", p ~= nil, true)
check("bus no to: writer's other target kept", p and p.ins[3] and #p.ins[3] or 0, 1)
check("bus no to: no bus key", (p and (table.concat(p.keys, ",")):find("bus:", 1, true)), nil)
check("bus no to: warned (bus + writer)", count("yellow"), 2)

-- bus whose only `to` is dangling counts as no `to`
reset()
p = plan({
    { name = "a", def = "sine", to = "bus1" },
    { bus = "bus1", to = "ghost" },
    { name = "b", def = "lpf", to = "main" },
})
check("bus all targets dropped: plan built", p ~= nil, true)
check("bus all targets dropped: writer silent", p and p.out[1], nil)

-- 6. bus nobody writes dropped
reset()
p = plan({
    { name = "a", def = "sine", to = "b" },
    { bus = "lonely", to = "b" },
    { name = "b", def = "lpf", to = "main" },
})
check("bus unwritten: plan built", p ~= nil, true)
check("bus unwritten: no bus key", (p and (table.concat(p.keys, ",")):find("bus:", 1, true)), nil)
check("bus unwritten: warned", count("yellow"), 1)

-- a valid bus still works
reset()
p = plan({
    { name = "a", def = "sine", to = "mix" },
    { bus = "mix", to = "b" },
    { name = "b", def = "lpf", to = "main" },
})
check("valid bus: plan built, no warning", (p ~= nil) and count("yellow") == 0, true)

-- 7. structural errors still refuse
reset()
check("malformed stage.slot refuses", plan({
    { name = "a", def = "sine", to = "b.c.d" }, { name = "b", def = "lpf" } }), nil)
check("  ... in red", count("red"), 1)
reset()
check("malformed channel prefix refuses", plan({
    { name = "a", def = "sine", to = "x->b" }, { name = "b", def = "lpf" } }), nil)
reset()
check("to + args.out refuses", plan({
    { name = "a", def = "sine", to = "ghost", args = { out = 3 } } }), nil)
reset()
check("duplicate target refuses", plan({
    { name = "a", def = "sine", to = { "b", "b" } }, { name = "b", def = "lpf" } }), nil)
reset()
check("ordering violation refuses", plan({
    { name = "b", def = "lpf" }, { name = "a", def = "sine", to = "b" } }), nil)
reset()
check("bus.slot refuses", plan({
    { name = "a", def = "sine", to = "mix.freq" }, { bus = "mix", to = "b" },
    { name = "b", def = "lpf" } }), nil)

-- placeholder stage: name "" and to "" must not read as a self-write
reset()
p = plan({ { name = "a", def = "sine", to = "b" }, { name = "", def = "lpf", to = "" },
    { name = "b", def = "lpf" } })
check("empty name/to: plan built", p ~= nil, true)
check("empty name/to: sibling wired", p and p.ins[3] and #p.ins[3] or 0, 1)
check("empty name/to: two warnings", count("yellow"), 2)
check("empty name/to: no red", count("red"), 0)

-- nested stage lists: spliced flat, in order, before planning
local splice = require("lib.sc.chain")._splice_stages
reset()
local function voice(i)
    return { { name = "env" .. i, def = "sine", to = "osc" .. i .. ".amp" },
             { name = "osc" .. i, def = "sine", to = "sum" } }
end
local flat = splice({ { voice(1), voice(2) }, { bus = "sum", to = "lp" }, {}, { name = "lp", def = "lpf" } })
check("splice: count", flat and #flat, 6)
check("splice: order", flat and (flat[1].name .. flat[2].name .. flat[3].name .. flat[4].name), "env1osc1env2osc2")
check("splice: bus kept", flat and flat[5].bus, "sum")
check("splice: no red", count("red"), 0)
p = flat and plan(flat)
check("splice: plan built", p ~= nil, true)
check("splice: lp hears the bus", p and p.ins[6] and #p.ins[6] or 0, 1)
check("splice: flat list unchanged", #splice({ { name = "a", def = "sine" } }), 1)
reset()
check("splice: nil hole in a nested list refuses", splice({ { voice(1)[1], nil, voice(1)[2] } }), nil)
check("splice: hole is red", count("red"), 1)
check("splice: hole names its place", printed[1] and printed[1].msg:find("stages[1][2]", 1, true) ~= nil, true)
reset()
check("splice: top-level hole refuses", splice({ voice(1)[1], nil, voice(1)[2] }), nil)
reset()
check("splice: a non-table entry refuses", splice({ voice(1)[1], 5 }), nil)
check("splice: non-table names its place", printed[1] and printed[1].msg:find("stages[2] is a number", 1, true) ~= nil, true)

-- a bus whose only writer is a dropped named output is itself dropped, not planned
reset()
p = plan({ { name = "a", def = "sine", to = { bogus = "harm" } },
    { bus = "harm", to = "b" }, { name = "b", def = "lpf", to = "main" } })
check("bus fed by a dropped output: plan built", p ~= nil, true)
check("bus fed by a dropped output: bus dropped", p and #p.keys, 0)
check("bus fed by a dropped output: b reads nothing", p and p.ins[3], nil)
check("bus fed by a dropped output: no red", count("red"), 0)

if fails > 0 then print(fails .. " FAILED"); os.exit(1) end
print("all passed")
