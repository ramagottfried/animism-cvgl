#include "CueRunner.h"
#include "CVAnalysis_FFI.h"
#include "MapOSC_FFI.h"
#include "MidiManager.h"
#include "SuperColliderManager.hpp"
#include "SuperColliderManager_FFI.h"
#include "Utility_FFI.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>

// Embedded cue manager script - no external file dependency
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

function CueManager:load_cue(index)
  -- Reload order file each time for hot-swap capability
  self:load_order()

  if not self.cue_order or not self.cue_order[index] then
    print("ERROR: No cue at index " .. index)
    return nil
  end
  
  local cue_name = self.cue_order[index]
  print("Loading cue: " .. index .. " -> " .. cue_name)
  
  -- Clear cache for hot-reload
  package.loaded[cue_name] = nil
  local ok2, mod = pcall(require, cue_name)
  if ok2 and type(mod) == "table" then
    return mod
  end
  print("ERROR loading cue: " .. tostring(mod))
  return nil
end

-- Names for the status protocol (/anim/cue/list, /anim/cue/current), from the order the last
-- load_order read. Read only.
function CueManager:name_at(index)
  local name = self.cue_order and self.cue_order[index]
  return name and tostring(name) or ""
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
  // We only care about files being modified.
  if (action != efsw::Actions::Modified)
  {
    return;
  }

  // Check if the modified file is a .lua file
  if (std::filesystem::path(filename).extension() != ".lua")
  {
    return;
  }

  // Check if it's a midi mapping file - warn about restart
  if (dir.find("/midi") != std::string::npos || dir.find("\\midi") != std::string::npos)
  {
    std::cerr << "\033[1;33m[MIDI MAPPING CHANGED] " << filename
              << " - Restart app to apply changes\033[0m" << std::endl;
    return; // Don't trigger cue reload for midi files
  }

  // This function runs on the watcher's thread.
  // We just set the atomic flag to signal the main thread.
  std::cout << "Watcher detected modification: " << filename << std::endl;
  m_runner->m_cueNeedsReload = true;
}

