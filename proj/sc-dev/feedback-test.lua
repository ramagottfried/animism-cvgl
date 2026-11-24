-- Manual check of the GL feedback loop (docs/gl-feedback-plan.md, stage 1), flow displace and the
-- masks on the two gains (docs/compositing-framework-plan.md, G2-mask). Starts with the frame in
-- the loop and under it (route both), held, DIS flow, lumakey on pregain
-- (dark content stays out of the loop, so the held trails show there); k turns it off.
-- Move the mouse: a trail of recent positions is drawn as lua_shape, routed through the loop.
--   q / a   decay up / down (seconds to -60 dB)      w / s   pregain up / down
--   f       frame route: screen / loop / both         o       the loop drawn on top / just above the frame
--   h       hold (fb 1) / decay                       x       freeze: pregain 0 / back
--   m       flow method DIS (2) / hsflow (0)          d / c   displace amt up / down
--   k       pregain mask lumakey on / off             e       fb mask lumakey on / off (erase)
--   n       pregain mask motion on / off              b       fb mask motion on / off
--   i       pregain mask invert                       u       fb mask invert
--   y       lumakey target black / white              t / g   lumakey tol up / down
--   z / v   motion tol up / down
--   j       pregain mask mask_combine on / off (a lumakey, b motion)
--   l       mask_combine op multiply / min / max      p   mask_combine b invert (bright AND still)
-- A drawable in the loop shows at /feedback/order, not its own /<prefix>/order.
-- If a key does nothing, check the claimed-key list printed at boot.

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}
local decay, pregain = 1.0, 1.0
local frame_route = 2 -- 0 screen, 1 loop, 2 both (the frame also under the loop on screen)
local ROUTE = { [0] = "screen", "loop", "both" }
local hold, frozen = true, false
local method, amt = 2, 1.0
local key_target, key_tol, key_fade = 0.0, 0.35, 0.1 -- lumakey
local motion_tol, motion_fade = 0.05, 0.1
local pregain_mask, fb_mask = "lumakey", "" -- "", "lumakey", "motion" or "mask_combine"
local OPS = { "multiply", "min", "max" }
local combine_op, combine_b_invert = 1, false -- mask_combine: index into OPS; a is lumakey, b motion
local pregain_invert, fb_invert = false, false
local loop_on_top = false -- /feedback/order 22 (above every drawable) or 1 (its default)

local function toggle(current, name)
    return current == name and "" or name
end

local function sendLoop(out)
    out:add("/feedback/enable", 1)
    out:add("/feedback/decay", decay)
    out:add("/feedback/fb", hold and 1 or 0)
    out:add("/feedback/pregain", frozen and 0 or pregain)
    out:add("/feedback/displace/amt", amt)
    out:add("/flow/method", method)
    out:add("/feedback/pregain/mask", pregain_mask)
    out:add("/feedback/fb/mask", fb_mask)
    out:add("/feedback/pregain/invert", pregain_invert and 1 or 0)
    out:add("/feedback/fb/invert", fb_invert and 1 or 0)
    out:add("/lumakey/target", key_target)
    out:add("/lumakey/tol", key_tol)
    out:add("/lumakey/fade", key_fade)
    out:add("/motion/tol", motion_tol)
    out:add("/motion/fade", motion_fade)
    out:add("/mask_combine/a", "lumakey")
    out:add("/mask_combine/b", "motion")
    out:add("/mask_combine/a/invert", 0)
    out:add("/mask_combine/b/invert", combine_b_invert and 1 or 0)
    out:add("/mask_combine/op", OPS[combine_op])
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
        elseif key == "w" then pregain = math.min(pregain + 0.1, 1)
        elseif key == "s" then pregain = math.max(pregain - 0.1, 0)
        elseif key == "f" then frame_route = (frame_route + 1) % 3
        elseif key == "o" then loop_on_top = not loop_on_top
        elseif key == "h" then hold = not hold
        elseif key == "x" then frozen = not frozen
        elseif key == "m" then method = method == 2 and 0 or 2
        elseif key == "d" then amt = math.min(amt + 0.25, 2)
        elseif key == "c" then amt = math.max(amt - 0.25, -2)
        elseif key == "k" then pregain_mask = toggle(pregain_mask, "lumakey")
        elseif key == "e" then fb_mask = toggle(fb_mask, "lumakey")
        elseif key == "n" then pregain_mask = toggle(pregain_mask, "motion")
        elseif key == "b" then fb_mask = toggle(fb_mask, "motion")
        elseif key == "i" then pregain_invert = not pregain_invert
        elseif key == "u" then fb_invert = not fb_invert
        elseif key == "y" then key_target = 1 - key_target
        elseif key == "t" then key_tol = math.min(key_tol + 0.05, 1)
        elseif key == "g" then key_tol = math.max(key_tol - 0.05, 0)
        elseif key == "z" then motion_tol = math.min(motion_tol + 0.05, 2)
        elseif key == "v" then motion_tol = math.max(motion_tol - 0.05, 0)
        elseif key == "j" then pregain_mask = toggle(pregain_mask, "mask_combine")
        elseif key == "l" then combine_op = combine_op % #OPS + 1
        elseif key == "p" then combine_b_invert = not combine_b_invert
        else return end
        sendLoop(outputBundle)
        printc("green", string.format("decay %.2f%s  pregain %.1f%s  frame route %s  loop %s", decay,
            hold and " (held)" or "", pregain, frozen and " (frozen)" or "", ROUTE[frame_route],
            loop_on_top and "on top" or "above frame"))
        printc("green", string.format("flow method %d  amt %.2f  lumakey target %.0f tol %.2f fade %.2f  motion tol %.2f fade %.2f",
            method, amt, key_target, key_tol, key_fade, motion_tol, motion_fade))
        printc("green", string.format("pregain mask '%s'%s  fb mask '%s'%s", pregain_mask,
            pregain_invert and " (inverted)" or "", fb_mask, fb_invert and " (inverted)" or ""))
        printc("green", string.format("mask_combine: lumakey %s motion%s", OPS[combine_op],
            combine_b_invert and " (motion inverted)" or ""))
    end
end

return cue
