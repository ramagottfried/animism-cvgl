-- keyboard_map.lua
-- Maps keyboard keys to actions
-- Note: Number keys can be specified as numbers (1, 2, 3) or strings ("1", "2", "3")

return {
  -- Number keys for direct cue selection
  [1] = { action = "cue", value = 1 },
  [2] = { action = "cue", value = 2 },
  [3] = { action = "cue", value = 3 },
  [4] = { action = "cue", value = 4 },
  [5] = { action = "cue", value = 5 },
  [6] = { action = "cue", value = 6 },
  [7] = { action = "cue", value = 7 },
  [8] = { action = "cue", value = 8 },
  [9] = { action = "cue", value = 9 },

  -- Navigation
  ["="] = { action = "cue_next" },  -- + key (same key as = without shift)
  ["-"] = { action = "cue_prev" },  -- - key
  
  -- Utilities
  r = { action = "reload_cue" },
}
