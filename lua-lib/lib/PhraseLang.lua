-- File: lib/PhraseLang.lua
-- Phrase strings: each character maps, through a langDef, to a function that
-- generates an event. A phrase is read by phase 0..1 or by wrapping index.
-- `default` in the langDef catches characters with no entry.
--
-- The typical use is a triggered sequence read by phase over a duration, like
-- an envelope:
--
--   local lang = { x = function(a) return { hit = true } end, default = function() return {} end }
--   local r = PhraseLang.at(elapsed / dur, "x..x", lang)   -- r.event, r.char, r.phase, r.idx
--   local r = PhraseLang.atIndex(step, "x..x", lang)       -- steps through, wrapping

local PhraseLang = {}

--- Looks up a character in a phrase by phase (0-1).
---@param phase number  position along `phrase`, 0..1
---@param phrase string
---@param langDef table Map of character -> fun(args): event. `default` catches misses.
---@param args any Passed to the generating function.
---@return {event: any, char: string, phase: number, idx: number} | {err: string}
function PhraseLang.at(phase, phrase, langDef, args)
    local len = string.len(phrase)
    if len == 0 then return { err = "?" } end

    local ph = 1 + (phase * len)
    local char_idx = math.floor(ph)
    -- Clamp so phase == 1.0 lands on the last character rather than past the end.
    if char_idx > len then char_idx = len elseif char_idx < 1 then char_idx = 1 end

    local char = phrase:sub(char_idx, char_idx)
    local case = langDef[char] or langDef.default
    if case then
        return { event = case(args), char = char, phase = ph - char_idx, idx = char_idx }
    end

    return { err = "?" }
end

--- Looks up a character in a phrase by index (1-based, wraps around).
---@param idx number  character index, 1-based, wrapping around the length of `phrase`
---@param phrase string
---@param langDef table  map of character to `fun(args): event`; `default` handles characters with no entry
---@param args any  passed to the generating function
---@return {event: any, char: string, idx: number} | {err: string}
function PhraseLang.atIndex(idx, phrase, langDef, args)
    local len = string.len(phrase)
    if len == 0 then return { err = "?" } end

    local char_idx = 1 + ((idx - 1) % len)
    local char = phrase:sub(char_idx, char_idx)
    local case = langDef[char] or langDef.default
    if case then
        return { event = case(args), char = char, idx = char_idx }
    end

    return { err = "?" }
end

return PhraseLang
