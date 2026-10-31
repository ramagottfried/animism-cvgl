#include "LuaShowRunner.h"
#include "CVAnalysis_FFI.h"
#include "MapOSC_FFI.h"
#include "MidiManager.h"
#include "SuperColliderManager.hpp"
#include "SuperColliderManager_FFI.h"
#include "Utility_FFI.h"
#include <GLFW/glfw3.h>
#include <iostream>
#include <string>

// Embedded cue manager script - no external file dependency
static const char *CUE_MANAGER_SCRIPT = R"lua(

CueManager = {}
CueManager.cue_order = nil

function CueManager:load_cue(index)
  -- Get cue order filename from global (set by C++) or use default
  local order_file = CVGL_CUE_ORDER_FILE or "set-cue-order"
  
  -- Reload order file each time for hot-swap capability
  package.loaded[order_file] = nil
  local ok, order = pcall(require, order_file)
  if ok and type(order) == "table" then
    self.cue_order = order
  else
    print("WARNING: Could not load " .. order_file .. ".lua: " .. tostring(order))
  end
  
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

return CueManager
)lua";

void LuaShowRunner::CueFileWatcher::handleFileAction(efsw::WatchID watchid, const std::string &dir,
                                                     const std::string &filename,
                                                     efsw::Action action, std::string oldFilename)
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
  m_runner->m_cue_needs_reload = true;
}

// The constructor creates the wrapper and initializes the entire system.
LuaShowRunner::LuaShowRunner(SuperColliderManager *scManager,
                             const std::vector<std::string> &packagePaths,
                             const std::string &cueDirectory, const std::string &cueOrderFile,
                             int defaultCueNumber, int defaultClockRate,
                             const std::vector<std::string> &midiDevices)
    : m_luaWrapper(std::make_unique<LuaWrapper>()), // Create the owned LuaWrapper
      m_scManager(scManager), m_cue_directory(cueDirectory), m_cue_order_file(cueOrderFile),
      m_package_paths(packagePaths), m_clockRate(defaultClockRate)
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
    m_midiManager.openPorts(midiDevices);
    // Register direct callback for low-latency MIDI processing
    m_midiManager.setHandler([this](const MidiMessage &msg) { processMidiMessage(msg); });
  }

  // Now, call our own private helper to set up the cue system.
  bool success = initializeCueSystem(packagePaths, defaultCueNumber);
  if (!success)
  {
    std::cerr << "\033[1;31mFATAL: LuaShowRunner failed to initialize cue system.\033[0m"
              << std::endl;
  }

  if (m_clockRate > 0)
  {
    startTimer(m_clockRate);
  }

  if (!m_cue_directory.empty())
  {
    std::cout << "Starting event-driven file watcher for: " << m_cue_directory << std::endl;

    // 1. Create the watcher and our listener.
    m_file_watcher = std::make_unique<efsw::FileWatcher>();
    m_cue_file_listener = std::make_unique<CueFileWatcher>(this);

    // 2. Add cue directory to watch
    m_cue_watch_id =
        m_file_watcher->addWatch(m_cue_directory, m_cue_file_listener.get(), true /* recursive */);

    // 3. Start watching. This spawns its own thread.
    m_file_watcher->watch();
  }
  else
  {
    std::cerr << "Warning: Could not determine cue directory for file watcher." << std::endl;
  }
}

LuaShowRunner::~LuaShowRunner()
{
  stopTimer();

  if (m_file_watcher && m_cue_watch_id > 0)
  {
    m_file_watcher->removeWatch(m_cue_watch_id);
  }
  // Use exchange to atomically get the value and reset the member to LUA_NOREF.
  unref(m_cueInitFunctionRef.exchange(LUA_NOREF));
  unref(m_cueUpdateFunctionRef.exchange(LUA_NOREF));
  unref(m_cueCloseFunctionRef.exchange(LUA_NOREF));
  // m_luaWrapper is a unique_ptr and will be destroyed automatically.
}

void LuaShowRunner::loadMidiMap(const std::string &device, const std::string &luaFilePath)
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  m_midiParsers[device].loadFromLua(m_luaWrapper.get(), luaFilePath);
}

void LuaShowRunner::loadKeyboardMap(const std::string &luaFilePath)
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

