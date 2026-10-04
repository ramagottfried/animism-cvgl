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
--      a looping sample (bufPlayer) -> pitchTrack -> pitchQuantizeBuf, which
--      writes a chord on the quantized note into a buffer; three bufTaps read one
--      note each, and three voices' `freq`s are MAPPED onto them, summed
--      onto one chain bus (`to = "harm"`), then the cross synth
--      and the vocoder, each reading a stage and that bus (`inputs = { voice, harm }`:
--      the first fills `in`, the second `in2`), each placed on `ambi` by its
--      own render stage.
--
-- Both are plain controls with no driver, so the chains live until killed.
package.loaded["lib.sc"] = nil -- dev: reload with the cue
local sc_lib = require("lib.sc")
local tbl = require("lib.table")

---@type cvgl.Cue
local cue = {}

local function granubuf(output)
    return sc_lib.chain(output, { key = "granuEx", stages = {
        {
            name = "pan", def = "gainsHoa3",
            inputs = false,
            args = { pos = 45 },
        },
        {
            name = "src", def = "granubuf",
            inputs = "pan",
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
    local scale = { 0, 2, 4 }   -- semitones above baseMIDI
    local chord = { 0, 1, 3 }       -- scale degrees from the sung note, one per tap
    return sc_lib.chain(output, { key = "autoTuneEx", stages = {
        {
            name = "voice", def = "bufPlayer",
            inputs = false,
            args = {
                bufNum = sc:getSampleBufferIdByName("GazzillionEar"),
                loop = 1,
--                reTrigHz = 2,
            },
        },
        { name = "track", def = "pitchTrack", inputs = "voice" },
        {
            name = "quant", def = "pitchQuantizeBuf",
            inputs = "track",
            args = {
                baseMIDI = 57,
                shift = 0,       -- scale steps added to every chord note; one octave = scaleLen
                inBuf = tbl.concat(scale, chord),
                scaleLen = #scale,
                chordLen = #chord,
                -- where the chord's notes are written, in Hz, every block. A table
                -- claims a pooled buffer, like envBuf; its contents are filler.
                notesBuf = { 0 },
            },
        },
        -- Three taps, each reading ONE note of quant's notesBuf: quant's output is
        -- that buffer's number, so `inputs = "quant"` is all a tap needs. `index` is
        -- which chord note (0 = the first degree); fractional glides between them.
        { name = "tap1", def = "bufTap", inputs = "quant", args = { index = 0 } },
        { name = "tap2", def = "bufTap", inputs = "quant", args = { index = 1 } },
        { name = "tap3", def = "bufTap", inputs = "quant", args = { index = 2 } },
        -- Three voices, one note each, `freq` MAPPED onto its tap. Any def with a
        -- `freq` will do. All three have `to = "harm"`, a chain bus: it is made
        -- implicitly, they sum onto it, and no stage owns it. The cross synth and
        -- the vocoder read it as `harm` in their `inputs`.
        { name = "saw1", def = "sawtooth", inputs = false, to = "harm", map = { freq = "tap1" }, args = { amp = 1, freqLag = 0.0 },},
        { name = "saw2", def = "sawtooth", inputs = false, to = "harm", map = { freq = "tap2" }, args = { amp = 0.5 } },
        { name = "saw3", def = "sawtooth", inputs = false, to = "harm", map = { freq = "tap3" }, args = { amp = 0.25 } },
        
        { name = "xsynth", def = "weightedCrossSynth", inputs = { "voice", "harm" }, args = { amp = 0.6 } },
        { name = "vocoder", def = "moogVocoder", inputs = { "voice", "harm" }, args = { amp = 0.5 } },
        { def = "renderHoa3", inputs = "xsynth", to = "ambi", args = { pos = -45 } },
        { def = "renderHoa3", inputs = "vocoder", to = "ambi", args = { pos = 45 } },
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
