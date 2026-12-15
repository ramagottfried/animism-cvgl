#include "lua/CueRunner.hpp"
#include "lua/ffi/CVAnalysis_FFI.hpp"
#include "lua/ffi/MapOSC_FFI.hpp"
#include "io/MidiManager.hpp"
#include "sc/SuperColliderManager.hpp"
#include "lua/ffi/SuperColliderManager_FFI.hpp"
#include "lua/ffi/Utility_FFI.hpp"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>

static const char *CUE_MANAGER_SCRIPT = R"lua(

CueManager = {}
CueManager.cue_order = nil

-- Reads the cue order file into self.cue_order. On a failed read the previous order is kept.
function CueManager:load_order()
  -- Get cue order filename from global (set by C++) or use default
  local order_file = CVGL_CUE_ORDER_FILE or "set-cue-order"

  package.loaded[order_file] = nil
  local ok, order = pcall(require, order_file)
  if ok and type(order) == "table" then
    self.cue_order = order
  else
    print("WARNING: Could not load " .. order_file .. ".lua: " .. tostring(order))
  end
end

-- A cue name's canonical form: one trailing ".lua" stripped, "/" as ".", as require names it.
function CueManager:canonical(name)
  name = tostring(name):gsub("%.lua$", "")
  return (name:gsub("/", "."))
end

-- True for a name that would leave the cue folders: empty, absolute, home-relative or with "..".
local function refused(name)
  return name == "" or name:find("^[/~.]") ~= nil or name:find("..", 1, true) ~= nil
end

-- The first index whose entry is the cue `cname`, else 0. Reads self.cue_order as last loaded.
function CueManager:index_of(cname)
  for i = 1, #(self.cue_order or {}) do
    if self:canonical(self.cue_order[i]) == cname then
      return i
    end
  end
  return 0
end

-- The file of the cue `cname`, found in the cue folder, then lua-lib/cues (CVGL_CUE_PATH).
function CueManager:path_of(cname)
  if refused(cname) then
    return nil, "cue names are relative to the cue folder or lua-lib/cues: " .. cname
  end
  local path, err = package.searchpath(cname, CVGL_CUE_PATH or "")
  if not path then
    return nil, "no cue named " .. cname .. ":" .. err
  end
  return path
end

-- For a name typed by a user: returns cname, index, found, err.
function CueManager:lookup(name)
  self:load_order()
  name = tostring(name)
  local cname = self:canonical(name)
  if refused(name) then
    return cname, 0, false, "cue names are relative to the cue folder or lua-lib/cues: " .. name
  end
  local path, err = self:path_of(cname)
  return cname, self:index_of(cname), path ~= nil, err
end

-- Loads a cue file. `cname` nil or "": the cue listed at `number`. Returns module|nil, cname,
-- number, where number is the one given if the order still lists cname there, else cname's
-- first index (0 when unlisted).
function CueManager:load(cname, number)
  self:load_order()

  if cname == nil or cname == "" then
    local entry = self.cue_order and self.cue_order[number]
    if not entry then
      print("ERROR: No cue at index " .. number)
      return nil, "", number
    end
    cname = self:canonical(entry)
  end

  local listed = self.cue_order and self.cue_order[number]
  if not (listed and self:canonical(listed) == cname) then
    number = self:index_of(cname)
  end

  if number > 0 then
    print("Loading cue: " .. number .. " -> " .. cname)
  else
    print("Loading cue: " .. cname .. " (not in the cue order)")
  end

  local path, err = self:path_of(cname)
  if not path then
    print("ERROR loading cue: " .. tostring(err))
    return nil, cname, number
  end
  local chunk, lerr = loadfile(path)
  if not chunk then
    print("ERROR loading cue: " .. tostring(lerr))
    return nil, cname, number
  end
  local ok, mod = pcall(chunk, cname)
  if ok and type(mod) == "table" then
    return mod, cname, number
  end
  print("ERROR loading cue: " .. tostring(mod))
  return nil, cname, number
end

function CueManager:names()
  local out = {}
  for i = 1, #(self.cue_order or {}) do
    out[i] = tostring(self.cue_order[i])
  end
  return out
end

return CueManager
)lua";

void CueRunner::CueFileWatcher::handleFileAction(efsw::WatchID watchid, const std::string &dir,
                                                 const std::string &filename, efsw::Action action,
                                                 std::string oldFilename)
{
  if ((action == efsw::Actions::Add || action == efsw::Actions::Delete ||
       action == efsw::Actions::Moved) &&
      m_runner->isUnderSharedCues(dir))
  {
    m_runner->rescanSharedCues();
  }

  if (action != efsw::Actions::Modified)
  {
    return;
  }

  if (std::filesystem::path(filename).extension() != ".lua")
  {
    return;
  }

  // A MIDI map is read once at startup: warn instead of reloading the cue.
  if (dir.find("/midi") != std::string::npos || dir.find("\\midi") != std::string::npos)
  {
    std::cerr << "\033[1;33m[MIDI MAPPING CHANGED] " << filename
              << " - Restart app to apply changes\033[0m" << std::endl;
    return;
  }

  // Runs on the watcher's thread; sets the flag the main thread polls.
  std::cout << "Watcher detected modification: " << filename << std::endl;
  m_runner->m_cueNeedsReload = true;
}

