-- File: cues/set-cue-order.lua
-- Defines the order of all available cues for the piece.

return {
    --"test_cue", -- Cue 1: A minimal cue for baseline performance testing.
    "cue_1",     -- Cue 1: The full, complex cue with dynamic drawing.
    "cue_2",    -- Cue 2: Controls only the C++ auto-drawables.
    "cue_3",    -- Cue 3: Sequencer test
    "cue_seq_test", -- Cue 3: Sequencer test
    "test_init_close_a", -- Cue 4: Test init/close with preprocess 0
    "test_init_close_b", -- Cue 5: Test init/close with preprocess 2 (canny)
}