bool LuaShowRunner::processKeyPress(int glfwKey, int mods)
{
  auto action = m_keyboardParser.processKey(glfwKey, mods);
  if (!action.has_value())
    return false;

  const auto &act = action.value();

  if (act.action == "cue" && act.intValue.has_value())
  {
    int newCue = act.intValue.value();
    std::cout << "Keyboard: Setting cue to " << newCue << std::endl;
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    m_currentCueNumber.store(newCue);
    m_isNewCue.store(true);
    m_cueStartTime = sys_clock_t::now();
    m_stateCache.clear();
    loadCue(newCue);
    return true;
  }
  else if (act.action == "cue_next")
  {
    int newCue = m_currentCueNumber.load() + 1;
    std::cout << "Keyboard: Cue next -> " << newCue << std::endl;
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    m_currentCueNumber.store(newCue);
    m_isNewCue.store(true);
    m_cueStartTime = sys_clock_t::now();
    m_stateCache.clear();
    loadCue(newCue);
    return true;
  }
  else if (act.action == "cue_prev")
  {
    int newCue = std::max(1, m_currentCueNumber.load() - 1);
    std::cout << "Keyboard: Cue prev -> " << newCue << std::endl;
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);
    m_currentCueNumber.store(newCue);
    m_isNewCue.store(true);
    m_cueStartTime = sys_clock_t::now();
    m_stateCache.clear();
    loadCue(newCue);
    return true;
  }
  else if (act.action == "reload_cue")
  {
    std::cout << "Keyboard: Reloading current cue" << std::endl;
    reloadCue();
    return true;
  }

  return false;
}

void LuaShowRunner::reloadCue()
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  loadCue(m_currentCueNumber.load());
}

bool LuaShowRunner::evalLua(const std::string &code)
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

bool LuaShowRunner::isReservedKey(int glfwKey) const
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

void LuaShowRunner::keyToLua(int glfwKey, int action, int mods)
{
  MapOSC toSend;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    MapOSC key_event;
    key_event.addMessage("/key/code", glfwKey);
    key_event.addMessage("/key/name", KeyboardParser::glfwKeyToName(glfwKey));
    key_event.addMessage("/key/state", action == GLFW_PRESS ? 1 : 0);
    addModifiers(key_event, "/key", mods);

    // Snapshot of the latest analysis data (lock-free), same as the MIDI path:
    // a cue reacting to a keystroke still wants the current frame's CV data.
    auto analysisSnapshot = std::atomic_load(&m_cachedAnalysisData);
    AnalysisData localData = *analysisSnapshot;
    // Use shared members to prevent dangling pointers in Lua
    m_sharedSafeEvent = key_event;
    m_sharedSafeOutput.clear();
    m_sharedSafeAnalysisData = localData;

    driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "key");

    if (!m_sharedSafeOutput.getMap().empty())
      toSend = m_sharedSafeOutput;
  }

  sendOutput(toSend);
}

void LuaShowRunner::mouseToLua(int button, int action, int mods, double nx, double ny, double px,
                               double py)
{
  MapOSC toSend;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    MapOSC mouse_event;
    mouse_event.addMessage("/mouse/button", button);
    switch (button)
    {
    case GLFW_MOUSE_BUTTON_LEFT:
      mouse_event.addMessage("/mouse/name", std::string("left"));
      break;
    case GLFW_MOUSE_BUTTON_RIGHT:
      mouse_event.addMessage("/mouse/name", std::string("right"));
      break;
    case GLFW_MOUSE_BUTTON_MIDDLE:
      mouse_event.addMessage("/mouse/name", std::string("middle"));
      break;
    default:
      mouse_event.addMessage("/mouse/name", "button_" + std::to_string(button));
      break;
    }
    mouse_event.addMessage("/mouse/state", action == GLFW_PRESS ? 1 : 0);
    // Normalized is what mapping code almost always wants; pixels are kept
    // alongside for anything addressing the camera image directly.
    mouse_event.addMessage("/mouse/x", (float)nx);
    mouse_event.addMessage("/mouse/y", (float)ny);
    mouse_event.addMessage("/mouse/px", (float)px);
    mouse_event.addMessage("/mouse/py", (float)py);
    addModifiers(mouse_event, "/mouse", mods);

    auto analysisSnapshot = std::atomic_load(&m_cachedAnalysisData);
    AnalysisData localData = *analysisSnapshot;
    m_sharedSafeEvent = mouse_event;
    m_sharedSafeOutput.clear();
    m_sharedSafeAnalysisData = localData;

    driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "mouse");

    if (!m_sharedSafeOutput.getMap().empty())
      toSend = m_sharedSafeOutput;
  }

  sendOutput(toSend);
}

