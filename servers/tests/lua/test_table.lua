---@diagnostic disable: undefined-global, undefined-field
-- File: servers/tests/lua/test_table.lua
--
-- Standalone tests for lib.table helpers.
--
--   luajit servers/tests/lua/test_table.lua
--
-- Exits non-zero if any check fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s",
        name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local tbl = require("lib.table")
local function join(t) return table.concat(t, ",") end

-- flatten
check("flatten: already flat", join(tbl.flatten({ 1, 2, 3 })), "1,2,3")
check("flatten: nested, any depth, in order", join(tbl.flatten({ 1, { 2, { 3, 4 } }, 5 })), "1,2,3,4,5")
check("flatten: empty tables contribute nothing", join(tbl.flatten({ {}, 1, { {} }, 2 })), "1,2")
check("flatten: empty input", #tbl.flatten({}), 0)

local a, b, c = { name = "a" }, { name = "b" }, { bus = "c" }
local recs = tbl.flatten({ { a, b }, c })
check("flatten: records are elements, count", #recs, 3)
check("flatten: records kept by reference", recs[1] == a and recs[2] == b and recs[3] == c, true)

local src = { { 1, 2 }, 3 }
tbl.flatten(src)
check("flatten: input untouched", #src == 2 and #src[1] == 2, true)
check("flatten: reachable through lib.utils", join(require("lib.utils").flatten({ { 1 }, 2 })), "1,2")

-- lists returned by lib are vectors (element-wise arithmetic)
local lib = require("lib.utils")
check("aseq / number", join(lib.aseq(0, 4) / 4), "0,0.25,0.5,0.75,1")
check("aseq * aseq", join(lib.aseq(1, 3) * lib.aseq(1, 3)), "1,4,9")
check("number list result is a vector again", join((lib.aseq(1, 3) + 1) * 2), "4,6,8")
check("nfill + number", join(lib.nfill(3, 1) + 1), "2,2,2")
check("mapFn result", join(lib.mapFn({ 1, 2 }, function(x) return x end) * 10), "10,20")
check("concat result", join(lib.concat({ 1 }, { 2 }) * 2), "2,4")
check("flatten result", join(lib.flatten({ { 1 }, 2 }) * 2), "2,4")
check("sort result", join(lib.sort({ 3, 1, 2 }) * 2), "2,4,6")
check("sortIDX result", join(lib.sortIDX({ 3, 1, 2 }) * 1), "2,3,1")
check("getByKey result", join(lib.getByKey({ 5, 6, 7 }, { 1, 3 }) + 0), "5,7")
check("mtof of a list", join(lib.round(lib.mtof({ 69, 81 }) / 2)), "220,440")
check("nrand result", #(lib.nrand(3) * 2), 3)
check("interpolate two lists", join(lib.interpolate(lib.aseq(0, 2), { 2, 3, 4 }, 0.5)), "1,2,3")
check("mapFn of a scalar stays a scalar", lib.mapFn(2, function(x) return x * 2 end), 4)
check("== is identity, not always true", lib.aseq(1, 3) == lib.aseq(1, 3), false)
check("== same list", (function() local v = lib.aseq(1, 3); return v == v end)(), true)
check("< on lists is an error", pcall(function() return lib.aseq(1, 3) < lib.aseq(1, 3) end), false)

-- element-wise comparison (named: the operators cannot return a list)
local function bools(t) local s = {}; for i, x in ipairs(t) do s[i] = tostring(x) end; return table.concat(s, ",") end
check("lt: list, list", bools(lib.lt({ 1, 2, 3 }, { 9, 0, 3 })), "true,false,false")
check("le: list, list", bools(lib.le({ 1, 2, 3 }, { 9, 0, 3 })), "true,false,true")
check("gt: list, list", bools(lib.gt({ 1, 2, 3 }, { 9, 0, 3 })), "false,true,false")
check("ge: list, list", bools(lib.ge({ 1, 2, 3 }, { 9, 0, 3 })), "false,true,true")
check("eq: list, list", bools(lib.eq({ 1, 2, 3 }, { 9, 0, 3 })), "false,false,true")
check("ne: list, list", bools(lib.ne({ 1, 2, 3 }, { 9, 0, 3 })), "true,true,false")
check("lt: list, number", bools(lib.lt({ 1, 2, 3 }, 2)), "true,false,false")
check("lt: number, list", bools(lib.lt(2, { 1, 2, 3 })), "false,false,true")
check("lt: shorter list decides the length", #lib.lt({ 1, 2, 3 }, { 5, 5 }), 2)
check("lt: two numbers give one boolean", lib.lt(1, 2), true)
check("eq: on aseq", bools(lib.eq(lib.aseq(1, 3), 2)), "false,true,false")

if fails > 0 then print(fails .. " FAILED"); os.exit(1) end
print("all passed")
