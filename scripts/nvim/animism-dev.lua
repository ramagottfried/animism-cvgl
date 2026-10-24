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