CueRunner::CueRunner(SuperColliderManager *scManager, const std::vector<std::string> &packagePaths,
                     const std::string &cueDirectory, const std::string &sharedCueDirectory,
                     const std::string &watchDirectory, const std::string &cueOrderFile,
                     int defaultCueNumber, int defaultClockRate,
                     const std::vector<std::string> &midiDevices)
    : m_cueDirectory(cueDirectory), m_cueOrderFile(cueOrderFile),
      m_luaWrapper(std::make_unique<LuaWrapper>()), m_clockRate(defaultClockRate),
      m_scManager(scManager)
{
  m_pieceStartTime = sys_clock_t::now();
  m_cueStartTime = m_pieceStartTime;

  CVAnalysis_FFI::init(m_luaWrapper->ptr());
  MapOSC_FFI::init(m_luaWrapper->ptr());
  Utility_FFI::init(m_luaWrapper->ptr());

  // The global `sc` is the SuperColliderManager.
  if (scManager)
  {
    SuperColliderManager_FFI::init(m_luaWrapper->ptr());
    pushObjectToLua(*scManager, "cvgl.SuperColliderManager");
    lua_setglobal(m_luaWrapper->ptr(), "sc");
  }
  if (!midiDevices.empty())
  {
    m_midiResults = m_midiManager.openPorts(midiDevices);
    m_midiManager.setHandler([this](const MidiMessage &msg) { processMidiMessage(msg); });
  }

  if (!sharedCueDirectory.empty() && std::filesystem::is_directory(sharedCueDirectory))
  {
    m_sharedCueDirectory = sharedCueDirectory;
    std::error_code ec;
    m_sharedCueRoot = std::filesystem::canonical(m_sharedCueDirectory, ec).string();
    rescanSharedCues();
  }

  bool success = initializeCueSystem(packagePaths, defaultCueNumber);
  if (!success)
  {
    std::cerr << "\033[1;31mFATAL: CueRunner failed to initialize cue system.\033[0m" << std::endl;
  }

  if (m_clockRate > 0)
  {
    startTimer(m_clockRate);
  }

  if (!watchDirectory.empty())
  {
    std::cout << "Starting event-driven file watcher for: " << watchDirectory << std::endl;

    m_fileWatcher = std::make_unique<efsw::FileWatcher>();
    m_cueFileListener = std::make_unique<CueFileWatcher>(this);

    m_cueWatchId =
        m_fileWatcher->addWatch(watchDirectory, m_cueFileListener.get(), true /* recursive */);
    if (!m_sharedCueDirectory.empty())
    {
      m_sharedCueWatchId = m_fileWatcher->addWatch(m_sharedCueDirectory, m_cueFileListener.get(),
                                                   true /* recursive */);
    }

    // The watcher runs its own thread.
    m_fileWatcher->watch();
  }
  else
  {
    std::cerr << "Warning: no directory to watch, so cues will not hot-reload." << std::endl;
  }
}

CueRunner::~CueRunner()
{
  stopTimer();

  if (m_fileWatcher && m_cueWatchId > 0)
  {
    m_fileWatcher->removeWatch(m_cueWatchId);
  }
  if (m_fileWatcher && m_sharedCueWatchId > 0)
  {
    m_fileWatcher->removeWatch(m_sharedCueWatchId);
  }
  // The watcher's thread writes the cue list: end it before any member is destroyed.
  m_fileWatcher.reset();
  unref(m_cueInitFnRef.exchange(LUA_NOREF));
  unref(m_cueUpdateFnRef.exchange(LUA_NOREF));
  unref(m_cueCloseFnRef.exchange(LUA_NOREF));
}

void CueRunner::loadMidiMap(const std::string &device, const std::string &luaFilePath)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_midiParsers[device].loadFromLua(m_luaWrapper.get(), luaFilePath);
}

void CueRunner::loadKeyboardMap(const std::string &luaFilePath)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_keyboardParser.loadFromLua(m_luaWrapper.get(), luaFilePath);

  // Every other key reaches the cue as a "key" event, so say once which ones do
  // not. Without this a cue binding a trigger to a claimed key just never fires,
  // and nothing anywhere says why. Printed at load, not per keystroke.
  if (m_keyboardParser.hasMappings())
  {
    std::cout << "\033[1;32mKeyboard reserved for cue nav: " << m_keyboardParser.describeMappings()
              << "\033[0m" << std::endl;
  }
}

bool CueRunner::processKeyPress(int glfwKey, int mods)
{
  const auto action = m_keyboardParser.processKey(glfwKey, mods);
  if (!action)
    return false;

  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  const int current = m_currentCueNumber.load();

  if (action->action == "cue" && action->intValue)
  {
    std::cout << "Keyboard: Setting cue to " << *action->intValue << std::endl;
    enterCue(*action->intValue);
  }
  else if (action->action == "cue_next")
  {
    std::cout << "Keyboard: Cue next -> " << current + 1 << std::endl;
    enterCue(current + 1);
  }
  else if (action->action == "cue_prev")
  {
    const int newCue = std::max(1, current - 1);
    std::cout << "Keyboard: Cue prev -> " << newCue << std::endl;
    enterCue(newCue);
  }
  else if (action->action == "reload_cue")
  {
    std::cout << "Keyboard: Reloading current cue" << std::endl;
    loadCue();
  }
  else
  {
    return false;
  }
  return true;
}

void CueRunner::reloadCue()
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  loadCue();
}

