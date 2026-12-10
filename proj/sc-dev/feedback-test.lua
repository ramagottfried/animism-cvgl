--[[ Manual check of the GL feedback loop (docs/gl-feedback-plan.md, stage 1), flow displace, the
masks on the two gains (docs/compositing-framework-plan.md, G2), G3's /chain (the spec's
"Tests", last paragraph), G4's user operations (the G4 spec's manual check) and G5's persistent
operation `trails` (the G5 spec's manual check). init sends the
starting state once: the loop listed in /chain, the frame in the loop and under it (route both),
held, DIS flow, lumakey on pregain (dark content stays out of the loop, so the held trails show
there). Set the rest from the ImGui panel, whose mask dropdowns also list the CV masks
(cv_display, cv_mask).
Move the mouse: a trail of recent positions is drawn as lua_shape, routed through the loop.
The loop is shown by layer 4 (/layer/4/tex feedback), at its /layer/4/order.

Keys (r reloads the cue, which is the starting state again):
  l  loop off / on by rewriting /chain. Off: layer 4 shows nothing and warns once that
     'feedback' is not in /chain; the frame and the bezier stay. On: the trails restart empty.
  s  G3 item 1's example on / off: /chain "_shapes _input lumakey feedback", /contour/to _shapes,
     /lumakey/in _shapes. The mouse trail goes into `_shapes` instead of the loop (wide, so there
     is a shape without a camera), and a swept bezier goes into `_input` (content without a
     camera).
     The pregain mask is lumakey inverted and the trails fade, so the frame and the bezier enter
     the loop everywhere except under the shapes: a dark stroke follows the mouse (and the
     contours, with a camera).
  k  layer 3 shows lumakey in red: red only where a shape is drawn, never over the frame (the key
     reads `_shapes` alone).
  m  G3-mix: off -> dissolve -> reveal -> off. Layer 2 (above layer 4) shows `mix` of camera (a) and
     the loop (b). Dissolve: /chain gains `mix`, and amount follows mouseX() on frame ticks (left
     is the camera, right the loop). Reveal: /chain gains `_reveal mix`, the mouse trail goes
     `to _reveal` (width 30) and is /mix/amount/mask at amount 1: the loop shows only along the
     trail and the camera elsewhere. Off: layer 2 off, `mix` and `_reveal` unlisted, the trail
     routed back. Composes with l and s.
  i  G4, G5: off -> rgb_split -> rgb_split then invert -> trails -> off. Layer 1 (above layer 2)
     shows the last operation: rgb_split of the camera, then invert reading rgb_split. While it
     shows, edit shader-lib/rgb_split.fs: a code change shows at the next render, a syntax error
     keeps the old program and prints the log, and a new input prints the restart line. Trails:
     the loop is cleared and then takes only the camera; the mouse trail goes into a target
     `_strokes` instead (and `_reveal`, when m is on it), /chain gains `_strokes trails`, and
     layer 1 shows `trails` (4 s to fall to -60 dB) above the loop. Composes with l, s and m.
  c  sends /gl/trails/clear and /gl/feedback/clear: both the operation's and the loop's trails
     empty at their next run.
Resize the window with the loop on: the trails clear and restart at the new size, unstretched.
Minimise and restore at the same size: the trails are kept. ]]

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}
local loop = true     -- `feedback` listed in /chain
local shapes = false  -- item 1's example
local keyLayer = false
local mixMode = 0         -- 0 off, 1 dissolve, 2 reveal
local opMode = 0          -- 0 off, 1 rgb_split, 2 rgb_split then invert, 3 trails

local function chain()
    local c = shapes and "_shapes _input lumakey" or "_input lumakey mask_combine"
    if loop then c = c .. " feedback" end
    if mixMode == 1 then c = c .. " mix" elseif mixMode == 2 then c = c .. " _reveal mix" end
    if opMode == 1 then c = c .. " rgb_split"
    elseif opMode == 2 then c = c .. " rgb_split invert"
    elseif opMode == 3 then c = c .. " _strokes trails" end
    return c
end

