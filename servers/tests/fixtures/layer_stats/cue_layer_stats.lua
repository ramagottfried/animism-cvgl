-- Writes what a frame tick reads from analysis:layer_stat_mean/var/max for contour 1, by name, by
-- index, and by a name no layer has.
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime) end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "frame" then return end
    outputBundle:set({
        ["/mean_name"] = analysis:layer_stat_mean("flow_x", 1),
        ["/mean_index"] = analysis:layer_stat_mean(2, 1),
        ["/mean_first"] = analysis:layer_stat_mean("a", 1),
        ["/mean_missing"] = analysis:layer_stat_mean("nosuch", 1),
        ["/var_name"] = analysis:layer_stat_var("flow_x", 1),
        ["/var_index"] = analysis:layer_stat_var(2, 1),
        ["/var_missing"] = analysis:layer_stat_var("nosuch", 1),
        ["/max_name"] = analysis:layer_stat_max("flow_x", 1),
        ["/max_index"] = analysis:layer_stat_max(2, 1),
        ["/max_missing"] = analysis:layer_stat_max("nosuch", 1),
    })
end

return cue