std::optional<cue_app::PatchCode> CueRunner::patchCode(const cue_app::SettingValues &now,
                                                       const cue_app::SettingValues &start,
                                                       const cue_app::SettingValues *was)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  lua_State *L = m_luaWrapper->ptr();
  const int top = lua_gettop(L);

  const std::string chunk =
      "return require(\"lib.gl\").patch_code(" + cue_app::formatLuaTable(now) + ", " +
      cue_app::formatLuaTable(start) + ", " +
      (was ? cue_app::formatLuaTable(*was) : std::string("nil")) + ")";

  std::string error;
  std::optional<cue_app::PatchCode> result;
  if (luaL_loadbuffer(L, chunk.data(), chunk.size(), "=patch") != 0 ||
      lua_pcall(L, 0, 2, 0) != 0)
  {
    const char *msg = lua_tostring(L, -1);
    error = msg ? msg : "unknown error";
  }
  else if (lua_type(L, top + 1) != LUA_TSTRING || !lua_istable(L, top + 2))
    error = "patch_code returned something other than a string and a table";
  else
  {
    cue_app::PatchCode code;
    size_t len = 0;
    const char *text = lua_tolstring(L, top + 1, &len);
    code.text.assign(text, len);
    const int n = (int)lua_objlen(L, top + 2);
    for (int i = 1; i <= n; ++i)
    {
      lua_rawgeti(L, top + 2, i);
      size_t alen = 0;
      const char *a = lua_tolstring(L, -1, &alen);
      if (a)
        code.left.emplace_back(a, alen);
      lua_pop(L, 1);
    }
    result = std::move(code);
  }
  lua_settop(L, top);

  if (!result)
    std::cerr << "[settings] no GL patch: " << error << std::endl;
  return result;
}

std::optional<std::string> CueRunner::glTypesCode(const std::string &info)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  lua_State *L = m_luaWrapper->ptr();
  const int top = lua_gettop(L);

  const std::string chunk = "return require(\"lib.gl\").types_code(" + info + ")";

  std::string error;
  std::optional<std::string> result;
  if (luaL_loadbuffer(L, chunk.data(), chunk.size(), "=gl_types") != 0 ||
      lua_pcall(L, 0, 1, 0) != 0)
  {
    const char *msg = lua_tostring(L, -1);
    error = msg ? msg : "unknown error";
  }
  else if (lua_type(L, top + 1) != LUA_TSTRING)
    error = "types_code returned something other than a string";
  else
  {
    size_t len = 0;
    const char *text = lua_tolstring(L, top + 1, &len);
    result = std::string(text, len);
  }
  lua_settop(L, top);

  if (!result)
    std::cerr << "[gl] no gl_types.lua: " << error << std::endl;
  return result;
}

bool CueRunner::evalLua(const std::string &code)
{
  bool ok = false;
  MapOSC toSend;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    lua_State *L = m_luaWrapper->ptr();
    const int top = lua_gettop(L);

    // The `lua` REPL's rule: an expression first, so results print; else a statement.
    const std::string asExpr = "return " + code;
    bool compiled = luaL_loadbuffer(L, asExpr.data(), asExpr.size(), "=repl") == 0;
    if (!compiled)
    {
      lua_pop(L, 1);
      compiled = luaL_loadbuffer(L, code.data(), code.size(), "=repl") == 0;
      if (!compiled)
      {
        std::cerr << lua_tostring(L, -1) << std::endl;
        lua_settop(L, top);
        return false;
      }
    }

    m_evalOutput.clear();
    pushObjectToLua(m_evalOutput, "cvgl.MapOSC");
    lua_setglobal(L, "output");
    pushObjectToLua(m_stateCache, "cvgl.MapOSC");
    lua_setglobal(L, "state");

    // pcall installs the traceback handler and prints the error itself.
    ok = m_luaWrapper->pcall(0, LUA_MULTRET);
    if (ok)
    {
      const int n = lua_gettop(L) - top;
      std::string line;
      for (int i = 1; i <= n; ++i)
      {
        lua_getglobal(L, "tostring");
        lua_pushvalue(L, top + i);
        const char *s = lua_pcall(L, 1, 1, 0) == 0 ? lua_tostring(L, -1) : nullptr;
        if (i > 1)
          line += '\t';
        line += s ? s : "<tostring failed>";
        lua_pop(L, 1);
      }
      if (n > 0)
        std::cout << line << std::endl;
    }

    lua_pushnil(L);
    lua_setglobal(L, "output");
    lua_pushnil(L);
    lua_setglobal(L, "state");
    lua_settop(L, top);

    if (!m_evalOutput.getMap().empty())
      toSend = m_evalOutput;
    m_evalOutput.clear();
  }

  sendOutput(toSend);
  return ok;
}

bool CueRunner::globalIsNil(const std::string &name)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  lua_State *L = m_luaWrapper->ptr();
  lua_getglobal(L, name.c_str());
  const bool isNil = lua_isnil(L, -1);
  lua_pop(L, 1);
  return isNil;
}

bool CueRunner::isReservedKey(int glfwKey) const
{
  return m_keyboardParser.isReserved(glfwKey);
}

namespace
{
// Shared by the key and mouse event bundles: modifier state as an int bitmask plus named flags.
void addModifiers(MapOSC &bundle, const std::string &prefix, int mods)
{
  bundle.addMessage(prefix + "/mods", mods);
  bundle.addMessage(prefix + "/shift", (mods & GLFW_MOD_SHIFT) ? 1 : 0);
  bundle.addMessage(prefix + "/ctrl", (mods & GLFW_MOD_CONTROL) ? 1 : 0);
  bundle.addMessage(prefix + "/alt", (mods & GLFW_MOD_ALT) ? 1 : 0);
  bundle.addMessage(prefix + "/cmd", (mods & GLFW_MOD_SUPER) ? 1 : 0);
}
} // namespace