-- Where the mouse trail goes: the `_reveal` target in reveal mode, else item 1's shapes or the
-- loop. In trails mode it stays out of the loop: into `_strokes`, and `_reveal` in reveal mode.
local function sendTrail(out)
    local trails = opMode == 3
    if mixMode == 2 then
        out:add("/gl/lua_shape/to", trails and "_reveal _strokes" or "_reveal")
        out:add("/gl/lua_shape/width", 30)
    elseif trails then
        out:add("/gl/lua_shape/to", "_strokes")
        out:add("/gl/lua_shape/width", 4)
    elseif shapes then
        out:add("/gl/lua_shape/to", "_shapes")
        out:add("/gl/lua_shape/width", 30)
    else
        out:add("/gl/lua_shape/to", "_input")
        out:add("/gl/lua_shape/width", 4)
    end
end

local function sendMix(out)
    out:add("/gl/chain", chain())
    out:add("/gl/layer/2/tex", "mix")
    out:add("/gl/layer/2/to", "screen")
    out:add("/gl/layer/2/color", 1, 1, 1, 1)
    out:add("/gl/layer/2/order", 2)
    out:add("/gl/layer/2/enable", mixMode ~= 0 and 1 or 0)
    out:add("/gl/mix/a", "camera")
    out:add("/gl/mix/b", "feedback")
    out:add("/gl/mix/amount/invert", 0)
    if mixMode == 2 then
        out:add("/gl/mix/amount/mask", "_reveal")
        out:add("/gl/mix/amount", 1.0)
    else
        out:add("/gl/mix/amount/mask", "")
    end
    sendTrail(out)
end

local function sendLoop(out)
    out:add("/gl/chain", chain())
    out:add("/gl/feedback/decay", 1.0)
    out:add("/gl/feedback/fb", 1) -- held
    out:add("/gl/feedback/pregain", 1.0)
    out:add("/gl/feedback/displace/amt", 1.0)
    out:add("/gl/flow/method", 2)
    out:add("/gl/feedback/pregain/mask", "lumakey")
    out:add("/gl/feedback/fb/mask", "")
    out:add("/gl/feedback/pregain/invert", 0)
    out:add("/gl/feedback/fb/invert", 0)
    out:add("/gl/lumakey/in", "_input")
    out:add("/gl/lumakey/luma", 0.0)
    out:add("/gl/lumakey/tol", 0.35)
    out:add("/gl/lumakey/fade", 0.1)
    out:add("/gl/motion/tol", 0.05)
    out:add("/gl/motion/fade", 0.1)
    out:add("/gl/mask_combine/a", "lumakey")
    out:add("/gl/mask_combine/b", "motion")
    out:add("/gl/mask_combine/a/invert", 0)
    out:add("/gl/mask_combine/b/invert", 0)
    out:add("/gl/mask_combine/op", "multiply")
    out:add("/gl/frame/to", "_input screen") -- both: the frame also under the loop on screen
    out:add("/gl/layer/4/tex", "feedback")
    out:add("/gl/layer/4/enable", 1)
    out:add("/gl/layer/4/color", 1, 1, 1, 1)
    out:add("/gl/layer/4/order", 1)
end

local function sendShapes(out)
    if shapes then
        out:add("/gl/chain", chain())
        out:add("/gl/contour/to", "_shapes")
        out:add("/gl/contour/enable", 1)
        out:add("/gl/lumakey/in", "_shapes")
        out:add("/gl/feedback/pregain/invert", 1)
        out:add("/gl/feedback/fb", 0.9)
        sendTrail(out)
        out:add("/gl/lua_bezier/to", "_input")
    else
        sendLoop(out)
        out:add("/gl/contour/to", "screen")
        out:add("/gl/contour/enable", 0)
        sendTrail(out)
        out:add("/gl/lua_bezier/to", "screen")
        out:add("/gl/lua_bezier/points", 0.1, 0.1, 0.5, 0.9, 0.9, 0.1)
    end
end

