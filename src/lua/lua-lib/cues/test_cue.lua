-- File: cues/test_cue.lua
-- A simple cue for testing, updated to the new API.

local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    print("SUCCESS: test_cue.lua initialized with the correct API.")
    -- You can send an initial OSC message here if you want, for example:
    outputBundle:add("/test_cue/status", "loaded")
end

--- update() is called every frame.
function cue.update(analysis, outputBundle, stateBundle, draw_bundle, cueTime, pieceTime)
    -- This cue does nothing every frame, serving as a minimal baseline.
    -- We can print something here for debugging, but it will be very noisy.
    print("test_cue update")
end

return cue
