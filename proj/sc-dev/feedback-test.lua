--[[ Manual check of the GL feedback loop, flow displace, the masks on the loop's gains, /gl/chain,
the user operations, and lib.gl: the whole picture is one patch (`picture`), made again from the flags
below at each key. A key therefore undoes what was set in the panel since the last one.

The cue starts with the loop on, the frame in the loop and under it, held, DIS flow, and lumakey on
pregain (dark content stays out of the loop, so the held trails show there). Set the rest from the
ImGui panel, whose mask dropdowns also list the CV masks (cv_display, cv_mask).
Move the mouse: a trail of recent positions is drawn as lua_shape, into the loop.
Layer 4 shows the loop.

Keys (r reloads the cue, which is the starting state again):
  l  loop off / on. Off: layer 4 goes; the frame and the bezier stay. On: the trails restart empty.
  s  the key made from shapes, on / off. The mouse trail goes into a target `_shapes` instead of the
     loop (wide, so there is a shape without a camera), lumakey keys `_shapes`, and a swept bezier
     goes into `_input` (content without a camera).
     The pregain mask is lumakey inverted and the trails fade, so the frame and the bezier enter
     the loop everywhere except under the shapes: a dark stroke follows the mouse (and the
     contours, with a camera).
  k  layer 3 shows lumakey in red: in s, red only where a shape is drawn, never over the frame.
  m  mix: off -> dissolve -> reveal -> off. Layer 2 (above layer 4) shows `mix` of camera (a) and the
     loop (b). Dissolve: the amount follows mouseX() (left is the camera, right the loop). Reveal:
     the mouse trail goes into a target `_reveal` (width 30), which is the amount's mask: the loop
     shows only along the trail and the camera elsewhere. Composes with l and s.
  i  operations: off -> rgb_split -> rgb_split then invert -> trails -> off. Layer 1 (above layer 2)
     shows the last one: rgb_split of the camera, then invert of rgb_split. While it shows, edit
     shader-lib/rgb_split.fs: a code change shows at the next render, a syntax error keeps the old
     program and prints the log, and a new input prints the restart line. Trails: all trails are
     cleared, and the mouse trail goes into a target `_strokes` instead of the loop (and `_reveal`,
     when m is on it); layer 1 shows `trails` of it (4 s to fall to -60 dB) above the loop.
     Composes with l, s and m.
  c  /gl/clear: all trails empty, the loop's and the operation's.
Resize the window with the loop on: the screen's size is fixed, so the trails stay.
Change to another cue that uses the loop and back: each starts with empty trails. Save this file:
the trails are kept. ]]

local gl = require("lib.gl")

---@type cvgl.Cue
local cue = {}

local TRAIL = 24 -- positions kept
local trail = {}
local loopOn = true
local shapesOn = false
local keyLayer = false
local mixMode = 0         -- 0 off, 1 dissolve, 2 reveal
local opMode = 0          -- 0 off, 1 rgb_split, 2 rgb_split then invert, 3 trails

local WHITE = { 1, 1, 1, 1 }

local function picture()
    local p = gl.patch()
    local shapes = shapesOn and p.target("_shapes")
    local input = p.target("_input")
    p.frame{ to = { input, "screen" } }
    p.flow{ method = 2 }
    p.lua_bezier{ to = shapes and input or "screen", points = { 0.1, 0.1, 0.5, 0.9, 0.9, 0.1 },
        width = 8, color = { 0, 1, 1, 1 } }

    local key = p.lumakey(shapes or input, { luma = 0, tol = 0.35, fade = 0.1 })
    if keyLayer then p.layer(3, key, { color = { 1, 0, 0, 0.5 } }) end
    if shapes then
        p.contour{ to = shapes }
    else -- listed for the panel: nothing here reads it
        p.mask_combine(key, p.motion{ tol = 0.05, fade = 0.1 }, { op = "multiply" })
    end

    local loop
    if loopOn then
        loop = p.feedback(input, { decay = 1, fb = shapes and 0.9 or 1, pregain = 1, displace_amt = 1,
            pregain_mask = key, pregain_invert = shapes and 1 or 0 })
        p.layer(4, loop, { color = WHITE, order = 1 })
    end

    local reveal = mixMode == 2 and p.target("_reveal")
    if mixMode ~= 0 then
        local settings = reveal and { amount = 1, amount_mask = reveal } or { amount = mouseX() }
        local mixed
        if loop then
            mixed = p.mix("camera", loop, settings)
        else
            mixed = p.mix("camera", settings)
        end
        p.layer(2, mixed, { color = WHITE, order = 2 })
    end

    local strokes
    if opMode == 3 then
        strokes = p.target("_strokes")
        p.layer(1, p.trails(strokes, { decay = 4 }), { color = WHITE, order = 3 })
    elseif opMode ~= 0 then
        local shown = p.rgb_split("camera")
        if opMode == 2 then shown = p.invert(shown) end
        p.layer(1, shown, { color = WHITE, order = 3 })
    end

    -- The mouse trail: into `_reveal` in reveal mode and `_strokes` in trails mode, else into
    -- `_shapes` or the loop. Wide where it is a mask.
    local to
    if reveal then
        to = strokes and { reveal, strokes } or reveal
    else
        to = strokes or shapes or input
    end
    local wide = reveal or (shapes and not strokes)
    p.lua_shape{ to = to, color = { 1, 1, 0, 1 }, width = wide and 30 or 4 }
    return p
end

local function send(out, what)
    local settings = picture():settings()
    out:set(settings)
    printc("green", ('%s: /gl/chain "%s"'):format(what, settings["/gl/chain"] or ""))
end

function cue.init(outputBundle, stateBundle, pieceTime)
    trail = {}
    loopOn, shapesOn, keyLayer, mixMode, opMode = true, false, false, 0, 0
    send(outputBundle, "feedback test: mouse trail through the loop. " ..
        "l loop, s shapes, k show the key, m mix, i operations, c clear trails")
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
        if shapesOn then -- swept, so something enters the loop without a camera
            local m = 0.5 + 0.4 * math.sin(cueTime * 1.5)
            outputBundle:add("/gl/lua_bezier/points", 0.1, 0.1, m, 0.9, 0.9, 0.1)
        end
    elseif source == "key" and event:get("/key/state", 0) == 1 then
        local key = event:get("/key/name", "?")
        if key == "l" then
            loopOn = not loopOn
            send(outputBundle, "loop " .. (loopOn and "on" or "off"))
        elseif key == "s" then
            shapesOn = not shapesOn
            send(outputBundle, "shapes " .. (shapesOn and "on" or "off"))
        elseif key == "k" then
            keyLayer = not keyLayer
            send(outputBundle, "layer 3 lumakey " .. (keyLayer and "on" or "off"))
        elseif key == "m" then
            mixMode = (mixMode + 1) % 3
            send(outputBundle, "mix " .. ({ [0] = "off", "dissolve", "reveal" })[mixMode])
        elseif key == "i" then
            opMode = (opMode + 1) % 4
            send(outputBundle, "operations " ..
                ({ [0] = "off", "rgb_split", "rgb_split, invert", "trails" })[opMode])
            -- The loop may hold the mouse trail from before.
            if opMode == 3 then outputBundle:add("/gl/clear", 1) end
        elseif key == "c" then
            outputBundle:add("/gl/clear", 1)
            printc("green", "cleared all trails")
        end
    end
end

return cue