// --- Public API Methods ---

LuaShowRunner::timepoint_t LuaShowRunner::getCueStartTime() const
{
  std::lock_guard<std::recursive_mutex> lock(m_luaLock);
  return m_cueStartTime;
}

bool LuaShowRunner::isNewCue() const
{
  return m_isNewCue.load();
}

// --- Public API Methods ---

void LuaShowRunner::processMidiMessage(const MidiMessage &msg)
{
  MapOSC toSend;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    // Parse MIDI bytes to named values bundle
    // A device with no map gets an empty parser so raw fields still flow
    static thread_local MidiParser emptyParser;
    auto parserIt = m_midiParsers.find(msg.device);
    MidiParser &parser = parserIt != m_midiParsers.end() ? parserIt->second : emptyParser;
    auto parsed = parser.parse(msg.bytes);
    if (!parsed)
      return; // e.g. the MSB of a 14-bit CC: wait for its LSB

    MapOSC midi_event = std::move(parsed->event);
    midi_event.addMessage("/midi/device", msg.device);

    // Check for action (e.g., "/cue +1")
    const std::string &action = parsed->action;
    if (!action.empty())
    {
      // Parse action as OSC-style command
      // For now, handle /cue specially
      if (action.find("/cue") == 0)
      {
        // Parse value after /cue
        std::string valueStr = action.substr(5); // Skip "/cue "
        if (!valueStr.empty())
        {
          int delta = 0;
          if (valueStr[0] == '+' || valueStr[0] == '-')
          {
            // Relative: +1 or -1
            delta = std::stoi(valueStr);
            int newCue = m_currentCueNumber.load() + delta;
            if (newCue >= 1)
            {
              std::cout << "MIDI action: cue " << m_currentCueNumber.load() << " -> " << newCue
                        << std::endl;
              m_currentCueNumber.store(newCue);
              m_isNewCue.store(true);
              m_cueStartTime = sys_clock_t::now();
              m_stateCache.clear();
              loadCue(newCue);
            }
          }
          else
          {
            // Absolute: "5"
            int newCue = std::stoi(valueStr);
            std::cout << "MIDI action: cue = " << newCue << std::endl;
            m_currentCueNumber.store(newCue);
            m_isNewCue.store(true);
            m_cueStartTime = sys_clock_t::now();
            m_stateCache.clear();
            loadCue(newCue);
          }
        }
      }
    }

    // Get a snapshot of the latest analysis data (lock-free)
    auto analysisSnapshot = std::atomic_load(&m_cachedAnalysisData);
    AnalysisData localData = *analysisSnapshot;
    // Use shared members to prevent dangling pointers in Lua
    m_sharedSafeEvent = midi_event; // Copy constructed/assigned
    m_sharedSafeOutput.clear();
    m_sharedSafeAnalysisData = localData;

    driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "midi");

    if (!m_sharedSafeOutput.getMap().empty())
      toSend = m_sharedSafeOutput;
  }

  sendOutput(toSend);
}

void LuaShowRunner::oscToLua(const MapOSC &inputBundle)
{
  MapOSC toSend;
  {
    std::lock_guard<std::recursive_mutex> lock(m_luaLock);

    if (inputBundle.addressExists("/cue"))
    {
      int newCueNumber = inputBundle.at("/cue").getInt();
      if (newCueNumber != m_currentCueNumber.load())
      {
        std::cout << "Setting new Lua cue: " << newCueNumber << " (was "
                  << m_currentCueNumber.load() << ")" << std::endl;
        m_currentCueNumber.store(newCueNumber);
        m_isNewCue.store(true);
        m_cueStartTime = sys_clock_t::now();
        m_stateCache.clear();
        loadCue(newCueNumber);
      }
    }

    // Get a snapshot of the latest analysis data (lock-free)
    auto analysisSnapshot = std::atomic_load(&m_cachedAnalysisData);
    AnalysisData localData = *analysisSnapshot;
    // Use shared members
    m_sharedSafeEvent = inputBundle;
    m_sharedSafeOutput.clear();
    m_sharedSafeAnalysisData = localData;

    driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "osc");

    if (!m_sharedSafeOutput.getMap().empty())
      toSend = m_sharedSafeOutput;

    m_stateCache.merge(inputBundle);
  }

  sendOutput(toSend);
}