void CueRunner::keyToLua(int glfwKey, int action, int mods)
{
  MapOSC event;
  event.addMessage("/key/code", glfwKey);
  event.addMessage("/key/name", KeyboardParser::glfwKeyToName(glfwKey));
  event.addMessage("/key/state", action == GLFW_PRESS ? 1 : 0);
  addModifiers(event, "/key", mods);

  MapOSC output;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    output = runTick(event, "key");
  }
  sendOutput(output);
}

void CueRunner::mouseToLua(int button, int action, int mods, double nx, double ny, double px,
                           double py)
{
  MapOSC event;
  event.addMessage("/mouse/button", button);
  switch (button)
  {
  case GLFW_MOUSE_BUTTON_LEFT:
    event.addMessage("/mouse/name", std::string("left"));
    break;
  case GLFW_MOUSE_BUTTON_RIGHT:
    event.addMessage("/mouse/name", std::string("right"));
    break;
  case GLFW_MOUSE_BUTTON_MIDDLE:
    event.addMessage("/mouse/name", std::string("middle"));
    break;
  default:
    event.addMessage("/mouse/name", "button_" + std::to_string(button));
    break;
  }
  event.addMessage("/mouse/state", action == GLFW_PRESS ? 1 : 0);
  // Normalized (0-1 over the screen, past it in the bars) is what mapping code almost always
  // wants; px, py are the same position in screen pixels.
  event.addMessage("/mouse/x", (float)nx);
  event.addMessage("/mouse/y", (float)ny);
  event.addMessage("/mouse/px", (float)px);
  event.addMessage("/mouse/py", (float)py);
  addModifiers(event, "/mouse", mods);

  MapOSC output;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    output = runTick(event, "mouse");
  }
  sendOutput(output);
}

void CueRunner::processMidiMessage(const MidiMessage &msg)
{
  MapOSC output;
  {
    // Held for the parse as well: loadMidiMap fills m_midiParsers under this lock.
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    // A device with no map gets an empty parser so raw fields still flow.
    static thread_local MidiParser emptyParser;
    auto parserIt = m_midiParsers.find(msg.device);
    MidiParser &parser = parserIt != m_midiParsers.end() ? parserIt->second : emptyParser;
    auto parsed = parser.parse(msg.bytes);
    if (!parsed)
      return; // e.g. the MSB of a 14-bit CC: wait for its LSB

    MapOSC event = std::move(parsed->event);
    event.addMessage("/midi/device", msg.device);

    applyMidiAction(parsed->action);
    output = runTick(event, "midi");
  }
  sendOutput(output);
}

void CueRunner::applyMidiAction(const std::string &action)
{
  const std::string prefix = "/cue ";
  if (action.compare(0, prefix.size(), prefix) != 0 || action.size() == prefix.size())
    return;

  const std::string value = action.substr(prefix.size());
  const int current = m_currentCueNumber.load();
  if (value[0] == '+' || value[0] == '-')
  {
    const int newCue = current + std::stoi(value);
    if (newCue < 1)
      return;
    std::cout << "MIDI action: cue " << current << " -> " << newCue << std::endl;
    enterCue(newCue);
  }
  else
  {
    const int newCue = std::stoi(value);
    std::cout << "MIDI action: cue = " << newCue << std::endl;
    enterCue(newCue);
  }
}

void CueRunner::oscToLua(const MapOSC &inputBundle)
{
  MapOSC output;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    if (inputBundle.addressExists("/cue"))
    {
      const auto &cueArg = inputBundle.at("/cue");
      if (cueArg.size() > 0 && cueArg.typetag(0) == 's')
        enterCueByName(cueArg.get<std::string>());
      else
      {
        const int newCue = cueArg.getInt();
        const int current = m_currentCueNumber.load();
        if (newCue != current)
        {
          std::cout << "Setting new Lua cue: " << newCue << " (was " << current << ")"
                    << std::endl;
          enterCue(newCue);
        }
      }
    }

    output = runTick(inputBundle, "osc");
    m_stateCache.merge(inputBundle);
  }
  sendOutput(output);
}

void CueRunner::frameDataToLua(AnalysisData &data, MapOSC &output)
{
  // The Janitor normally rides the timer thread, but a project with
  // clock_rate: 0 has no timer at all -- without this, a lost /n_end would
  // leak its node ID and pool slots for the life of the process. Throttled
  // internally, and deliberately outside the lock below.
  maybeRunJanitor();

  std::lock_guard<std::recursive_mutex> lock(m_luaLock);

  // Made by a processor that has since been deselected: not this cue's to see.
  if (processorChanged(data))
    return;

  // Before the cache, so timer/osc ticks see the same lists as the frame tick.
  closeOpenContours(data);
  deriveInstanceEvents(data);

  // The latest analysis, for the ticks that are not a frame (lock-free read).
  std::atomic_store(&m_cachedAnalysisData, std::make_shared<const AnalysisData>(data));

  output = runTick(MapOSC{}, data, "frame");
}

