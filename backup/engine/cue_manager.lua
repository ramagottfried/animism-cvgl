--- cue_manager.lua
-- This global table is the main entry point from C++ for managing cues.

CueManager = {}

--- Loads a cue file by number and returns its module table.
-- This function is called from C++ via LuaShowRunner.
-- @param cue_number The integer number of the cue to load.
-- @return The entire cue module table (which contains init and update).
function CueManager:load_cue(cue_number)
    print("Loading cue: " .. cue_number)
    local cue_path = "cues.cue_" .. cue_number

    -- Crucial for live-reloading
    package.loaded[cue_path] = nil

    local ok, cue_module = pcall(require, cue_path)

    if not ok then
        print("ERROR loading cue module: " .. tostring(cue_module))
        return nil -- Return nil on failure
    end

    -- A valid cue module must be a table.
    if type(cue_module) == 'table' then
        return cue_module
    else
        print("ERROR: Cue module " .. cue_path .. " did not return a table.")
        return nil
    end
end
