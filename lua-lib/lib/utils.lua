-- File: lib/utils.lua
-- This is a convenience module that loads and combines all other `lib`
-- modules into a single `lib` table for ease of use and backward compatibility.
--
-- For new code, it is recommended to require the specific modules you need, e.g.,
-- local tbl = require("lib.table")
-- local mathutil = require("lib.math")


---@class lib.utils: lib.table, lib.vector, lib.osc, lib.random
local lib = {}


-- 1. Load all sub-modules
local table_utils = require("lib.table")
local vector_utils = require("lib.vector")
local osc_utils = require("lib.osc")
local random_utils = require("lib.random")

-- 2. Merge them into the main `lib` table
for k, v in pairs(table_utils) do
    lib[k] = v
end
for k, v in pairs(vector_utils) do
    lib[k] = v
end
for k, v in pairs(osc_utils) do
    lib[k] = v
end
for k, v in pairs(random_utils) do
    lib[k] = v
end

-- 3. Define a global print function that depends on obj2string
--- Prints through the Max host (`oluajit`) when running in Max, else to stdout.
---@param msg any  stringified with obj2string
lib.print = function(msg)
    ---@diagnostic disable-next-line: undefined-global
    if oluajit then
        ---@diagnostic disable-next-line: undefined-global
        oluajit.max_print(lib.obj2string(msg))
    else
        print(lib.obj2string(msg))
    end
end

--- Checks if a value is not nil. Important for odot compatibility.
---@param v any The value to check.
---@return boolean # true if the value is not nil, false otherwise.
lib.bound = function(v)
    return v ~= nil
end

return lib