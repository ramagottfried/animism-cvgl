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
--   a  the autotune, one node per stage (pitchQuantize.scd dev example 2):
--      a looping sample (bufPlayer) -> pitchTrack -> pitchQuantize, a sawChord
--      whose `freq` is MAPPED onto the quantized pitch, then the cross synth
--      and the vocoder, each reading TWO stages (`from = { voice, harm }`:
--      the first fills `in`, the second `in2`), each placed on `ambi` by its
--      own render stage.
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
                bufNum = sc:getSampleBufferIdByName("GazzillionEar"),
                loop = 1,
--                reTrigHz = 2,
            },
        },
        { name = "track", def = "pitchTrack", from = "voice" },
        {
            name = "quant", def = "pitchQuantize",
            from = "track",
            args = {
                baseMIDI = 57,
                degree = 10        -- scale steps; one octave = the scale length (4 by default)
            },
        },
        {
            name = "harm", def = "sawChord",
            from = false,
            map = { freq = "quant" },
            args = {
                amp = 1,
                freqLag = 0.0,
                intervals = { 0, 3, 7, 10 },   -- semitones above freq, one per voice (/n_setn)
            },
        },
        { name = "xsynth", def = "weightedCrossSynth", from = { "voice", "harm" }, args = { amp = 1.5 } },
        { name = "vocoder", def = "moogVocoder", from = { "voice", "harm" }, args = { amp = 0.5 } },
        { def = "renderHoa3", from = "xsynth", to = "ambi", args = { pos = -45 } },
        { def = "renderHoa3", from = "vocoder", to = "ambi", args = { pos = 45 } },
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
    toggle(output, "autoTuneEx", autoTune)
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
