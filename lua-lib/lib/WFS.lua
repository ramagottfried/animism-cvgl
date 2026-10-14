-- File: lib/WFS.lua
-- A reusable class for Wave Field Synthesis calculations.

local lib = require("lib.utils")

-------------------------------------------------------------------------------
-- 1. WFS Class Definition
-------------------------------------------------------------------------------
-- This "class" will manage speaker layouts and calculate WFS parameters.

---@class WFSPoint
---@field x number
---@field y number
---@class WFSConfig
---@field speed_of_sound? number  m/s (default 343.0)
---@class WFSSpeakerConfig
---@field xy? number[]|WFSPoint[]  interleaved {x1,y1,x2,y2,..} or a list of {x=,y=} points
---@field x? number[]  speaker x coordinates, used with `y` when `xy` is absent
---@field y? number[]  speaker y coordinates
---@class WFS
---@field speed_of_sound number
---@field speaker_positions WFSPoint[]
local WFS = {}
WFS.__index = WFS

--- Creates a new WFS system instance.
-- @param config Table with configuration, e.g., { speed_of_sound = 343.0 }
---@param config? WFSConfig  optional; `speed_of_sound` defaults to 343.0
---@return WFS
function WFS:new(config)
    config = config or {}
    local self = setmetatable({}, WFS)
    self.speed_of_sound = config.speed_of_sound or 343.0
    self.speaker_positions = {}
    return self
end

--- Configures the speaker positions.
-- @param config Table describing the speaker layout, e.g.,
--   { xy = { {x=0, y=-2}, {x=0, y=2} } } -- Nested tables
--   or { xy = {-2, 1.5, 0, 1.5} }      -- Interleaved list
--   or { x = {0, 0}, y = {-2, 2} }      -- Separate x/y tables
---@param config WFSSpeakerConfig
function WFS:set_speakers(config)
    self.speaker_positions = {}
    print("\n--- Setting up speaker array from coordinates ---")

    -- Option 1: A single table for 'xy'
    if config.xy and type(config.xy) == 'table' and #config.xy > 0 then
        -- Option 1a: Interleaved list of numbers {x1, y1, x2, y2, ...}
        if type(config.xy[1]) == 'number' then
            for i = 1, #config.xy, 2 do
                if config.xy[i+1] then -- Make sure there's a pair
                    table.insert(self.speaker_positions, {x = config.xy[i], y = config.xy[i+1]})
                end
            end
        -- Option 1b: A table of {x, y} pairs
        elseif type(config.xy[1]) == 'table' then
            self.speaker_positions = lib.deepCopy(config.xy) -- Use deepCopy to be safe
        end

    -- Option 2: Two separate tables for x and y coordinates
    elseif config.x and config.y and type(config.x) == 'table' and type(config.y) == 'table' then
        lib.zipMap(function(x, y)
            table.insert(self.speaker_positions, {x = x, y = y})
        end, config.x, config.y)

    else
        print("Error: Speaker coordinates must be provided as an 'xy' table (interleaved or nested) or as 'x' and 'y' tables.")
    end
    
    print(string.format("Set up %d speaker positions.", #self.speaker_positions))
end


-------------------------------------------------------------------------------
-- 2. Private Helper and Calculation Methods
-------------------------------------------------------------------------------

-- Helper to find min/max in a table
local function get_min_max(tbl)
    if not tbl or #tbl == 0 then return nil, nil end
    local min_val = tbl[1]
    local max_val = tbl[1]
    for i = 2, #tbl do
        if tbl[i] < min_val then min_val = tbl[i] end
        if tbl[i] > max_val then max_val = tbl[i] end
    end
    return min_val, max_val
end

-- Helper to normalize a table of gains
local function normalize_gains(gains)
    local _, max_gain = get_min_max(gains)
    local normalized = {}
    if not max_gain or max_gain == 0 then return gains end -- Avoid division by zero
    for i = 1, #gains do
        normalized[i] = gains[i] / max_gain
    end
    return normalized
end

-- Calculates Euclidean distance from a point to every speaker
function WFS:_calculate_distances(point)
    local distances = {}
    for i = 1, #self.speaker_positions do
        local speaker = self.speaker_positions[i]
        local dx = speaker.x - point.x
        local dy = speaker.y - point.y
        distances[i] = math.sqrt(dx^2 + dy^2)
    end
    return distances
end

function WFS:_calculate_standard_wfs(virtual_source)
    local distances = self:_calculate_distances(virtual_source)
    local delays_sec = {}
    for i = 1, #distances do
        delays_sec[i] = distances[i] / self.speed_of_sound
    end
    local min_delay, _ = get_min_max(delays_sec)
    local relative_delays = {}
    for i = 1, #delays_sec do
        relative_delays[i] = delays_sec[i] - min_delay
    end
    local gains = {}
    for i = 1, #distances do
        gains[i] = 1.0 / math.sqrt(distances[i] + 1e-6)
    end
    return relative_delays, normalize_gains(gains)
end

function WFS:_calculate_focus_wfs(focus_point)
    local distances = self:_calculate_distances(focus_point)
    local _, max_distance = get_min_max(distances)
    local relative_delays = {}
    for i = 1, #distances do
        relative_delays[i] = (max_distance - distances[i]) / self.speed_of_sound
    end
    local gains = {}
    for i = 1, #distances do
        gains[i] = math.sqrt(distances[i])
    end
    return relative_delays, normalize_gains(gains)
end

--- Calculates WFS delays and gains for a given source position.
-- It automatically chooses between standard WFS and focus WFS.
-- @param source_pos table The source position {x, y}.
-- @return table A list of delays (in seconds).
-- @return table A list of normalized gains.
---@param source_pos WFSPoint  `{x=, y=}`; `x` below the speakers' minimum x selects standard WFS, otherwise focus WFS
---@return number[] delays  seconds, relative to the earliest speaker
---@return number[] gains  normalized to a peak of 1
function WFS:set_source(source_pos)
    local min_x, _ = get_min_max(lib.mapFn(self.speaker_positions, function(p) return p.x end))

    if not min_x then
        print("WFS:set_source Error: No speakers defined. Call set_speakers() first.")
        return {}, {}
    end

    if source_pos.x < min_x then
        print(string.format("\n-> Source at {x=%.2f, y=%.2f} is OUTSIDE the array. Using STANDARD method.", source_pos.x, source_pos.y))
        return self:_calculate_standard_wfs(source_pos)
    else
        print(string.format("\n-> Source at {x=%.2f, y=%.2f} is INSIDE the array. Using FOCUS method.", source_pos.x, source_pos.y))
        return self:_calculate_focus_wfs(source_pos)
    end
end

return WFS