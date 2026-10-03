-- File: proj/svg-score-player/chains.lua
--
-- Two chain setups to copy from, one per key. Each key toggles: the chain is
-- KEYED, so a second press frees its group (both stages at once).
--
--   g  granubuf. granubuf does not place itself: it reads per-grain gains on
--      its input, written by a `gainsHoa3` stage (an order-3 encode of a unit
--      signal, `pos` in degrees). Its output is the 16 harmonics, so it writes
--      straight onto `ambi` with no render stage.
--
--   a  autoTune. A looping sample (bufPlayer) through the one-def autoTune --
--      pitchTrack -> pitchQuantize -> sawChord, then cross synth + vocoder of
--      the voice against that chord -- placed on `ambi` by a render stage.
--      The separate-node version (pitchQuantize.scd dev example 2) cannot be
--      a chain yet: the cross synth and the vocoder read TWO stages, and a
--      chain stage has one `from`.
--
-- Both are plain controls with no driver, so the chains live until killed.
package.loaded["lib.sc"] = nil -- dev: reload with the cue
local sc_lib = require("lib.sc")

---@type cvgl.Cue
local cue = {}

local function granubuf(output)
    return sc_lib.chain(output, { key = "granuEx", stages = {
        {
            name = "pan", def = "gainsHoa3",
            from = false,
            args = { pos = 45 },
        },
        {
            name = "src", def = "granubuf",
            from = "pan",
            to = "ambi",
            args = {
                buf = sc:getSampleBufferIdByName("cowbell"),
                trigRate = 0.05,   -- seconds between grains
                overlap = 4,       -- grain length = overlap * trigRate
                rate = 0.5,
                pos = 0.1,         -- 0..1 into the buffer
                amp = 0.5,
            },
        },
    } })
end

local function autoTune(output)
    return sc_lib.chain(output, { key = "autoTuneEx", stages = {
        {
            name = "voice", def = "bufPlayer",
            from = false,
            args = {
                bufNum = sc:getSampleBufferIdByName("hightom"),
                loop = 1,
                reTrigHz = 2,
            },
        },
        {
            name = "tune", def = "autoTune",
            from = "voice",
            args = {
                baseMIDI = 59,
                degree = 0,        -- scale steps; one octave = the scale length (4 by default)
                harmAmp = 0.3,
                xsynthAmp = 1,
                vocoderAmp = 1,
            },
        },
        {
            def = "renderHoa3",
            from = "tune",
            to = "ambi",
            args = { pos = -45 },
        },
    } })
end

local function toggle(output, key, spawn)
    local id = sc:persistentID(key, false)
    if id and id >= 0 then
        sc_lib.kill(output, key)
        printc("dim", key .. " off")
    else
        spawn(output)
        printc("green", key .. " on")
    end
end

function cue.init(output)
    printc("green", "chains: g = granubuf, a = autoTune (each key toggles)")
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    if source == "key" and event:get("/key/state", 0) == 1 then
        local key = event:get("/key/name", "?")
        if key == "g" then toggle(output, "granuEx", granubuf) end
        if key == "a" then toggle(output, "autoTuneEx", autoTune) end
    end
end

function cue.close(output)
    for _, key in ipairs({ "granuEx", "autoTuneEx" }) do
        local id = sc:persistentID(key, false)
        if id and id >= 0 then sc_lib.kill(output, key) end
    end
end

return cue
