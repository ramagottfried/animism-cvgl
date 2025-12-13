-- test_init_close_b.lua - Test cue with preprocessing mode 2 (canny edge detection)
local cue = {}

local awaiting_first_frame = true

function cue.init(outputBundle, stateBundle, pieceTime)
    print(">>> TEST CUE B INIT: Setting preprocess mode 2 (canny)")
    awaiting_first_frame = true
    
    -- Set CV preprocessing mode - applied before next frame's analysis
    outputBundle:add("/use/preprocess", 2)
    outputBundle:add("/canny/min", 50)
    outputBundle:add("/canny/max", 150)
end

function cue.close(outputBundle, stateBundle, pieceTime)
    print(">>> TEST CUE B CLOSE: Cleaning up at pieceTime " .. pieceTime)
    outputBundle:add("/synth/release", 1)
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    -- Wait for first frame with correct CV settings
    if awaiting_first_frame then
        if source == "frame" then
            print(">>> TEST CUE B: First frame received with new CV settings")
            awaiting_first_frame = false
        else
            return
        end
    end

    if source == "frame" then
        -- Magenta hull for test cue B
        outputBundle:add("/hull/color", 1, 0, 1, 1)
        outputBundle:add("/hull/enable", true)
        outputBundle:add("/contour/enable", true)
        outputBundle:add("/contour/color", 1, 0.5, 0, 0.3)
    end
end

return cue
