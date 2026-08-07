--[[
Static check: do the cues send SynthDef arguments that exist?

    luajit servers/tests/lua/test_cue_args.lua

Complements the runtime check in lib/sc.lua rather than duplicating it. That one
only sees arguments actually *sent*, so a cue block behind `if nil and ...`, or
one that simply has not run yet, is invisible to it — which is exactly when you
want to know, because you re-enable the block, listen for a change, and hear
nothing. This reads the source instead.

Compares every literal `spawn` / `spawn_persistent` call against
proj/<name>/synth_controls.lua, which the SC boot script generates from the
SynthDefs actually loaded.

LIMITS, worth knowing before trusting a clean run:
  - literal tables only. `args` built up dynamically, or a `def` held in a
    variable, is skipped silently.
  - comments are stripped first, so commented-out cue code is not checked.
  - a project with no synth_controls.lua is skipped (boot the server to make it).

Three outcomes, like tests/sc/: a KNOWN mismatch is one that is listed below as
deliberately unfixed; anything else fails. A KNOWN entry that stops matching
also fails, so the list cannot rot.
]]

-- ---------------------------------------------------------------------------
-- Mismatches that are known and deliberately not fixed.
--
-- Renaming these changes the sound, which is a musical decision, not a
-- mechanical one. All are in sc-1.lua's `if nil and source == "frame"` block,
-- so they are latent rather than live -- but they WILL be discarded by the
-- server the moment that block is switched on.
-- ---------------------------------------------------------------------------
local KNOWN = {
    ["sc-1.lua:sineSlider:fOffset"] = "should be freqOffset",
    ["sc-1.lua:sineSlider:fScale"]  = "should be freqScale",
    ["sc-1.lua:sineSlider:aOffset"] = "should be ampOffset",
    ["sc-1.lua:sineSlider:aScale"]  = "should be ampScale",
}

-- Keys that appear in an args table but are not SynthDef arguments.
local NOT_AN_ARG = {}

-- ---------------------------------------------------------------------------
local root = (arg[0] or ""):match("^(.*)servers/tests/lua/") or "./"

local function read(path)
    local f = io.open(path, "r")
    if not f then return nil end
    local s = f:read("*a")
    f:close()
    return s
end

--- Strips block and line comments. Commented-out code is not code, and leaving
--- it in produced findings for cue blocks that no longer exist.
local function strip_comments(src)
    src = src:gsub("%-%-%[%[.-%]%]", " ")
    src = src:gsub("%-%-[^\n]*", "")
    return src
end

--- Returns the balanced {...} starting at `from`, or nil.
local function balanced(src, from)
    local depth, i = 0, from
    while i <= #src do
        local c = src:sub(i, i)
        if c == "{" then depth = depth + 1
        elseif c == "}" then
            depth = depth - 1
            if depth == 0 then return src:sub(from, i) end
        end
        i = i + 1
    end
end