void CueRunner::closeOpenContours(AnalysisData &data)
{
  if (m_nTrackingRestartsSeen != 0 && data.n_tracking_restarts != m_nTrackingRestartsSeen)
  {
    // First frame after a tracking restart: its tracking was reset, so its own note-off lists are
    // empty.
    data.prev_id.assign(m_openContourIds.begin(), m_openContourIds.end());
    data.noteOff_prev_idx.resize(data.prev_id.size());
    for (size_t i = 0; i < data.noteOff_prev_idx.size(); ++i)
      data.noteOff_prev_idx[i] = (int32_t)i;
    m_openContourIds.clear();
  }
  else
  {
    for (int32_t j : data.noteOff_prev_idx)
      if (j >= 0 && (size_t)j < data.prev_id.size())
        m_openContourIds.erase(data.prev_id[j]);
  }
  // Note-offs first: an id can be closed and reopened in one frame (ids recycle).
  for (int32_t i : data.noteOn_idx)
    if (i >= 0 && (size_t)i < data.id.size())
      m_openContourIds.insert(data.id[i]);
  m_nTrackingRestartsSeen = data.n_tracking_restarts;
}

void CueRunner::deriveInstanceEvents(AnalysisData &data)
{
  for (PointSet &set : data.point_sets)
  {
    std::set<int> &seen = m_seenInstanceIds[set.name];
    set.started_idx.clear();
    set.continued_idx.clear();
    set.ended_id.clear();
    for (size_t i = 0; i < set.id.size(); ++i)
      (seen.count(set.id[i]) ? set.continued_idx : set.started_idx).push_back((int32_t)i);
    const std::set<int> now(set.id.begin(), set.id.end());
    for (int id : seen) // a std::set: ascending
      if (!now.count(id))
        set.ended_id.push_back(id);
    seen = now;
  }
}

MapOSC CueRunner::runTick(const MapOSC &event, const AnalysisData &data, const char *source)
{
  m_tickEvent = event;
  m_tickAnalysis = data;
  m_tickOutput.clear();
  driveCueTick(m_tickEvent, m_tickAnalysis, m_tickOutput, source);
  return m_tickOutput;
}

MapOSC CueRunner::runTick(const MapOSC &event, const char *source)
{
  // The shared_ptr keeps the snapshot alive while it is copied, even if a frame replaces it.
  const auto latest = std::atomic_load(&m_cachedAnalysisData);
  // After a processor change the cache still holds the old processor's last frame until the new
  // one's first arrives; a tick in between sees no analysis rather than that.
  if (processorChanged(*latest))
    return runTick(event, AnalysisData{}, source);
  return runTick(event, *latest, source);
}

void CueRunner::setCueStartFn(std::function<void(MapOSC &, bool)> fn)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_cueStartFn = std::move(fn);
}

void CueRunner::setGlSettings(const std::vector<std::string> &addresses,
                              const std::map<std::string, std::vector<std::string>> &operations)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  lua_State *L = m_luaWrapper->ptr();
  lua_newtable(L);
  lua_newtable(L);
  for (size_t i = 0; i < addresses.size(); ++i)
  {
    m_luaWrapper->push(addresses[i]);
    lua_rawseti(L, -2, static_cast<int>(i + 1));
  }
  m_luaWrapper->setField("addresses", -2);
  lua_newtable(L);
  for (const auto &[name, images] : operations)
  {
    lua_newtable(L);
    for (size_t i = 0; i < images.size(); ++i)
    {
      m_luaWrapper->push(images[i]);
      lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    m_luaWrapper->setField(name.c_str(), -2);
  }
  m_luaWrapper->setField("operations", -2);
  lua_setglobal(L, "gl_settings");
}

void CueRunner::setProcessorChangedFn(std::function<bool(const AnalysisData &)> changed)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_processorChangedFn = std::move(changed);
}

bool CueRunner::processorChanged(const AnalysisData &data) const
{
  return m_processorChangedFn && m_processorChangedFn(data);
}

void CueRunner::enterCue(int cueNumber)
{
  enterCueAs("", cueNumber);
}

void CueRunner::enterCueNamed(const std::string &cueName)
{
  enterCueAs(cueName, 0);
}

void CueRunner::enterCueAs(const std::string &cueName, int cueNumber)
{
  m_cueEntered = true;
  m_currentCueName = cueName;
  m_currentCueNumber.store(cueNumber);
  m_stateCache.clear();
  // Set here as well as in loadCue, which puts the old start time back when a load fails:
  // a switch to a cue that fails to load still restarts the cue clock, only a reload keeps it.
  m_cueStartTime = sys_clock_t::now();
  loadCue();
}

// A /cue string: listed cues are entered by their number, others by name. A name that cannot be
// found leaves the running cue alone.
void CueRunner::enterCueByName(const std::string &name)
{
  lua_State *L = m_luaWrapper->ptr();
  if (m_cueManagerRef == LUA_NOREF)
    return;

  m_luaWrapper->getRef(m_cueManagerRef);
  lua_getfield(L, -1, "lookup");
  lua_pushvalue(L, -2);
  lua_pushstring(L, name.c_str());
  if (lua_pcall(L, 2, 4, 0) != 0)
  {
    std::cerr << "CueManager:lookup failed: " << lua_tostring(L, -1) << std::endl;
    lua_pop(L, 2); // the error and the CueManager table
    return;
  }
  const std::string cname = lua_isstring(L, -4) ? lua_tostring(L, -4) : "";
  const int index = (int)lua_tointeger(L, -3);
  const bool found = lua_toboolean(L, -2) != 0;
  const std::string err = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
  lua_pop(L, 5); // the four results and the CueManager table

  if (!found)
  {
    std::cerr << "\033[1;31m" << (err.empty() ? "No cue named " + name : err) << "\033[0m"
              << std::endl;
    return;
  }

  const int current = m_currentCueNumber.load();
  if (index > 0)
  {
    if (index != current)
    {
      std::cout << "Setting new Lua cue: " << index << " (was " << current << ")" << std::endl;
      enterCue(index);
    }
    return;
  }
  if (current == 0 && m_currentCueName == cname)
    return;
  std::cout << "Setting new Lua cue: " << cname << " (was "
            << (current > 0 || m_currentCueName.empty() ? std::to_string(current)
                                                        : m_currentCueName)
            << ")" << std::endl;
  enterCueNamed(cname);
}

