-- Writes what a frame tick reads from analysis:frame_time(), frame_interval() and aspect().
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime) end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "frame" then return end
    outputBundle:set({
        ["/frame_time"] = analysis:frame_time(),
        ["/frame_interval"] = analysis:frame_interval(),
        ["/aspect"] = analysis:aspect(),
    })
end

return cue
