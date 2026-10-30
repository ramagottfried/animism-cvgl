-- File: proj/svg-score-player/score.lua
--
-- Plays an svg-parse-to-data export through lib/SvgScore.lua. The cue decides
-- which score and which instrument definition plays each stave (ORCH); each
-- instrument decides what its own notation means -- docs/score-to-sound.md is
-- the design. `trace = true` below prints where every fact came from at each
-- onset.

for _, m in ipairs({ "lib.SvgScore", "instr.fl", "instr.cb", "instr.foo", "instr.held" }) do
    package.loaded[m] = nil -- dev: a saved instrument file reloads with the cue
end
local SvgScore = require("lib.SvgScore")

local ORCH = {
    fl  = require("instr.fl"),
    cb  = require("instr.cb"),
    foo = require("instr.foo"),
    mod = require("instr.held"), -- the same stave type as foo, held and driven per tick instead of baked
}

---@type cvgl.Cue
local cue = {}
local player

function cue.init(output)
    player = SvgScore.load("exported-score-sequence", { sidecar = "exported-score-info" })
        :player{ orch = ORCH, trace = true }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    if source == "timer" then player:tick(event, analysis, output, state, cueTime, pieceTime, source) end
end

function cue.close(output)
    if player then player:stop(output) end
end

return cue
