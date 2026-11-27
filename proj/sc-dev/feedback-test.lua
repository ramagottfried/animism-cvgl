-- Manual check of the GL feedback loop (docs/gl-feedback-plan.md, stage 1), flow displace and the
-- masks on the two gains (docs/compositing-framework-plan.md, G2). init sends the starting state
-- once: the loop listed in /chain, the frame in the loop and under it (route both), held, DIS flow,
-- lumakey on pregain (dark content stays out of the loop, so the held trails show there). No keys:
-- set the rest from the ImGui panel, whose mask dropdowns also list the CV masks (cv_display,
-- cv_mask).
-- Move the mouse: a trail of recent positions is drawn as lua_shape, routed through the loop.
-- The loop is shown by layer 4 (/layer/4/tex feedback), at its /layer/4/order.

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}

local function sendLoop(out)
    out:add("/chain", "input lumakey mask_combine feedback")
    out:add("/feedback/decay", 1.0)
    out:add("/feedback/fb", 1) -- held
    out:add("/feedback/pregain", 1.0)
    out:add("/feedback/displace/amt", 1.0)
    out:add("/flow/method", 2)
    out:add("/feedback/pregain/mask", "lumakey")
    out:add("/feedback/fb/mask", "")
    out:add("/feedback/pregain/invert", 0)
    out:add("/feedback/fb/invert", 0)
    out:add("/lumakey/luma", 0.0)
    out:add("/lumakey/tol", 0.35)
    out:add("/lumakey/fade", 0.1)
    out:add("/motion/tol", 0.05)
    out:add("/motion/fade", 0.1)
    out:add("/mask_combine/a", "lumakey")
    out:add("/mask_combine/b", "motion")
    out:add("/mask_combine/a/invert", 0)
    out:add("/mask_combine/b/invert", 0)
    out:add("/mask_combine/op", "multiply")
    out:add("/frame/to", "input screen") -- both: the frame also under the loop on screen
    out:add("/layer/4/tex", "feedback")
    out:add("/layer/4/enable", 1)
    out:add("/layer/4/color", 1, 1, 1, 1)
    out:add("/layer/4/order", 1)
end

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "feedback test: mouse trail through the loop")
    trail = {}
    outputBundle:add("/lua_shape/enable", 1)
    outputBundle:add("/lua_shape/to", "input")
    outputBundle:add("/lua_shape/color", 1, 1, 0, 1)
    outputBundle:add("/lua_shape/width", 4)
    outputBundle:add("/lua_bezier/enable", 1)
    outputBundle:add("/lua_bezier/points", 0.1, 0.1, 0.5, 0.9, 0.9, 0.1)
    outputBundle:add("/lua_bezier/width", 8)
    outputBundle:add("/lua_bezier/color", 0, 1, 1, 1)
    sendLoop(outputBundle)
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source == "frame" then
        trail[#trail + 1] = { mouseX(), mouseY() }
        if #trail > TRAIL then table.remove(trail, 1) end
        if #trail >= 2 then
            local pts = {}
            for _, p in ipairs(trail) do
                pts[#pts + 1] = p[1]
                pts[#pts + 1] = p[2]
            end
            outputBundle:add("/lua_shape/points", unpack(pts))
        end
    end
end

return cue
