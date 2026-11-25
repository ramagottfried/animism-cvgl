-- test_init_close_a.lua - Test cue with preprocessing mode 0 (basic threshold)
local cue = {}

local awaiting_first_frame = true

function cue.init(outputBundle, stateBundle, pieceTime)
    print(">>> TEST CUE A INIT: Setting preprocess mode 0 (basic)")
    awaiting_first_frame = true
    
    -- Set CV preprocessing mode - applied before next frame's analysis
    outputBundle:set({
        ["/lua_bezier/enable"] = 0,
        ["/use/preprocess"] = "basic",
        ["/gauss/sigma"] = 5,  
        ["/threshold"] = 100,
        ["/cvimage/1/enable"] = 0,
        ["/hull/enable"] = 1,    
        ["/minrect/enable"] = 1  
    })

end

function cue.close(outputBundle, stateBundle, pieceTime)
    print(">>> TEST CUE A CLOSE: Cleaning up at pieceTime " .. pieceTime)
    outputBundle:add("/synth/release", 1)
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    -- Wait for first frame with correct CV settings
    if awaiting_first_frame then
        if source == "frame" then
            print(">>> TEST CUE A: First frame received with new CV settings")
            awaiting_first_frame = false
        else
            return
        end
    end

    if source == "frame" then
        -- Blue hull for test cue A
        outputBundle:add("/hull/color", 0, 0.5, 1, 1)
        outputBundle:add("/contour/color", 0.2, 0.4, 0.8, 0.3)
    end
end

return cue
