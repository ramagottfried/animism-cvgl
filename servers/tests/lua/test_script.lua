-- /Users/rgottfri/Documents/dev/animism-cvgl/servers/tests/lua/test_script.lua

-- This script tests the fully object-oriented, 1-based FFI bridge.

function test_data_to_osc(analysis, bundle)
    -- The API is consistent, clean, and uses idiomatic 1-based indexing.
    bundle:clear()

    local num_contours = analysis:get_num_contours()

    -- Iterate through all available contours using a standard Lua for loop.
    for i = 1, num_contours do
        -- Get data for the current contour using the 1-based index 'i'.
        local area = analysis:get_contour_area(i)
        local center_x = analysis:get_center_x(i)

        -- Create OSC messages with unique addresses for each contour.
        bundle:add("/lua/contour/" .. i .. "/area", area)
        bundle:add("/lua/contour/" .. i .. "/center_x", center_x)
    end

    bundle:add("/lua/status", "processed")
end
