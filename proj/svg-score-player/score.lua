-- File: proj/svg-score-player/score.lua
--
-- Plays an svg-parse-to-data export through lib/SvgScore.lua. The cue holds
-- the three decisions -- which score, which instrument is which synth, what
-- the drawn dynamics mean -- and the library resolves and spawns the rest.
-- docs/score-to-sound.md is the design; `trace = true` below prints where
-- every param came from at each onset.

package.loaded["lib.SvgScore"] = nil -- force reload for dev
local SvgScore = require("lib.SvgScore")

---@type cvgl.Cue
local cue = {}

-- instrument -> synth. The score names the instrument; this decides what it IS.
-- `curves` aliases this page's pre-convention curve names to synth args (a
-- curve drawn as `lpFreq~` would need no entry). `args` are plain extra spawn
-- args -- sinewave reads `freq` as MIDI only with freq_mode = 1.
local ORCH = {
    fl  = { def = "sinewave",   args = { freq_mode = 1 }, send = { encoded = 1.0, reverb = 0.2 }, curves = { breath = "lpFreq" } },
    cb  = { def = "sinewave",   args = { freq_mode = 1 }, send = { encoded = 1.0, reverb = 0.1 } },
    foo = { def = "noiseSynth", send = { encoded = 1.0 }, curves = { env = "lpFreq" }, amp = 0.6 },
    mod = { def = "noiseSynth", send = { encoded = 1.0 }, curves = { env = "lpFreq" }, amp = 0.6 },
}

-- what the drawn dynamics mean, for these synths. "subp" is the export's
-- flush-joined spelling of the authored "sub p".
local DYN = { ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0 }

local player

function cue.init(output)
    player = SvgScore.load("exported-score"):player{ orch = ORCH, dyn = DYN, trace = true }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    if source == "timer" then player:tick(output, cueTime, analysis) end
end

function cue.close(output)
    if player then player:stop(output) end
end

return cue
