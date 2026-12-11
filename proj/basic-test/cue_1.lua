local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    print("hello from cue 1")
    
    outputBundle:set({
        ["/gl/lua_bezier/enable"] = 1,
        ["/cv/process"] = "basic",
        ["/cv/basic/gauss/sigma"] = 5,  
        ["/cv/basic/thresh"] = 100,
        ["/gl/hull/filled/enable"] = 1,
        ["/gl/defect/line/enable"] = 1,
        ["/gl/defect/dot/enable"] = 1,
        ["/gl/layer/1/enable"] = 0,
        ["/gl/hull/enable"] = 1,    
        ["/gl/minrect/enable"] = 1  
    })
end

--- update() is called every frame.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    -- Only run visual logic on frame updates
    if source == "frame" then

        -- OSC logic for audio server
        if cueTime < 0.5 then outputBundle:add("/vca/gain", cueTime / 0.5) end
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

        local num_contours = analysis:num_contours()

        -- --- Declarative control of C++ managed 'hull' ---
        if num_contours > 5 then
            outputBundle:add("/gl/hull/color", 0, 0, 1, 1) -- Blue
        else
            outputBundle:add("/gl/hull/color", 0, 1, 0, 1) -- Green
        end

        -- --- Declarative control for the filled contour ---
        if num_contours > 0 then
            outputBundle:add("/gl/contour/enable", true)
            outputBundle:add("/gl/contour/color", 0.25, 0.5, 1.0, 0.2)
        else
            outputBundle:add("/gl/contour/enable", false)
        end

        -- --- Declarative control of Lua-managed 'lua_shape' ---
        if num_contours > 1 then
            local points_table = {}
            for i = 1, num_contours do
                -- Flatten the points into the table: {x1, y1, x2, y2, ...}, in screen 0-1
                local sx, sy = cameraToScreen(analysis:centroid_x(i), analysis:centroid_y(i))
                table.insert(points_table, sx)
                table.insert(points_table, sy)
            end

            outputBundle:add("/gl/lua_shape/points", points_table)
            outputBundle:add("/gl/lua_shape/enable", 1)
            outputBundle:add("/gl/lua_shape/color", 1, 1, 0, 1)
        else
            outputBundle:add("/gl/lua_shape/enable", 0)
        end

        -- --- Declarative control of Lua-managed 'lua_bezier' ---
        local control_y = (math.sin(cueTime * 2.0) + 1.0) / 2.0 * 0.8 + 0.1
        -- Flatten the points for the bundle
        local bezier_points = { 0.1, 0.1, 0.5, control_y, 0.5, 1.0 - control_y, 0.9, 0.9 }

        outputBundle:add("/gl/lua_bezier/points", unpack(bezier_points))
        outputBundle:add("/gl/lua_bezier/resolution", 64)
        outputBundle:add("/gl/lua_bezier/color", 0, 1, 1, 0.25)
        outputBundle:add("/gl/lua_bezier/width", 2)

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

                local points = analysis:contour_points(i)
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
