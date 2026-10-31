#pragma once

#include "DrawCommand.hpp"
#include "KeyboardParser.h"
#include "LuaWrapper.h"
#include "MapOSC.hpp"
#include "MidiManager.h"
#include "MidiParser.h"
#include "cvglAnalysisData.hpp"
#include <atomic>
#include <chrono>
#include <efsw/efsw.hpp>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class SuperColliderManager; // Forward declaration

class LuaShowRunner
{
public:
  // The public API remains clean and simple.
  explicit LuaShowRunner(SuperColliderManager *scManager,
                         const std::vector<std::string> &packagePaths,
                         const std::string &cueDirectory, const std::string &cueOrderFile,
                         int defaultCueNumber, int defaultClockRate = 0,
                         const std::vector<std::string> &midiDevices = {});
  ~LuaShowRunner();

  void frameDataToLua(AnalysisData &data, MapOSC &osc_bundle);

  void oscToLua(const MapOSC &inputBundle);

  // Load MIDI mapping from Lua file for one device (the config key it was opened under)
  void loadMidiMap(const std::string &device, const std::string &luaFilePath);

  // Load keyboard mapping from Lua file
  void loadKeyboardMap(const std::string &luaFilePath);

  // Process key press event, returns true if action was triggered
  bool processKeyPress(int glfwKey, int mods);

  // True if keyboard_map.lua claims this key for cue navigation. Such a key is
  // eaten -- on release as well as press, so a cue never sees a half event pair.
  bool isReservedKey(int glfwKey) const;

  // Evaluate a line of Lua in the live state (REPL). Tries "return <code>" first and falls back
  // to <code> as a statement; results are printed via tostring, errors with a traceback. The
  // globals `output` and `state` are set for the duration of the call, and whatever the call
  // wrote to `output` is sent afterwards. Returns false on a compile or runtime error.
  bool evalLua(const std::string &code);

  int currentCue() const
  {
    return m_currentCueNumber.load();
  }

  // Reload the current cue from disk (what the keyboard map's reload_cue does).
  void reloadCue();

  // Deliver a key press/release to the cue as a "key" event. Callers must have
  // ruled out reserved keys (isReservedKey) and auto-repeat first.
  void keyToLua(int glfwKey, int action, int mods);

  // Deliver a mouse button press/release to the cue as a "mouse" event.
  // Position is passed in both normalized (0-1 over the window) and pixel form.
  void mouseToLua(int button, int action, int mods, double nx, double ny, double px, double py);

  std::optional<std::vector<float>> getTableColor(const char *key, int tableIndex = -1) const;
  std::optional<std::vector<cv::Point2f>> getTablePoints(const char *key,
                                                         int tableIndex = -1) const;

  bool isNewCue() const;

  // Check if there are pending CV settings from cue init
  // Check if there are pending CV settings from cue init
  bool hasPendingCVSettings();
  // Consume and return pending CV settings (thread-safe)
  MapOSC consumePendingCVSettings();

  using sys_clock_t = std::chrono::system_clock;
  using timepoint_t = std::chrono::time_point<sys_clock_t>;
  using duration_t = std::chrono::duration<double>;

  timepoint_t getCueStartTime() const;

  void setOSCSender(std::function<void(MapOSC &)> sender)
  {
    m_oscSender = sender;
  }

private:
  class CueFileWatcher : public efsw::FileWatchListener
  {
  public:
    // Explicitly bind this listener to its parent LuaShowRunner.
    explicit CueFileWatcher(LuaShowRunner *runner) : m_runner(runner)
    {
    }

    // This is the callback that efsw will execute on its own thread.
    void handleFileAction(efsw::WatchID watchid, const std::string &dir,
                          const std::string &filename, efsw::Action action,
                          std::string oldFilename) override;

  private:
    LuaShowRunner *m_runner;
  };

  std::unique_ptr<efsw::FileWatcher> m_file_watcher;
  std::unique_ptr<CueFileWatcher> m_cue_file_listener;
  efsw::WatchID m_cue_watch_id;
  std::atomic<bool> m_cue_needs_reload = false;
  std::string m_cue_directory;
  std::string m_cue_order_file;

