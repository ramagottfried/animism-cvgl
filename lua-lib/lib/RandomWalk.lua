-- File: lib/RandomWalk.lua
-- A simple class for generating a 1D random walk value.

local vector_utils = require("lib.vector")

---@class RandomWalkConfig
---@field initial_value? number  starting state (default math.random())
---@class RandomWalk
---@field state any  current value (a number)
---@field direction number  +1 or -1
local RandomWalk = {}
RandomWalk.__index = RandomWalk

--- Advances the walk one step and returns the new state, folded into min..max.
---@param prob_change number  0..1 chance of reversing direction first
---@param step_size number  distance moved per call (times the current direction), before folding into `min`..`max`
---@param min? number  (default 0.0)
---@param max? number  (default 1.0)
---@return number
function RandomWalk:step(prob_change, step_size, min, max)
    local step = step_size

    local min_ = min or 0.0
    local max_ = max or 1.0

    if math.random() < prob_change then
        self.direction = self.direction * -1
    end

    self.state = vector_utils.fold(self.state + step * self.direction, min_, max_)

    return self.state
end

--- Creates a new RandomWalk instance.
-- @param config? table An optional table with an `initial_value`.
-- @return RandomWalk
---@param config? RandomWalkConfig  optional; `initial_value` is the starting state (default `math.random()`)
---@return RandomWalk
function RandomWalk:new(config)
    config = config or {}
    local self = setmetatable({}, RandomWalk)

    self.state = config.initial_value or math.random()
    self.direction = 1

    return self
end


return RandomWalk