bool CueRunner::initializeCueSystem(const std::vector<std::string> &packagePaths,
                                    int defaultCueNumber)
{
  m_luaWrapper->getGlobal("package");
  m_luaWrapper->getField("path");
  std::string current_path = m_luaWrapper->getString();
  m_luaWrapper->pop(1);

  for (const auto &path : packagePaths)
  {
    current_path.append(";" + path);
  }

  if (!m_cueDirectory.empty())
  {
    current_path.append(";" + m_cueDirectory + "/?.lua");
  }

  m_luaWrapper->push(current_path);
  m_luaWrapper->setField("path");
  m_luaWrapper->pop(1);

  m_luaWrapper->push(m_cueOrderFile);
  lua_setglobal(m_luaWrapper->ptr(), "CVGL_CUE_ORDER_FILE");

  // Where a cue name is found: the cue folder, then the cues every project can use.
  std::string cuePath;
  if (!m_cueDirectory.empty())
    cuePath = m_cueDirectory + "/?.lua";
  if (!m_sharedCueDirectory.empty())
    cuePath += (cuePath.empty() ? "" : ";") + m_sharedCueDirectory + "/?.lua";
  m_luaWrapper->push(cuePath);
  lua_setglobal(m_luaWrapper->ptr(), "CVGL_CUE_PATH");

  if (luaL_dostring(m_luaWrapper->ptr(), CUE_MANAGER_SCRIPT) != 0)
  {
    std::cerr << "\033[1;31mFATAL: Failed to load embedded CueManager script\033[0m" << std::endl;
    std::cerr << lua_tostring(m_luaWrapper->ptr(), -1) << std::endl;
    return false;
  }

  m_luaWrapper->getGlobal("CueManager");
  if (m_luaWrapper->isTable())
  {
    m_cueManagerRef = m_luaWrapper->createRef();

    // Read the cue order now, so its names are known before the first cue loads
    // (/anim/cue/list at startup). Every load re-reads it.
    callCueManager("load_order");
    updateCueList();

    if (defaultCueNumber > 0)
    {
      std::cout << "Loading default startup cue from config: " << defaultCueNumber << std::endl;
      enterCue(defaultCueNumber);
    }

    return true;
  }
  else
  {
    // Not printError: nothing on the stack is an error string.
    std::cerr << "\033[1;31mFATAL: Global 'CueManager' table not found\033[0m" << std::endl;
    m_luaWrapper->pop(1);
    return false;
  }
}

void CueRunner::unref(int ref)
{
  if (ref != LUA_NOREF)
  {
    m_luaWrapper->unref(ref);
  }
}

void CueRunner::callCueManager(const char *method)
{
  lua_State *L = m_luaWrapper->ptr();
  m_luaWrapper->getRef(m_cueManagerRef);
  lua_getfield(L, -1, method);
  lua_pushvalue(L, -2);
  if (lua_pcall(L, 1, 0, 0) != 0)
  {
    std::cerr << "CueManager:" << method << " failed: " << lua_tostring(L, -1) << std::endl;
    lua_pop(L, 1);
  }
  lua_pop(L, 1); // the CueManager table
}

std::vector<std::string> CueRunner::cueNames()
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  std::vector<std::string> names;
  if (m_cueManagerRef == LUA_NOREF)
    return names;

  lua_State *L = m_luaWrapper->ptr();
  m_luaWrapper->getRef(m_cueManagerRef);
  lua_getfield(L, -1, "names");
  lua_pushvalue(L, -2);
  if (lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1))
  {
    const int n = (int)lua_objlen(L, -1);
    for (int i = 1; i <= n; ++i)
    {
      lua_rawgeti(L, -1, i);
      names.push_back(lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 2); // the result (or the error) and the CueManager table
  return names;
}

CueList CueRunner::cueList() const
{
  std::lock_guard<std::mutex> lock(m_cueListMutex);
  return m_cueList;
}

// Caller holds m_luaLock. cueNames() takes it again (recursive) before the list mutex is held.
void CueRunner::updateCueList()
{
  std::vector<std::string> order = cueNames();
  std::lock_guard<std::mutex> lock(m_cueListMutex);
  m_cueList.order = std::move(order);
  m_cueList.number = m_currentCueNumber.load();
  m_cueList.name = m_currentCueName;
}

bool CueRunner::isUnderSharedCues(const std::string &dir) const
{
  if (m_sharedCueRoot.empty())
    return false;
  std::string d = dir;
  while (d.size() > 1 && d.back() == '/')
    d.pop_back();
  return d == m_sharedCueRoot ||
         d.compare(0, m_sharedCueRoot.size() + 1, m_sharedCueRoot + "/") == 0;
}

// Names as CueManager:canonical makes them: relative path, .lua stripped, '/' as '.'.
void CueRunner::rescanSharedCues()
{
  if (m_sharedCueDirectory.empty())
    return;
  namespace fs = std::filesystem;
  std::vector<std::string> names;
  std::error_code ec;
  fs::recursive_directory_iterator it(m_sharedCueDirectory, ec), end;
  while (!ec && it != end)
  {
    std::error_code fec;
    if (it->is_regular_file(fec) && !fec && it->path().extension() == ".lua")
    {
      fs::path rel = it->path().lexically_relative(m_sharedCueDirectory);
      rel.replace_extension("");
      std::string name = rel.generic_string();
      for (char &c : name)
        if (c == '/')
          c = '.';
      names.push_back(std::move(name));
    }
    it.increment(ec);
  }
  std::sort(names.begin(), names.end());
  std::lock_guard<std::mutex> lock(m_cueListMutex);
  m_cueList.shared = std::move(names);
}

std::string CueRunner::currentCueName()
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  return m_currentCueName;
}

