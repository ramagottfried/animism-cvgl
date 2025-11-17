-- File: my_piece/cues/test_cue.lua
-- File: cues/test_cue.lua
-- A simple cue for testing purposes.

local cue = {}

--- INIT: Runs once when the cue starts.
-- @param state The full, sanitized state table.
-- @return A table of OSC messages to send to Max.
function cue:init(state)
    print("[CUE_LOGIC] test_cue:init() called. Elapsed time: " .. state.elapsed)
    local out = {}
    out["/voice/amp"] = 0.0 -- Set initial gain
    return out
end

--- UPDATE: Runs on every frame.
-- @param state The full, sanitized state table.
-- @return A table of OSC messages to send to Max.
function cue:update(state)
    -- Map the microphone 'quality' to the voice amplitude
    local quality = state.mic["1"].quality
    local out = {}
    out["/voice/amp"] = quality -- Direct mapping
    return out
end

return cue