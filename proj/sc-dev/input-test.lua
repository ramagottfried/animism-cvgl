-- input-test.lua
-- Scratch cue for the "key" / "mouse" event sources and the mouseX()/mouseY()
-- poll. No SC involvement -- it only prints, so it is safe to leave loaded.
--
-- Try any key except the reserved ones (1-9, =, -, r for cue nav; and the
-- cmd chords cmd+c/a/f/w/esc) -- those are eaten before a cue sees them, and
-- the reserved list is printed once at boot.

---@type cvgl.Cue
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "input-test: press keys / click; cursor polled once a second")
end

local lastPoll = 0
local lastTimerPoll = 0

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
            event:get("/mouse/x", 0), 
            event:get("/mouse/y", 0),
            event:get("/mouse/px", 0),
            event:get("/mouse/py", 0))
        )

    elseif source == "frame" then
        -- Position is polled, never pushed -- read it whenever you tick. Once a
        -- second here only to keep the console readable; a real cue would use
        -- the value every frame without printing it.
        if cueTime - lastPoll >= 1.0 then
            lastPoll = cueTime
            printc("dim", string.format("cursor %.3f, %.3f", mouseX(), mouseY()))
        end

    elseif source == "timer" then
        -- The "metro bang" read, and the one to copy for real mapping work.
        -- `event` is empty on a timer tick -- only a click carries /mouse/*, so
        -- reading those here would just print the defaults. Position comes from
        -- the poll instead, which is current no matter what woke the cue.
        --
        -- The timer runs at clock_rate (1000 Hz in this project), so a print on
        -- every tick is unreadable; throttle to taste. A cue *using* the value
        -- rather than printing it would drop the guard and read every tick.
        if cueTime - lastTimerPoll >= 0.01 then
            lastTimerPoll = cueTime
            local mx, my = mouseX(), mouseY()
            printc("yellow", string.format(
                "timer poll  norm(%.3f, %.3f)  ->  freq %.0f Hz, pan %.2f",
                mx, my,
                -- What the poll is actually for: map it to something.
                100 + mx * 4900,   -- x -> frequency
                my * 2 - 1))       -- y -> pan, -1..1
        end
    end
end

return cue
