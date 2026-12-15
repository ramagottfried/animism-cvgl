#pragma once

#include "io/KeyboardParser.hpp"
#include "lua/LuaWrapper.hpp"
#include "io/MapOSC.hpp"
#include "io/MidiManager.hpp"
#include "io/MidiParser.hpp"
#include "cv/AnalysisData.hpp"
#include "lua/SettingsDump.hpp"
#include "lua/CueList.hpp"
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
  // `cueDirectory` goes on the Lua package path. `sharedCueDirectory` (lua-lib/cues: cues any
  // project can use) is where a cue name is looked for after `cueDirectory`, and is watched too;
  // empty or not a directory: unused. `watchDirectory` is watched, recursive: a .lua modified
  // anywhere under it reloads the current cue. Empty: no watcher.
  explicit CueRunner(SuperColliderManager *scManager, const std::vector<std::string> &packagePaths,
                     const std::string &cueDirectory, const std::string &sharedCueDirectory,
                     const std::string &watchDirectory,
                     const std::string &cueOrderFile, int defaultCueNumber,
                     int defaultClockRate = 0, const std::vector<std::string> &midiDevices = {});
  ~CueRunner();

  // A camera frame's analysis as a "frame" tick. What the cue wrote is returned in `output`
  // instead of being sent, because the caller routes it (engine parameters as well as OSC out).
  // Analysis a deselected CV processor made is dropped and `output` left untouched (see
  // setProcessorChangedFn).
  void frameDataToLua(AnalysisData &data, MapOSC &output);

  // An incoming OSC bundle as an "osc" tick. A "/cue" message (a number, or a cue's name)
  // switches cue first, and the bundle is merged into the cue's `state` afterwards.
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

  // True if the Lua global `name` is unset (lua_getglobal, under the Lua lock).
  bool globalIsNil(const std::string &name);

  // The lib.gl patch for the /gl/ settings `now` (lib.gl's patch_code, run under the Lua lock).
  // Any error is one line on stderr and nullopt.
  std::optional<cue_app::PatchCode> patchCode(const cue_app::SettingValues &now,
                                              const cue_app::SettingValues &start,
                                              const cue_app::SettingValues *was);

  // The text of the project's gl_types.lua (lib.gl's types_code, run under the Lua lock) for the
  // `info` table as Lua constructor text. Any error is one line on stderr and nullopt.
  std::optional<std::string> glTypesCode(const std::string &info);

  int currentCue() const
  {
    return m_currentCueNumber.load();
  }

  // The canonical name of the current cue ("" when a number with no cue was entered, or none).
  std::string currentCueName();

  // Reload the current cue from disk (what the keyboard map's reload_cue does).
  void reloadCue();

  // Deliver a key press/release to the cue as a "key" event. Callers must have
  // ruled out reserved keys (isReservedKey) and auto-repeat first.
  void keyToLua(int glfwKey, int action, int mods);

  // Deliver a mouse button press/release to the cue as a "mouse" event.
  // Position is 0-1 over the screen the piece renders (past 0-1 over the black bars), Y down,
  // and the same in screen pixels.
  void mouseToLua(int button, int action, int mods, double nx, double ny, double px, double py);

  using sys_clock_t = std::chrono::system_clock;
  using timepoint_t = std::chrono::time_point<sys_clock_t>;
  using duration_t = std::chrono::duration<double>;

  void setOSCSender(std::function<void(MapOSC &)> sender)
  {
    m_oscSender = sender;
  }

  // Asked whether the processor has changed since an analysis was made; such analysis is skipped
  // as a frame tick, and other ticks read empty analysis until the new processor's first frame.
  // Unset (lua_cli, tests): every analysis is current. Takes the Lua lock, so it is safe once the
  // timer is running.
  void setProcessorChangedFn(std::function<bool(const AnalysisData &)> changed);

  // Called when a cue starts: on the tick where its file has loaded and its init (if any) has
  // run without an error, after init and before update, with that tick's output. `entered` is
  // true when the cue was entered (/cue, the first cue), false when it was loaded again (a save,
  // an SC boot); a cue entered with an error still counts as entered when it starts later.
  // Runs under the Lua lock.
  void setCueStartFn(std::function<void(MapOSC &output, bool entered)> fn);

  // Makes the Lua global gl_settings = { addresses = {...}, operations = { name = { image
  // input NAMEs } } }, which lib.gl reads to check a patch.
  void setGlSettings(const std::vector<std::string> &addresses,
                     const std::map<std::string, std::vector<std::string>> &operations);

  // Called at the end of every loadCue with the cue number (0: not in the cue order), its
  // canonical name ("" if there is none) and whether its Lua loaded. Runs under the Lua lock, on
  // whichever thread loaded the cue, so it must be quick and must not call back into the runner
  // except cueNames(). Set it before the first cue loads.
  using StatusCallback =
      std::function<void(int number, const std::string &name, bool loaded)>;
  void setStatusCallback(StatusCallback cb)
  {
    m_statusCallback = std::move(cb);
  }

  // The cue order's names as last read (at startup and by every cue load), index 0 = cue 1.
  std::vector<std::string> cueNames();

  // A snapshot of the cue order, the shared cues and the current cue. Takes only its own mutex,
  // never the Lua lock, so the render thread does not wait on a tick.
  CueList cueList() const;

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
  efsw::WatchID m_sharedCueWatchId = 0;
  std::atomic<bool> m_cueNeedsReload = false;
  std::string m_cueDirectory;
  std::string m_cueOrderFile;
  std::string m_sharedCueDirectory;
  // m_sharedCueDirectory as a realpath: efsw reports realpaths, the config path may hold `..`.
  std::string m_sharedCueRoot;

  // The cue list snapshot. m_cueListMutex is taken after the Lua lock, never before it.
  mutable std::mutex m_cueListMutex;
  CueList m_cueList;
  // Refreshes order, number and name. Caller holds m_luaLock.
  void updateCueList();
  // Walks m_sharedCueDirectory for *.lua; safe from any thread.
  void rescanSharedCues();
  // True when an efsw `dir` is the shared folder or under it.
  bool isUnderSharedCues(const std::string &dir) const;

  bool initializeCueSystem(const std::vector<std::string> &packagePaths, int defaultCueNumber);
  // callClose false: the old cue's voices are already gone (an SC boot cleared
  // them), so its close() has nothing to end and would only warn about unknown keys.
  // Loads the cue held by m_currentCueName / m_currentCueNumber, and stores the name and number
  // the load reports.
  void loadCue(bool callClose = true);
  void reportCueLoaded(bool loaded);
  void callCueManager(const char *method); // a no-argument CueManager method; hold m_luaLock once threads run
  // False until a cue was entered.
  bool cueEverEntered() const;
  std::string currentCueLabel() const;
  // True when there is no init or it ran without an error.
  bool callCueInit(int initFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueClose(int closeFnRef, MapOSC &outputBundle, MapOSC &stateCache, double pieceTime);
  void callCueUpdate(int updateFnRef, MapOSC &event, AnalysisData &data, MapOSC &output_bundle,
                     MapOSC &stateCache, double cueTime, double pieceTime,
                     const std::string &source);
  void driveCueTick(MapOSC &event, AnalysisData &data, MapOSC &output, const std::string &source);
  // driveCueTick's steps, in order. Caller holds m_luaLock.
  void reloadIfChanged();
  void reenterIfSCBooted();
  // True while the first cue is held (server not ready yet); starts cueTime when it lets go.
  bool holdFirstCue();

  // The one tick path every entry point goes through. Copies `event` and `data` into the tick
  // storage below, runs driveCueTick, and returns what the cue wrote. Caller holds m_luaLock.
  MapOSC runTick(const MapOSC &event, const AnalysisData &data, const char *source);
  // The same against the latest frame's analysis, for ticks that are not a frame.
  MapOSC runTick(const MapOSC &event, const char *source);

  // Switch to another cue: its init runs on the next tick, with cueTime and `state` starting
  // over. Caller holds m_luaLock.
  void enterCue(int cueNumber);
  // Switch to a cue that is not in the cue order, by canonical name (its number is 0).
  void enterCueNamed(const std::string &cueName);
  void enterCueAs(const std::string &cueName, int cueNumber);
  // A /cue string: looks the name up, then enters it by number when listed or by name.
  void enterCueByName(const std::string &name);

  void processMidiMessage(const MidiMessage &msg);
  // A MIDI map's action string: "/cue +1", "/cue -1" or "/cue 5". Caller holds m_luaLock.
  void applyMidiAction(const std::string &action);
  void unref(int ref);
  template <typename T> void pushObjectToLua(T &obj, const char *metatableName);

  std::unique_ptr<LuaWrapper> m_luaWrapper;

  int m_cueManagerRef = LUA_NOREF;
  std::atomic<int> m_cueInitFnRef = LUA_NOREF;
  std::atomic<int> m_cueUpdateFnRef = LUA_NOREF;
  std::atomic<int> m_cueCloseFnRef = LUA_NOREF;
  std::atomic<int> m_currentCueNumber = 0;
  // Canonical name of the cue entered or loaded. Guarded by m_luaLock.
  std::string m_currentCueName;
  std::atomic<bool> m_isNewCue = false;
  // The last loadCue's file loaded. Guarded by m_luaLock.
  bool m_cueLoaded = false;
  // enterCue set it; a cue start clears it. Guarded by m_luaLock.
  bool m_cueEntered = false;
  std::function<void(MapOSC &, bool)> m_cueStartFn; // guarded by m_luaLock
  timepoint_t m_pieceStartTime;
  timepoint_t m_cueStartTime;
  // false until holdFirstCue() lets the first cue go (server answered, or 2 s)
  std::atomic<bool> m_firstInitReleased{false};
  MapOSC m_stateCache;
  MapOSC m_evalOutput; // `output` global during evalLua

  // Lock-free cache of the latest analysis data for timer/osc threads
  std::shared_ptr<const AnalysisData> m_cachedAnalysisData = std::make_shared<AnalysisData>();

  // MIDI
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

  // When maybeRunJanitor last ran SuperColliderManager::tick() (steady-clock ns).
  std::atomic<int64_t> m_lastJanitorNs{0};

  void timerLoop();
  void startTimer(int rate);
  void stopTimer();

  /**
   * Runs SuperColliderManager::tick() (the leak sweep and buffer-map requests) at
   * most every 100 ms, from whichever thread gets there first. MUST be called
   * outside m_luaLock: tick() takes only the manager's own mutex, and holding the
   * Lua lock across it makes the frame path wait on the timer thread.
   */
  void maybeRunJanitor();

  /**
   * Sends `bundle` if there is anything in it. MUST be called outside
   * m_luaLock -- this is a UDP sendto, and holding the Lua lock across a
   * syscall delays every other thread that needs to drive a cue tick.
   */
  void sendOutput(MapOSC &bundle);
  // Under m_luaLock, like every call of m_processorChangedFn.
  bool processorChanged(const AnalysisData &data) const;
  // Closes what the cue left open when tracking restarted (processor change, passthrough,
  // /cv/track/reset): on the first frame after a restart, rewrites data's note-off lists to hold
  // every open id, then records this frame's note-ons/offs. Under m_luaLock; not for stale
  // frames, whose lists never reached the cue.
  void closeOpenContours(AnalysisData &data);
  // Ids opened by note-ons in frames the cue ran and not yet closed; describes the tracking
  // stream, so it survives cue changes and hot reloads. Guarded by m_luaLock.
  std::set<int> m_openContourIds;
  // n_tracking_restarts of the last frame the cue ran; 0 = none yet. Guarded by m_luaLock.
  uint64_t m_nTrackingRestartsSeen = 0;
  // Fills each point set's started / continued / ended lists against the ids the cue last saw in
  // that set; under m_luaLock, frames the cue runs only.
  void deriveInstanceEvents(AnalysisData &data);
  // The ids of each point set in the last frame the cue ran; describes the instance stream, so
  // it survives cue changes and hot reloads. Guarded by m_luaLock.
  std::map<std::string, std::set<int>> m_seenInstanceIds;
  std::function<bool(const AnalysisData &)> m_processorChangedFn;
};