void CueRunner::loadCue(bool callClose)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);

  if (m_cueManagerRef == LUA_NOREF)
    return;

  // Save old timestamp in case cue loading fails
  auto oldCueStartTime = m_cueStartTime;

  // Marked new at once to block stale GL updates during loading.
  m_isNewCue = true;
  m_cueLoaded = false;
  m_cueStartTime = sys_clock_t::now();

  int closeRef = m_cueCloseFnRef.load();
  if (callClose && closeRef != LUA_NOREF)
  {
    timepoint_t now = m_cueStartTime;
    duration_t pieceTime = now - m_pieceStartTime;
    MapOSC closeOutput;
    callCueClose(closeRef, closeOutput, m_stateCache, pieceTime.count());

    if (m_oscSender && !closeOutput.getMap().empty())
    {
      m_oscSender(closeOutput);
    }
  }

  unref(m_cueInitFnRef.exchange(LUA_NOREF));
  unref(m_cueUpdateFnRef.exchange(LUA_NOREF));
  unref(m_cueCloseFnRef.exchange(LUA_NOREF));

  m_luaWrapper->getRef(m_cueManagerRef);
  m_luaWrapper->getField("load");
  m_luaWrapper->getRef(m_cueManagerRef); // self
  if (m_currentCueName.empty())
    lua_pushnil(m_luaWrapper->ptr());
  else
    m_luaWrapper->push(m_currentCueName);
  m_luaWrapper->push(m_currentCueNumber.load());

  // Returns the cue module table (or nil), the cue's name and its number.
  if (!m_luaWrapper->pcall(3, 3))
  {
    // Failed: the old start time comes back so geometry is not marked stale.
    m_cueStartTime = oldCueStartTime;
    m_isNewCue = false;
    m_luaWrapper->pop(1); // the CueManager table
    reportCueLoaded(false);
    return;
  }

  // Stack: [CueManager, cue_module_table, name, number].
  {
    lua_State *L = m_luaWrapper->ptr();
    m_currentCueName = lua_isstring(L, -2) ? lua_tostring(L, -2) : "";
    m_currentCueNumber.store((int)lua_tointeger(L, -1));
    m_luaWrapper->pop(2);
  }

  // Stack: [CueManager, cue_module_table]. update, init and close are each optional.
  const bool loaded = m_luaWrapper->isTable();
  m_cueLoaded = loaded;
  if (loaded)
  {
    auto refCueFn = [this](const char *name, std::atomic<int> &ref)
    {
      m_luaWrapper->getField(name);
      if (m_luaWrapper->isFunction())
        ref = m_luaWrapper->createRef();
      else
        m_luaWrapper->pop(1);
    };
    refCueFn("update", m_cueUpdateFnRef);
    refCueFn("init", m_cueInitFnRef);
    refCueFn("close", m_cueCloseFnRef);
  }

  m_luaWrapper->pop(2);
  reportCueLoaded(loaded);
}

// The end of every loadCue, under m_luaLock.
void CueRunner::reportCueLoaded(bool loaded)
{
  updateCueList();
  if (m_statusCallback)
    m_statusCallback(m_currentCueNumber.load(), m_currentCueName, loaded);
}

template <typename T> void CueRunner::pushObjectToLua(T &obj, const char *metatableName)
{
  void *userdata = m_luaWrapper->newUserdata(sizeof(T *));
  *static_cast<T **>(userdata) = &obj;
  m_luaWrapper->getMetatable(metatableName);
  m_luaWrapper->setMetatableOnUserdata();
}

bool CueRunner::callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache,
                            double pieceTime)
{
  if (initFnRef == LUA_NOREF)
    return true;
  m_luaWrapper->getRef(initFnRef);
  pushObjectToLua(outputBundle, "cvgl.MapOSC");
  pushObjectToLua(stateCache, "cvgl.MapOSC");
  m_luaWrapper->push(pieceTime);
  return m_luaWrapper->pcall(3, 0);
}

void CueRunner::callCueClose(int closeFnRef, MapOSC &outputBundle, MapOSC &stateCache,
                             double pieceTime)
{
  if (closeFnRef == LUA_NOREF)
    return;
  m_luaWrapper->getRef(closeFnRef);
  pushObjectToLua(outputBundle, "cvgl.MapOSC");
  pushObjectToLua(stateCache, "cvgl.MapOSC");
  m_luaWrapper->push(pieceTime);
  m_luaWrapper->pcall(3, 0);
}

