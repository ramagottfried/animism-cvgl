-- File: lib/vector.lua
-- A comprehensive library for vector-like operations on Lua tables,
-- including operator overloading and a suite of named vectorized functions.

---@class lib.vector
local M = {}
local table_utils = require("lib.table")

local function metaMapFn(a, b, fn_)
    local out = {}

    local a_tab = type(a) == 'table' and a or { a }
    local type2 = type(b)
    if type2 == 'table' then --indexwise
        local shorterTab = #a_tab < #b and a_tab or b
        for i, v in ipairs(shorterTab) do
            out[i] = fn_(a_tab[i], b[i]) --assumes that the arrays have the same indexes
        end
    else --scalar
        for i, v in ipairs(a_tab) do
            out[i] = fn_(a_tab[i], b)
        end
    end
    setmetatable(out, M.metatable)
    return out
end

-- The shared table from lib.table, so the lists its functions return are vectors too.
local metaFn = table_utils.vector_meta

metaFn.__add = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return x + y
    end)
end

metaFn.__sub = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return x - y
    end)
end

metaFn.__mul = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return x * y
    end)
end

metaFn.__div = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return x / y
    end)
end

metaFn.__pow = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return math.pow(x, y)
    end)
end

metaFn.__mod = function(a, b)
    return metaMapFn(a, b, function(x, y)
        return math.fmod(x, y)
    end)
end

-- No comparison metamethods on purpose. Lua turns the result of == < <= into a
-- boolean, so an element-wise table always read as true; `a == b` is identity
-- and `a < b` is an error, as for any table. Element-wise: M.eq, ne, lt, le, gt, ge.

---
-- Named Vectorized Functions
---

--- Linearly scales a value from an input range to an output range.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@param in_min number The minimum of the input range.
---@param in_max number The maximum of the input range.
---@param out_min number The minimum of the output range.
---@param out_max number The maximum of the output range.
---@return T The scaled value(s).
function M.scale(in_val, in_min, in_max, out_min, out_max)
    if in_max == in_min then
        return table_utils.mapFn(in_val, function(x)
            return out_min
        end)
    else
        local m = (out_max - out_min) / (in_max - in_min);
        local b = (out_min - (m * in_min));

        return table_utils.mapFn(in_val,
                function(x)
                    return m * x + b
                end
        )
    end
end

--- Wraps a value within a given range.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@param x_min number The minimum of the wrapping range.
---@param x_max number The maximum of the wrapping range.
---@return T The wrapped value(s).
function M.wrap(in_val, x_min, x_max)
    local range = x_max - x_min;

    return table_utils.mapFn(in_val,
            function(x)
                return math.fmod(math.fmod((x - x_min), range) + range, range) + x_min;
            end
    )
end

--- Converts a number to an integer by flooring it (equivalent to `math.floor`).
---@generic T: number|number[]
---@param in_val T The input value(s).
---@return T The floored integer value(s).
function M.int32(in_val)
    return table_utils.mapFn(in_val,
            function(x)
                return math.floor(x);
            end
    )
end

--- Clips a value to be within a given range.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@param min number The minimum of the clipping range.
---@param max number The maximum of the clipping range.
---@return T The clipped value(s).
function M.clip(in_val, min, max)
    local _min = math.min(min, max)
    local _max = math.max(min, max)

    return table_utils.mapFn(in_val,
            function(x)
                return math.min(math.max(x, _min), _max)
            end
    )
end

--- Folds a value within a given range, like a triangle wave.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@param lo1 number The low boundary of the folding range.
---@param hi1 number The high boundary of the folding range.
---@return T The folded value(s).
function M.fold(in_val, lo1, hi1)
    return table_utils.mapFn(in_val,
            function(v)
                local lo
                local hi
                if (lo1 == hi1) then
                    return lo1
                end

                if (lo1 > hi1) then
                    hi = lo1;
                    lo = hi1;
                else
                    lo = lo1;
                    hi = hi1;
                end

                local range = hi - lo;
                local numWraps = 0;
                if (v >= hi) then
                    v = v - range;
                    if (v >= hi) then
                        numWraps = math.floor((v - lo) / range);
                        v = v - range * numWraps;
                    end
                    numWraps = numWraps + 1
                elseif v < lo then
                    v = v + range;
                    if (v < lo) then
                        numWraps = math.floor((v - lo) / range);
                        v = v - range * numWraps;
                    end
                    numWraps = numWraps - 1
                end

                if (math.abs(numWraps) % 2) == 1 then
                    v = hi + lo - v
                end
                return v
            end
    )
end

--- Linearly scales a value and then clips it to the output range.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@param in_min number The minimum of the input range.
---@param in_max number The maximum of the input range.
---@param out_min number The minimum of the output range.
---@param out_max number The maximum of the output range.
---@return T The scaled and clipped value(s).
function M.scale_clip(in_val, in_min, in_max, out_min, out_max)
    if in_max == in_min then
        return table_utils.mapFn(in_val, function(x)
            return M.clip(out_min, out_min, out_max)
        end)
    else
        local m = (out_max - out_min) / (in_max - in_min);
        local b = (out_min - (m * in_min));

        return table_utils.mapFn(in_val,
                function(x)
                    return M.clip(m * x + b, out_min, out_max)
                end
        )
    end
