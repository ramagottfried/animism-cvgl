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
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class SuperColliderManager;

// Runs the show's cues: owns the Lua state, loads and hot-reloads cue files, and turns every
// input (camera frame, OSC, MIDI, key, mouse, timer) into one call of the current cue's update().
//
// Entry points are called from several threads (render, OSC, MIDI, timer, file watcher); each
// takes m_luaLock for the tick and sends the cue's output after releasing it.
class CueRunner
{
public:
  // `cueDirectory` goes on the Lua package path. `watchDirectory` is watched, recursive: a .lua
  // modified anywhere under it reloads the current cue. Empty: no watcher.
  explicit CueRunner(SuperColliderManager *scManager, const std::vector<std::string> &packagePaths,
                     const std::string &cueDirectory, const std::string &watchDirectory,
                     const std::string &cueOrderFile, int defaultCueNumber,
                     int defaultClockRate = 0, const std::vector<std::string> &midiDevices = {});
  ~CueRunner();

  // A camera frame's analysis as a "frame" tick. What the cue wrote is returned in `output`
  // instead of being sent, because the caller routes it (engine parameters as well as OSC out).
  // Analysis a deselected CV processor made is dropped and `output` left untouched (see
  // setProcessorGeneration).
  void frameDataToLua(AnalysisData &data, MapOSC &output);

  // An incoming OSC bundle as an "osc" tick. A "/cue" message switches cue first, and the
  // bundle is merged into the cue's `state` afterwards.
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

  // Check if there are pending CV settings from cue init
  bool hasPendingCVSettings();
  // Consume and return pending CV settings (thread-safe)
  MapOSC consumePendingCVSettings();
  // Counts cue inits (one per cue load, whether or not the cue has an init). Read it BEFORE
  // consuming pending settings: every init up to that number has its settings already pending.
  std::uint64_t cueInitGeneration();

  using sys_clock_t = std::chrono::system_clock;
  using timepoint_t = std::chrono::time_point<sys_clock_t>;
  using duration_t = std::chrono::duration<double>;

  void setOSCSender(std::function<void(MapOSC &)> sender)
  {
    m_oscSender = sender;
  }

  // The current cvglCV::processorGeneration(). Analysis stamped with another generation was made
  // by a deselected processor: its frame tick is skipped, and the other ticks read empty analysis
  // instead of it until the new processor's first frame. Unset (lua_cli, tests), every analysis
  // is current. Takes the Lua lock, so it is safe once the timer is running.
  void setProcessorGeneration(std::function<uint64_t()> current);

  // Called at the end of every loadCue with the cue number, its name from the cue order ("" if
  // none) and whether its Lua loaded. Runs under the Lua lock, on whichever
  // thread loaded the cue, so it must be quick and must not call back into the runner except
  // cueNames(). Set it before the first cue loads.
  using StatusCallback =
      std::function<void(int number, const std::string &name, bool loaded)>;
  void setStatusCallback(StatusCallback cb)
  {
    m_statusCallback = std::move(cb);
  }

  // The cue order's names as last read (at startup and by every cue load), index 0 = cue 1.
  std::vector<std::string> cueNames();

  // What MidiManager::openPorts found for each configured device, in config order.
  const std::vector<MidiManager::PortResult> &midiResults() const
  {
    return m_midiResults;
  }

private:
  class CueFileWatcher : public efsw::FileWatchListener
  {
  public:
    explicit CueFileWatcher(CueRunner *runner) : m_runner(runner)
    {
    }

    // This is the callback that efsw will execute on its own thread.
    void handleFileAction(efsw::WatchID watchid, const std::string &dir,
                          const std::string &filename, efsw::Action action,
                          std::string oldFilename) override;

  private:
    CueRunner *m_runner;
  };

  std::unique_ptr<efsw::FileWatcher> m_fileWatcher;
  std::unique_ptr<CueFileWatcher> m_cueFileListener;
  efsw::WatchID m_cueWatchId;
  std::atomic<bool> m_cueNeedsReload = false;
  std::string m_cueDirectory;
  std::string m_cueOrderFile;

