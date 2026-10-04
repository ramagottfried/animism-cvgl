local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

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
                -- its render stage); doneAction freeGroup does the same on a release.
                local noise_event = { stages = {
                    { name = "drv", def = "phraseDriver", args = { dur = 1 } },
                    { name = "ampP", def = "phrase", inputs = "drv",
                      args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 0.0} } } },
                    { name = "henonP", def = "phrase", inputs = "drv",
                      args = { val = sc_lib.param{ x = {0.0, 0.1, 0.5}, y = {200.0, 30.0, 127.0} } } },
                    { name = "lpP", def = "phrase", inputs = "drv",
                      args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {127.0, 50.0} } } },
                    { name = "src", def = "noiseSynth", inputs = false,
                      map = { amp = "ampP", henonFreq = "henonP", lpFreq = "lpP" },
                      args = {
                        downSamp = 10000,
                        henon_freq_mode = 1,
                        doneAction = sc_lib.done.freeGroup,
                    } },
                    { def = "renderHoa3", to = "ambi", inputs = "src", args = { pos = 0 } },
                    { def = "sendDup2", inputs = "src", to = "reverbSend", args = { amp = 0.2 } },
                } }
                sc_lib.chain(outputBundle, noise_event)
            end

    end
end

return cue
