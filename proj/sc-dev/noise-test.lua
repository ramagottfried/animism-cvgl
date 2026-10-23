local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
local d = require("lib.sc.defs")

---@type cvgl.Cue
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "mouse to noise test")
end

local lastPoll = 0
local lastTimerPoll = 0

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)

    if source == "timer" then
        if cueTime - lastTimerPoll >= 0.01 then
            lastTimerPoll = cueTime
            local mx, my = mouseX(), mouseY()

        end
    elseif source == "key" and event:get("/key/state", 0) == 1 then
            local key = event:get("/key/name", "?")
            if key == "x" then
                -- ok this is fine,
                -- but toggling over to the gl window to press the button is annoying
                -- better to use a midi controller for this or automate the call with a timer
                -- for testing.
                -- noiseSynth writes raw mono and nothing else: placement and the
                -- reverb send are chain stages. The driver's dur ends the chain (and
                -- its render stage).
                local noise_event = { stages = {
                    d.phraseDriver("drv", { dur = 1 }, { to = { "ampP", "henonP", "lpP" } }),
                    d.phrase("ampP", { val = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 0.0} } }, { to = "src.amp" }),
                    -- MIDI notes; henonFreq is Hz, hence the mtof stage
                    d.phrase("henonP", { val = sc_lib.param{ x = {0.0, 0.1, 0.5}, y = {200.0, 30.0, 127.0} } }, { to = "henonMtof" }),
                    d.mtof("henonMtof", {}, { to = "src.henonFreq" }),
                    d.phrase("lpP", { val = sc_lib.param{ x = {0.0, 1.0}, y = {127.0, 50.0} } }, { to = "src.lpFreq" }),
                    d.noiseSynth("src", {
                        downSamp = 10000,
                    }, { to = { "rend", "wet" } }),
                    d.renderHoa3("rend", { pos = 0 }, { to = "ambi" }),
                    d.sendDup2("wet", { amp = 0.2 }, { to = "reverbSend" }),
                } }
                sc_lib.chain(outputBundle, noise_event)
            end

    end
end

return cue
