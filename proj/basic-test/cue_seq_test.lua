local Sequencer = require("lib.Sequencer")

local cue = {}

-- A sequence of state changes. Each event is a table of OSC address -> value;
-- the event holds until the next one, so re-sending every tick is safe.
local my_seq = Sequencer:new({
    times = {
        [0.0] = { ["/hull/color"] = {1, 0, 0, 1}, ["/hull/width"] = 2.0 },     -- Red at start
        [1.0] = { ["/hull/color"] = {0, 1, 0, 1}, ["/hull/width"] = 5.0 },     -- Green at 1s, thicker
        [2.0] = { ["/hull/color"] = {0, 0, 1, 1}, ["/hull/width"] = 2.0 },     -- Blue at 2s, thinner
        [3.0] = { ["/contour/enable"] = false },                               -- Disable contour
        [4.0] = { ["/contour/enable"] = true, ["/contour/color"] = {1, 1, 0, 1} }, -- Enable contour (Yellow)
    }
})

-- The playhead. Holds its own position, so this cue could run several readers
-- over the same sequence without them interfering.
local play = my_seq:cursor()

function cue.init(outputBundle, stateBundle, pieceTime)
    print("Sequencer Test Cue Initialized")

    outputBundle:set({
        ["/lua_bezier/enable"] = 0,
        ["/use/preprocess"] = "basic",
        ["/gauss/sigma"] = 5,
        ["/threshold"] = 100,
        ["/mask/enable"] = 0,
        ["/hull/enable"] = 1,
        ["/minrect/enable"] = 1
    })
    play:reset()
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)

    -- Only run the sequencer logic on the timer or frame tick (avoid redundant checks on every MIDI event)
    if source == "timer" or source == "frame" then

        local result = play:at(cueTime)

        if result then
            -- Send every payload key as an OSC message. Sequencer metadata is
            -- "_"-prefixed, so it never collides with an OSC address here.
            for addr, val in pairs(result.event) do
                if not Sequencer.isMeta(addr) then
                    if type(val) == "table" then
                        output:add(addr, unpack(val))  -- unpack color {r,g,b,a}
                    elseif type(val) ~= "function" then
                        output:add(addr, val)
                    end
                end
            end

            -- `changed` is true only on the tick a new event became active.
            if result.changed then
                print(string.format("[Seq] Time: %.2f | Idx: %d", cueTime, result.idx))
            end
        end
    end
end

return cue