  bool initializeCueSystem(const std::vector<std::string> &packagePaths, int defaultCueNumber);
  // callClose false: the old cue's voices are already gone (an SC boot cleared
  // them), so its close() has nothing to end and would only warn about unknown keys.
  void loadCue(int cueNumber, bool callClose = true);
  void reportCueLoaded(int cueNumber, bool loaded);
  void callCueManager(const char *method); // a no-argument CueManager method; hold m_luaLock once threads run
  std::string cueNameAt(int cueNumber);
  void callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueClose(int closeFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueUpdate(int updateFnRef, MapOSC &event, AnalysisData &data, MapOSC &output_bundle,
                     MapOSC &stateCache, double cueTime, double pieceTime,
                     const std::string &source);
  void driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output, const std::string &source);

  // The one tick path every entry point goes through. Copies `event` and `data` into the tick
  // storage below, runs driveCueTick, and returns what the cue wrote. Caller holds m_luaLock.
  MapOSC runTick(const MapOSC &event, const AnalysisData &data, const char *source);
  // The same against the latest frame's analysis, for ticks that are not a frame.
  MapOSC runTick(const MapOSC &event, const char *source);

  // Switch to another cue: its init runs on the next tick, with cueTime and `state` starting
  // over. Caller holds m_luaLock.
  void enterCue(int cueNumber);

  void processMidiMessage(const MidiMessage &msg);
  // A MIDI map's action string: "/cue +1", "/cue -1" or "/cue 5". Caller holds m_luaLock.
  void applyMidiAction(const std::string &action);
  void unref(int ref);
  template <typename T> void pushObjectToLua(T &obj, const char *metatableName);

  std::unique_ptr<LuaWrapper> m_luaWrapper;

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
  std::uint64_t m_initGeneration = 0; // under m_pendingCVLock
  std::mutex m_pendingCVLock;

  // Lock-free cache of the latest analysis data for timer/osc threads
  std::shared_ptr<const AnalysisData> m_cachedAnalysisData = std::make_shared<AnalysisData>();

  // Integrated MIDI Manager and Parser
  MidiManager m_midiManager;
  std::vector<MidiManager::PortResult> m_midiResults;
  std::unordered_map<std::string, MidiParser> m_midiParsers; // keyed by device

  // Keyboard parser
  KeyboardParser m_keyboardParser;

  // What a tick hands to Lua (event, output, analysis). Members rather than locals so that a
  // cue which wrongly keeps a reference past its update() reads stale data, not freed stack.
  // Guarded by m_luaLock.
  MapOSC m_tickEvent;
  MapOSC m_tickOutput;
  AnalysisData m_tickAnalysis;

  // Threading and Timing
  mutable std::recursive_mutex m_luaLock; // Protects Lua state
  std::thread m_timerThread;
  std::function<void(MapOSC &)> m_oscSender;
  StatusCallback m_statusCallback;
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
  // Under m_luaLock, like every read of m_processorGeneration.
  bool isStale(const AnalysisData &data) const;
  // Closes what the cue left open when tracking restarted (processor change, passthrough,
  // /cv/track/reset): on the first frame of a new track_epoch, rewrites data's note-off lists to
  // hold every open id, then records this frame's note-ons/offs. Under m_luaLock; not for stale
  // frames, whose lists never reached the cue.
  void closeOpenContours(AnalysisData &data);
  // Ids opened by note-ons in frames the cue ran and not yet closed; describes the tracking
  // stream, so it survives cue changes and hot reloads. Guarded by m_luaLock.
  std::set<int> m_openContourIds;
  // track_epoch of the last frame the cue ran; 0 = none yet. Guarded by m_luaLock.
  uint64_t m_lastTrackEpoch = 0;
  std::function<uint64_t()> m_processorGeneration;
};