void LuaShowRunner::frameDataToLua(AnalysisData &data, MapOSC &output_bundle)
{
  // The Janitor normally rides the timer thread, but a project with
  // clock_rate: 0 has no timer at all -- without this, a lost /n_end would
  // leak its node ID and pool slots for the life of the process. Throttled
  // internally, and deliberately outside the lock below.
  maybeRunJanitor();

  std::lock_guard<std::recursive_mutex> lock(m_luaLock);

  // Cross-Cue Consistency Check:
  // If this frame was captured BEFORE the current cue started loading, it contains
  // analysis data from the PREVIOUS cue configuration. We must drop it to prevent
  // "wrong analysis frame" glitches.
  if (data.frame_time < m_cueStartTime)
  {
    // Optional: debug print?
    // std::cout << "Dropping stale analysis frame." << std::endl;
    return;
  }

  // Cache the analysis data atomically for timer/osc/midi threads (lock-free access)
  std::atomic_store(&m_cachedAnalysisData, std::make_shared<const AnalysisData>(data));

  // Drive "frame" event (includes hot reload, init check, time calc)
  m_sharedSafeEvent.clear(); // empty frame event
  m_sharedSafeOutput.clear();
  m_sharedSafeAnalysisData = data; // Copy current frame data to safe storage

  driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "frame");

  // Copy output back to the caller's bundle
  output_bundle = m_sharedSafeOutput;
}

bool LuaShowRunner::initializeCueSystem(const std::vector<std::string> &packagePaths,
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
  if (!m_cue_directory.empty())
  {
    current_path.append(";" + m_cue_directory + "/?.lua");
  }

  m_luaWrapper->push(current_path);
  m_luaWrapper->setField("path");
  m_luaWrapper->pop(1);

  // Set the cue order file global for Lua to use
  m_luaWrapper->push(m_cue_order_file);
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

    if (defaultCueNumber > 0)
    {
      std::cout << "Loading default startup cue from config: " << defaultCueNumber << std::endl;
      m_currentCueNumber.store(defaultCueNumber);
      m_isNewCue.store(true);
      m_cueStartTime = sys_clock_t::now();
      loadCue(defaultCueNumber);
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

void LuaShowRunner::unref(int ref)
{ // Now takes by value
  if (ref != LUA_NOREF)
  {
    m_luaWrapper->unref(ref);
  }
}

void LuaShowRunner::loadCue(int cueNumber, bool callClose)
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
    return;
  }

  // Stack: [cue_module_table]

  if (m_luaWrapper->isTable())
  {
    // Get Update
    m_luaWrapper->getField("update");
    if (m_luaWrapper->isFunction())
    {
      m_cueUpdateFunctionRef = m_luaWrapper->createRef();
    }
    else
    {
      m_luaWrapper->pop(1);
    }

    // Get Init
    m_luaWrapper->getField("init");
    if (m_luaWrapper->isFunction())
    {
      m_cueInitFunctionRef = m_luaWrapper->createRef();
    }
    else
    {
      m_luaWrapper->pop(1);
    }

    // Get Close (optional)
    m_luaWrapper->getField("close");
    if (m_luaWrapper->isFunction())
    {
      m_cueCloseFunctionRef = m_luaWrapper->createRef();
    }
    else
    {
      m_luaWrapper->pop(1);
    }
  }

  // Pop the cue module table
  m_luaWrapper->pop(1);

  // Reset timestamps (moved to start of function)
}

