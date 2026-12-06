-- File: lib/ScalePlayer.lua
-- A utility for mapping scale degrees and MIDI notes to a musical scale.
local table_utils = require("lib.table")

local ScalePlayer = {}
---@class ScalePlayerSetOpts
---@field scale? number[]  semitone offsets of one octave, ascending; default keeps the current scale
---@class ScalePlayerShiftOpts
---@field scale? number[]  semitone offsets; default keeps the current scale
---@field baseMIDI? number  MIDI note of degree 1; default keeps the current base
---@field shift? number  semitones added to the input note first (default 0)

-- note: these should be per instance vars not global to the module.
local scale = {0,2,4,5,7,9,11}
local baseMIDI = 48

--[[
Sets the global scale used by other functions in this module.
@param args (table): a table with `{ scale }`, where scale is a table of semitone offsets
--]]
---@param args ScalePlayerSetOpts  `{ scale = ... }` semitone offsets; the current scale is kept when `scale` is nil
function ScalePlayer.setScale(args)
    scale = args.scale or scale
end


-- Index of the entry of `t` nearest `value`, and the signed distance (entry - value).
-- Unused; kept for a nearest-degree snap (fractional scales, sieves). Ignores octave wrap.
local function find_closest_idx(t, value)
    local closest_idx
    local dist
    for i, n in ipairs(t) do
        local dx = n - value
        if dist == nil or math.abs(dx) < math.abs(dist) then
            closest_idx = i
            dist = dx
        end
    end
    return closest_idx, dist
end


--[[
Finds the index of the largest value in a sorted table `t`
that is less than or equal to a given value `v`.

@param v (number): The value to search for.
@param t (table): A numerically-sorted table of values (the scale degrees).
@return (number): The index (1-based) of the found scale degree.
                  Returns 0 if `v` is smaller than all elements in `t`.
--]]
local function getLowerIDXinSortedSet(v, t)
    -- The input table `t` is assumed to be sorted in ascending order.
    -- We iterate backwards. The first value we find that is <= v
    -- will be the correct one.
    for i = #t, 1, -1 do
        if t[i] <= v then
            return i
        end
    end

    -- If the loop completes, it means `v` is smaller than all elements in `t`.
    -- We return 0 as a special value to signal this to the calling function.
    return 0
end

--[[
Maps a scale degree `step` to a MIDI note based on a given `scale` and `baseMIDI`.

@param args (table): a table with `{ step, scale, baseMIDI }`, where step is an integer or table of integers
@return (number|table): the MIDI note(s), same shape as `step`
--]]
---@generic T: integer|integer[]
---@param args { step: T, scale?: number[], baseMIDI?: number }  `step`: 1-based scale degree(s), beyond the scale wraps into other octaves; `scale`: semitone offsets, default keeps the current scale (initially {0,2,4,5,7,9,11}); `baseMIDI`: MIDI note of degree 1, default keeps the current base (initially 48)
---@return T  MIDI note(s), same shape as `step`
function ScalePlayer.scaleStep(args)

    local step = args.step
    scale = args.scale or scale
    baseMIDI = args.baseMIDI or baseMIDI

    local scale_len = #scale

    local midi = table_utils.mapFn(step,
            function(s)
                -- Calculate how many full octaves the offset adds or subtracts.
                local octave = math.floor((s - 1) / scale_len)

                -- Wrap the index to be within the scale's bounds [1, scale_len].
                local wrapped_degree_index = ((s - 1) % scale_len) + 1

                -- Get the actual semitone value for the mapped scale degree.
                local scale_degree_semitones = scale[wrapped_degree_index]

                -- Reconstruct the final MIDI note from its constituent parts.
                local final_note = baseMIDI + (octave * 12) + scale_degree_semitones
                return final_note
            end
    )

    return midi
end


--[[
Maps MIDI keys one-to-one onto a tuning: key `baseMIDI + k` plays `tuning[k % #tuning + 1]`
semitones above `baseMIDI`, plus 12 per wrap. A 12-entry tuning is a retuned keyboard; the
result is a fractional MIDI note (feed it to midicps / `freq`). Reads and writes no module state.
--]]
---@generic T: number|number[]
---@param m T  integer MIDI key(s)
---@param args { tuning: number[], baseMIDI?: number }  `tuning`: semitone offsets of one octave, ascending, first usually 0 (cents/100); `baseMIDI`: the key that plays `tuning[1]` (default 60)
---@return T  tuned fractional MIDI note(s), same shape as `m`
function ScalePlayer.tuned(m, args)
    local tuning = assert(args.tuning, "ScalePlayer.tuned: args.tuning is required")
    local base = args.baseMIDI or 60
    local n = #tuning
    return table_utils.mapFn(m, function(key)
        local d = key - base
        return base + 12 * math.floor(d / n) + tuning[d % n + 1]
    end)
end


--[[
Maps an incoming MIDI note `m` to a note in a scale.
This version is corrected to handle octave boundaries and uses the
 `getLowerIDXinSortedSet` helper function.

@param m (number): The input MIDI note.
@param params (table): A table with `{ baseMIDI, scale, shift }`.
@param offset (number, optional): An integer to shift the mapped scale degree.
@return (number): The new, scale-corrected MIDI note.
--]]
---@param m number  input MIDI note
---@param params ScalePlayerShiftOpts
---@param offset? integer  scale degrees to shift the mapped note by (default 0)
---@return number
function ScalePlayer.midiScaleShift(m, params, offset)
    local _offset = offset or 0
    scale = params.scale or scale
    baseMIDI = params.baseMIDI or baseMIDI

    local scale_len = #scale

    -- If the scale is empty, return the original note to avoid errors.
    if scale_len == 0 then
        return m
    end

    -- Apply the global shift from params.
    local mm = m + (params.shift or 0)

    -- The core of the fix: correctly separate the note into its octave and
    -- chroma components relative to the scale's base MIDI note.
    -- The old method using `% 12` lost the octave context.
    local diff = mm - baseMIDI
    local octave = math.floor(diff / 12)
    local chroma = diff - (octave * 12) -- A value from 0 to 11.999...

    -- Use the robust helper to find the scale degree index.
    local lowerIDX = getLowerIDXinSortedSet(chroma, scale)

    -- Handle the case where the chroma was below the first scale degree.
    if lowerIDX == 0 then
        -- The helper returned 0, so we map to the highest degree
        -- of the *previous* octave.
        lowerIDX = scale_len
        octave = octave - 1
    end

    -- Apply the user-provided offset to the found scale degree index.
    local final_degree_index = lowerIDX + _offset

    -- Calculate how many full octaves the offset adds or subtracts.
    local octave_from_offset = math.floor((final_degree_index - 1) / scale_len)

    -- Wrap the index to be within the scale's bounds [1, scale_len].
    local wrapped_degree_index = ((final_degree_index - 1) % scale_len) + 1

    -- Get the actual semitone value for the mapped scale degree.
    local scale_degree_semitones = scale[wrapped_degree_index]

    -- Reconstruct the final MIDI note from its constituent parts.
    local final_note = baseMIDI + ((octave + octave_from_offset) * 12) + scale_degree_semitones

    return final_note
end

return ScalePlayer