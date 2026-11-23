-- Manual check of the GL feedback loop (docs/gl-feedback-plan.md, stage 1).
-- Move the mouse: a trail of recent positions is drawn as lua_shape, routed through the loop.
--   q / a   decay up / down (seconds to -60 dB)      w / s   in up / down
--   f       the camera frame in / out of the loop    o       the loop drawn on top / just above the frame
-- A drawable in the loop shows at /feedback/order, not its own /<prefix>/order.
-- If a key does nothing, check the claimed-key list printed at boot.

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}
local decay, feed_in = 1.0, 1.0
local frame_in_loop = false
local loop_on_top = false -- /feedback/order 22 (above every drawable) or 1 (its default)

local function sendLoop(out)
    out:add("/feedback/enable", 1)
    out:add("/feedback/decay", decay)
    out:add("/feedback/in", feed_in)
    out:add("/frame/feedback", frame_in_loop and 1 or 0)
    out:add("/feedback/order", loop_on_top and 22 or 1)
end

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "feedback test: mouse trail through the loop")
    trail = {}
    outputBundle:add("/lua_shape/enable", 1)
    outputBundle:add("/lua_shape/feedback", 1)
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
    elseif source == "key" and event:get("/key/state", 0) == 1 then
        local key = event:get("/key/name", "?")
        if key == "q" then decay = math.min(decay * 1.5, 60)
        elseif key == "a" then decay = math.max(decay / 1.5, 0)
        elseif key == "w" then feed_in = math.min(feed_in + 0.1, 1)
        elseif key == "s" then feed_in = math.max(feed_in - 0.1, 0)
        elseif key == "f" then frame_in_loop = not frame_in_loop
        elseif key == "o" then loop_on_top = not loop_on_top
        else return end
        sendLoop(outputBundle)
        printc("green", string.format("decay %.2f  in %.1f  frame in loop %s  loop %s", decay, feed_in,
            tostring(frame_in_loop), loop_on_top and "on top" or "above frame"))
    end
end

return cue
