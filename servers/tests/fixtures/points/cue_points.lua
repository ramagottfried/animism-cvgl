-- Writes what a frame tick saw of the point set "p": the started / continued indices (1-based) and
-- the ended ids, each as { count, v, v, ... } so an empty list still arrives; the instance count;
-- and what an unknown set name and point name do.
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime) end

local function list(values)
    local t = { #values }
    for _, v in ipairs(values) do t[#t + 1] = v end
    return t
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "frame" then return end
    local ok = pcall(analysis.num_instances, analysis, "nope")
    local k = analysis:point_index("p", "b")
    local kok = pcall(analysis.point_index, analysis, "p", "zz")
    outputBundle:set({
        ["/started"] = list(analysis:instances_started("p")),
        ["/continued"] = list(analysis:instances_continued("p")),
        ["/ended"] = list(analysis:instances_ended("p")),
        ["/num"] = analysis:num_instances("p"),
        ["/err"] = ok and 0 or 1,
        ["/k"] = k or -1,
        ["/kerr"] = kok and 0 or 1,
    })
end

return cue
