--[[ Manual check of the points model models/movenet.json (decoder kind "movenet", docs/ml-models-plan.md
R9): the first person's skeleton drawn with lua_shape over the camera image.

Needs the network fetched once: python3 scripts/fetch_models.py. Without it the boot prints
"not fetched" and /cv/models "movenet" is refused.

The skeleton is one path through instance 1's points, left out where a point's score is under 0.2.
lua_shape takes screen 0-1 with the origin top-left and Y down (LineMesh: ndc y = 1 - 2y), as
mouseX()/mouseY(); the model's points are 0-1 of the camera frame with Y up, like contour_points.
cameraToScreen(x, y) converts one to the other, through the camera's placement.

MoveNet tells left from right by the body, so with the camera flipped (applyFlip) left_wrist is
probably the performer's right wrist.

The cue prints "started <ids>" / "ended <ids>" when instances appear and go, and once a second the
instance count, their ids and instance 1's nose (x, y, score).

Keys (r reloads the cue, which is the starting state again):
  m  models: "movenet" -> "none"
  p  process: "none" -> "basic" (the contours are drawn)
  s  min_score: 0.2 -> 0.4 -> 0.1 ]]

local gl = require("lib.gl")

---@type cvgl.Cue
local cue = {}

local SET = "movenet"
local MODELS = { SET, "none" }
local PROCESSES = { "none", "basic" }
local MIN_SCORES = { 0.2, 0.4, 0.1 }
local MIN_POINT_SCORE = 0.2

-- One path through the body: left leg up to the left hand and back, the head, the right arm, the
-- right leg, and across the hips.
local PATH = {
    "left_ankle", "left_knee", "left_hip", "left_shoulder", "left_elbow", "left_wrist",
    "left_elbow", "left_shoulder", "nose", "right_shoulder", "right_elbow", "right_wrist",
    "right_elbow", "right_shoulder", "right_hip", "right_knee", "right_ankle", "right_knee",
    "right_hip", "left_hip",
}

local models, process, minScore, lastPrint

local function picture()
    local p = gl.patch()
    p.frame{}
    if PROCESSES[process] == "basic" then
        p.contour{ color = { 1, 0.5, 0, 0.4 } }
    end
    p.lua_shape{ color = { 1, 1, 0, 1 }, width = 4 }
    return p
end

-- Everything, every time: the same list again is no change.
local function send(out, what)
    local s = picture():settings()
    s["/cv/models"] = MODELS[models]
    s["/cv/process"] = PROCESSES[process]
    s["/cv/" .. SET .. "/min_score"] = MIN_SCORES[minScore]
    out:set(s)
    printc("green", ("%s | models \"%s\", process \"%s\", min_score %.1f"):format(
        what, MODELS[models], PROCESSES[process], MIN_SCORES[minScore]))
end

local function step(i, n)
    return i % n + 1
end

-- Instance 1's skeleton as screen points, or none.
local function skeleton(analysis)
    local pts = {}
    if analysis:num_instances(SET) < 1 then
        return pts
    end
    for _, name in ipairs(PATH) do
        local k = analysis:point_index(SET, name)
        if k and analysis:point_score(SET, 1, k) >= MIN_POINT_SCORE then
            local sx, sy = cameraToScreen(analysis:point_x(SET, 1, k), analysis:point_y(SET, 1, k))
            pts[#pts + 1] = sx
            pts[#pts + 1] = sy
        end
    end
    if #pts < 4 then
        return {}
    end
    return pts
end

local function ids(analysis, indices)
    local t = {}
    for _, i in ipairs(indices) do t[#t + 1] = analysis:instance_id(SET, i) end
    return table.concat(t, " ")
end

function cue.init(outputBundle, stateBundle, pieceTime)
    models, process, minScore, lastPrint = 1, 1, 1, 0
    send(outputBundle, "movenet-test")
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source == "frame" then
        outputBundle:add("/gl/lua_shape/points", unpack(skeleton(analysis)))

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
            local all = {}
            for i = 1, n do all[#all + 1] = i end
            local nose = "no instance"
            local k = analysis:point_index(SET, "nose")
            if n >= 1 and k then
                nose = ("nose %.2f, %.2f (score %.2f)"):format(
                    analysis:point_x(SET, 1, k), analysis:point_y(SET, 1, k),
                    analysis:point_score(SET, 1, k))
            end
            printc("green", ("%s | %d instances, ids [%s] | %s"):format(SET, n, ids(analysis, all), nose))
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
    elseif key == "p" then
        process = step(process, #PROCESSES)
        send(outputBundle, "process")
    elseif key == "s" then
        minScore = step(minScore, #MIN_SCORES)
        send(outputBundle, "min_score")
    end
end

return cue