template <typename T> void LuaShowRunner::pushObjectToLua(T &obj, const char *metatableName)
{
  void *userdata = m_luaWrapper->newUserdata(sizeof(T *));
  *static_cast<T **>(userdata) = &obj;
  m_luaWrapper->getMetatable(metatableName);
  m_luaWrapper->setMetatableOnUserdata();
}

void LuaShowRunner::callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache,
                                double pieceTime)
{
  if (initFnRef == LUA_NOREF)
    return;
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
  }
}

void LuaShowRunner::callCueClose(int closeFnRef, MapOSC &outputBundle, MapOSC &stateCache,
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

void LuaShowRunner::callCueUpdate(int updateFnRef, MapOSC &event, AnalysisData &data,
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
  m_luaWrapper->pcall(7, 0); // Now 7 arguments
}

void LuaShowRunner::driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output,
                                 const std::string &source)
{
  // 1. Hot reload check (file watcher triggered)
  if (m_cue_needs_reload.exchange(false))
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

std::optional<std::vector<float>> LuaShowRunner::getTableColor(const char *key,
                                                               int tableIndex) const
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

std::optional<std::vector<cv::Point2f>> LuaShowRunner::getTablePoints(const char *key,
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
      // Now we can use our own new methods recursively!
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

void LuaShowRunner::startTimer(int rate)
{
  stopTimer();
  if (rate <= 0)
    return;
  m_clockRate = rate;
  m_timerRunning = true;
  m_timerThread = std::thread(&LuaShowRunner::timerLoop, this);
  std::cout << "Lua Timer started at " << rate << " Hz" << std::endl;
}

void LuaShowRunner::stopTimer()
{
  m_timerRunning = false;
  if (m_timerThread.joinable())
  {
    m_timerThread.join();
  }
}

void LuaShowRunner::maybeRunJanitor()
{
  if (!m_scManager)
    return;

  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
  const int64_t intervalNs = 100'000'000; // 100ms; the Janitor's own margin is 500ms

  int64_t last = m_lastJanitorNs.load(std::memory_order_relaxed);
  if (nowNs - last < intervalNs)
    return;

  // Whichever thread wins the exchange runs it; the others skip this round.
  if (!m_lastJanitorNs.compare_exchange_strong(last, nowNs, std::memory_order_relaxed))
    return;

  m_scManager->tick();
}

void LuaShowRunner::sendOutput(MapOSC &bundle)
{
  if (m_oscSender && !bundle.getMap().empty())
    m_oscSender(bundle);
}

void LuaShowRunner::timerLoop()
{
  double interval = 1.0 / m_clockRate;
  while (m_timerRunning)
  {
    auto start = std::chrono::steady_clock::now();

    // Copied out under the lock, sent after releasing it: m_sharedSafeOutput is
    // shared with the frame/midi/osc paths, so it cannot be read unlocked.
    MapOSC toSend;

    {
      std::lock_guard<std::recursive_mutex> lock(m_luaLock);

      // Get a snapshot of the latest analysis data (lock-free)
      auto analysisSnapshot = std::atomic_load(&m_cachedAnalysisData);
      AnalysisData localData = *analysisSnapshot;

      // Use shared members to prevent dangling pointers from stack
      m_sharedSafeEvent.clear();
      m_sharedSafeOutput.clear();
      m_sharedSafeAnalysisData = localData;

      // Drive tick (includes hot reload, init check, time calc, update)
      driveCueTick(m_sharedSafeEvent, m_sharedSafeAnalysisData, m_sharedSafeOutput, "timer");

      if (!m_sharedSafeOutput.getMap().empty())
        toSend = m_sharedSafeOutput;
    }

    // Outside the Lua lock: a UDP syscall and the SC resource sweep held here
    // would stall the frame thread, which is where CV-driven events originate.
    sendOutput(toSend);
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

bool LuaShowRunner::hasPendingCVSettings()
{
  std::lock_guard<std::mutex> lock(m_pendingCVLock);
  return !m_pendingCVSettings.getMap().empty();
}

MapOSC LuaShowRunner::consumePendingCVSettings()
{
  std::lock_guard<std::mutex> lock(m_pendingCVLock);
  MapOSC result = std::move(m_pendingCVSettings);
  m_pendingCVSettings.clear();
  return result;
}