void CueRunner::callCueUpdate(int updateFnRef, MapOSC &event, AnalysisData &data,
                              MapOSC &output_bundle, MapOSC &stateCache, double cueTime,
                              double pieceTime, const std::string &source)
{
  if (updateFnRef == LUA_NOREF)
    return;
  m_luaWrapper->getRef(updateFnRef);
  pushObjectToLua(event, "cvgl.MapOSC");
  pushObjectToLua(data, "cvgl.AnalysisData");
  pushObjectToLua(output_bundle, "cvgl.MapOSC"); // the cue writes its commands here
  pushObjectToLua(stateCache, "cvgl.MapOSC");
  m_luaWrapper->push(cueTime);
  m_luaWrapper->push(pieceTime);
  m_luaWrapper->push(source);
  m_luaWrapper->pcall(7, 0);
}

void CueRunner::driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output,
                             const std::string &source)
{
  reloadIfChanged();
  reenterIfSCBooted();
  if (holdFirstCue())
    return;

  timepoint_t now = sys_clock_t::now();
  duration_t pieceTime = now - m_pieceStartTime;
  duration_t cueTime = now - m_cueStartTime;

  // Init runs once, on the first tick after a cue is loaded.
  if (m_isNewCue.exchange(false))
  {
    const bool initOk = callCueInit(m_cueInitFnRef.load(), output, m_stateCache, pieceTime.count());
    if (m_cueLoaded && initOk && m_cueStartFn)
    {
      const bool entered = m_cueEntered;
      m_cueEntered = false;
      m_cueStartFn(output, entered);
    }
  }

  callCueUpdate(m_cueUpdateFnRef.load(), event, data, output, m_stateCache, cueTime.count(),
                pieceTime.count(), source);
}

bool CueRunner::cueEverEntered() const
{
  return !m_currentCueName.empty() || m_currentCueNumber.load() != 0;
}

// The current cue for a log line: its number when listed, else its name.
std::string CueRunner::currentCueLabel() const
{
  const int number = m_currentCueNumber.load();
  return number > 0 ? std::to_string(number) : m_currentCueName;
}

// A watched file changed (the file watcher set the flag): load the current cue again.
void CueRunner::reloadIfChanged()
{
  if (!m_cueNeedsReload.exchange(false))
    return;
  if (!cueEverEntered())
    return;
  std::cout << "File change detected. Reloading cue: " << currentCueLabel() << std::endl;
  loadCue();
  m_cueStartTime = sys_clock_t::now();
}

// SC booted: its /sc/reset cleared the voice group, so the running cue's voices are gone.
// Re-enter the cue (init again, cueTime from 0) once the server can take spawns, so the cue
// sounds without leaving and coming back. No close: there is nothing left to close.
void CueRunner::reenterIfSCBooted()
{
  if (!m_scManager || !m_scManager->getCueReload())
    return;
  if (!cueEverEntered())
    return;
  std::cout << "SC booted: re-entering cue " << currentCueLabel() << " (its voices were cleared)"
            << std::endl;
  loadCue(false);
  m_cueStartTime = sys_clock_t::now();
}

// App start: hold the first cue (init AND update) until the server has answered /getBuffers,
// or init's spawns are refused for want of the pools and name maps, with nothing to run it
// again. cueTime starts when it is let go.
bool CueRunner::holdFirstCue()
{
  if (!m_scManager || m_firstInitReleased)
    return false;
  if (!m_scManager->readyForFirstCueInit())
    return true;
  m_firstInitReleased = true;
  m_cueStartTime = sys_clock_t::now();
  return false;
}

void CueRunner::startTimer(int rate)
{
  stopTimer();
  if (rate <= 0)
    return;
  m_clockRate = rate;
  m_timerRunning = true;
  m_timerThread = std::thread(&CueRunner::timerLoop, this);
  std::cout << "Lua Timer started at " << rate << " Hz" << std::endl;
}

void CueRunner::stopTimer()
{
  m_timerRunning = false;
  if (m_timerThread.joinable())
  {
    m_timerThread.join();
  }
}

void CueRunner::maybeRunJanitor()
{
  if (!m_scManager)
    return;

  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
  const int64_t intervalNs = 100'000'000; // 100ms

  int64_t last = m_lastJanitorNs.load(std::memory_order_relaxed);
  if (nowNs - last < intervalNs)
    return;

  // Whichever thread wins the exchange runs it; the others skip this round.
  if (!m_lastJanitorNs.compare_exchange_strong(last, nowNs, std::memory_order_relaxed))
    return;

  m_scManager->tick();
}

void CueRunner::sendOutput(MapOSC &bundle)
{
  if (m_oscSender && !bundle.getMap().empty())
    m_oscSender(bundle);
}

void CueRunner::timerLoop()
{
  double interval = 1.0 / m_clockRate;
  while (m_timerRunning)
  {
    auto start = std::chrono::steady_clock::now();

    MapOSC output;
    {
      std::lock_guard<std::recursive_mutex> lock(m_luaLock);
      output = runTick(MapOSC{}, "timer");
    }

    // Outside the Lua lock: a UDP syscall and the SC resource sweep held here
    // would stall the frame thread, which is where CV-driven events originate.
    sendOutput(output);
    maybeRunJanitor();

    auto end = std::chrono::steady_clock::now();
    std::chrono::duration<double> elapsed = end - start;
    double sleepTime = interval - elapsed.count();

    // Sleep most of the wait, spin the rest, for precision.
    if (sleepTime > 0)
    {
      auto target_time = start + std::chrono::duration<double>(interval);

      if (sleepTime > 0.002)
      {
        std::this_thread::sleep_for(std::chrono::duration<double>(sleepTime - 0.001));
      }

      while (std::chrono::steady_clock::now() < target_time)
      {
        std::this_thread::yield();
      }
    }
  }
}
