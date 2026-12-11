local Sequence = require("lib.Sequence")
local sc_lib = require("lib.sc")
local lib = require("lib.utils")

local cue = {}

-- A rhythmic pattern. Sequence.steps lays entries out end to end: each advances by
-- its own _dur, falling back to `step`. So the grid is even here, but a note
-- can take its own time (see the dotted note below) and a bare number is a rest.
local step = 0.1
local pattern = Sequence.steps(step, {
    { note = 60, amp = 0.5 },
    { note = 60, amp = 0.2 },
    { note = 64, amp = 0.3 },
    { note = 60, amp = 0.2 },
    { note = 67, amp = 0.4, _dur = step * 1.5 },  -- dotted: holds 1.5 steps
    { note = 60, amp = 0.2 },
    { note = 64, amp = 0.3 },
    { note = 72, amp = 0.2 },
})

-- The tracker reports each step as it starts (`state == 1`), exactly once.
-- `loop` wraps time at the pattern's duration; the cue passes growing time.
local play = pattern:set{ loop = true }:tracker{}

function cue.init(outputBundle, stateBundle, pieceTime)
    print("Sequence Test Cue Initialized (Cue 3).")
    play:reset()
    outputBundle:set({
        ["/gl/hull/enable"] = 1,
        ["/gl/hull/filled/enable"] = 1,
        ["/gl/minrect/enable"] = 1,
        ["/gl/defect/line/enable"] = 1,
        ["/gl/defect/dot/enable"] = 1,
        ["/gl/layer/1/enable"] = 1,
        ["/gl/layer/1/color"] = {0, 1, 1, 0.3}, -- Cyan
        ["/gl/layer/1/invert"] = 0
    })
end


function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)

    if source == "timer" then
        for _, e in ipairs(play:at(cueTime)) do
            if e.state == 1 then
                local evt = e.data
                local n = evt.note

                -- sc_lib.spawn handles node ID, janitor registration, and buffers:
                -- table-valued args are written to pooled buffers and passed to the
                -- synth as buffer numbers, which avoids the async /b_alloc race that
                -- allocating per-note ran into.
                sc_lib.spawn(outputBundle, {
                    def = "envSynth",
                    duration = 300,  -- janitor backstop in ms; envSynth has doneAction:2
                    args = {
                        valBuf    = { lib.mtof(n), lib.mtof(n + 2), lib.mtof(n + 4), lib.mtof(n + 5) },
                        durBuf    = { 0.1, 0.01, 0.01, 0.01 },
                        interpBuf = { 0, 0, 0, 0 },
                        len       = 1,
                    },
                })

                -- Visual feedback (immediate)
                outputBundle:add("/gl/layer/1/color", 0, 1, 1, evt.amp + 0.2)
            end
        end
    end
end

return cue
