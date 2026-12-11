local Sequence = require("lib.Sequence")

local cue = {}

-- A sequence of state changes. Each event is a table of OSC address -> value;
-- the event holds until the next one, so re-sending every tick is safe.
local my_seq = Sequence.times{
    [0.0] = { ["/gl/hull/color"] = {1, 0, 0, 1}, ["/gl/hull/width"] = 2.0 },     -- Red at start
    [1.0] = { ["/gl/hull/color"] = {0, 1, 0, 1}, ["/gl/hull/width"] = 5.0 },     -- Green at 1s, thicker
    [2.0] = { ["/gl/hull/color"] = {0, 0, 1, 1}, ["/gl/hull/width"] = 2.0 },     -- Blue at 2s, thinner
    [3.0] = { ["/gl/contour/enable"] = false },                               -- Disable contour
    [4.0] = { ["/gl/contour/enable"] = true, ["/gl/contour/color"] = {1, 1, 0, 1} }, -- Enable contour (Yellow)
}

-- A read needs no playhead object: my_seq:at(t) is the same for the same t.
-- `last` remembers the previous segment so the cue can tell when a new one arrives.
local last

function cue.init(outputBundle, stateBundle, pieceTime)
    print("Sequence Test Cue Initialized")

    outputBundle:set({
    ["/gl/lua_bezier/enable"] = 0,
    ["/cv/process"] = "basic",
    ["/cv/basic/gauss/sigma"] = 5,
    ["/cv/basic/thresh"] = 100,
    ["/gl/hull/filled/enable"] = 1,
    ["/gl/defect/line/enable"] = 1,
    ["/gl/defect/dot/enable"] = 1,
    ["/gl/layer/1/enable"] = 0,
    ["/gl/hull/enable"] = 1,
    ["/gl/minrect/enable"] = 1
    })
    last = nil
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)

    -- Only run the sequence logic on the timer or frame tick (avoid redundant checks on every MIDI event)
    if source == "timer" or source == "frame" then

        local seg = my_seq:at(cueTime)

        if seg then
            -- Send every payload key as an OSC message. Sequence metadata is
            -- "_"-prefixed, so it never collides with an OSC address here.
            for addr, val in pairs(seg) do
                if not Sequence.isMeta(addr) then
                    if type(val) == "table" then
                        output:add(addr, unpack(val))  -- unpack color {r,g,b,a}
                    elseif type(val) ~= "function" then
                        output:add(addr, val)
                    end
                end
            end

            -- A stepped read returns the sequence's own segment table, so a
            -- different table means a new segment became active.
            if not rawequal(seg, last) then
                print(string.format("[Seq] Time: %.2f", cueTime))
                last = seg
            end
        end
    end
end

return cue
