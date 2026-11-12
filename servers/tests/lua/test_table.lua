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

if fails > 0 then print(fails .. " FAILED"); os.exit(1) end
print("all passed")
