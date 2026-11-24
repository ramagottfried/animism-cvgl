-- Manual check of the GL feedback loop (docs/gl-feedback-plan.md, stage 1), flow displace and the
-- feed-in luma key. Starts with the frame in the loop and under it (route both), held, DIS flow;
-- press k once it has filled.
-- Move the mouse: a trail of recent positions is drawn as lua_shape, routed through the loop.
--   q / a   decay up / down (seconds to -60 dB)      w / s   in up / down
--   f       frame route: screen / loop / both         o       the loop drawn on top / just above the frame
--   h       hold (scalar 1) / decay                  x       freeze: in 0 / back
--   m       flow method DIS (2) / hsflow (0)         d / c   displace amt up / down
--   k       luma key on / off                        y       key target black / white
--   t / g   key tol up / down                        e       key erase: keyed pixels clear the loop
-- A drawable in the loop shows at /feedback/order, not its own /<prefix>/order.
-- If a key does nothing, check the claimed-key list printed at boot.

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}
local decay, feed_in = 1.0, 1.0
local frame_route = 2 -- 0 screen, 1 loop, 2 both (the frame also under the loop on screen)
local ROUTE = { [0] = "screen", "loop", "both" }
local hold, frozen = true, false
local method, amt = 2, 1.0
local key_on, key_target, key_tol, key_fade = false, 0.0, 0.35, 0.1 -- k after the loop has filled
local key_erase = false
local loop_on_top = false -- /feedback/order 22 (above every drawable) or 1 (its default)

local function sendLoop(out)
    out:add("/feedback/enable", 1)
    out:add("/feedback/decay", decay)
    out:add("/feedback/scalar", hold and 1 or 0)
    out:add("/feedback/in", frozen and 0 or feed_in)
    out:add("/feedback/displace/amt", amt)
    out:add("/flow/method", method)
    out:add("/feedback/key/mix", key_on and 1 or 0)
    out:add("/feedback/key/target", key_target)
    out:add("/feedback/key/tol", key_tol)
    out:add("/feedback/key/fade", key_fade)
    out:add("/feedback/key/erase", key_erase and 1 or 0)
    out:add("/frame/feedback", frame_route)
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
        elseif key == "f" then frame_route = (frame_route + 1) % 3
        elseif key == "o" then loop_on_top = not loop_on_top
        elseif key == "h" then hold = not hold
        elseif key == "x" then frozen = not frozen
        elseif key == "m" then method = method == 2 and 0 or 2
        elseif key == "d" then amt = math.min(amt + 0.25, 2)
        elseif key == "c" then amt = math.max(amt - 0.25, -2)
        elseif key == "k" then key_on = not key_on
        elseif key == "y" then key_target = 1 - key_target
        elseif key == "t" then key_tol = math.min(key_tol + 0.05, 1)
        elseif key == "g" then key_tol = math.max(key_tol - 0.05, 0)
        elseif key == "e" then key_erase = not key_erase
        else return end
        sendLoop(outputBundle)
        printc("green", string.format("decay %.2f%s  in %.1f%s  frame route %s  loop %s", decay,
            hold and " (held)" or "", feed_in, frozen and " (frozen)" or "", ROUTE[frame_route],
            loop_on_top and "on top" or "above frame"))
        printc("green", string.format("flow method %d  amt %.2f  key %s%s target %.0f tol %.2f fade %.2f",
            method, amt, key_on and "on" or "off", key_erase and " (erase)" or "", key_target, key_tol, key_fade))
    end
end

return cue
