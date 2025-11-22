
local cue = {}

--- update() is called every frame.
-- @param analysis The live cvgl.AnalysisData object.
-- @param outputBundle The cvgl.MapOSC object to be populated.
-- @param stateBundle The persistent cvgl.MapOSC state object.
-- @param cueTime The seconds since this cue started.
-- @param pieceTime The seconds since the application started.
function cue.update(analysis, outputBundle, stateBundle, cueTime, pieceTime)
    local draw_commands = {}

    -- OSC logic for audio server
    if cueTime < 0.5 then outputBundle:add("/vca/gain", cueTime / 0.5) end
    local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
    outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

    local num_contours = analysis:get_num_contours()

    -- --- Declarative control of C++ managed 'auto_hull' ---
    if num_contours > 5 then
        table.insert(draw_commands, { name = "auto_hull", color = {0, 0, 1, 1} }) -- Blue
    else
        table.insert(draw_commands, { name = "auto_hull", color = {0, 1, 0, 1} }) -- Green
    end

    -- --- Declarative control of Lua-managed 'lua_shape' ---
    if num_contours > 1 then
        local points_table = {}
        for i = 1, num_contours do
            local x = analysis:get_centroid_x(i)
            local y = analysis:get_centroid_y(i)
            table.insert(points_table, {x = x, y = y})
        end

        table.insert(draw_commands, {
            command = "draw_line",
            name = "lua_shape",
            points = points_table,
            enabled = true,
            color = {1, 1, 0, 1},
            width = 5.0
        })
    else
        table.insert(draw_commands, { name = "lua_shape", enabled = false })
    end

    -- --- Declarative control of Lua-managed 'lua_bezier' ---
    local control_y = (math.sin(cueTime * 2.0) + 1.0) / 2.0 * 0.8 + 0.1
    local bezier_points = {
        {x = 0.1, y = 0.1}, {x = 0.5, y = control_y},
        {x = 0.5, y = 1.0 - control_y}, {x = 0.9, y = 0.9}
    }

    table.insert(draw_commands, {
        command = "draw_bezier",
        name = "lua_bezier",
        points = bezier_points,
        resolution = 64,
        enabled = true,
        width = 13.0,
        color = {0, 1, 1, 0.25}
    })

    -- --- Dynamically register and draw a line for EACH contour ---
    if num_contours > 0 then
        for i = 1, num_contours do
            local line_name = string.format("contour_line_%d", i)

            -- Use the generic 'get' method with a default value.
            if not stateBundle:get(line_name .. "_registered", false) then
                table.insert(draw_commands, {
                    command = "register_drawable",
                    name = line_name,
                    order = 15 + i -- Stagger draw order
                })
                stateBundle:add(line_name .. "_registered", true)
            end

            -- This placeholder draws vertical lines. Replace with real contour points when ready.
            local points = {{x = 0.1 * i, y = 0.1}, {x = 0.1 * i, y = 0.9}}

            table.insert(draw_commands, {
                command = "draw_line",
                name = line_name,
                points = points,
                color = {1, i / num_contours, 0, 1}, -- Color changes with index
                width = 2.0,
                enabled = true
            })
        end
    end

    return draw_commands
end

return cue
