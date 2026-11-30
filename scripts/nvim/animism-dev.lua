-- Loaded into nvim by bin/animism-dev; needs $ANIMISM_ROOT.
--
-- gf on require("lib.sc") resolves the way the engine does: <root>/<module>.lua for each
-- package_paths root, files only. Vim's own search would stop at lua-lib/lib/sc/ (the folder
-- beside sc.lua) before trying the suffix.

local root = vim.env.ANIMISM_ROOT
local roots = { root .. '/lua-lib', root .. '/lua-lib/lib' }

function _G.animism_includeexpr(fname)
  local module = fname:gsub('%.', '/')
  for _, dir in ipairs(roots) do
    local path = dir .. '/' .. module .. '.lua'
    if vim.fn.filereadable(path) == 1 then
      return path
    end
  end
  return require('vim._ftplugin.lua').includeexpr(fname)
end

local function apply(buf)
  vim.bo[buf].includeexpr = 'v:lua.animism_includeexpr(v:fname)'
end

vim.api.nvim_create_autocmd('FileType', {
  pattern = 'lua',
  callback = function(ev) apply(ev.buf) end,
})
for _, buf in ipairs(vim.api.nvim_list_bufs()) do
  if vim.bo[buf].filetype == 'lua' then apply(buf) end
end

