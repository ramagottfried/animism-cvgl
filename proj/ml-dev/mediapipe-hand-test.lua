--[[ Manual check of the points model models/mediapipe_hand.json (decoder kind "mediapipe_hand",
docs/ml-models-plan.md R10): every hand's 21 points drawn with lua_shape over the camera image.

Needs the two networks fetched once: python3 scripts/fetch_models.py. Without them the boot prints
"not fetched" and /cv/models "mediapipe_hand" is refused.

The hands are one path through every hand's points: the wrist, the thumb out and back, then the
index, middle, ring and pinky out and back from their bases, the bases joined, and back to the
wrist. lua_shape is one path in one colour, so the colour is the first hand's label: left yellow,
right cyan. lua_shape takes screen 0-1 with the origin top-left and Y down, as mouseX()/mouseY();
the model's points are 0-1 of the camera frame with Y up, like contour_points. cameraToScreen(x, y)
converts one to the other, through the camera's placement.

The label is the hand as it appears in the frame (MediaPipe's own, not inverted). A camera flip
mirrors the frame before analysis, which makes it the performer's other hand, so this project leaves
the camera unflipped and mirrors the display with a view flip (config.json, screen.views).

The cue prints "started <ids>" / "ended <ids>" when hands appear and go, and once a second each
hand's id, label and score.

Keys (r reloads the cue, which is the starting state again):
  m  models: "mediapipe_hand" -> "none"
  h  max_instances: 2 -> 1
  s  min_score: 0.5 -> 0.7 -> 0.3 ]]

local gl = require("lib.gl")

---@type cvgl.Cue
local cue = {}

local SET = "mediapipe_hand"
local MODELS = { SET, "none" }
local MAX_INSTANCES = { 2, 1 }
local MIN_SCORES = { 0.5, 0.7, 0.3 }
local COLORS = { left = { 1, 1, 0, 1 }, right = { 0, 1, 1, 1 } }

-- Point indices (0 = wrist): the thumb out and back, each finger out and back from its base, the
-- bases joined (5 9 13 17 are the finger bases), and back to the wrist.
local PATH = {
    0, 1, 2, 3, 4, 3, 2, 1, 0,
    5, 6, 7, 8, 7, 6, 5,
    9, 10, 11, 12, 11, 10, 9,
    13, 14, 15, 16, 15, 14, 13,
    17, 18, 19, 20, 19, 18, 17, 0,
}

local models, maxInstances, minScore, lastPrint

local function picture()
    local p = gl.patch()
    p.frame{}
    p.lua_shape{ color = COLORS.right, width = 4 }
    return p
end

-- Everything, every time: the same list again is no change.
local function send(out, what)
    local s = picture():settings()
    s["/cv/models"] = MODELS[models]
    s["/cv/" .. SET .. "/max_instances"] = MAX_INSTANCES[maxInstances]
    s["/cv/" .. SET .. "/min_score"] = MIN_SCORES[minScore]
    out:set(s)
    printc("green", ("%s | models \"%s\", max_instances %d, min_score %.1f"):format(
        what, MODELS[models], MAX_INSTANCES[maxInstances], MIN_SCORES[minScore]))
end

local function step(i, n)
    return i % n + 1
end

-- One path through every hand, as screen points (points are 1-based, so index + 1).
local function hands(analysis)
    local pts = {}
    for i = 1, analysis:num_instances(SET) do
        for _, k in ipairs(PATH) do
            local sx, sy = cameraToScreen(analysis:point_x(SET, i, k + 1), analysis:point_y(SET, i, k + 1))
            pts[#pts + 1] = sx
            pts[#pts + 1] = sy
        end
    end
    return pts
end

local function ids(analysis, indices)
    local t = {}
    for _, i in ipairs(indices) do t[#t + 1] = analysis:instance_id(SET, i) end
    return table.concat(t, " ")
end

function cue.init(outputBundle, stateBundle, pieceTime)
    models, maxInstances, minScore, lastPrint = 1, 1, 1, 0
    send(outputBundle, "mediapipe-hand-test")
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source == "frame" then
        outputBundle:add("/gl/lua_shape/points", unpack(hands(analysis)))
        local first = analysis:instance_label(SET, 1)
        if first then
            outputBundle:add("/gl/lua_shape/color", unpack(COLORS[first] or COLORS.right))
        end

        local started = analysis:instances_started(SET)
        if #started > 0 then
            printc("green", "started " .. ids(analysis, started))
        end
        local ended = analysis:instances_ended(SET)
        if #ended > 0 then
            printc("green", "ended " .. table.concat(ended, " "))
        end

        if cueTime - lastPrint >= 1 then
            lastPrint = cueTime
            local n = analysis:num_instances(SET)
            for i = 1, n do
                printc("green", ("%s | hand id %d, %s, score %.2f"):format(
                    SET, analysis:instance_id(SET, i), analysis:instance_label(SET, i),
                    analysis:instance_score(SET, i)))
            end
        end
        return
    end
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then
        return
    end
    local key = event:get("/key/name", "?")
    if key == "m" then
        models = step(models, #MODELS)
        send(outputBundle, "models")
    elseif key == "h" then
        maxInstances = step(maxInstances, #MAX_INSTANCES)
        send(outputBundle, "max_instances")
    elseif key == "s" then
        minScore = step(minScore, #MIN_SCORES)
        send(outputBundle, "min_score")
    end
end

return cue
