-- faderFoxEC4.lua
-- MIDI mapping for faderFoxEC4 (encoders in NRPN mode, parameters 0-15, 14-bit)

return {
  -- Channel 1
  [1] = {
    nrpn = {
      [0] = { type = "knob", name = "knob_1", bits = 14 },
      [1] = { type = "knob", name = "knob_2", bits = 14 },
      [2] = { type = "knob", name = "knob_3", bits = 14 },
      [3] = { type = "knob", name = "knob_4", bits = 14 },
      [4] = { type = "knob", name = "knob_5", bits = 14 },
      [5] = { type = "knob", name = "knob_6", bits = 14 },
      [6] = { type = "knob", name = "knob_7", bits = 14 },
      [7] = { type = "knob", name = "knob_8", bits = 14 },
      [8] = { type = "knob", name = "knob_9", bits = 14 },
      [9] = { type = "knob", name = "knob_10", bits = 14 },
      [10] = { type = "knob", name = "knob_11", bits = 14 },
      [11] = { type = "knob", name = "knob_12", bits = 14 },
      [12] = { type = "knob", name = "knob_13", bits = 14 },
      [13] = { type = "knob", name = "knob_14", bits = 14 },
      [14] = { type = "knob", name = "knob_15", bits = 14 },
      [15] = { type = "knob", name = "knob_16", bits = 14 },
    }
  }
}
