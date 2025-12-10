-- File: lib/RandomWalk.lua
-- A simple class for generating a 1D random walk value.

local vector_utils = require("lib.vector")

local RandomWalk = {}
RandomWalk.__index = RandomWalk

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
function RandomWalk:new(config)
    config = config or {}
    local self = setmetatable({}, RandomWalk)

    self.state = config.initial_value or math.random()
    self.direction = 1

    return self
end


return RandomWalk