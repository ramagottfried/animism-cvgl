-- File: proj/svg-score-player/chains.lua
--
-- Two chain setups to copy from, one per key. Each key toggles: the chain is
-- KEYED, so a second press frees its group (both stages at once).
--
--   g  granubuf. granubuf does not place itself: it reads per-grain gains on
--      its input, written by a `renderHoa3` stage (gainsMode = 1) (an order-3 encode of a unit
--      signal, `pos` in degrees). Its output is the 16 harmonics, so it writes
--      straight onto `ambi` with no render stage.
--
--   a  the autotune, one node per stage (pitchQuantize.scd dev example 2):
--      a looping sample (bufPlayer) -> pitchTrack -> pitchQuantizeBuf, which
--      writes a chord on the quantized note into a buffer; three bufTaps read one
--      note each (`to = "saw1.freq"` MAPS a tap onto a voice's `freq`), and the
--      three voices are summed onto one named bus, `{ bus = "harm" }`, whose `to`
--      feeds the second input (`in2`) of the cross synth and the vocoder. Those
--      two also get `voice` on their `in` (voice's `to` lists them), and each is
--      placed on `ambi` by its own render stage. Every connection is declared by
--      the WRITER: a stage's `to` names who reads it.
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
            name = "pan", def = "renderHoa3",
            to = "src",
            args = { pos = 45, gainsMode = 1 },
        },
        {
            name = "src", def = "granubuf",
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
    local scale = { 0, 2.04, 3.86, 4.98, 7.02, 9, 10.88 }   -- semitones above baseMIDI
    local chord = { 0, 2, 4 }       -- scale degrees from the sung note, one per tap
    return sc_lib.chain(output, { key = "autoTuneEx", stages = {
        {
            name = "voice", def = "bufPlayer",
            to = { "track", "xsynth", "vocoder", "directOut"},
            args = {
                bufNum = sc:getSampleBufferIdByName("GazzillionEar"), --bsn_tele_44, GazzillionEar
                loop = 1,
--                reTrigHz = 2,
            },
        },
        { name = "directOut", def = "send1", to = "xpan", args = { amp = 0.0 } },
        { name = "track", def = "pitchTrack", to = "quant" },
        {
            name = "quant", def = "pitchQuantizeBuf",
            to = { "tap1", "tap2", "tap3" },
            args = {
                baseMIDI = 45,
                shift = 0,       -- semitones added to the sung pitch before it is quantized to the scale
                inBuf = tbl.concat(scale, chord),
                scaleLen = #scale,
                chordLen = #chord,
                -- where the chord's notes are written, in Hz, every block. A table
                -- claims a pooled buffer, like envBuf; its contents are filler.
                notesBuf = { 0 },
            },
        },
        -- Three taps, each reading ONE note of quant's notesBuf: quant's output is
        -- that buffer's number, so quant's `to` listing the tap is all a tap needs. `index` is
        -- which chord note (0 = the first degree); fractional glides between them.
        { name = "tap1", def = "bufTap", to = "saw1.freq", args = { index = 0 } },
        { name = "tap2", def = "bufTap", to = "saw2.freq", args = { index = 1 } },
        { name = "tap3", def = "bufTap", to = "saw3.freq", args = { index = 2 } },
        -- Three voices, one note each, `freq` MAPPED onto its tap (the tap's
        -- `to = "sawN.freq"`). Any def with a `freq` will do. All three have
        -- `to = "harm"`, a named chain bus: they sum onto it, and no stage owns it.
        -- Its own `to` (the `{ bus = "harm" }` entry below) feeds the second input
        -- of the cross synth and the vocoder.
        { name = "saw1", def = "sawtooth", to = "harm", args = { amp = 1, freqLag = 0.01 },},
        { name = "saw2", def = "sawtooth", to = "harm", args = { amp = 1 } },
        { name = "saw3", def = "sawtooth", to = "harm", args = { amp = 0.5 } },
        { bus = "harm", to = { "xsynth.in2", "vocoder.in2" } },
        { name = "xsynth", def = "fftCrossSynth", to = "xpan", args = { amp = 1 } },
        { name = "vocoder", def = "moogVocoder", to = "vpan", args = { amp = 0.5 } },
        { name = "xpan", def = "renderHoa3", to = "ambi", args = { pos = -45 } },
        { name = "vpan", def = "renderHoa3", to = "ambi", args = { pos = 45 } },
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
