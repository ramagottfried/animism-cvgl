
package.loaded["lib.sc"] = nil -- dev: reload with the cue
local sc_lib = require("lib.sc")

---@type cvgl.Cue
local cue = {}

local synth_keys = {}
local synth_ids = {}

local chan = 0

function cue.init(output)
  local p = sc_lib.patch()
  local key = "speakerTester"

  local noise = p.pinkNoise{ }
  local chanSelect = p.chanSelect("setChan", noise, { ch = chan })
  local _, stageIds = sc_lib.chain(output, { key = key, stages = p:stages(chanSelect, "mainPre") })
  table.insert(synth_keys, key)
  synth_ids[key] = stageIds or {}
  print("lib version 2, testing channel: " .. chan)
  print("n key to move to next channel")
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  if source == "key" and event:get("/key/state", 0) == 1 then
    local key = event:get("/key/name", "?")
    if key == "n" then
      chan = (chan + 1) % sc_lib.chans_of("mainPre")
      print("testing channel: " .. chan)
      sc_lib.set(output, synth_ids["speakerTester"].setChan, { ch = chan } )
    end
  end
end

function cue.close(output)
  for _, key in ipairs(synth_keys) do
    local id = sc:persistentID(key, false)
    if id and id >= 0 then sc_lib.release(output, key, 2) end
  end
end

return cue
