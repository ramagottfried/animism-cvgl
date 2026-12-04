-- Writes the contour ids a frame tick saw: note-on, sustain and note-off ids. Each list is sent
-- as { count, id, id, ... } so an empty list still arrives.
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime) end

local function list(ids)
    local t = { #ids }
    for _, v in ipairs(ids) do t[#t + 1] = v end
    return t
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "frame" then return end
    local on, sus, off = {}, {}, {}
    for _, i in ipairs(analysis:noteOn_idx()) do on[#on + 1] = analysis:id(i) end
    for _, i in ipairs(analysis:sustain_idx()) do sus[#sus + 1] = analysis:id(i) end
    local prev = analysis:prev_id()
    for _, j in ipairs(analysis:noteOff_prev_idx()) do off[#off + 1] = prev[j] end
    outputBundle:set({ ["/on"] = list(on), ["/sus"] = list(sus), ["/off"] = list(off) })
end

return cue
