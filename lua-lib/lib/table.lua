-- File: lib/table.lua
-- A collection of utility functions for manipulating Lua tables.

---@class lib.table
local M = {}

--- The metatable every list returned by lib carries: element-wise + - * / ^ %
--- against a number or another list (`lib.aseq(0, 7) / 7`). The operators are
--- filled in by lib/vector.lua, which requires this module (so it cannot be the
--- other way round); with only lib.table loaded the lists behave as plain tables.
--- Lists get it, records do not (deep_merge, union, deepCopy return what they were given).
M.vector_meta = {}
local function vec(t) return setmetatable(t, M.vector_meta) end

--- Recursively merges the 'source' table into the 'target' table.
--- Used by the sanitizer to merge live data into the default schema.
---@param target table  merged into, in place (e.g. default_state)
---@param source? table  merged from (e.g. live_state); a non-table is a no-op
function M.deep_merge(target, source)
    if type(source) ~= "table" then return end

    for key, value in pairs(source) do
        if type(value) == "table" and type(target[key]) == "table" then
            -- Recurse into sub-tables
            M.deep_merge(target[key], value)
        else
            -- Overwrite/set the value
            target[key] = value
        end
    end
end

--- Merges t2 into t1 (non-recursive).
--- Used by the ProcessManager to merge init/update tables.
---@param t1 table  the target, modified in place
---@param t2? table  the source; nil is a no-op
function M.simple_merge(t1, t2)
    if not t2 then return end
    for k, v in pairs(t2) do
        t1[k] = v
    end
end

--- Checks if a table is empty.
---@param t table The table to check.
---@return boolean # true if the table is empty, false otherwise.
function M.isEmpty(t)
    return next(t) == nil
end

--- Creates a deep copy of any Lua value, including tables with metatables and cycles.
---@param orig any The value to copy.
---@return any A deep copy of the original value.
function M.deepCopy(orig)
    local visited = {}
    local function copy_recursive(orig)
        local orig_type = type(orig)
        local copy
        if orig_type == 'table' then
            if visited[orig] then
                return visited[orig]
            end
            copy = {}
            visited[orig] = copy
            for orig_key, orig_value in next, orig, nil do
                copy[copy_recursive(orig_key)] = copy_recursive(orig_value)
            end
            setmetatable(copy, copy_recursive(getmetatable(orig)))
        else -- number, string, boolean, etc
            copy = orig
        end
        return copy
    end
    return copy_recursive(orig)
end

--- Creates a new table by *deeply* merging table `b` into a deep copy of table `a`.
-- This is a non-destructive version of deep_merge.
---@param a? table The base table.
---@param b? table The table with values to overwrite/add.
---@return table # A new, deeply merged table.
function M.union(a, b)
    if not a then
        return M.deepCopy(b)
    elseif not b then
        return M.deepCopy(a)
    end

    local out = M.deepCopy(a)
    M.deep_merge(out, b) -- Use deep_merge to combine them
    return out
end

--- Recursively converts any Lua object to a string, with protection against cyclic tables.
---@param o any The Lua object to convert.
---@return string A string representation of the object.
function M.obj2string(o)
    local visited = {}
    local function tostring_recursive(o)
        if type(o) == 'table' then
            if visited[o] then
                return "'<...cyclic table...>' "
            end
            visited[o] = true
            local s = '{ '
            -- Collect and sort keys to ensure deterministic output
            local keys = {}
            for k in pairs(o) do table.insert(keys, k) end
            table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)

            for _, k in ipairs(keys) do
                local v = o[k]
                if type(k) ~= 'number' then k = '"' .. k .. '"' end
                s = s .. '[' .. k .. '] = ' .. tostring_recursive(v) .. ','
            end
            return s .. '} '
        else
            return tostring(o)
        end
    end
    return tostring_recursive(o)
end

--- Applies a function element-wise across multiple lists (zip map).
-- The number of iterations is determined by the shortest list.
---@param fn function The function to apply.
---@param ... table Varargs of tables to iterate over.
function M.zipMap(fn, ...)
    local lists = {...}
    if #lists == 0 then return end

    -- Find the length of the shortest list to avoid nil errors
    local min_len = #lists[1]
    for i = 2, #lists do
        if #lists[i] < min_len then
            min_len = #lists[i]
        end
    end

    -- Iterate and apply the function
    for i = 1, min_len do
        local args = {}
        for j = 1, #lists do
            table.insert(args, lists[j][i])
        end
        fn(unpack(args))
    end
