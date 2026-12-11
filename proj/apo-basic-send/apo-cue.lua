local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "basic cue, only sending osc to max")
    
    -- defaults
    outputBundle:set({
        ["/gl/minrect/enable"] = 1,
        ["/gl/minrect/width"] = 0.5,
        ["/gl/minrect/color"] = {1, 1, 1, 0.25},
        ["/gl/defect/line/enable"] = 1,
        ["/gl/defect/dot/enable"] = 1,
        ["/gl/layer/1/enable"] = 0,
        ["/gl/hull/enable"] = 1,
        ["/gl/hull/width"] = 1,
        ["/gl/hull/color"] = {1, 1, 1, 0.25},
        ["/gl/hull/filled/enable"] = 0,
        ["/gl/contour/enable"] = 0,
        ["/cv/parents_only"] = 1,
        ["/defects/enable"] = 1,
        ["/gl/defect/line/color"] = {1, 1, 1, 0.25},
        ["/gl/defect/dot/color"] = {1, 1, 1, 0.25},
        ["/gl/defect/dot/radius"] = 3,
    })
    
end

local fade = 0
local direction = 1
local fadeStartTime = 0
local fadeDuration = 5
local active = false

--- update() is called every frame.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    if source == "osc" then
        if event:exists("/fadeIn") then
            -- Fade In: Open the vignette (0 -> 1)
            direction = 1
            fade = 0
            fadeStartTime = pieceTime
            active = true
            printc("green", "Starting Fade In (0->1)")
        elseif event:exists("/fadeOut") then
            -- Fade Out: Close the vignette (1 -> 0)
            direction = -1
            fade = 1
            fadeStartTime = pieceTime
            active = true
            printc("green", "Starting Fade Out (1->0)")
        end
    end


    if source == "frame" then

        -- data to Max
        analysis:populate_bundle(outputBundle)
    
        -- fade
        if active == true then
            local elapsed = pieceTime - fadeStartTime
            local delta = elapsed / fadeDuration
            
            -- If fading in (0->1), start at 0, add delta
            if direction > 0 then
                fade = 0.0 + delta
            else
                -- If fading out (1->0), start at 1, subtract delta
                fade = 1.0 - delta
            end

            if fade < 0 then fade = 0 end
            if fade > 1 then fade = 1 end
            
            outputBundle:add("/gl/frame/vignette/xyr", 0.5, 0.5, fade)
            outputBundle:add("/gl/frame/vignette/fadeSize", 0.1)
            -- outputBundle:print() -- Comment out print to avoid spamming console
            
            -- Stop if we hit the target
            if (direction > 0 and fade >= 1) or (direction < 0 and fade <= 0) then
                active = false
               -- printc("yellow", "Fade complete", fade)
            end
        end
    end


    

end

return cue