  // Library watching
  std::vector<std::string> m_package_paths;
  std::vector<efsw::WatchID> m_lib_watch_ids;

  std::mutex m_dirty_lock;
  std::vector<std::string> m_dirty_modules;

  // --- Private Helper Methods ---
  bool initializeCueSystem(const std::vector<std::string> &packagePaths, int defaultCueNumber);
  // callClose false: the old cue's voices are already gone (an SC boot cleared
  // them), so its close() has nothing to end and would only warn about unknown keys.
  void loadCue(int cueNumber, bool callClose = true);
  std::string resolveModuleFromPath(const std::string &filepath);
  void callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueClose(int closeFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueUpdate(int updateFnRef, MapOSC &event, AnalysisData &data, MapOSC &output_bundle,
                     MapOSC &stateCache, double cueTime, double pieceTime,
                     const std::string &source);
  void driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output, const std::string &source);
  void processMidiMessage(const MidiMessage &msg);
  void unref(int ref);
  template <typename T> void pushObjectToLua(T &obj, const char *metatableName);

  // The ShowRunner now OWNS the LuaWrapper directly.
  std::unique_ptr<LuaWrapper> m_luaWrapper;

  // State variables remain the same
  int m_cueManagerRef = LUA_NOREF;
  std::atomic<int> m_cueInitFunctionRef = LUA_NOREF;
  std::atomic<int> m_cueUpdateFunctionRef = LUA_NOREF;
  std::atomic<int> m_cueCloseFunctionRef = LUA_NOREF;
  std::atomic<int> m_currentCueNumber = 0;
  std::atomic<bool> m_isNewCue = false;
  timepoint_t m_pieceStartTime;
  timepoint_t m_cueStartTime;
  // false until the first cue is let through driveCueTick step 1c (server answered, or 2 s)
  std::atomic<bool> m_firstInitReleased{false};
  MapOSC m_stateCache;
  MapOSC m_evalOutput; // `output` global during evalLua

  // Pending CV settings from init, applied before next frame analysis
  MapOSC m_pendingCVSettings;
  std::mutex m_pendingCVLock;

  // Lock-free cache of the latest analysis data for timer/osc threads
  std::shared_ptr<const AnalysisData> m_cachedAnalysisData = std::make_shared<AnalysisData>();

  // Integrated MIDI Manager and Parser
  MidiManager m_midiManager;
  std::unordered_map<std::string, MidiParser> m_midiParsers; // keyed by device

  // Keyboard parser
  KeyboardParser m_keyboardParser;

  // Safe Shared Storage for Lua Callbacks
  // These members prevent "dangling pointer" crashes if Lua code improperly retains
  // references to arguments (event, output, data) across frames.
  MapOSC m_sharedSafeEvent;
  MapOSC m_sharedSafeOutput;
  // Note: AnalysisData can be large, but we need a stable copy for Lua safety.
  AnalysisData m_sharedSafeAnalysisData;

  // Threading and Timing
  mutable std::recursive_mutex m_luaLock; // Protects Lua state
  std::thread m_timerThread;
  std::function<void(MapOSC &)> m_oscSender;
  std::function<void()> m_tickCallback;
  std::atomic<bool> m_timerRunning = false;
  int m_clockRate = 0; // 0 = disabled

  SuperColliderManager *m_scManager = nullptr;

  // The Janitor only needs to run often enough to notice a node that is already
  // 500ms past its expected end, so it is throttled rather than run per tick,
  // and always called with m_luaLock released.
  std::atomic<int64_t> m_lastJanitorNs{0};

  void timerLoop();
  void startTimer(int rate);
  void stopTimer();

  /**
   * Runs the SuperCollider Janitor at most every ~100ms, from whichever thread
   * gets there first. MUST be called outside m_luaLock: it only touches
   * SuperColliderManager state (which has its own mutex), and holding the Lua
   * lock across it is what made the frame path wait on the timer thread.
   */
  void maybeRunJanitor();

  /**
   * Sends `bundle` if there is anything in it. MUST be called outside
   * m_luaLock -- this is a UDP sendto, and holding the Lua lock across a
   * syscall delays every other thread that needs to drive a cue tick.
   */
  void sendOutput(MapOSC &bundle);
};
