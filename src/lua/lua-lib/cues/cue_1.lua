--- cues/cue_1.lua
-- This module now has access to a persistent state bundle.

local cue = {}

--- init() is called once when the cue becomes active.
-- @param outputBundle The cvgl.MapOSC object for initial values.
-- @param stateBundle A cvgl.MapOSC object with persistent state.
-- @param pieceTime The seconds since the application started.
function cue.init(outputBundle, stateBundle, pieceTime)
    print("Cue 1 Initializing! Piece has been running for " .. pieceTime .. " seconds.")

    -- Read an initial gain from the state, or default to 0.8 if not provided.
    -- Note: getFloat() is a placeholder for the FFI method you would create.
    local initial_gain = stateBundle:get("/gain", 0.8)

    outputBundle:add("/filter/resonance", initial_gain)
    outputBundle:add("/vca/gain", 0.0) -- Start with gain at 0 for the fade-in
end


--- update() is called every frame.
-- @param analysis The live cvgl.AnalysisData object.
-- @param outputBundle The cvgl.MapOSC object to be populated.
-- @param stateBundle The persistent cvgl.MapOSC state object.
-- @param cueTime The seconds since this cue started.
-- @param pieceTime The seconds since the application started.
function cue.update(analysis, outputBundle, stateBundle, cueTime, pieceTime)
    -- Use cueTime to create an animation (e.g., a 0.5 second fade-in)
    if cueTime < 0.5 then
        outputBundle:add("/vca/gain", cueTime / 0.5)
    end

    -- Read a 'rate' parameter from the state to control animation speed, default to 1.0
    local rate = stateBundle:get("/rate", 1.0)
    local speed = (2 * math.pi) / (10.0 / rate) -- A rate of 2.0 makes it twice as fast

    local sine_wave = (math.sin(cueTime * speed) + 1) / 2
    outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

    -- Use live analysis data
    local num_contours = analysis:get_num_contours()
    outputBundle:add("/num_contours", num_contours)

    for i = 1, num_contours do
        local area = analysis:get_contour_area(i)
        outputBundle:add("/contour/" .. i .. "/area", area)
    end
end

return cue
