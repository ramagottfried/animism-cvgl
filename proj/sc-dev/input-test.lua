-- input-test.lua
-- Scratch cue for the "key" / "mouse" event sources and the mouseX()/mouseY()
-- poll. No SC involvement -- it only prints, so it is safe to leave loaded.
--
-- Try any key except the reserved ones (1-9, =, -, r for cue nav; C, Cmd+A, F,
-- W, Esc for the window) -- those are eaten before a cue ever sees them, and
-- the reserved list is printed once at boot.

---@type cvgl.Cue
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "input-test: press keys / click; cursor polled once a second")
end

local lastPoll = 0

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)

    if source == "key" then
        -- Reserved keys never arrive here, so no filtering is needed.
        printc("cyan", string.format(
            "key %s (code %d) %s  mods: shift=%d ctrl=%d alt=%d cmd=%d",
            event:get("/key/name", "?"),
            event:get("/key/code", -1),
            event:get("/key/state", 0) == 1 and "press" or "release",
            event:get("/key/shift", 0),
            event:get("/key/ctrl", 0),
            event:get("/key/alt", 0),
            event:get("/key/cmd", 0)))

    elseif source == "mouse" then
        printc("magenta", string.format(
            "mouse %s %s  norm(%.3f, %.3f)  px(%.0f, %.0f)",
            event:get("/mouse/name", "?"),
            event:get("/mouse/state", 0) == 1 and "press" or "release",
            event:get("/mouse/x", 0), event:get("/mouse/y", 0),
            event:get("/mouse/px", 0), event:get("/mouse/py", 0)))

    elseif source == "frame" then
        -- Position is polled, never pushed -- read it whenever you tick. Once a
        -- second here only to keep the console readable; a real cue would use
        -- the value every frame without printing it.
        if cueTime - lastPoll >= 1.0 then
            lastPoll = cueTime
            printc("dim", string.format("cursor %.3f, %.3f", mouseX(), mouseY()))
        end
    end
end

return cue