end

--- Joins two arrays into a new one: a's elements, then b's.
---@param a any[]
---@param b any[]
---@return any[]
function M.concat(a, b)
    local out = {}
    for i = 1, #a do out[i] = a[i] end
    for i = 1, #b do out[#a + i] = b[i] end
    return vec(out)
end

--- Flattens nested arrays into a new one, to any depth, keeping order.
--- A table with an entry at index 1 is a list and is opened; anything else is
--- an element and is kept: a scalar, or a record with only named fields (so a
--- list of records, such as sc_lib.chain stages, stays a list of records). An
--- empty table contributes nothing. A record that also has an array part
--- (`{ 1, 2, name = "x" }`) would be opened as a list, losing its named fields.
--- Stops at a nil, like ipairs.
---@param list any[]
---@param out? any[]  appended to when given (used by the recursion)
---@return any[]
function M.flatten(list, out)
    out = out or {}
    for _, e in ipairs(list) do
        if type(e) == "table" and e[1] ~= nil then
            M.flatten(e, out)
        elseif type(e) ~= "table" or next(e) ~= nil then
            out[#out + 1] = e
        end
    end
    return vec(out)
end

--- Creates an arithmetic sequence.
---@param from number The starting number of the sequence.
---@param to number The ending number of the sequence.
---@param step? number The increment between numbers. Defaults to 1, or -1 when `to` < `from`.
---@return number[] A new table containing the arithmetic sequence.
function M.aseq(from, to, step)
    local ret = {}
    for i = from, to, step or (to < from and -1 or 1) do
        table.insert(ret, i)
    end
    return vec(ret)
end

--- Creates a table filled with `n` copies of a value.
---@param n number The number of times to fill.
---@param v any The value to fill with.
---@return any[] A new table filled with the value.
function M.nfill(n, v)
    local out = {}
    for i = 1, n do
        table.insert(out, v)
    end
    return vec(out)
end

--- Applies a function to a single value or to each element of a table.
---@param val_ any|any[] The value or table of values to map over.
---@param fn_ function The function to apply to each value.
---@return any|any[] The result of applying the function.
function M.mapFn(val_, fn_)
    if type(val_) == 'table' then
        local out = {}
        for i, v in ipairs(val_) do
            out[i] = fn_(v)
        end
        return vec(out)
    else
        return fn_(val_)
    end
end

--- Returns the length of a table, or 1 for a scalar value.
-- Note: Returning 1 for a scalar is unconventional but supports vector-style operations.
---@param v any|table The value or table.
---@return number # The length of the table, or 1 if it's not a table.
function M.length(v)
    if type(v) == 'table' then
        return #v
    else
        return 1
    end
end

--- Retrieves values from a table by a single key or a list of keys.
---@param t table The source table.
---@param k any|any[] The key or table of keys to retrieve.
---@return any[] A table containing the retrieved values.
function M.getByKey(t, k)
    if type(t) == 'table' then
        local out = {}
        if type(k) == 'table' then
            for i, v in ipairs(k) do
                out[i] = t[v]
            end
        else
            out[1] = t[k]
        end
        return vec(out)
    else
        return vec({t})
    end
end

--- Sorts a table and returns the original indices in sorted order.
---@param t table The table to sort.
---@return number[] A new table containing the original indices of the sorted values.
function M.sortIDX(t)
    if type(t) == 'table' and next(t) ~= nil then
        local sorted = {}
        for k, v in pairs(t) do
            table.insert(sorted, { k, v })
        end

        table.sort(sorted, function(a, b) return a[2] < b[2] end)

        local sortedIDX = {}
        for i, v in ipairs(sorted) do
            sortedIDX[i] = v[1]
        end
        return vec(sortedIDX)
    else
        return vec({})
    end
end

--- Returns a new, sorted copy of a table.
---@param t table The table to sort.
---@return table # A new, sorted copy of the table.
function M.sort(t)
    if type(t) == 'table' and #t ~= 0 then
        local sorted = {}
        for _, v in pairs(t) do
            table.insert(sorted, v)
        end
        table.sort(sorted, function(a, b) return a < b end)
        return vec(sorted)
    else
        return vec({})
    end
end

--- Finds the first occurrence of a value in a list and returns its 1-based index.
---@param k any The value to find.
---@param l table The list to search in.
---@return number|nil # The 1-based index of the value if found, otherwise nil.
function M.find(k, l)
    for i, v in ipairs(l) do
        if v == k then
            return i
        end
    end
    return nil
end

return M