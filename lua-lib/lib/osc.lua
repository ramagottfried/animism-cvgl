-- File: lib/osc.lua
-- Utilities for handling OSC-style address paths and strings.

---@class lib.osc
local M = {}

--- Splits a string by a delimiter.
---@param text string The string to split.
---@param delim? string The delimiter pattern. Defaults to whitespace.
---@return string[] A table of substrings.
function M.split(text, delim)
    -- from https://stackoverflow.com/questions/1426954/split-string-in-lua
    local result = {}
    local magic = "().%+-*?[]^$"

    if delim == nil then
        delim = "%s"
    elseif string.find(delim, magic, 1, true) then
        -- escape magic
        delim = "%" .. delim
    end

    local pattern = "[^" .. delim .. "]+"
    for w in string.gmatch(text, pattern) do
        table.insert(result, w)
    end
    return result
end

--- Recursively converts table keys into slash-separated strings (like OSC addresses).
---@param t table The table to convert.
---@param sep2slash string The separator in the keys to be replaced with a slash.
---@return table out  a new table with keys converted to OSC-like address paths.
function M.slashify(t, sep2slash)
    local out = {}
    for k, v in pairs(t) do
        local addr = "/" .. string.gsub(k, sep2slash, "/")
        if type(v) == 'table' then
            out[addr] = M.slashify(v, sep2slash)
        else
            out[addr] = v
        end
    end
    return out
end

--- Checks if a table appears to be a dictionary with string keys, not a simple list.
---@param t table The table to check.
---@return boolean true if the first key found is a string.
local function isStringKeyedTable(t)
    if type(t) ~= 'table' or next(t) == nil then
        return false
    end
    local k, _ = next(t)
    return type(k) == 'string'
end

--- Recursively unnests a table with slash-separated keys into a nested table structure.
-- This function is designed to be robust and can handle mixed input.
---@param t table The table to convert, with keys like "/foo/bar".
---@return table # A new, deeply nested table.
function M.deslashify(t)
    local out = {}
    if type(t) ~= 'table' then return out end

    for k, v in pairs(t) do
        if type(k) == 'string' and #k > 0 and string.sub(k, 1, 1) == '/' then
            local parts = M.split(string.sub(k, 2), "/")
            local current_table = out
            for i = 1, #parts - 1 do
                local part = parts[i]
                if not current_table[part] then current_table[part] = {} end
                current_table = current_table[part]
            end
            local last_part = parts[#parts]
            if last_part and last_part ~= "" then
                if isStringKeyedTable(v) then
                    current_table[last_part] = M.deslashify(v)
                else
                    current_table[last_part] = v
                end
            end
        elseif type(v) == 'table' then
            out[k] = M.deslashify(v)
        else
            out[k] = v
        end
    end
    return out
end

return M