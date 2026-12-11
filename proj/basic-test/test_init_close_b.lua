-- test_init_close_b.lua - Test cue with preprocessing mode 2 (canny edge detection)
local cue = {}

local awaiting_first_frame = true

function cue.init(outputBundle, stateBundle, pieceTime)
    print(">>> TEST CUE B INIT: Setting preprocess mode 2 (canny)")
    awaiting_first_frame = true
    
    outputBundle:set({
        ["/cv/process"] = "canny",
        ["/cv/canny/min"] = 30,
        ["/cv/canny/max"] = 100,
        ["/cv/canny/gauss/sigma"] = 1,
        ["/cv/canny/thresh"] = 10,
        ["/gl/hull/filled/enable"] = 1,
        ["/gl/defect/line/enable"] = 1,
        ["/gl/defect/dot/enable"] = 1,
        ["/gl/layer/1/enable"] = 1,
        ["/gl/layer/1/invert"] = 0,
        ["/gl/layer/1/color"] = {1, 0, 1, 0.8},
        ["/gl/hull/enable"] = 0,
        ["/gl/contour/enable"] = 1,
        ["/gl/minrect/enable"] = 0
    })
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


        --print(analysis:num_contours() )

    end
end

return cue
