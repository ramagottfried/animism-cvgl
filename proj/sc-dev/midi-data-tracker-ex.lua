package.loaded["lib.sc"] = nil -- dev: reload with the cue
local sc_lib = require("lib.sc")
local lib = require("lib.utils")
local d = require("lib.sc.defs")
package.loaded["lib.DataTracker"] = nil -- dev: reload with the cue
local DataTracker = require("lib.DataTracker")

---@type cvgl.Cue
local cue = {}

function cue.init(output)
  printc("blue", "cue midi test")
end

-- One voice per gesture. The key includes the gesture count, so a gesture that starts
-- while the previous voice is still releasing gets its own chain (a key still in use is refused).
local function voiceKey(tr) return "voice/" .. tr.name .. "/" .. tr.gestureCount end
local function voiceFreq(v) return 110 * 2 ^ (v * 4) end   -- 0..1 -> 110..1760 Hz

-- EC4: spawn a voice on "start", retune it on "move", release it on "end".
local function voice(tr, phase, output)
  local key = voiceKey(tr)
  if phase == "start" then
    sc_lib.chain(output, { key = key, stages = {
      -- envelope written onto saw.amp; gate 0 (from release) fades it, then frees the whole chain
      d.envADSR("env", { gate = 1, attack = 0.02, release = 0.3,
                         doneAction = sc_lib.done.freeGroup }, { to = "saw.amp" }),
      d.sawtooth("saw", { freq = voiceFreq(tr.value), freqLag = 0.02 }, { to = "vol" }),
      d.send("vol", { amp = 0.1 }, { to = "pan" }),
      d.panStereo("pan", { pos = 0 }, { to = "mainPre" }),
    } })
  elseif phase == "move" then
    sc_lib.set(output, key, { freq = voiceFreq(tr.value) })
  else -- "end"
    sc_lib.release(output, key)
  end
end

-- One callback per bank, for every control: "start" and "move" fire on the MIDI event,
-- "end" fires in tick once `gap` seconds pass without one.
local function onGesture(tr, phase, output)
  if tr.bank.device == "Faderfox EC4" then voice(tr, phase, output) end

  if phase == "end" then
    -- `after`: time from the last event to this end; should be `gap` plus at most a tick
    print(string.format("%8.3f %-13s %-10s end   %.2fs  moved %+.3e  after %.3fs",
      tr.lastTick, tr.bank.device, tr.name, tr.time - tr.gestureStart, tr:gestureDelta(), tr.lastTick - tr.time))
  else
    print(string.format("%8.3f %-13s %-10s %-5s val %.3e  delta %+.3e  rate %+.3e/s",
      tr.time, tr.bank.device, tr.name, phase, tr.value, tr:delta(), tr.rate))
  end
end

local ec4 = DataTracker.Bank:newMidi("Faderfox EC4", { smooth = 0, onGesture = onGesture, gap = 0.2 })
local nanoK = DataTracker.Bank:newMidi("nanoKONTROL2", { smooth = 0, onGesture = onGesture, gap = 0.2 })

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  -- midi trackers
  ec4:update(event, cueTime, source, output)
  nanoK:update(event, cueTime, source, output)
end

-- A reload mid-gesture rebuilds the trackers, so that gesture's "end" never comes:
-- release any voice still held.
function cue.close(output)
  for _, tr in pairs(ec4.trackers) do
    if tr.active then sc_lib.release(output, voiceKey(tr)) end
  end
end

return cue
