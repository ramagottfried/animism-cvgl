local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "basic cue, only sending osc to max")
    -- You can perform one-time setup here if needed.
end

--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    if source == "frame" then
        analysis:populate_bundle(outputBundle)
    end

end

return cue
