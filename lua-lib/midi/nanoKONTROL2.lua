-- nanoKONTROL2.lua
-- MIDI mapping for Korg nanoKONTROL2

return {
  -- Channel 1
  [1] = {
    cc = {
      -- Faders (0-7)
      [0] = { type = "fader", name = "fader_1" },
      [1] = { type = "fader", name = "fader_2" },
      [2] = { type = "fader", name = "fader_3" },
      [3] = { type = "fader", name = "fader_4" },
      [4] = { type = "fader", name = "fader_5" },
      [5] = { type = "fader", name = "fader_6" },
      [6] = { type = "fader", name = "fader_7" },
      [7] = { type = "fader", name = "fader_8" },

      -- Knobs (16-23)
      [16] = { type = "knob", name = "knob_1" },
      [17] = { type = "knob", name = "knob_2" },
      [18] = { type = "knob", name = "knob_3" },
      [19] = { type = "knob", name = "knob_4" },
      [20] = { type = "knob", name = "knob_5" },
      [21] = { type = "knob", name = "knob_6" },
      [22] = { type = "knob", name = "knob_7" },
      [23] = { type = "knob", name = "knob_8" },

      -- Transport buttons
      [43] = { type = "button", name = "prev", action = "/cue -1" },
      [44] = { type = "button", name = "next", action = "/cue +1" },
      [41] = { type = "button", name = "play" },
      [42] = { type = "button", name = "stop" },
      [45] = { type = "button", name = "record" },

      -- Solo buttons (32-39)
      [32] = { type = "button", name = "solo_1" },
      [33] = { type = "button", name = "solo_2" },
      [34] = { type = "button", name = "solo_3" },
      [35] = { type = "button", name = "solo_4" },
      [36] = { type = "button", name = "solo_5" },
      [37] = { type = "button", name = "solo_6" },
      [38] = { type = "button", name = "solo_7" },
      [39] = { type = "button", name = "solo_8" },

      -- Mute buttons (48-55)
      [48] = { type = "button", name = "mute_1" },
      [49] = { type = "button", name = "mute_2" },
      [50] = { type = "button", name = "mute_3" },
      [51] = { type = "button", name = "mute_4" },
      [52] = { type = "button", name = "mute_5" },
      [53] = { type = "button", name = "mute_6" },
      [54] = { type = "button", name = "mute_7" },
      [55] = { type = "button", name = "mute_8" },

      -- Record buttons (64-71)
      [64] = { type = "button", name = "rec_1" },
      [65] = { type = "button", name = "rec_2" },
      [66] = { type = "button", name = "rec_3" },
      [67] = { type = "button", name = "rec_4" },
      [68] = { type = "button", name = "rec_5" },
      [69] = { type = "button", name = "rec_6" },
      [70] = { type = "button", name = "rec_7" },
      [71] = { type = "button", name = "rec_8" },
    }
  }
}