CueRunner::CueRunner(SuperColliderManager *scManager, const std::vector<std::string> &packagePaths,
                     const std::string &cueDirectory, const std::string &watchDirectory,
                     const std::string &cueOrderFile, int defaultCueNumber,
                     int defaultClockRate, const std::vector<std::string> &midiDevices)
    : m_cueDirectory(cueDirectory), m_cueOrderFile(cueOrderFile),
      m_luaWrapper(std::make_unique<LuaWrapper>()), m_clockRate(defaultClockRate),
      m_scManager(scManager)
{
  m_pieceStartTime = sys_clock_t::now();
  m_cueStartTime = m_pieceStartTime;

  // Initialize the FFI bindings first.
  CVAnalysis_FFI::init(m_luaWrapper->ptr());
  MapOSC_FFI::init(m_luaWrapper->ptr());
  Utility_FFI::init(m_luaWrapper->ptr());

  // Initialize SuperColliderManager FFI and global 'sc' object
  if (scManager)
  {
    SuperColliderManager_FFI::init(m_luaWrapper->ptr());
    pushObjectToLua(*scManager, "cvgl.SuperColliderManager");
    lua_setglobal(m_luaWrapper->ptr(), "sc");
  }
  // Configure MIDI devices directly in the manager
  if (!midiDevices.empty())
  {
    m_midiResults = m_midiManager.openPorts(midiDevices);
    // Register direct callback for low-latency MIDI processing
    m_midiManager.setHandler([this](const MidiMessage &msg) { processMidiMessage(msg); });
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

    // 1. Create the watcher and our listener.
    m_fileWatcher = std::make_unique<efsw::FileWatcher>();
    m_cueFileListener = std::make_unique<CueFileWatcher>(this);

    // 2. Watch the directory, recursive
    m_cueWatchId =
        m_fileWatcher->addWatch(watchDirectory, m_cueFileListener.get(), true /* recursive */);

    // 3. Start watching. This spawns its own thread.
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
  // Use exchange to atomically get the value and reset the member to LUA_NOREF.
  unref(m_cueInitFunctionRef.exchange(LUA_NOREF));
  unref(m_cueUpdateFunctionRef.exchange(LUA_NOREF));
  unref(m_cueCloseFunctionRef.exchange(LUA_NOREF));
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
    loadCue(current);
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
  loadCue(m_currentCueNumber.load());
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

bool CueRunner::isReservedKey(int glfwKey) const
{
  return m_keyboardParser.isReserved(glfwKey);
}

namespace
{
// Shared by the key and mouse event bundles: modifier state as an int bitmask
// plus named flags, since picking bits apart in Lua is more friction than it is
// worth for something this small.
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
      const int newCue = inputBundle.at("/cue").getInt();
      const int current = m_currentCueNumber.load();
      if (newCue != current)
      {
        std::cout << "Setting new Lua cue: " << newCue << " (was " << current << ")" << std::endl;
        enterCue(newCue);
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
  if (isStale(data))
    return;

  // Before the cache, so timer/osc ticks see the same lists as the frame tick.
  closeOpenContours(data);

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
  if (isStale(*latest))
    return runTick(event, AnalysisData{}, source);
  return runTick(event, *latest, source);
}

void CueRunner::setProcessorChangedFn(std::function<bool(const AnalysisData &)> changed)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_processorChangedFn = std::move(changed);
}

bool CueRunner::isStale(const AnalysisData &data) const
{
  return m_processorChangedFn && m_processorChangedFn(data);
}

void CueRunner::enterCue(int cueNumber)
{
  m_currentCueNumber.store(cueNumber);
  m_stateCache.clear();
  // Set here as well as in loadCue, which puts the old start time back when a load fails:
  // a switch to a cue that fails to load still restarts the cue clock, only a reload keeps it.
  m_cueStartTime = sys_clock_t::now();
  loadCue(cueNumber);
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

  // Add cue directory for set-cue-order.lua and other project-level scripts
  if (!m_cueDirectory.empty())
  {
    current_path.append(";" + m_cueDirectory + "/?.lua");
  }

  m_luaWrapper->push(current_path);
  m_luaWrapper->setField("path");
  m_luaWrapper->pop(1);

  // Set the cue order file global for Lua to use
  m_luaWrapper->push(m_cueOrderFile);
  lua_setglobal(m_luaWrapper->ptr(), "CVGL_CUE_ORDER_FILE");

  // Load embedded cue manager script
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
    // (/anim/cue/list at startup). Every load_cue re-reads it.
    callCueManager("load_order");

    if (defaultCueNumber > 0)
    {
      std::cout << "Loading default startup cue from config: " << defaultCueNumber << std::endl;
      enterCue(defaultCueNumber);
    }

    return true;
  }
  else
  {
    m_luaWrapper->printError("Global 'CueManager' table not found");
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

std::string CueRunner::cueNameAt(int cueNumber)
{
  lua_State *L = m_luaWrapper->ptr();
  std::string name;
  m_luaWrapper->getRef(m_cueManagerRef);
  lua_getfield(L, -1, "name_at");
  lua_pushvalue(L, -2);
  lua_pushinteger(L, cueNumber);
  if (lua_pcall(L, 2, 1, 0) == 0)
  {
    if (lua_isstring(L, -1))
      name = lua_tostring(L, -1);
  }
  lua_pop(L, 2); // the result (or the error) and the CueManager table
  return name;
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

void CueRunner::loadCue(int cueNumber, bool callClose)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);

  if (m_cueManagerRef == LUA_NOREF)
    return;

  // Save old timestamp in case cue loading fails
  auto oldCueStartTime = m_cueStartTime;

  // Immediately mark as new cue to block stale GL updates during loading
  m_isNewCue = true;
  m_cueStartTime = sys_clock_t::now();

  // Call close on the current cue before switching (if it exists)
  int closeRef = m_cueCloseFunctionRef.load();
  if (callClose && closeRef != LUA_NOREF)
  {
    timepoint_t now = m_cueStartTime; // Use the captured time
    duration_t pieceTime = now - m_pieceStartTime;
    MapOSC closeOutput;
    callCueClose(closeRef, closeOutput, m_stateCache, pieceTime.count());

    // Send any output from close callback
    if (m_oscSender && !closeOutput.getMap().empty())
    {
      m_oscSender(closeOutput);
    }
  }

  // Atomically swap the current refs with LUA_NOREF and get the old values
  // to unref them.
  unref(m_cueInitFunctionRef.exchange(LUA_NOREF));
  unref(m_cueUpdateFunctionRef.exchange(LUA_NOREF));
  unref(m_cueCloseFunctionRef.exchange(LUA_NOREF));

  m_luaWrapper->getRef(m_cueManagerRef); // Push CueManager table
  m_luaWrapper->getField("load_cue");    // Get the load_cue method
  m_luaWrapper->getRef(m_cueManagerRef); // Push self (CueManager table again)
  m_luaWrapper->push(cueNumber);

  // Expect 1 return value: the cue module table
  if (!m_luaWrapper->pcall(2, 1))
  {
    // Cue loading failed - restore old timestamp so geometry isn't marked stale
    m_cueStartTime = oldCueStartTime;
    m_isNewCue = false;
    reportCueLoaded(cueNumber, false);
    return;
  }

  // Stack: [cue_module_table]. update, init and close are each optional.
  const bool loaded = m_luaWrapper->isTable();
  if (loaded)
  {
    auto takeFunction = [this](const char *name, std::atomic<int> &ref)
    {
      m_luaWrapper->getField(name);
      if (m_luaWrapper->isFunction())
        ref = m_luaWrapper->createRef();
      else
        m_luaWrapper->pop(1);
    };
    takeFunction("update", m_cueUpdateFunctionRef);
    takeFunction("init", m_cueInitFunctionRef);
    takeFunction("close", m_cueCloseFunctionRef);
  }

  m_luaWrapper->pop(1);
  reportCueLoaded(cueNumber, loaded);
}

// The end of every loadCue, under m_luaLock.
void CueRunner::reportCueLoaded(int cueNumber, bool loaded)
{
  if (m_statusCallback)
    m_statusCallback(cueNumber, cueNameAt(cueNumber), loaded);
}

template <typename T> void CueRunner::pushObjectToLua(T &obj, const char *metatableName)
{
  void *userdata = m_luaWrapper->newUserdata(sizeof(T *));
  *static_cast<T **>(userdata) = &obj;
  m_luaWrapper->getMetatable(metatableName);
  m_luaWrapper->setMetatableOnUserdata();
}

void CueRunner::callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache,
                            double pieceTime)
{
  // Every cue load starts a new settings baseline (cueInitGeneration), including one with no
  // init. Bumped under the pending lock, after init has run, so a frame that reads the new
  // number is guaranteed to find this init's settings pending.
  if (initFnRef == LUA_NOREF)
  {
    std::lock_guard<std::mutex> lock(m_pendingCVLock);
    ++m_initGeneration;
    return;
  }
  m_luaWrapper->getRef(initFnRef);
  pushObjectToLua(outputBundle, "cvgl.MapOSC");
  pushObjectToLua(stateCache, "cvgl.MapOSC");
  m_luaWrapper->push(pieceTime);
  m_luaWrapper->pcall(3, 0);

  // Store all init output to pending buffer
  // They will be applied before the next frame's preprocess via setMainParams
  // which routes to CV/main handlers as appropriate
  {
    std::lock_guard<std::mutex> lock(m_pendingCVLock);
    m_pendingCVSettings.merge(outputBundle);
    ++m_initGeneration;
  }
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
  pushObjectToLua(output_bundle, "cvgl.MapOSC"); // Lua writes all commands here
  pushObjectToLua(stateCache, "cvgl.MapOSC");
  m_luaWrapper->push(cueTime);
  m_luaWrapper->push(pieceTime);
  m_luaWrapper->push(source);
  m_luaWrapper->pcall(7, 0);
}

void CueRunner::driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output,
                             const std::string &source)
{
  // 1. Hot reload check (file watcher triggered)
  if (m_cueNeedsReload.exchange(false))
  {
    std::cout << "File change detected. Reloading cue: " << m_currentCueNumber.load() << std::endl;
    loadCue(m_currentCueNumber.load());
    m_cueStartTime = sys_clock_t::now();
  }

  // 1b. SC booted: its /sc/reset cleared the voice group, so the running cue's
  // voices are gone. Re-enter the cue (init again, cueTime from 0) once the
  // server can take spawns, so the cue sounds without leaving and coming back.
  if (m_scManager && m_scManager->takeCueReloadAfterReset())
  {
    std::cout << "SC booted: re-entering cue " << m_currentCueNumber.load()
              << " (its voices were cleared)" << std::endl;
    loadCue(m_currentCueNumber.load(), false);
    m_cueStartTime = sys_clock_t::now();
  }

  // 1c. App start: hold the first cue (init AND update) until the server has
  // answered /getBuffers, or init's spawns are refused for want of the pools
  // and name maps, with nothing to run it again. cueTime starts when it is let go.
  if (m_scManager && !m_firstInitReleased)
  {
    if (!m_scManager->readyForFirstCueInit())
      return;
    m_firstInitReleased = true;
    m_cueStartTime = sys_clock_t::now();
  }

  // 2. Time calculations
  timepoint_t now = sys_clock_t::now();
  duration_t pieceTime = now - m_pieceStartTime;
  duration_t cueTime = now - m_cueStartTime;

  // 3. Cue init (runs once after cue change)
  if (m_isNewCue.exchange(false))
  {
    callCueInit(m_cueInitFunctionRef.load(), output, m_stateCache, pieceTime.count());
  }

  // 4. Cue update
  callCueUpdate(m_cueUpdateFunctionRef.load(), event, data, output, m_stateCache, cueTime.count(),
                pieceTime.count(), source);
}