end

--- Calculates the sum of a table of numbers, or returns the value if it's a scalar.
---@param val_ number|number[] The value or table of values to sum.
---@return number The sum of the values.
function M.sum(val_)
    if type(val_) == 'table' then
        local total = 0
        for i, v in ipairs(val_) do
            total = total + v
        end
        return total
    else
        return val_
    end
end

--- Rounds a number to the nearest integer.
---@generic T: number|number[]
---@param in_val T The input value(s).
---@return T The rounded value(s).
function M.round(in_val)
    return table_utils.mapFn(in_val, function(x)
        return math.floor(x + 0.5)
    end)
end

--- Converts a MIDI note number to frequency (Hz).
---@generic T: number|number[]
---@param in_val T The MIDI note number(s).
---@param a4? number The reference frequency for A4. Defaults to 440.
---@return T The frequency in Hz.
function M.mtof(in_val, a4)
    local refHz = a4 or 440.

    return table_utils.mapFn(in_val, function(x)
        return refHz * math.pow(2., (x - 69.) / 12.);
    end)
end

--- Converts frequency (Hz) to a MIDI note number.
---@generic T: number|number[]
---@param in_val T The frequency in Hz.
---@param a4? number The reference frequency for A4. Defaults to 440.
---@return T The MIDI note number.
function M.ftom(in_val, a4)
    local refHz = a4 or 440.

    return table_utils.mapFn(in_val, function(x)
        return 69.0 + (12.0 * math.log(x / refHz, 2.));
    end)
end

--- Converts decibels (dB) to a linear amplitude value.
---@generic T: number|number[]
---@param db T The decibel value(s).
---@return T The linear amplitude value(s).
function M.dbtoa(db)
    return table_utils.mapFn(db, function(d)
        return math.pow(10, d / 20)
    end)
end

--- Converts a linear amplitude value to decibels (dB).
---@generic T: number|number[]
---@param amp T The linear amplitude value(s).
---@return T The decibel value(s).
function M.atodb(amp)
    return table_utils.mapFn(amp, function(a)
        if a > 0 then
            return 20 * math.log10(a)
        else
            -- Return a very low dB value for silence to avoid -inf from log(0)
            return -144.0
        end
    end)
end

local function linearInterp(a, b, t)
    return a + ((b - a) * t)
end

--- Interpolates between two values or recursively between two tables.
---@param a any The starting value or table.
---@param b any The ending value or table.
---@param t number The interpolation phase (0-1).
---@return any The interpolated result.
function M.interpolate(a, b, t)
    if type(a) == 'table' and type(b) == 'table' then
        if #a > 0 and #b > 0 then
            return linearInterp(a, b, t)
        else
            local out = {}
            for k, v in pairs(a) do
                if b[k] ~= nil then
                    out[k] = M.interpolate(v, b[k], t)
                else
                    out[k] = v -- include, but don't interpolate things not in table b
                end
            end
            return out
        end
    elseif type(a) == 'function' or type(b) == 'function' then
        return a
    else
        return linearInterp(a, b, t)
    end
end

---
-- Element-wise comparison. These are named functions because Lua turns the
-- result of the == < <= operators into one boolean, so an operator cannot
-- return a list (see the note at the metamethods above).
---

local function compare(a, b, fn_)
    local a_list, b_list = type(a) == 'table', type(b) == 'table'
    if not a_list and not b_list then return fn_(a, b) end
    local out = {}
    if a_list and b_list then -- indexwise, to the shorter list
        for i = 1, math.min(#a, #b) do out[i] = fn_(a[i], b[i]) end
    elseif a_list then
        for i, v in ipairs(a) do out[i] = fn_(v, b) end
    else
        for i, v in ipairs(b) do out[i] = fn_(a, v) end
    end
    return setmetatable(out, metaFn)
end

--- Element-wise `a == b`. Each side is a number or a list; a number is compared
--- against every element of a list, and two lists are compared index by index
--- up to the shorter one. Two numbers give one boolean.
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.eq(a, b) return compare(a, b, function(x, y) return x == y end) end

--- Element-wise `a ~= b` (see eq).
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.ne(a, b) return compare(a, b, function(x, y) return x ~= y end) end

--- Element-wise `a < b` (see eq).
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.lt(a, b) return compare(a, b, function(x, y) return x < y end) end

--- Element-wise `a <= b` (see eq).
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.le(a, b) return compare(a, b, function(x, y) return x <= y end) end

--- Element-wise `a > b` (see eq).
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.gt(a, b) return compare(a, b, function(x, y) return x > y end) end

--- Element-wise `a >= b` (see eq).
---@param a number|number[]
---@param b number|number[]
---@return boolean|boolean[]
function M.ge(a, b) return compare(a, b, function(x, y) return x >= y end) end

M.metatable = metaFn

--- Recursively applies the vector-operation metatable to a table and all its sub-tables.
---@param t table The table to process.
---@return table The table with metatables applied.
function M.setMetatable(t)
    if type(t) == 'table' then
        for k, v in pairs(t) do
            M.setMetatable(v)
        end
        return setmetatable(t, M.metatable)
    else
        return t
    end
end

return M