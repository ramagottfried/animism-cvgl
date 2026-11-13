-- File: lib/random.lua
-- A collection of utility functions related to randomness.

---@class lib.random
local M = {}
local vector_meta = require("lib.table").vector_meta

math.randomseed(os.time())

--- Creates a table of n random numbers.
---@param v number The number of random values.
---@return number[] A table of random numbers.
function M.nrand(v)
    local ret = {}
    for i = 1, v do
        table.insert(ret, math.random())
    end
    return setmetatable(ret, vector_meta)
end

--- Selects a random index from a list based on weights.
-- @param weights table A list of numbers representing weights.
-- @return number The 1-based index of the selected item.
---@param weights number[]  non-negative weights
---@return integer  1-based index of the selected item
function M.weighted(weights)
    local sum = 0;

    for _, v in ipairs(weights) do
        sum = sum + v
    end

    local rnd = math.random() * sum

    for i, v in ipairs(weights) do
        if rnd < v then
            return i
        end
        rnd = rnd - v
    end

    return #weights -- Fallback to the last item
end

return M
