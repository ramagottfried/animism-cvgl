--- ProcessManager.lua (The Generic Engine)
-- This is a reusable "class" that knows how to run a show.

local lib = require("lib.utils")
local json = require("lib.json")
local ProcessManager = {}
ProcessManager.__index = ProcessManager

--- Creates a new engine instance.
-- @param config A table containing:
--   { cues, cue_order, default_state_json }
-- @return A new ProcessManager instance.
function ProcessManager:new(config)
    local self = setmetatable({}, ProcessManager)

    -- Store the injected, piece-specific configuration
    self.cues = config.cues             -- The table of loaded cue files
    self.cue_order = config.cue_order   -- The array of cue names

    -- Parse the default state JSON string internally
    local ok, parsed_state = pcall(json.decode, config.default_state_json)
    if not ok then
        lib.print("!!! CRITICAL ERROR: ProcessManager could not parse default_state JSON. !!!")
        lib.print(parsed_state) -- Print the error
        self.default_state = {} -- Fallback to empty table
    else
        self.default_state = parsed_state -- Store the *parsed table*
    end

    -- Internal engine state (all generic)
    self.currentCueIdx = 0
    self.currentCueObj = nil
    self.startTime = 0

    return self
end

--- Internal generic sanitizer method.
-- This runs "online" (in the processing loop).
-- @param input table The raw, deslashed table from o.luajit.
-- @param raw_input table The raw, OSC-style table from o.luajit.
-- @return table The clean, sane state table for this frame.
function ProcessManager:_sanitize(raw_input)
    -- A. Convert the flat, OSC-style input into a nested table
    local nested_input = lib.deslashify(raw_input)

    -- B. Create a fresh copy of the defaults
    -- This is critical for statelessness
    local new_state = lib.deepCopy(self.default_state)

    -- C. Merge the LIVE (and now nested) input table *over* the defaults
    -- This will overwrite defaults with any live data that exists.
    lib.deep_merge(new_state, nested_input)

    -- D. Apply metatable for vector operations to the entire state table
    lib.setMetatable(new_state)

    return new_state
end


--- The main processing function called every frame.
-- @param input The raw 'odot' bundle from Max.
-- @return A table of OSC messages to send back to Max.
function ProcessManager:process(input)

    -- 1. Call the internal sanitizer to get the clean state
    local state = self:_sanitize(input)

    -- 2. Handle generic timing and cue logic
    local time = input["/time"] or 0
    local newCueIdx = input["/cueIDX"] or 0

    state.isNew = (newCueIdx ~= self.currentCueIdx)
    self.currentCueIdx = newCueIdx

    if state.isNew then
        self.startTime = time
        if self.cue_order[self.currentCueIdx] then
            self.currentCueObj = self.cues[ self.cue_order[self.currentCueIdx] ]
        else
            self.currentCueObj = nil -- Safety check
        end
    end

    state.elapsed = time - self.startTime

    -- 3. Run the cue logic
    local out = {}
    if self.currentCueObj then

        -- Run 'init' if it's a new cue
        if state.isNew and self.currentCueObj.init then
            local init_out = self.currentCueObj:init(state)
            lib.simple_merge(out, init_out) -- Use the lib's function
        end

        -- Run 'update' every frame
        if self.currentCueObj.update then
            local update_out = self.currentCueObj:update(state)
            lib.simple_merge(out, update_out) -- Use the lib's function
        end
    end

    -- Add elapsed time to output for Max-side debugging
    out.elapsed = state.elapsed
    return out
end

return ProcessManager
