local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    print("hello from cue 1")

    -- You can perform one-time setup here if needed.
end

--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, draw_bundle, cueTime, pieceTime, source)
    
    -- Only run visual logic on frame updates
    if source == "frame" then
        -- The old 'draw_commands' table is no longer needed.

        -- OSC logic for audio server (unchanged)
        if cueTime < 0.5 then outputBundle:add("/vca/gain", cueTime / 0.5) end
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

        local num_contours = analysis:get_num_contours()

        -- --- Declarative control of C++ managed 'auto_hull' ---
        if num_contours > 5 then
            draw_bundle:add("/auto_hull/color", 0, 0, 1, 1) -- Blue
        else
            draw_bundle:add("/auto_hull/color", 0, 1, 0, 1) -- Green
        end

        -- --- Declarative control for the filled contour ---
        if num_contours > 0 then
            draw_bundle:add("/auto_contour/enabled", true)
            draw_bundle:add("/auto_contour/color", 0.25, 0.5, 1.0, 0.2)
        else
            draw_bundle:add("/auto_contour/enabled", false)
        end

        -- --- Declarative control of Lua-managed 'lua_shape' ---
        if num_contours > 1 then
            local points_table = {}
            for i = 1, num_contours do
                -- Flatten the points into the table: {x1, y1, x2, y2, ...}
                table.insert(points_table, analysis:get_centroid_x(i))
                table.insert(points_table, analysis:get_centroid_y(i))
            end

            draw_bundle:add("/lua_shape/command", "draw_line")
            draw_bundle:add("/lua_shape/points", unpack(points_table))
            draw_bundle:add("/lua_shape/enabled", true)
            draw_bundle:add("/lua_shape/color", 1, 1, 0, 1)
            draw_bundle:add("/lua_shape/width", 5.0)
        else
            draw_bundle:add("/lua_shape/enabled", false)
        end

        -- --- Declarative control of Lua-managed 'lua_bezier' ---
        local control_y = (math.sin(cueTime * 2.0) + 1.0) / 2.0 * 0.8 + 0.1
        -- Flatten the points for the bundle
        local bezier_points = { 0.1, 0.1, 0.5, control_y, 0.5, 1.0 - control_y, 0.9, 0.9 }

        draw_bundle:add("/lua_bezier/command", "draw_bezier")
        draw_bundle:add("/lua_bezier/points", unpack(bezier_points))
        draw_bundle:add("/lua_bezier/resolution", 64)
        draw_bundle:add("/lua_bezier/enabled", true)
        draw_bundle:add("/lua_bezier/width", 13.0)
        draw_bundle:add("/lua_bezier/color", 0, 1, 1, 0.25)

        -- --- Dynamically register and draw a line for EACH contour ---
        if num_contours > 0 then
            for i = 1, num_contours do
                local line_name = string.format("contour_line_%d", i)

                -- Use the generic 'get' method with a default value to register once.
                if not stateBundle:get(line_name .. "_registered", false) then
                    draw_bundle:add(string.format("/%s/command", line_name), "register_drawable")
                    draw_bundle:add(string.format("/%s/order", line_name), 15 + i)
                    stateBundle:add(line_name .. "_registered", true)
                end

                -- NOTE: This assumes the get_contour_points function has been added to the FFI.
                -- If not, this will error.
                local points = analysis:get_contour_points(i)
                if points and #points > 0 then
                    local flat_points = {}
                    for _, p in ipairs(points) do
                        table.insert(flat_points, p.x)
                        table.insert(flat_points, p.y)
                    end

                    draw_bundle:add(string.format("/%s/command", line_name), "draw_line")

                    draw_bundle:add(string.format("/%s/points", line_name), flat_points)

                    draw_bundle:add(string.format("/%s/color", line_name), 1, i / num_contours, 0, 1)
                    draw_bundle:add(string.format("/%s/width", line_name), 2.0)
                    draw_bundle:add(string.format("/%s/enabled", line_name), true)
                    draw_bundle:add(string.format("/%s/closed", line_name), true)
                else
                    -- If there are no points, ensure the line is disabled.
                    draw_bundle:add(string.format("/%s/enabled", line_name), false)
                end
            end
        end
    end
end

return cue
