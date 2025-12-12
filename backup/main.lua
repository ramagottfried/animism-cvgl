-- This is an example "main" file you would load in o.luajit
-- It configures paths and wires together the engine and the piece's cues.

-- Prepend the 'lunar' submodule to Lua's package path.
-- This gives our local engine modules priority over any globally installed ones
-- and allows `require("engine.ProcessManager")` to work reliably.
local separator = package.config:sub(1,1)
package.path = table.concat({".", "lunar", "?" .. ".lua"}, separator) .. ";" .. package.path

-- 1. Require all components
local ProcessManager = require("engine.ProcessManager")
local lib = require("lib.utils")

-- Load the cue order from inside the 'cues' directory
local cue_order_table = require("cues.set-cue-order")

-- 2. Load all cue files for this piece
local cue_files = {}
for i, cueName in ipairs(cue_order_table) do
    if cueName and cueName ~= "" then
        local ok, cue_mod = pcall(require, "cues." .. cueName)
        if ok then
            cue_files[cueName] = cue_mod
        else
            lib.print("Error loading cue: " .. cueName)
            lib.print(lib.obj2string(cue_mod)) -- Use obj2string for detailed error messages
        end
    end
end

---------------------------------------------------------------------
-- 3. PIECE-SPECIFIC: Define the "Schema" (Default State)
-- This is just a raw string to be parsed by the engine.
---------------------------------------------------------------------

-- Paste your JSON from Max inside the [[ ... ]] brackets
local default_state_json_string = [[
{
    "mic": {
        "1": {
            "dB": -100.0,
            "centroid": 0,
            "flatness": 0,
            "pitch": 0,
            "power": 0,
            "quality": 0,
            "midi": 0,
            "onset": 0
        }
    },
    "foot": {
        "octaves": 0,
        "mode": 0,
        "count": 0
    }
}
]]

---------------------------------------------------------------------
-- 4. Create the Engine Instance
---------------------------------------------------------------------
local myPieceEngine = ProcessManager:new({
    -- Pass the raw JSON string to the engine,
    -- where it gets parsed for the sanitizer
    default_state_json = default_state_json_string,

    cues = cue_files,
    cue_order = cue_order_table
})

---------------------------------------------------------------------
-- 5. Define the Global Function for Max
---------------------------------------------------------------------
-- This is the function 'o.luajit' will call by name.
-- 'input' is the full OSC bundle
function proc(input)
    -- Call the engine's process method
    return myPieceEngine:process(input)
end

lib.print("main.lua loaded successfully.")
lib.print("schema: " .. default_state_json_string)