-- Tabs named by t:name (set by animism-dev's --cpp layout) show that name and the focused file;
-- the rest show the file as the default tabline does
function _G.animism_tabline()
  local s = ''
  for nr = 1, vim.fn.tabpagenr('$') do
    local win = vim.fn.tabpagewinnr(nr)
    local file = vim.fn.fnamemodify(vim.fn.bufname(vim.fn.tabpagebuflist(nr)[win]), ':t')
    if file == '' or file:match('^neo%-tree') then file = nil end
    local name = vim.fn.gettabvar(nr, 'name', '')
    local label = name ~= '' and (file and name .. ': ' .. file or name) or (file or '[No Name]')
    s = s .. (nr == vim.fn.tabpagenr() and '%#TabLineSel#' or '%#TabLine#')
      .. '%' .. nr .. 'T ' .. label .. ' '
  end
  return s .. '%#TabLineFill#%T'
end
vim.o.tabline = '%!v:lua.animism_tabline()'

-- --cpp layout: tab 1 the repo, tab 2 the project (tcd'd there), each with its own Neo-tree.
-- A named tab gets its tree the first time it is entered: neo-tree opens async, and two opens
-- issued back to back at startup clash (one tree goes missing, the wrong tab ends up current)
local function show_tree()
  if vim.t.name and not vim.t.tree_shown then
    vim.t.tree_shown = true
    require('neo-tree.command').execute({ action = 'show', dir = vim.fn.getcwd(-1, 0) })
  end
end

function _G.animism_cpp_tabs()
  local proj = vim.env.ANIMISM_PROJ
  vim.t.name = vim.fn.fnamemodify(root, ':t')
  vim.cmd('tabnew')
  vim.cmd('tcd ' .. vim.fn.fnameescape(proj))
  vim.t.name = vim.fn.fnamemodify(proj, ':t')
  vim.cmd('tabfirst')
  vim.api.nvim_create_autocmd('TabEnter', { callback = show_tree })
  show_tree()
end

-- OSC address completion for table keys, the one place lua_ls offers none:
--   output:set({ ["/gl/fe|
-- The addresses come from the project's osc_types.lua (written by lua_core at boot), found upward
-- from the buffer. `output:add("/` is left to lua_ls.
local osc_types = {}  -- path -> { mtime, items }
local function load_osc_types(buf)
  local dir = vim.fs.dirname(vim.api.nvim_buf_get_name(buf))
  local path = vim.fs.find('osc_types.lua', { upward = true, path = dir })[1]
  local stat = path and vim.uv.fs_stat(path)
  if not stat then return end
  local cached = osc_types[path]
  if cached and cached.mtime == stat.mtime.sec then return cached.items end
  local items = {}
  for line in io.lines(path) do
    local addr, info = line:match('^%-%-%-| "([^"]+)" # (.*)$')
    if addr then
      local menu, desc = info, ''
      local cut = info:find(' — ', 1, true)
      if cut then menu, desc = info:sub(1, cut - 1), info:sub(cut + #' — ') end
      items[#items + 1] = { word = addr, menu = menu, info = desc, icase = 1, user_data = 'osc_addr' }
    end
  end
  osc_types[path] = { mtime = stat.mtime.sec, items = items }
  return items
end

-- text typed so far after  ["  under the cursor, or nil when not in a key string
local function osc_key_typed()
  local col = vim.api.nvim_win_get_cursor(0)[2]
  return vim.api.nvim_get_current_line():sub(1, col):match('%[%s*"(/[^"]*)$')
end

-- lua_ls offers its own string completions there and would replace this menu: drop them
local osc_vim_complete = vim.fn.complete
vim.fn.complete = function(startcol, matches)
  local first = matches[1] or (matches.words or {})[1]
  if vim.bo.filetype == 'lua' and not (type(first) == 'table' and first.user_data == 'osc_addr')
    and osc_key_typed() then return end
  return osc_vim_complete(startcol, matches)
end

-- after accepting or dismissing the menu, wait for the next edit before offering it again
vim.api.nvim_create_autocmd('CompleteDone', {
  pattern = '*.lua',
  callback = function(ev) vim.b[ev.buf].osc_addr_tick = vim.b[ev.buf].changedtick end,
})

-- output:add("/ : lua_ls has the addresses, but / is not one of its trigger characters, so the menu
-- opened by the quote closes on the slash. Ask for it again, only right after a quote (a / that
-- divides opens nothing).
vim.api.nvim_create_autocmd('TextChangedI', {
  pattern = '*.lua',
  callback = function()
    local col = vim.api.nvim_win_get_cursor(0)[2]
    local before = vim.api.nvim_get_current_line():sub(1, col)
    if before:match('"/$') and not before:match('%[%s*"/$') and vim.lsp.completion then
      vim.lsp.completion.get()
    end
  end,
})
vim.api.nvim_create_autocmd({ 'TextChangedI', 'CursorMovedI' }, {
  pattern = '*.lua',
  callback = function(ev)
    if vim.b[ev.buf].osc_addr_tick == vim.b[ev.buf].changedtick then return end
    local typed = osc_key_typed()
    if not typed then return end
    if vim.fn.pumvisible() == 1 then
      local cur = vim.fn.complete_info({ 'items' }).items[1]
      if cur and cur.user_data == 'osc_addr' then return end  -- ours: Vim narrows it as you type
    end
    local items = load_osc_types(ev.buf)
    if not items then return end
    if typed ~= '/' then items = vim.fn.matchfuzzy(items, typed, { key = 'word' }) end
    if #items > 0 then vim.fn.complete(vim.api.nvim_win_get_cursor(0)[2] - #typed + 1, items) end
  end,
})

-- Tab inside  ["/addr|"]  : finish the key and go to the value,  ["/addr"] = |,
-- With the address menu open, Tab first takes the highlighted item (or keeps what was typed).
-- Anywhere else Tab is unchanged: the next snippet field, else a tab.
local function osc_key_to_value()
  local row, col = unpack(vim.api.nvim_win_get_cursor(0))
  local line = vim.api.nvim_get_current_line()
  local before, after = line:sub(1, col), line:sub(col + 1)
  local done = after:match('^"%s*%]%s*=%s*')                -- the key already has its  = : jump past it
  if done then
    vim.api.nvim_win_set_cursor(0, { row, col + #done })
    return
  end
  local close = after:match('^"%s*%]') or after:match('^"') or ''  -- what autopairs left after the cursor
  local rest = after:sub(#close + 1)
  local head = before .. '"] = '
  vim.api.nvim_set_current_line(head .. (rest:match('^%s*,') and '' or ',') .. rest)
  vim.api.nvim_win_set_cursor(0, { row, #head })
end

local function osc_tab()
  if osc_key_typed() then
    if vim.fn.pumvisible() == 1 then
      local key = vim.fn.complete_info({ 'selected' }).selected ~= -1 and '<C-y>' or '<C-e>'
      vim.api.nvim_feedkeys(vim.api.nvim_replace_termcodes(key, true, false, true), 'n', false)
      vim.schedule(function() if osc_key_typed() then osc_key_to_value() end end)
    else
      osc_key_to_value()
    end
  elseif vim.snippet.active({ direction = 1 }) then
    vim.snippet.jump(1)
  else
    vim.api.nvim_feedkeys(vim.api.nvim_replace_termcodes('<Tab>', true, false, true), 'n', false)
  end
end

local function map_osc_tab(buf)
  vim.keymap.set('i', '<Tab>', osc_tab, { buffer = buf, desc = 'OSC key: go to the value' })
end
vim.api.nvim_create_autocmd('FileType', { pattern = 'lua', callback = function(ev) map_osc_tab(ev.buf) end })
for _, b in ipairs(vim.api.nvim_list_bufs()) do
  if vim.api.nvim_buf_is_loaded(b) and vim.bo[b].filetype == 'lua' then map_osc_tab(b) end
end