--- Keys declared at the TOP level of a table literal. Depth-aware so that
--- `id_bus_defs.mix({ main = 1 })` and `sc_lib.env{ x = {...} }` do not leak
--- their inner keys in -- which is what made a hand-maintained skip list
--- necessary in the first draft.
local function top_level_keys(tbl)
    local keys, braces, parens, i = {}, 0, 0, 1
    while i <= #tbl do
        local c = tbl:sub(i, i)
        if c == "{" then braces = braces + 1
        elseif c == "}" then braces = braces - 1
        elseif c == "(" then parens = parens + 1
        elseif c == ")" then parens = parens - 1
        elseif c == '"' or c == "'" then
            local q = c
            repeat i = i + 1 until i > #tbl or (tbl:sub(i, i) == q and tbl:sub(i - 1, i - 1) ~= "\\")
        elseif braces == 1 and parens == 0 and c:match("[%a_]") then
            local name, rest = tbl:match("^([%a_][%w_]*)%s*=()", i)
            if name and tbl:sub(rest, rest) ~= "=" then
                keys[#keys + 1] = name
                i = rest - 1
            else
                while i <= #tbl and tbl:sub(i, i):match("[%w_]") do i = i + 1 end
                i = i - 1
            end
        end
        i = i + 1
    end
    return keys
end

--- Every literal spawn/spawn_persistent call: { def = ..., args = {...} }.
local function spawn_calls(src)
    local calls, pos = {}, 1
    while true do
        local s, e = src:find("spawn[%w_]*%s*%(", pos)
        if not s then break end
        pos = e + 1
        local open = src:find("{", e)
        local block = open and balanced(src, open)
        if block then
            local def = block:match('def%s*=%s*"([%w_]+)"')
            local as = block:find("args%s*=%s*{")
            local args = as and balanced(block, block:find("{", as))
            if def and args then calls[#calls + 1] = { def = def, args = args } end
            pos = open + #block
        end
    end
    return calls
end

local function ls(dir)
    local out, p = {}, io.popen('ls -1 "' .. dir .. '" 2>/dev/null')
    if not p then return out end
    for line in p:lines() do out[#out + 1] = line end
    p:close()
    return out
end

-- ---------------------------------------------------------------------------
local pass, known_hit, fails = 0, 0, 0
local seen_known = {}

local function fail(msg)
    fails = fails + 1
    print("  FAIL     " .. msg)
end

print("=== cue args vs synth_controls.lua ===\n")

local projects, checked_files = ls(root .. "proj"), 0
for _, proj in ipairs(projects) do
    local dir = root .. "proj/" .. proj
    local manifest_src = read(dir .. "/synth_controls.lua")
    if manifest_src then
        local ok, controls = pcall(load(manifest_src, proj .. "/synth_controls.lua"))
        if not ok or type(controls) ~= "table" then
            fail(proj .. "/synth_controls.lua does not load as a Lua table")
        else
            for _, file in ipairs(ls(dir)) do
                if file:match("%.lua$") and file ~= "synth_controls.lua" then
                    local src = read(dir .. "/" .. file)
                    if src then
                        checked_files = checked_files + 1
                        for _, call in ipairs(spawn_calls(strip_comments(src))) do
                            local spec = controls[call.def]
                            if not spec then
                                fail(file .. ": no SynthDef '" .. call.def .. "' in the manifest")
                            else
                                for _, key in ipairs(top_level_keys(call.args)) do
                                    local base = key:match("^(.*)Env$")
                                    local ok_key
                                    if base then
                                        ok_key = spec[base .. "TimeBuf"] and spec[base .. "ValBuf"]
                                    else
                                        ok_key = spec[key] ~= nil
                                    end
                                    if not ok_key and not NOT_AN_ARG[key] then
                                        local id = file .. ":" .. call.def .. ":" .. key
                                        if KNOWN[id] then
                                            if not seen_known[id] then
                                                seen_known[id] = true
                                                known_hit = known_hit + 1
                                                print("  KNOWN    " .. id .. "  (" .. KNOWN[id] .. ")")
                                            end
                                        else
                                            fail(id .. " -- the SynthDef has no such argument")
                                        end
                                    else
                                        pass = pass + 1
                                    end
                                end
                            end
                        end
                    end
                end
            end
        end
    end
end

-- A KNOWN entry that no longer matches means someone fixed it (remove the
-- entry) or the scan stopped seeing the call. Both want looking at.
for id, why in pairs(KNOWN) do
    if not seen_known[id] then
        fail("KNOWN entry no longer found: " .. id .. " (" .. why .. ") -- fixed? remove it from KNOWN")
    end
end

print("")
if checked_files == 0 then
    print("no cue files checked -- boot the SC server to generate proj/<name>/synth_controls.lua")
end
print(string.format("---- %d args ok, %d known, %d failed (%d files) ----",
    pass, known_hit, fails, checked_files))
if known_hit > 0 and fails == 0 then
    print("     known mismatches are latent: see docs/sc-sequencing-plan.md item 7")
end
os.exit(fails > 0 and 1 or 0)