local function sendOps(out)
    out:add("/gl/chain", chain())
    out:add("/gl/rgb_split/inputImage", "camera")
    out:add("/gl/invert/inputImage", "rgb_split")
    out:add("/gl/trails/inputImage", "_strokes")
    out:add("/gl/trails/decay", 4.0)
    out:add("/gl/layer/1/tex", opMode == 3 and "trails" or opMode == 2 and "invert" or "rgb_split")
    out:add("/gl/layer/1/to", "screen")
    out:add("/gl/layer/1/color", 1, 1, 1, 1)
    out:add("/gl/layer/1/order", 3)
    out:add("/gl/layer/1/enable", opMode ~= 0 and 1 or 0)
    sendTrail(out)
end

local function sendKeyLayer(out)
    out:add("/gl/layer/3/tex", "lumakey")
    out:add("/gl/layer/3/color", 1, 0, 0, 0.5)
    out:add("/gl/layer/3/enable", keyLayer and 1 or 0)
end

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "feedback test: mouse trail through the loop. " ..
        "l loop, s item 1, k show the key, m mix, i operations, c clear trails")
    trail = {}
    loop, shapes, keyLayer, mixMode, opMode = true, false, false, 0, 0
    outputBundle:add("/gl/lua_shape/enable", 1)
    outputBundle:add("/gl/lua_shape/to", "_input")
    outputBundle:add("/gl/lua_shape/color", 1, 1, 0, 1)
    outputBundle:add("/gl/lua_shape/width", 4)
    outputBundle:add("/gl/lua_bezier/enable", 1)
    outputBundle:add("/gl/lua_bezier/to", "screen")
    outputBundle:add("/gl/lua_bezier/points", 0.1, 0.1, 0.5, 0.9, 0.9, 0.1)
    outputBundle:add("/gl/lua_bezier/width", 8)
    outputBundle:add("/gl/lua_bezier/color", 0, 1, 1, 1)
    outputBundle:add("/gl/contour/to", "screen")
    outputBundle:add("/gl/contour/enable", 0)
    sendLoop(outputBundle)
    sendKeyLayer(outputBundle)
    sendMix(outputBundle)
    sendOps(outputBundle)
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
            outputBundle:add("/gl/lua_shape/points", unpack(pts))
        end
        if mixMode == 1 then
            outputBundle:add("/gl/mix/amount", mouseX())
        end
        if shapes then -- swept, so something enters the loop without a camera
            local m = 0.5 + 0.4 * math.sin(cueTime * 1.5)
            outputBundle:add("/gl/lua_bezier/points", 0.1, 0.1, m, 0.9, 0.9, 0.1)
        end
    elseif source == "key" and event:get("/key/state", 0) == 1 then
        local key = event:get("/key/name", "?")
        if key == "l" then
            loop = not loop
            outputBundle:add("/gl/chain", chain())
            printc("green", "/gl/chain \"" .. chain() .. "\"")
        elseif key == "s" then
            shapes = not shapes
            sendShapes(outputBundle)
            printc("green", "item 1 " .. (shapes and "on" or "off") .. ": /chain \"" .. chain() .. "\"")
        elseif key == "k" then
            keyLayer = not keyLayer
            sendKeyLayer(outputBundle)
            printc("green", "layer 3 lumakey " .. (keyLayer and "on" or "off"))
        elseif key == "m" then
            mixMode = (mixMode + 1) % 3
            sendMix(outputBundle)
            printc("green", "mix " .. ({ [0] = "off", "dissolve", "reveal" })[mixMode] ..
                ": /chain \"" .. chain() .. "\"")
        elseif key == "i" then
            opMode = (opMode + 1) % 4
            sendOps(outputBundle)
            -- The loop may hold the mouse trail from before.
            if opMode == 3 then outputBundle:add("/gl/feedback/clear", 1) end
            local what = ({ [0] = "off", "rgb_split", "rgb_split, invert", "trails" })[opMode]
            printc("green", "operations " .. what .. ": /chain \"" .. chain() .. "\"")
        elseif key == "c" then
            outputBundle:add("/gl/trails/clear", 1)
            outputBundle:add("/gl/feedback/clear", 1)
            printc("green", "cleared trails and the loop")
        end
    end
end

return cue
