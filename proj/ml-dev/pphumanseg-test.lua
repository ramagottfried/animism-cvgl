--[[ Manual check of ProcessorImageModel (models/pphumanseg.json, a described image model): the
network loads at boot, its mask is a stat layer named after the model, and the threshold gives
contours.

Needs the network fetched once: python3 scripts/fetch_models.py. Without it the boot prints
"not fetched" and /cv/process "basic pphumanseg" is refused.

With "basic" first, the cv textures are basic's, not the model's: only the first processor in
/cv/process publishes. Press p to make the model first.

Every second the cue prints, for contours 1 to 3, the share of the contour that is person
(the mask's mean over the contour, 0-1).

Keys (r reloads the cue, which is the starting state again):
  p  process: "basic pphumanseg" -> "pphumanseg" (the model finds the contours, and publishes)
  t  threshold: 128 -> 192 -> 64
  v  view: cv_display over the camera -> cv_mask alone -> camera alone ]]

local gl = require("lib.gl")

---@type cvgl.Cue
local cue = {}

local MODEL = "pphumanseg"
local PROCESSES = { "basic " .. MODEL, MODEL }
local THRESHOLDS = { 128, 192, 64 }
local VIEWS = { "cv_display over the camera", "cv_mask alone", "camera alone" }

local process, threshold, view, lastPrint

local function picture()
    local p = gl.patch()
    p.frame{ enable = view ~= 2 }
    if view == 1 then
        p.layer(1, "cv_display", { color = { 1, 1, 1, 1 } })
    elseif view == 2 then
        p.layer(1, "cv_mask", { color = { 1, 1, 1, 1 } })
    end
    p.contour{ color = { 1, 0.5, 0, 0.4 } }
    return p
end

-- Everything, every time: the same /cv/process again is no change.
local function send(out, what)
    local s = picture():settings()
    s["/cv/process"] = PROCESSES[process]
    s["/cv/" .. MODEL .. "/threshold"] = THRESHOLDS[threshold]
    out:set(s)
    printc("green", ("%s | process \"%s\", threshold %d, %s"):format(
        what, PROCESSES[process], THRESHOLDS[threshold], VIEWS[view]))
end

local function step(i, n)
    return i % n + 1
end

function cue.init(outputBundle, stateBundle, pieceTime)
    process, threshold, view, lastPrint = 1, 1, 1, 0
    send(outputBundle, MODEL .. "-test")
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source == "frame" then
        if cueTime - lastPrint >= 1 then
            lastPrint = cueTime
            local shares = {}
            for i = 1, math.min(3, analysis:num_contours()) do
                shares[#shares + 1] = ("%d: %.2f"):format(i, analysis:layer_stat_mean(MODEL, i) / 255)
            end
            printc("green", MODEL .. " share of contour that is person | " ..
                (#shares > 0 and table.concat(shares, ", ") or "no contours"))
        end
        return
    end
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then
        return
    end
    local key = event:get("/key/name", "?")
    if key == "p" then
        process = step(process, #PROCESSES)
        send(outputBundle, "process")
    elseif key == "t" then
        threshold = step(threshold, #THRESHOLDS)
        send(outputBundle, "threshold")
    elseif key == "v" then
        view = step(view, #VIEWS)
        send(outputBundle, "view")
    end
end

return cue
