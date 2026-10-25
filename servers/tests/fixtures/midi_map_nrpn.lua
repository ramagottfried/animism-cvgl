return {
  [1] = {
    nrpn = {
      [1] = { type = "knob", name = "knob_7" },
      [130] = { type = "knob", name = "knob_14", bits = 14 }, -- MSB 1, LSB 2
    },
    rpn = {
      [0] = { type = "knob", name = "bend_range" },
    },
  },
  [2] = {
    cc = {
      [99] = { type = "fader", name = "fader_99" },
    },
  },
}
