--[[ lib.gl: write the GL picture of a cue as expressions.

    local gl = require("lib.gl")
    local p = gl.patch()
    local input = p.target("_input")
    p.frame{ to = { input, "screen" } }
    p.flow{ method = 2 }
    local key    = p.lumakey(input, { luma = 1, tol = 0.069, fade = 0.113 })
    local moving = p.motion{ tol = 0.763, fade = 0 }
    local mask   = p.mask_combine(key, moving)
    local loop   = p.feedback(input, { fb = 1, displace_amt = 1, pregain_mask = mask })
    p.layer(1, loop)
    output:set(p:settings())

The engine runs a chain of operations listed in order in the string setting
/gl/chain ("_input lumakey mask_combine feedback"). Images the chain makes are
read by later entries; a target (a name starting with `_`) is an image that
drawables are drawn into. Drawables (frame, contour, hull, layer 1-4, ...) are
switched on with /gl/<x>/enable and drawn into /gl/<x>/to. A patch writes all of
that from the order of the calls, and returns it as the table output:set takes.

Calls on p (a dot, not a colon, except for the last two):

  p.target(name)      a target: "_" then [a-z0-9_]+, at most 8 per patch. It is
                      listed in /gl/chain where it is made. Returns its image.
  p.<operation>(image, ..., [settings])
                      lists the operation in /gl/chain and returns its image.
                      The images fill its inputs in order: lumakey and feedback
                      take `in`; mask_combine and mix take `a`, `b`; a user
                      operation takes its image inputs in file order. The first
                      is required, the others optional.
  p.motion([settings])
                      returns the motion mask. It is not listed in /gl/chain and
                      takes no image.
  p.<drawable>([image], [settings])
                      switches the drawable on (an `enable` in the settings
                      wins). Returns nothing. A drawable with a `tex` setting
                      (contour, hull_filled) takes an optional image first,
                      sent as its tex.
  p.layer(n, image, [settings])
                      layer n; the image is required.
  p.flow{...}, p.defect{...}
                      settings only. Return nothing.
  p:settings()        a new table for output:set: /gl/reset, /gl/chain and
                      every setting written.
  p:print()           the same as text, one setting per line, /gl/chain first
                      (also tostring(p)). Returns p.

Cmd+P in the app (and its "Print settings") prints the current picture as a patch.
The editor help for these calls (completion, descriptions, start values) is the
project's gl_types.lua, which lua_core writes at boot through M.types_code.

An image is what a call returned, or the name of a source as a string:
"camera", "camera_<n>" or "cv_<name>". An operation's or drawable's own image
inputs (in, a, b, tex, a user operation's inputs) are passed as arguments, not
as settings. These settings take an image too, sent as its name: feedback's
pregain_mask and fb_mask, mix's amount_mask, a layer's mask. `to` on a drawable
takes a target, "screen" or a list of them.

Names: a setting's address without /gl/ is split into an owner and a setting,
and every `/` becomes `_`. The owner is the longest operation name or drawable
prefix the address starts with, else its first segment. So /gl/feedback/pregain/mask
is p.feedback{ pregain_mask = ... }, /gl/hull/filled/color is
p.hull_filled{ color = ... }, /gl/defect/min_depth is p.defect{ min_depth = ... }
and /gl/layer/2/mask/invert is p.layer(2, image, { mask_invert = ... }). The
address lists come from the global gl_settings the engine defines; without it
(lua_cli, plain luajit) nothing is checked, every call is accepted and returns
an image, and p:settings() is empty.

Everything a patch does not mention goes back to its value at app start: the
patch sends /gl/reset, which resets every /gl/ setting its bundle does not name.
Of the drawables only the camera image (frame) starts on: p.frame{ enable = false }
leaves it out.
Each operation, drawable, layer and target can be made once per patch.

A mistake is an error raised at the line of the cue that made it. ]]

local M = {}

local this_source = debug.getinfo(1, "S").source

-- Raise `msg` at the first caller outside this file.
local function fail(msg)
    local level = 2
    while true do
        local info = debug.getinfo(level, "Sl")
        if not info then break end
        if info.what ~= "C" and info.source ~= this_source then
            error(("%s:%d: %s"):format(info.short_src, info.currentline, msg), 0)
        end
        level = level + 1
    end
    error(msg, 0)
end

local Image = { __tostring = function(self) return self.name end }
local Patch = {}
local states = setmetatable({}, { __mode = "k" })

local MAX_TARGETS = 8

-- The operations the engine has built in, with their image inputs.
local BUILTIN_OPERATIONS = {
    lumakey = { "in" },
    mask_combine = { "a", "b" },
    feedback = { "in" },
    mix = { "a", "b" },
    motion = {},
}

local MASK_KINDS = { lumakey = true, motion = true, mask_combine = true }

-- One line each, for the editor help; an owner missing here has none.
local BUILTIN_DESCRIPTIONS = {
    lumakey = "A mask from an image's luma: 0 within tol of luma, rising to 1 over fade.",
    motion = "A mask from the camera's motion: 0 below tol, rising to 1 over fade.",
    mask_combine = "Two masks into one: multiply, min or max where both have data.",
    feedback = "The loop: takes in a target and keeps trails of it, which fall by fb or decay.",
    mix = "Blends a toward b by amount, which a mask can scale.",
    frame = "The camera image, with colour, crop and vignette. The one drawable on at app start.",
    layer = "Shows an image, cropped by an optional mask.",
    contour = "The contours, filled with a colour or an image.",
    hull = "The contours' convex hulls, outlined.",
    hull_filled = "The contours' convex hulls, filled with a colour or an image.",
    minrect = "Each contour's minimum-area rectangle, outlined.",
    defect = "Which convexity defects defect_line and defect_dot draw.",
    defect_line = "The contours' convexity defects, as lines.",
    defect_dot = "The contours' convexity defects, as dots.",
    lua_shape = "A polyline through the points a cue sends.",
    lua_bezier = "A Bezier curve through the control points a cue sends.",
    flow = "The camera flow field that motion and feedback's displacement read.",
}

local function is_image(v)
    return type(v) == "table" and getmetatable(v) == Image
end

local function is_source(s)
    if type(s) ~= "string" then return false end
    return s == "camera" or s:match("^camera_%d+$") ~= nil or s:match("^cv_[a-z0-9_]+$") ~= nil
end

local function source_image(name)
    return { name = name, kind = "source", source = true, cv = name:sub(1, 3) == "cv_" }
end

local function describe(img)
    if img.source then return ('the source "%s"'):format(img.name) end
    if img.kind == "target" then return ("the target '%s'"):format(img.name) end
    return ("an image from %s"):format(img.kind)
end

local RULE_TEXT = {
    target = "a target (from p.target)",
    mask = 'a lumakey, motion or mask_combine image or a "cv_<name>" source',
}

local function accepts(rule, img)
    if rule == "target" then return img.kind == "target" end
    if rule == "mask" then return MASK_KINDS[img.kind] == true or (img.source and img.cv) or false end
    return true
end

local function sorted_keys(t)
    local keys = {}
    for k in pairs(t) do keys[#keys + 1] = k end
    table.sort(keys)
    return keys
end

-- The names: owners worked out from a gl_settings table ------------------

local function build_names(gs)
    local ops = {}
    for name, inputs in pairs(BUILTIN_OPERATIONS) do ops[name] = inputs end
    for name, inputs in pairs(gs.operations or {}) do ops[name] = inputs end

    local rests = {}
    for _, addr in ipairs(gs.addresses or {}) do
        local rest = type(addr) == "string" and addr:match("^/gl/(.+)$")
        if rest then rests[#rests + 1] = { addr = addr, rest = rest } end
    end

    -- candidates for an owner: operation names and drawable prefixes
    local candidates, drawable = {}, {}
    for name in pairs(ops) do candidates[name] = true end
    for _, a in ipairs(rests) do
        local prefix = a.rest:match("^(.+)/enable$")
        if prefix and not ops[a.rest:match("^[^/]+")] then
            drawable[prefix] = true
            candidates[prefix] = true
        end
    end

    local owners = {}
    local function owner_of(prefix, addr)
        local name = (prefix:gsub("/", "_"))
        local owner = owners[name]
        if owner and owner.prefix ~= prefix then
            fail(("gl_settings: the addresses %s and %s both give the owner '%s'"):format(
                owner.addr or ("/gl/" .. owner.prefix), addr, name))
        end
        if not owner then
            owner = {
                name = name, prefix = prefix, addr = addr, settings = {},
                inputs = {}, input_set = {},
                kind = ops[prefix] and "operation" or (drawable[prefix] and "drawable" or "settings"),
            }
            owners[name] = owner
        end
        return owner
    end

    for name, inputs in pairs(ops) do
        local owner = owner_of(name, nil)
        for i, input in ipairs(inputs) do
            owner.inputs[i] = input
            owner.input_set[input] = true
        end
    end

    for _, a in ipairs(rests) do
        local best
        for cand in pairs(candidates) do
            if (a.rest == cand or a.rest:sub(1, #cand + 1) == cand .. "/")
                and (not best or #cand > #best) then
                best = cand
            end
        end
        best = best or a.rest:match("^[^/]+")
        local tail = a.rest:sub(#best + 2)
        if tail ~= "" then
            local owner = owner_of(best, a.addr)
            owner.addr = owner.addr or a.addr
            local setting = (tail:gsub("/", "_"))
            local have = owner.settings[setting]
            if have then
                fail(("gl_settings: the addresses %s and %s both give p.%s the setting '%s'"):format(
                    have, a.addr, owner.name, setting))
            end
            owner.settings[setting] = a.addr
        end
    end

    for _, owner in pairs(owners) do
        if owner.kind == "drawable" and owner.settings.tex then
            owner.inputs[1] = "tex"
            owner.input_set.tex = true
        end
    end

    local layers = {}
    for name, owner in pairs(owners) do
        local n = name:match("^layer_(%d+)$")
        if n and owner.kind == "drawable" then layers[tonumber(n)] = owner end
    end
    local names = { owners = owners, layers = layers }
    for _, owner in pairs(owners) do owner.names = names end
    return names
end

local cached_source, cached_names

local function names_for(gs)
    if cached_source ~= gs then
        cached_names = build_names(gs)
        cached_source = gs
    end
    return cached_names
end

local function known_list(names)
    local list = { "target" }
    for name in pairs(names.owners) do
        if not names.owners[name].name:match("^layer_%d+$") or names.owners[name].kind ~= "drawable" then
            list[#list + 1] = name
        end
    end
    if next(names.layers) then list[#list + 1] = "layer" end
    table.sort(list)
    return table.concat(list, ", ")
end

-- Checking one call -------------------------------------------------------

local function call_form(owner)
    local n = owner.name:match("^layer_(%d+)$")
    if n and owner.kind == "drawable" then return ("p.layer(%s, image, ...)"):format(n) end
    return ("p.%s(image, ...)"):format(owner.name)
end

local function label_of(owner)
    local n = owner.name:match("^layer_(%d+)$")
    if n and owner.kind == "drawable" then return ("p.layer(%s)"):format(n) end
    return "p." .. owner.name
end

-- p:frame{...} and p:target(...) pass p itself first.
local function check_dot(p, label, ...)
    if select("#", ...) >= 1 and (...) == p then
        fail(("%s was called with a colon; it takes a dot: %s(...)"):format(label, label))
    end
end

-- Sort the arguments into images and one settings table (last, no metatable).
local function collect(p, label, ...)
    local n = select("#", ...)
    local images, settings = {}, nil
    for i = 1, n do
        local v = select(i, ...)
        local t = type(v)
        if v == nil then
            fail(("%s: argument %d is nil (an image that was never made?)"):format(label, i))
        elseif is_image(v) then
            if v.patch ~= p then
                fail(("%s: argument %d is an image from another patch"):format(label, i))
            end
            images[#images + 1] = v
        elseif t == "string" then
            if not is_source(v) then
                fail(('%s: argument %d is the string "%s", which is not an image. An image is what a p. call '
                    .. 'returned, or a source name: "camera", "camera_<n>", "cv_<name>"'):format(label, i, v))
            end
            images[#images + 1] = source_image(v)
        elseif t == "table" and getmetatable(v) == nil then
            if i ~= n then
                fail(("%s: argument %d is the settings table, which comes last"):format(label, i))
            end
            settings = v
        else
            fail(("%s: argument %d is %s; the arguments are images, then one settings table"):format(
                label, i, t == "table" and "a table that is neither an image nor a plain settings table"
                    or ("a " .. t)))
        end
    end
    return images, settings
end

local function claim(st, key, what)
    if st.made[key] then fail(("%s was made twice in one patch"):format(what)) end
end

local function setting_rule(owner, key)
    if owner.name == "feedback" and (key == "pregain_mask" or key == "fb_mask") then return "mask" end
    if owner.name == "mix" and key == "amount_mask" then return "any" end
    if owner.kind == "drawable" and owner.name:match("^layer_%d+$") and key == "mask" then return "any" end
    return nil
end

local function input_rule(owner, input)
    if owner.name == "feedback" and input == "in" then return "target" end
    if owner.name == "mask_combine" and (input == "a" or input == "b") then return "mask" end
    return nil
end

local function check_input(label, input, rule, img)
    if rule and not accepts(rule, img) then
        fail(("%s: input '%s' takes only %s, not %s"):format(label, input, RULE_TEXT[rule], describe(img)))
    end
end

local function unknown_setting(owner, label, key)
    local best
    for name, other in pairs(owner.names.owners) do
        if name:sub(1, #owner.name + 1) == owner.name .. "_" then
            local rest = name:sub(#owner.name + 2)
            if key:sub(1, #rest + 1) == rest .. "_" and other.settings[key:sub(#rest + 2)] then
                if not best or #name > #best.name or (#name == #best.name and name < best.name) then
                    best = { name = name, setting = key:sub(#rest + 2) }
                end
            end
        end
    end
    if best then
        fail(("%s has no setting '%s'; it is p.%s{ %s = ... }"):format(label, key, best.name, best.setting))
    end
    local list = {}
    for _, name in ipairs(sorted_keys(owner.settings)) do
        if not owner.input_set[name] then list[#list + 1] = name end
    end
    fail(("%s has no setting '%s'. Its settings: %s"):format(label, key,
        #list > 0 and table.concat(list, ", ") or "(none)"))
end

local function to_value(p, label, v)
    local targets, words = {}, {}
    local function one(item)
        if item == "screen" then
            words[#words + 1] = "screen"
        elseif is_image(item) and item.kind == "target" then
            if item.patch ~= p then fail(label .. ": `to` has a target from another patch") end
            words[#words + 1] = item.name
            targets[#targets + 1] = item
        else
            fail(label .. ': `to` takes a target (from p.target), "screen", or a non-empty list of them')
        end
    end
    if type(v) == "table" and getmetatable(v) == nil then
        if #v == 0 then fail(label .. ': `to` takes a target (from p.target), "screen", or a non-empty list of them') end
        for i = 1, #v do one(v[i]) end
    else
        one(v)
    end
    return table.concat(words, " "), targets
end

local function plain_value(label, key, v)
    local t = type(v)
    if t == "number" or t == "boolean" or t == "string" then return end
    if t == "table" and getmetatable(v) == nil then
        local count = 0
        for k, item in pairs(v) do
            count = count + 1
            if type(item) ~= "number" or type(k) ~= "number" then count = -1 break end
        end
        if count == #v then return end
    end
    fail(("%s: setting '%s' takes a number, boolean, string or list of numbers"):format(label, key))
end

-- Check a settings table; fill ctx.writes (address -> value), ctx.shown, ctx.targets.
local function check_settings(p, owner, label, settings, ctx)
    if not settings then return end
    for k in pairs(settings) do
        if type(k) ~= "string" then
            fail(("%s: settings are named; found the key %s"):format(label, tostring(k)))
        end
    end
    for _, key in ipairs(sorted_keys(settings)) do
        local value = settings[key]
        if owner.input_set[key] then
            fail(("%s: '%s' is an input, not a setting; pass it as an argument: %s"):format(
                label, key, call_form(owner)))
        end
        local addr = owner.settings[key]
        if not addr then unknown_setting(owner, label, key) end
        local rule = setting_rule(owner, key)
        if owner.kind == "drawable" and key == "to" then
            local text, targets = to_value(p, label, value)
            ctx.writes[addr] = text
            for _, t in ipairs(targets) do ctx.targets[#ctx.targets + 1] = t end
        elseif rule then
            local img
            if is_image(value) then
                if value.patch ~= p then
                    fail(("%s: setting '%s' is an image from another patch"):format(label, key))
                end
                img = value
            elseif is_source(value) then
                img = source_image(value)
            else
                fail(('%s: setting \'%s\' takes an image (what a p. call returned, or a source name)'):format(
                    label, key))
            end
            if not accepts(rule, img) then
                fail(("%s: setting '%s' takes only %s, not %s"):format(label, key, RULE_TEXT[rule], describe(img)))
            end
            ctx.writes[addr] = img.name
            if img.order then ctx.shown[#ctx.shown + 1] = img end
        elseif is_image(value) then
            fail(("%s: setting '%s' does not take an image"):format(label, key))
        else
            plain_value(label, key, value)
            ctx.writes[addr] = value
        end
    end
end

local function commit(st, ctx)
    for addr, v in pairs(ctx.writes) do st.written[addr] = v end
end

local function new_image(p, name, kind, order)
    return setmetatable({ patch = p, name = name, kind = kind, order = order }, Image)
end

-- The calls ---------------------------------------------------------------

local function call_operation(p, st, owner, ...)
    local label = "p." .. owner.name
    check_dot(p, label, ...)
    local images, settings = collect(p, label, ...)
    local inputs = owner.inputs
    if #images > #inputs then
        fail(("%s takes %s, got %d"):format(label,
            #inputs == 0 and "no image" or (#inputs .. " image(s): " .. table.concat(inputs, ", ")), #images))
    end
    if #inputs >= 1 and #images == 0 then
        fail(("%s needs an image for its input '%s': %s"):format(label, inputs[1], call_form(owner)))
    end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    for i, img in ipairs(images) do
        check_input(label, inputs[i], input_rule(owner, inputs[i]), img)
        ctx.writes["/gl/" .. owner.prefix .. "/" .. inputs[i]] = img.name
    end
    check_settings(p, owner, label, settings, ctx)
    st.made[owner.name] = true
    commit(st, ctx)
    if owner.name == "motion" then
        return new_image(p, owner.name, owner.name, nil)
    end
    st.chain[#st.chain + 1] = owner.name
    return new_image(p, owner.name, owner.name, #st.chain)
end

local function call_drawable(p, st, owner, label, require_image, ...)
    local images, settings = collect(p, label, ...)
    local takes_image = owner.input_set.tex
    if #images > 1 or (#images == 1 and not takes_image) then
        fail(("%s takes %s"):format(label, takes_image and "one image" or "no image"))
    end
    if require_image and #images == 0 then
        fail(("%s needs an image: %s"):format(label, call_form(owner)))
    end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    if images[1] then
        ctx.writes[owner.settings.tex] = images[1].name
        if images[1].order then ctx.shown[1] = images[1] end
    end
    check_settings(p, owner, label, settings, ctx)
    local enable = owner.settings.enable
    if enable and ctx.writes[enable] == nil then ctx.writes[enable] = true end
    for _, t in ipairs(ctx.targets) do
        for _, img in ipairs(ctx.shown) do
            if img.order >= t.order then
                fail(("%s is drawn into the target '%s' while showing '%s', which is that target or was made "
                    .. "after it; the chain reads earlier entries only"):format(label, t.name, img.name))
            end
        end
    end
    st.made[owner.name] = true
    commit(st, ctx)
end

local function call_settings_only(p, st, owner, ...)
    local label = "p." .. owner.name
    check_dot(p, label, ...)
    local images, settings = collect(p, label, ...)
    if #images > 0 then fail(label .. " takes no image") end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    check_settings(p, owner, label, settings, ctx)
    st.made[owner.name] = true
    commit(st, ctx)
end

local function call_target(p, st, ...)
    check_dot(p, "p.target", ...)
    local name = ...
    if select("#", ...) ~= 1 or type(name) ~= "string" then
        fail('p.target takes one name: p.target("_input")')
    end
    if not name:match("^_[a-z0-9_]+$") then
        fail(("p.target: '%s' is not a target's name (\"_\" then [a-z0-9_]+)"):format(name))
    end
    claim(st, name, "the target '" .. name .. "'")
    if st.targets >= MAX_TARGETS then
        fail(("p.target: '%s' is past the limit of %d targets"):format(name, MAX_TARGETS))
    end
    st.made[name] = true
    st.targets = st.targets + 1
    st.chain[#st.chain + 1] = name
    return new_image(p, name, "target", #st.chain)
end

local function call_layer(p, st, names, ...)
    check_dot(p, "p.layer", ...)
    local n = ...
    if type(n) ~= "number" then
        fail("p.layer takes the layer's number first: p.layer(1, image, ...)")
    end
    local owner = names.layers[n]
    if not owner then
        local list = {}
        for _, k in ipairs(sorted_keys(names.layers)) do list[#list + 1] = tostring(k) end
        fail(("p.layer(%s): there is no such layer. Layers: %s"):format(tostring(n), table.concat(list, ", ")))
    end
    return call_drawable(p, st, owner, label_of(owner), true, select(2, ...))
end

-- p:settings() text -------------------------------------------------------

local function format_value(v)
    local t = type(v)
    if t == "string" then return ("%q"):format(v) end
    if t == "number" then return ("%.14g"):format(v) end
    if t == "table" then
        if #v == 0 then return "{}" end
        local parts = {}
        for i, item in ipairs(v) do parts[i] = ("%.14g"):format(item) end
        return "{ " .. table.concat(parts, ", ") .. " }"
    end
    return tostring(v)
end

local function settings_of(p)
    local st = states[p]
    local out = {}
    if not st.names then return out end
    out["/gl/reset"] = 1
    out["/gl/chain"] = table.concat(st.chain, " ")
    for addr, v in pairs(st.written) do out[addr] = v end
    return out
end

local function text_of(p)
    local out = settings_of(p)
    local keys = {}
    for k in pairs(out) do
        if k ~= "/gl/chain" then keys[#keys + 1] = k end
    end
    table.sort(keys)
    if out["/gl/chain"] then table.insert(keys, 1, "/gl/chain") end
    local lines = {}
    for i, k in ipairs(keys) do
        lines[i] = ('["%s"] = %s,'):format(k, format_value(out[k]))
    end
    return table.concat(lines, "\n")
end

local function method_check(self, name, form)
    if type(self) ~= "table" or not states[self] then
        fail(("p.%s() was called with a dot; it takes a colon: %s"):format(name, form))
    end
end

local methods = {
    settings = function(self)
        method_check(self, "settings", "p:settings()")
        return settings_of(self)
    end,
    print = function(self)
        method_check(self, "print", "p:print()")
        local text = text_of(self)
        if text ~= "" then print(text) end
        return self
    end,
}

Patch.__tostring = function(self) return text_of(self) end

Patch.__index = function(p, key)
    if type(key) ~= "string" then return nil end
    if methods[key] then return methods[key] end
    local st = states[p]
    local names = st.names
    if not names then
        if key == "target" then
            return function(name) return new_image(p, type(name) == "string" and name or "target", "target", nil) end
        end
        return function() return new_image(p, key, key, nil) end
    end
    if key == "target" then
        return function(...) return call_target(p, st, ...) end
    end
    if key == "layer" and next(names.layers) then
        return function(...) return call_layer(p, st, names, ...) end
    end
    local owner = names.owners[key]
    if not owner then
        fail(("p.%s is not an operation or drawable. Known: %s"):format(key, known_list(names)))
    end
    if owner.kind == "drawable" then
        local n = key:match("^layer_(%d+)$")
        if n then
            fail(("p.%s is not a call; a layer is p.layer(%s, image, ...)"):format(key, n))
        end
        return function(...)
            check_dot(p, "p." .. key, ...)
            return call_drawable(p, st, owner, "p." .. key, false, ...)
        end
    elseif owner.kind == "operation" then
        return function(...) return call_operation(p, st, owner, ...) end
    end
    return function(...) return call_settings_only(p, st, owner, ...) end
end

--- A new, empty patch. Reads the global `gl_settings` (the engine's address list
--- and user operations) once per table; without it nothing is checked.
---@return GlPatch p
function M.patch()
    local gs = rawget(_G, "gl_settings")
    local p = setmetatable({}, Patch)
    states[p] = {
        names = type(gs) == "table" and names_for(gs) or nil,
        chain = {}, made = {}, written = {}, targets = 0,
    }
    return p
end

-- A patch's code from the settings ---------------------------------------

-- Words that cannot be a local's name in the code: Lua's own, and the code's two.
local RESERVED = {}
for word in ([[and break do else elseif end false for function goto if in local nil not or
    repeat return then true until while p output]]):gmatch("%a+") do
    RESERVED[word] = true
end

local function is_name(s)
    return s:match("^[%a_][%w_]*$") ~= nil and not RESERVED[s]
end

local function same(a, b)
    if type(a) ~= "table" or type(b) ~= "table" then return a == b end
    if #a ~= #b then return false end
    for i = 1, #a do
        if a[i] ~= b[i] then return false end
    end
    return true
end

local function value_code(v)
    if is_image(v) then return v.name end
    if type(v) ~= "table" then return format_value(v) end
    local parts = {}
    for i, item in ipairs(v) do parts[i] = value_code(item) end
    return "{ " .. table.concat(parts, ", ") .. " }"
end

local function settings_code(settings)
    local parts = {}
    for i, key in ipairs(sorted_keys(settings)) do
        parts[i] = (is_name(key) and "%s = %s" or '["%s"] = %s'):format(key, value_code(settings[key]))
    end
    return "{ " .. table.concat(parts, ", ") .. " }"
end

--- The code of a patch that gives the settings `now`: what Cmd+P prints. `now`,
--- `start` and `was` are tables of address -> value: every /gl/ setting as it is,
--- at app start, and what its changes are marked against (nil: no marks). Also
--- returns the addresses that differ from `start` or `was` and that the patch
--- does not set. The code is "" if there is nothing to write or it cannot be
--- written as a patch.
---@return string code, string[] left
function M.patch_code(now, start, was)
    local changed, marked = {}, {}
    for addr, v in pairs(now) do
        if was and was[addr] ~= nil and not same(v, was[addr]) then marked[addr] = true end
        if marked[addr] or not same(v, start[addr]) then changed[addr] = v end
    end

    local p = M.patch()
    local names = states[p].names
    if not names then return "", sorted_keys(changed) end

    -- Each call is made on p and written down. What a patch refuses is left to its calls.
    local images = {} -- name -> the image of p
    local lines = {}  -- { code = , settings = the owner's: name -> address }
    local make

    local function image(name)
        if name == "motion" and not images.motion then make(names.owners.motion) end
        return images[name] or (is_source(name) and name) or nil
    end

    -- A drawable's `to`; nil if it is nowhere, or somewhere the patch has no image for.
    local function places(text)
        local list = {}
        for word in text:gmatch("%S+") do
            local place = word == "screen" and word or images[word]
            if not place then return nil end
            list[#list + 1] = place
        end
        if #list > 1 then return list end
        return list[1]
    end

    local function changed_settings(owner)
        local out = {}
        for key, addr in pairs(owner.settings) do
            local v = changed[addr]
            if v ~= nil and not owner.input_set[key] then
                if setting_rule(owner, key) then
                    out[key] = image(v)
                elseif owner.kind == "drawable" and key == "to" then
                    out[key] = places(v)
                else
                    out[key] = v
                end
            end
        end
        if owner.kind == "drawable" then
            -- the call itself switches it on
            out.enable = nil
            if now[owner.settings.enable] == false then out.enable = false end
        end
        return out
    end

    function make(owner)
        local name, args, code = owner.name, {}, {}
        local layer = owner.kind == "drawable" and name:match("^layer_(%d+)$")
        if layer then
            name, args[1], code[1] = "layer", tonumber(layer), layer
        end
        for _, input in ipairs(owner.inputs) do
            local img = image(now["/gl/" .. owner.prefix .. "/" .. input])
            if img then
                args[#args + 1], code[#code + 1] = img, value_code(img)
            end
        end
        local settings = changed_settings(owner)
        local text = "p." .. name
        if next(settings) == nil then
            text = text .. "(" .. table.concat(code, ", ") .. ")"
        else
            args[#args + 1] = settings
            local set = settings_code(settings)
            text = text .. (#code == 0 and set or ("(" .. table.concat(code, ", ") .. ", " .. set .. ")"))
        end
        local ok, img = pcall(function() return p[name](unpack(args)) end)
        if not ok then return false end
        if is_image(img) then
            images[img.name] = img
            text = ("local %s = %s"):format(img.name, text)
        end
        lines[#lines + 1] = { code = text, settings = owner.settings }
        return true
    end

    local ok = true
    for word in (now["/gl/chain"] or ""):gmatch("%S+") do
        local owner = names.owners[word]
        if word:sub(1, 1) == "_" then
            local made, img = pcall(function() return p.target(word) end)
            ok = ok and made
            images[word] = made and img or nil
            lines[#lines + 1] = { code = ('local %s = p.target("%s")'):format(word, word), settings = {} }
        elseif not (owner and owner.kind == "operation" and is_name(word) and make(owner)) then
            ok = false
        end
    end

    -- then motion if nothing read it, the settings-only owners, the drawables as they are drawn
    local rank = { operation = 1, settings = 2, drawable = 3 }
    local others = {}
    for name, owner in pairs(names.owners) do
        local any = false
        for _, addr in pairs(owner.settings) do any = any or changed[addr] ~= nil end
        if any and (owner.kind ~= "operation" or (name == "motion" and not images.motion)) then
            others[#others + 1] = owner
        end
    end
    local function order(owner)
        return owner.kind == "drawable" and now[owner.settings.order] or 0
    end
    table.sort(others, function(a, b)
        if a.kind ~= b.kind then return rank[a.kind] < rank[b.kind] end
        if order(a) ~= order(b) then return order(a) < order(b) end
        return a.name < b.name
    end)
    for _, owner in ipairs(others) do make(owner) end

    -- The patch must send what `now` holds, and nothing else.
    local sent = settings_of(p)
    for addr, v in pairs(sent) do
        if addr ~= "/gl/reset" and not same(v, now[addr]) then ok = false end
    end
    if not ok or #lines == 0 then return "", sorted_keys(changed) end

    local left = {}
    for _, addr in ipairs(sorted_keys(changed)) do
        if sent[addr] == nil then left[#left + 1] = addr end
    end

    local function marks(settings)
        local list = {}
        for _, key in ipairs(sorted_keys(settings)) do
            local addr = settings[key]
            if marked[addr] and sent[addr] ~= nil then
                list[#list + 1] = ("%s was %s"):format(key, format_value(was[addr]))
            end
        end
        return #list > 0 and " -- " .. table.concat(list, ", ") or ""
    end

    local out = { 'local p = require("lib.gl").patch()' }
    if marked["/gl/chain"] then -- no call holds the chain, so its mark has lines of its own
        local function listed(chain) return chain ~= "" and chain or "(empty)" end
        out[2] = "-- the chain changed since the cue started:"
        out[3] = "--   was: " .. listed(was["/gl/chain"])
        out[4] = "--   now: " .. listed(now["/gl/chain"])
    end
    for _, line in ipairs(lines) do out[#out + 1] = line.code .. marks(line.settings) end
    out[#out + 1] = "output:set(p:settings())"
    return table.concat(out, "\n") .. "\n", left
end

-- The editor help: lua_ls types of the calls --------------------------------

local LUA_KEYWORDS = {}
for word in ([[and break do else elseif end false for function goto if in local nil not or
    repeat return then true until while]]):gmatch("%a+") do
    LUA_KEYWORDS[word] = true
end

local function is_identifier(s)
    return s:match("^[%a_][%w_]*$") ~= nil and not LUA_KEYWORDS[s]
end

-- One line of text: every run of whitespace is one space.
local function fold(s)
    return (tostring(s or ""):gsub("%s+", " "):gsub("^ ", ""):gsub(" $", ""))
end

local function quoted(s)
    return '"' .. s:gsub('[\\"]', "\\%0"):gsub("\n", "\\n"):gsub("\r", "\\r") .. '"'
end

local LUA_TYPES = {
    float = "number", int = "integer", bool = "boolean|0|1", color = "number[]",
    ["float[]"] = "number[]", string = "string",
}

local FRAME_WIDTH = 80

-- The call written out with the settings that have a start value, wrapped at
-- FRAME_WIDTH; `open` and `close` hold the arguments before and after the table.
local function call_lines(head, items, open, close)
    local lines, current = {}, "---" .. head .. open
    for i, item in ipairs(items) do
        local piece = item .. (i < #items and "," or (" " .. close))
        if i > 1 and #current + 1 + #piece > FRAME_WIDTH then
            lines[#lines + 1] = current
            current = "---    " .. piece
        else
            current = current .. " " .. piece
        end
    end
    lines[#lines + 1] = current
    return lines
end

--- The text of gl_types.lua: the calls of a patch and their settings, for
--- lua_ls. `info` is { settings = address -> { type, min, max, description,
--- start, choices }, sources = { names }, descriptions = operation -> text }.
--- Reads the global gl_settings. The hand-written half is lib/gl/types.lua.
---@param info table
---@return string
function M.types_code(info)
    local gs = rawget(_G, "gl_settings")
    if type(gs) ~= "table" then error("lib.gl types_code: there is no gl_settings", 2) end
    local names = names_for(gs)
    local by_address = info.settings or {}
    local out = {
        "---@meta",
        "-- Generated by lua_core at boot from the GL settings, through lib.gl; "
            .. "rewritten when it changes. Do not edit.",
        "-- The calls of a GL patch (lib.gl) and their settings. "
            .. "The hand-written half is lua-lib/lib/gl/types.lua.",
        "",
        "--- An image source, by name.",
    }
    local function add(line) out[#out + 1] = line end

    local sources, cv = info.sources or {}, {}
    if #sources == 0 then
        add("---@alias GlSource string")
    else
        add("---@alias GlSource")
        for _, name in ipairs(sources) do
            add("---| " .. quoted(name))
            if name:sub(1, 3) == "cv_" then cv[#cv + 1] = name end
        end
    end
    add("")
    add("--- A source a mask input or setting takes: the CV textures.")
    if #cv == 0 then
        add("---@alias GlMaskSource GlMask")
    else
        add("---@alias GlMaskSource")
        for _, name in ipairs(cv) do add("---| " .. quoted(name)) end
    end

    -- the owners that have a p.<name> or a layer
    local owners = {}
    for name, owner in pairs(names.owners) do
        local own_call = name == "target" or name == "settings" or name == "print"
        if is_identifier(name) and not own_call then owners[#owners + 1] = owner end
    end
    table.sort(owners, function(a, b) return a.name < b.name end)

    local function is_layer(owner)
        return owner.kind == "drawable" and owner.name:match("^layer_%d+$") ~= nil
    end

    local function field_type(owner, key, entry)
        if owner.kind == "drawable" and key == "to" then return "GlTo" end
        local rule = setting_rule(owner, key)
        if rule == "mask" then return "GlMask|GlMaskSource" end
        if rule == "any" then return "GlImage|GlSource" end
        if not entry then return "any" end
        if entry.type == "string" and entry.choices then
            local list = {}
            for _, choice in ipairs(entry.choices) do
                if choice ~= "" then list[#list + 1] = quoted(choice) end
            end
            if #list > 0 then return table.concat(list, "|") end
        end
        return LUA_TYPES[entry.type] or "any"
    end

    -- The start value as patch code, nil when a patch cannot say it.
    local function start_code(owner, key, entry)
        local v = entry and entry.start
        if v == nil then return nil end
        if setting_rule(owner, key) and not is_source(v) then return nil end
        if owner.kind == "drawable" and key == "to" and v ~= "screen" then return nil end
        return value_code(v)
    end

    local function field_keys(owner)
        local keys = {}
        for key in pairs(owner.settings) do
            if not owner.input_set[key] then keys[#keys + 1] = key end
        end
        table.sort(keys)
        return keys
    end

    for _, owner in ipairs(owners) do
        add("")
        add("---@class (exact) GlArgs." .. owner.name)
        for _, key in ipairs(field_keys(owner)) do
            local entry = by_address[owner.settings[key]]
            local parts = {}
            if entry then
                if fold(entry.description) ~= "" then parts[#parts + 1] = fold(entry.description) end
                if (entry.type == "float" or entry.type == "int") and entry.min and entry.max then
                    parts[#parts + 1] = format_value(entry.min) .. ".." .. format_value(entry.max)
                end
                local start = start_code(owner, key, entry)
                if start then parts[#parts + 1] = "start " .. start end
            end
            add(("---@field %s? %s%s"):format(
                is_identifier(key) and key or ('["%s"]'):format(key), field_type(owner, key, entry),
                #parts > 0 and "  " .. table.concat(parts, " · ") or ""))
        end
    end

    add("")
    add("---@class GlPatchDefs")
    add("local GlPatchDefs = {}")

    -- the calls
    local function doc_head(description, does)
        local lines = {}
        if description and description ~= "" then lines[#lines + 1] = "--- " .. description end
        lines[#lines + 1] = "--- " .. does
        lines[#lines + 1] = "---"
        return lines
    end

    local function described(name)
        local text = BUILTIN_DESCRIPTIONS[name] or (info.descriptions or {})[name]
        return text and fold(text) or nil
    end

    -- "key = value" for every setting of the owner that has a start, `enable` of a drawable left out
    local function start_items(owner)
        local items = {}
        for _, key in ipairs(field_keys(owner)) do
            if not (owner.kind == "drawable" and key == "enable") then
                local start = start_code(owner, key, by_address[owner.settings[key]])
                if start then
                    items[#items + 1] = (is_identifier(key) and "%s = %s" or '["%s"] = %s'):format(key, start)
                end
            end
        end
        return items
    end

    local calls = {}
    for _, owner in ipairs(owners) do
        if not is_layer(owner) then
            local name, does, returns = owner.name, nil, nil
            local params = {}
            local ins = owner.inputs
            local class = "GlArgs." .. name
            local function names_of(i)
                local input = ins[i]
                if is_identifier(input) and input ~= "settings" and input ~= "n" then return input end
                return #ins == 1 and "image" or ("image" .. i)
            end
            local call_args = {}
            if owner.kind == "operation" and #ins > 0 then
                for i, input in ipairs(ins) do
                    local rule = input_rule(owner, input)
                    local ty = rule == "target" and "GlTarget"
                        or rule == "mask" and "GlMask|GlMaskSource" or "GlImage|GlSource"
                    local pname = names_of(i)
                    if i == 1 then
                        params[#params + 1] = { pname, ty }
                        call_args[#call_args + 1] = pname
                    else
                        params[#params + 1] = { pname .. "?", ty .. "|" .. class }
                        call_args[#call_args + 1] = "[" .. pname .. "]"
                    end
                end
            elseif owner.kind == "drawable" and #ins > 0 then
                params[#params + 1] = { "image?", "GlImage|GlSource|" .. class }
                call_args[#call_args + 1] = "[image]"
            end
            params[#params + 1] = { "settings?", class }
            if owner.kind == "operation" then
                returns = MASK_KINDS[name] and "GlMask" or "GlImage"
                does = name == "motion" and "Not listed in /gl/chain, and takes no image; returns its mask."
                    or "Listed in /gl/chain where it is called; returns its image."
            elseif owner.kind == "drawable" then
                does = "The call switches it on (an `enable` in the settings wins); returns nothing."
            else
                does = "Settings only; returns nothing."
            end
            local lines = doc_head(described(name), does)
            lines[#lines + 1] = "---```lua"
            local items = start_items(owner)
            local head = "p." .. name
            if #call_args > 0 then
                local open = "(" .. table.concat(call_args, ", ")
                if #items > 0 then
                    for _, l in ipairs(call_lines(head .. open .. ",", items, " {", "})")) do
                        lines[#lines + 1] = l
                    end
                else
                    lines[#lines + 1] = "---" .. head .. open .. ")"
                end
            elseif #items > 0 then
                for _, l in ipairs(call_lines(head .. "{", items, "", "}")) do lines[#lines + 1] = l end
            else
                lines[#lines + 1] = "---" .. head .. "()"
            end
            lines[#lines + 1] = "---```"
            calls[#calls + 1] = { name = name, lines = lines, params = params, returns = returns }
        end
    end

    -- layers: one call, an overload per layer
    local numbers = {}
    for n in pairs(names.layers) do numbers[#numbers + 1] = n end
    table.sort(numbers)
    if #numbers > 0 then
        local lines = doc_head(described("layer"), "Layer n: the call switches it on; returns nothing.")
        lines[#lines + 1] = "---```lua"
        lines[#lines + 1] = "---p.layer(n, image, [settings])"
        lines[#lines + 1] = "---```"
        local ns, classes = {}, {}
        for i, n in ipairs(numbers) do
            ns[i], classes[i] = tostring(n), "GlArgs." .. names.layers[n].name
        end
        local params = {
            { "n", table.concat(ns, "|") }, { "image", "GlImage|GlSource" },
            { "settings?", table.concat(classes, "|") },
        }
        local overloads = {}
        for i, n in ipairs(numbers) do
            overloads[i] = ("---@overload fun(n: %d, image: GlImage|GlSource, settings?: %s)"):format(
                n, classes[i])
        end
        calls[#calls + 1] = { name = "layer", lines = lines, params = params, overloads = overloads }
    end
    table.sort(calls, function(a, b) return a.name < b.name end)

    for _, call in ipairs(calls) do
        add("")
        for _, line in ipairs(call.lines) do add(line) end
        local pnames = {}
        for i, prm in ipairs(call.params) do
            add(("---@param %s %s"):format(prm[1], prm[2]))
            pnames[i] = (prm[1]:gsub("%?$", ""))
        end
        if call.returns then add("---@return " .. call.returns) end
        for _, line in ipairs(call.overloads or {}) do add(line) end
        add(("function GlPatchDefs.%s(%s) end"):format(call.name, table.concat(pnames, ", ")))
    end
    return table.concat(out, "\n") .. "\n"
end

return M
