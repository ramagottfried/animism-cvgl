local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    print("hello from cue 1")
    
    outputBundle:set({
        ["/lua_bezier/enable"] = 1,
        ["/use/preprocess"] = "basic",
        ["/gauss/sigma"] = 5,  
        ["/threshold"] = 100,
        ["/mask/enable"] = 0,
        ["/hull/enable"] = 1,    
        ["/minrect/enable"] = 1  
    })
    -- You can perform one-time setup here if needed.
end

--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    -- Only run visual logic on frame updates
    if source == "frame" then

        -- OSC logic for audio server (unchanged)
        if cueTime < 0.5 then outputBundle:add("/vca/gain", cueTime / 0.5) end
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

        local num_contours = analysis:get_num_contours()

        -- --- Declarative control of C++ managed 'hull' ---
        if num_contours > 5 then
            outputBundle:add("/hull/color", 0, 0, 1, 1) -- Blue
        else
            outputBundle:add("/hull/color", 0, 1, 0, 1) -- Green
        end

        -- --- Declarative control for the filled contour ---
        if num_contours > 0 then
            outputBundle:add("/contour/enable", true)
            outputBundle:add("/contour/color", 0.25, 0.5, 1.0, 0.2)
        else
            outputBundle:add("/contour/enable", false)
        end

        -- --- Declarative control of Lua-managed 'lua_shape' ---
        if num_contours > 1 then
            local points_table = {}
            for i = 1, num_contours do
                -- Flatten the points into the table: {x1, y1, x2, y2, ...}
                table.insert(points_table, analysis:get_centroid_x(i))
                table.insert(points_table, analysis:get_centroid_y(i))
            end

            outputBundle:add("/lua_shape/points", points_table)
            outputBundle:add("/lua_shape/enable", 1)
            outputBundle:add("/lua_shape/color", 1, 1, 0, 1)
        else
            outputBundle:add("/lua_shape/enable", 0)
        end

        -- --- Declarative control of Lua-managed 'lua_bezier' ---
        local control_y = (math.sin(cueTime * 2.0) + 1.0) / 2.0 * 0.8 + 0.1
        -- Flatten the points for the bundle
        local bezier_points = { 0.1, 0.1, 0.5, control_y, 0.5, 1.0 - control_y, 0.9, 0.9 }

        outputBundle:add("/lua_bezier/points", unpack(bezier_points))
        outputBundle:add("/lua_bezier/resolution", 64)
        outputBundle:add("/lua_bezier/color", 0, 1, 1, 0.25)
        outputBundle:add("/lua_bezier/width", 2)

        -- --- Dynamically register and draw a line for EACH contour ---
        if num_contours > 0 then
            for i = 1, num_contours do
                local line_name = string.format("contour_line_%d", i)

                -- Use the generic 'get' method with a default value to register once.
                if not stateBundle:get(line_name .. "_registered", false) then
                    outputBundle:add(string.format("/%s/command", line_name), "register_drawable")
                    outputBundle:add(string.format("/%s/order", line_name), 15 + i)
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

                    outputBundle:add(string.format("/%s/command", line_name), "draw_line")

                    outputBundle:add(string.format("/%s/points", line_name), flat_points)

                    outputBundle:add(string.format("/%s/color", line_name), 1, i / num_contours, 0, 1)
                    outputBundle:add(string.format("/%s/width", line_name), 2.0)
                    outputBundle:add(string.format("/%s/enable", line_name), true)
                    outputBundle:add(string.format("/%s/closed", line_name), true)
                else
                    -- If there are no points, ensure the line is disabled.
                    outputBundle:add(string.format("/%s/enabled", line_name), false)
                end
            end
        end
    end
end

return cue
