local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    -- This cue has no special one-time setup.
    print("Minimal Test Cue Initialized.")
end

--- update() is called every frame.
function cue.update(analysis, outputBundle, stateBundle, draw_bundle, cueTime, pieceTime)

    -- OSC logic for audio server (can be commented out if not needed for testing)
    local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
    outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

    local num_contours = analysis:get_num_contours()

    -- --- Declarative control of C++ managed 'auto_hull' ---
    -- This simply changes the color of the hull based on the number of contours.
    if num_contours > 5 then
        draw_bundle:add("/auto_hull/color", 1, 0, 0, 1) -- Red
    else
        draw_bundle:add("/auto_hull/color", 0, 1, 0, 1) -- Green
    end

    -- --- Declarative control for the C++ managed filled contour ---
    -- This enables or disables the filled contour based on presence.
    if num_contours > 0 then
        draw_bundle:add("/auto_contour/enabled", true)
    else
        draw_bundle:add("/auto_contour/enabled", false)
    end

    -- All dynamic, per-contour drawing loops have been removed for this test.

end

return cue
