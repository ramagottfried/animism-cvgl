--[[ Manual check of ProcessorTextureSynthesis (MobileNetV3 feature maps,
models/mobilenet_v3_features.onnx) and the ModelRunner it runs through: the model loads at boot,
every output of the network can be chosen and shown, and the threshold gives contours.

Layer 1 shows the chosen output's feature map (cv_display) over the camera image. Contours are
drawn when the threshold is above 0; at 0 the whole map is one contour, so none are drawn.
A cue cannot read the output's name: the boot print "Outputs (118)" lists the names in index
order, and the ImGui panel shows /cv/texturesynthesis/layer.

Keys (r reloads the cue, which is the starting state again):
  right / left  next / previous output (shift: 10 at a time). 0 is the first convolution,
                117 the network's final output.
  up / down     channel: -1 is every channel combined, 0 and up one channel (shift: 10 at a
                time). A channel past the output's count shows the combination.
  m             how channel -1 combines them: max -> mean -> argmax
  t             threshold: 0 (off) -> 64 -> 128 -> 192
  b             blur sigma on the feature map: 0 -> 2 -> 5
  v             view: feature map over the camera -> feature map alone -> camera alone ]]

local gl = require("lib.gl")

---@type cvgl.Cue
local cue = {}

local OUTPUTS = 118 -- the shipped model's, printed at boot as "Outputs (118)"
local MODES = { [0] = "max", "mean", "argmax" }
local THRESHOLDS = { 0, 64, 128, 192 }
local BLURS = { 0, 2, 5 }
local VIEWS = { "feature map over the camera", "feature map alone", "camera alone" }

local index, channel, mode, threshold, blur, view

local function picture()
    local p = gl.patch()
    p.frame{ enable = view ~= 2 }
    if view ~= 3 then
        p.layer(1, "cv_display", { color = { 1, 1, 1, 1 } })
    end
    if THRESHOLDS[threshold] > 0 then
        p.contour{ color = { 1, 0.5, 0, 0.4 } }
    end
    return p
end

-- Everything, every time: the same /cv/process again is no change.
local function send(out, what)
    local s = picture():settings()
    s["/cv/process"] = "texturesynthesis"
    s["/cv/texturesynthesis/layer/index"] = index
    s["/cv/texturesynthesis/channel"] = channel
    s["/cv/texturesynthesis/mode"] = mode
    s["/cv/texturesynthesis/threshold"] = THRESHOLDS[threshold]
    s["/cv/texturesynthesis/blur"] = BLURS[blur]
    out:set(s)
    printc("green", ("%s | output %d, channel %d (%s), threshold %d, blur %d, %s"):format(
        what, index, channel, MODES[mode], THRESHOLDS[threshold], BLURS[blur], VIEWS[view]))
end

local function clamp(x, lo, hi)
    return math.max(lo, math.min(hi, x))
end

local function step(i, n)
    return i % n + 1
end

function cue.init(outputBundle, stateBundle, pieceTime)
    index, channel, mode, threshold, blur, view = 0, -1, 0, 1, 1, 1
    send(outputBundle, "texturesynthesis-test")
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then
        return
    end
    local key = event:get("/key/name", "?")
    local by = event:get("/key/shift", 0) == 1 and 10 or 1
    if key == "right" or key == "left" then
        index = clamp(index + (key == "right" and by or -by), 0, OUTPUTS - 1)
        send(outputBundle, "output")
    elseif key == "up" or key == "down" then
        channel = math.max(-1, channel + (key == "up" and by or -by))
        send(outputBundle, "channel")
    elseif key == "m" then
        mode = (mode + 1) % 3
        send(outputBundle, "mode")
    elseif key == "t" then
        threshold = step(threshold, #THRESHOLDS)
        send(outputBundle, "threshold")
    elseif key == "b" then
        blur = step(blur, #BLURS)
        send(outputBundle, "blur")
    elseif key == "v" then
        view = step(view, #VIEWS)
        send(outputBundle, "view")
    end
end

return cue