std::optional<std::vector<float>> CueRunner::getTableColor(const char *key, int tableIndex) const
{
  m_luaWrapper->getField(key, tableIndex);
  if (!m_luaWrapper->isTable())
  {
    m_luaWrapper->pop(1);
    return std::nullopt;
  }

  std::vector<float> color_vec;
  m_luaWrapper->pushNil(); // first key
  while (m_luaWrapper->next(-2))
  { // table is at -2
    if (m_luaWrapper->isNumber(-1))
    {
      color_vec.push_back(m_luaWrapper->getDouble(-1));
    }
    m_luaWrapper->pop(1);
  }
  m_luaWrapper->pop(1); // pop the color table
  return color_vec;
}

std::optional<std::vector<cv::Point2f>> CueRunner::getTablePoints(const char *key,
                                                                  int tableIndex) const
{
  m_luaWrapper->getField(key, tableIndex);
  if (!m_luaWrapper->isTable())
  {
    m_luaWrapper->pop(1);
    return std::nullopt;
  }

  std::vector<cv::Point2f> points_vec;
  m_luaWrapper->pushNil();
  while (m_luaWrapper->next(-2))
  {
    if (m_luaWrapper->isTable(-1))
    {
      auto x = m_luaWrapper->getTableDouble("x", -1);
      auto y = m_luaWrapper->getTableDouble("y", -1);
      if (x && y)
      {
        points_vec.emplace_back(static_cast<float>(*x), static_cast<float>(*y));
      }
    }
    m_luaWrapper->pop(1);
  }
  m_luaWrapper->pop(1);
  return points_vec;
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

    // Hybrid sleep/spin for precision
    if (sleepTime > 0)
    {
      auto target_time = start + std::chrono::duration<double>(interval);

      // If we have plenty of time (> 2ms), sleep partially
      if (sleepTime > 0.002)
      {
        std::this_thread::sleep_for(std::chrono::duration<double>(sleepTime - 0.001));
      }

      // Spin for the remainder
      while (std::chrono::steady_clock::now() < target_time)
      {
        // Busy wait
        std::this_thread::yield();
      }
    }
  }
}

bool CueRunner::hasPendingCVSettings()
{
  std::lock_guard<std::mutex> lock(m_pendingCVLock);
  return !m_pendingCVSettings.getMap().empty();
}

std::uint64_t CueRunner::cueInitGeneration()
{
  std::lock_guard<std::mutex> lock(m_pendingCVLock);
  return m_initGeneration;
}

MapOSC CueRunner::consumePendingCVSettings()
{
  std::lock_guard<std::mutex> lock(m_pendingCVLock);
  MapOSC result = std::move(m_pendingCVSettings);
  m_pendingCVSettings.clear();
  return result;
}
