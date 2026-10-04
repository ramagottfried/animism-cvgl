-- File: seq-toxy-test.lua
--
-- Demonstrates docs/sc-sequencing-plan.md item 5: Sequencer:toXY bridges a
-- Lua-side Sequencer (built and reshaped with its own combinators) straight
-- into an SC phrase envelope via sc_lib.param -- no hand-written x/y arrays,
-- no converter glue.
--
-- One Sequencer, two fields (henonFreq, amp) sampled off the SAME timeline,
-- so the amp envelope and the pitch envelope stay in sync by construction.
-- Each keypress regenerates the envelope fresh -- per-trigger variation lives
-- in Lua (item 4's decision), not inside toXY, which only ever samples one
-- static cycle.

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

package.loaded["lib.Sequencer"] = nil 
local Sequencer = require("lib.Sequencer")

---@type cvgl.Cue
local cue = {}

-- A short phrase, as MIDI note numbers (henon_freq_mode = 1 below reads
-- henonFreq through .midicps) with a hand-shaped amp envelope per note.
local baseSeq = Sequencer.fromSteps(0.15, {
    { henonFreq = 48, amp = 0.9 },
    { henonFreq = 55, amp = 0.5 },
    { henonFreq = 127, amp = 0.8 },
    { henonFreq = 63, amp = 0.4 },
    { henonFreq = 67, amp = 0.7 },
    { henonFreq = 58, amp = 0.3 },
})

local baseSineSeq = Sequencer.fromSteps(0.25, {
    { midi = 48 },
    { midi = 55 },
    { midi = 127 },
    { midi = 63 },
    { midi = 67 },
    { midi = 58 },
})


local timePitchSeq = Sequencer:new({
    times = {
        [0.0] = { midi = 48 },
        [1.0] = { midi = 55 },
        [3.0] = { midi = 63 },
        [4.0] = { midi = 67 },
        [5.0] = { midi = 58 },
        [5.5] = { midi = 127 },
        [6.0] = { midi = 127 }, -- without interp need end point
    }
})

timePitchSeq:init()



-- Swing: push every other step later. A combinator applied once, ahead of
-- time -- this is the "compose a phrase" half of the bridge.
local swungSeq = baseSineSeq:mapTimes(function(t, ev, i)
    return (i % 2 == 0) and t + (0.25 / 3) or t
end)

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "seq-toxy-test: press 'v' to play a phrase (alternates forward/reverse)")
end

local playReversed = false

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source == "key" and event:get("/key/state", 0) == 1 then
        local key = event:get("/key/name", "?")
        if key == "v" then
            -- Regenerate per trigger: alternate the same composed phrase
            -- forward and reversed, then re-sample fresh each time.
            local seq = baseSeq

            -- noiseSynth is a mono source now: placement and the reverb send are
            -- chain stages. The driver's dur ends the phrase and, with it, the group;
            -- freeGroup on the source does the same for a released gate.
            local phrase_event = { stages = {
                { name = "drv", def = "phraseDriver", args = { dur = seq:duration() } },
                -- sc_lib.param takes toXY's {x=, y=} table directly --
                -- this IS the bridge, not a call into a converter.
                { name = "henonP", def = "phrase", inputs = "drv",
                  args = { val = sc_lib.param(seq:toXY("henonFreq")) } },
                { name = "ampP", def = "phrase", inputs = "drv",
                  args = { val = sc_lib.param(seq:toXY("amp")) } },
                -- MIDI-note range, not Hz -- the body runs this through
                -- .midicps unconditionally (noiseSynth.scd), same units
                -- noise-test.lua's own lpFreq envelope uses.
                { name = "lpP", def = "phrase", inputs = "drv",
                  args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {96, 55} } } },
                { name = "src", def = "noiseSynth", inputs = false,
                  map = { henonFreq = "henonP", amp = "ampP", lpFreq = "lpP" },
                  args = {
                    -- Constant off: downSamp = 0 bypasses the downsampler.
                    downSamp = 0,
                    henon_freq_mode = 1, -- henonFreq read as MIDI notes (.midicps)
                    doneAction = sc_lib.done.freeGroup,
                } },
                { def = "renderHoa3", to = "ambi", inputs = "src", args = { pos = 0 } },
                { def = "sendDup2", inputs = "src", to = "reverbSend", args = { amp = 0.2 } },
            } }
            sc_lib.chain(outputBundle, phrase_event)
        end

        if key == "x" then
            -- Regenerate per trigger: alternate the same composed phrase
            -- forward and reversed, then re-sample fresh each time.
--            local seq = playReversed and swungSeq:reverse() or swungSeq
            --playReversed = not playReversed

            local seq = timePitchSeq

            -- sine is raw mono: placement (pos 0, the old pan) and the
            -- reverb send are chain stages.
            local phrase_event = { stages = {
                { name = "drv", def = "phraseDriver", args = { dur = 1 } },
                { name = "freqP", def = "phrase", inputs = "drv",
                  args = { val = sc_lib.param(seq:toXY("midi"), {interp = 0}) } },
                { name = "src", def = "sine", inputs = false,
                  map = { freq = "freqP" },
                  args = {
                    freq_mode = 1, -- midi
                    amp = 0.5,
                    doneAction = sc_lib.done.freeGroup,   -- a released gate frees its render/send stages too
                } },
                { def = "renderHoa3", to = "ambi", inputs = "src", args = { pos = 0 } },
                { def = "sendDup2", inputs = "src", to = "reverbSend", args = { amp = 0.2 } },
            } }
            sc_lib.chain(outputBundle, phrase_event)
            --sc_lib.describe(phrase_event)
        end
    end
end

return cue
