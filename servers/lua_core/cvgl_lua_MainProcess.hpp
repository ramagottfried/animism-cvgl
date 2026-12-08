// in servers/lua_core/cvgl_lua_MainProcess.hpp

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "CueRunner.h"
#include "MapOSC.hpp"
#include "SettingsDump.hpp"
#include "StatusSender.hpp"
#include "SuperColliderManager.hpp"
#include "SwapBuffer.hpp"
#include "cvglAnalysisData.hpp"
#include "cvglCV.hpp"
#include "cvglContext.hpp"
#include "cvglGUI.hpp"
#include "cvglProfile.hpp"
#include "cvglRecorder.hpp"
#include "cvglRenderer.hpp"
#include "cvglScene.hpp"
#include "cvglUDPServer.hpp"
#include "cvglViews.hpp"

// Forward-declare some classes to keep the header clean
class cvglCameraBase;

class cvgl_lua_MainProcess
{
  // Declared first: destroyed last, as the base classes used to be.
  cvglUDPServer m_udp;
  cvglCV m_cv;

public:
  // --- Public API ---
  bool init(const std::string &projectRoot, const std::string &configPath);
  void run();
  void stop();
  ~cvgl_lua_MainProcess();

  // Ctrl-C / SIGTERM. The handler only flips an atomic; the run loop polls it,
  // so an interrupt leaves through stop() like Cmd+Q does instead of killing
  // the process mid-frame and orphaning SC voices (§2a).
  static void installSignalHandlers();
  static void requestShutdown();
  static bool shutdownRequested();

  // GL context - public for main to access
  cvglContext context;

private:
  // --- Setup: the steps of init(), in the order it runs them ---
  bool startCamerasAndWindow(const AppConfig &appConfig);
  void initGui(const AppConfig &appConfig);

  // --- One pass of the main loop, and its steps ---
  void draw();
  // What frameToGL moved to the GL thread's side; each true when new.
  struct IsNew
  {
    bool camera_frame = false;
    bool results = false;
    bool inspector_bundle = false;
  };
  IsNew frameToGL();
  void updateContours(bool new_results);
  void uploadCameraTextures(); // the analysis frame and the in-use cameras' frames, into the scene

  // --- Input Handling (Event-driven) ---
  void onKey(GLFWwindow *window, int key, int scancode, int action, int mods);
  static void KeyCallback(GLFWwindow *window, int key, int scancode, int action, int mods);

  void onMouseButton(GLFWwindow *window, int button, int action, int mods);
  static void MouseButtonCallback(GLFWwindow *window, int button, int action, int mods);

  // Cursor position is stored, not dispatched -- see Utility_FFI::setMousePosition.
  static void CursorPosCallback(GLFWwindow *window, double xpos, double ypos);

  // Window-level shortcuts (fullscreen, quit, capture, inspector). Claimed the
  // same way keyboard_map.lua's keys are, so they never reach a cue either.
  bool isAppShortcut(int key, int mods) const;
  bool handleAppShortcut(GLFWwindow *window, int key, int mods);

  // A cursor in `window`'s points -> 0-1 over the screen through that view's region (past the
  // region's edge over its bars), Y down, as both the poll store and the click event report it.
  void normalizedCursor(GLFWwindow *window, double px, double py, double &nx, double &ny);

  // Registers key/mouse callbacks on the window. Called from whichever branch of
  // init() ends up creating it.
  void installInputCallbacks();
  // User pointer and key callback only: all the Analysis window gets (see installInputCallbacks).
  void installKeyCallbacks(GLFWwindow *window);

  // --- Thread Callbacks & Processing ---

  void receivedBundle(MapOSC &b);

  void processFrame(cv::UMat &frame, int camera_id);
  void cacheCameraFrame(const cv::UMat &frame, int camera_id);
  void applyCVSettings();

  // receive data from the analysis threads, wired through cvglCV callbacks in init()
  void processMapping(AnalysisData data);
  void sendOSCBundle(MapOSC &bundle);
  void geometryToGL(AnalysisData &data);

  static std::atomic<bool> s_shutdown_requested;

  std::atomic<bool> m_has_received_first_frame = {false};

  // Written by the analysis threads, taken by the GL thread once per draw (frameToGL).
  SwapBuffer<AnalysisResults> m_analysis_results; // contour geometry for the scene
  SwapBuffer<MapOSC> m_inspector_bundle;          // analysis data + Lua output, for the inspector

  // Implementation of IControllable (For "Main" Section)
  std::vector<Parameter> mainParameters();

  // --- Parameter & State Management ---
  void setMainParams(MapOSC &b);
  void captureFrame(int camera_id = 1, const std::string &filename = "imageCap.png");
  inline void useCameraID(int i)
  {
    m_use_camera_id = i;
  }

  // Every parameter in the app. Built once by initMainParamHandlers(); OSC dispatch, the GUI and
  // the printed API listing all read it.
  ParameterRegistry m_params;
  void initMainParamHandlers();
  // Set at the end of initMainParamHandlers. The cameras start before it, and a frame must not
  // apply pending cue settings into m_params while it is being filled.
  std::atomic<bool> m_paramsReady{false};

  // --- Settings dump and log (docs/settings-dump-plan.md). Main thread only, except the atomic.
  // Written by processFrame: the cue init generation whose settings have been applied.
  std::atomic<std::uint64_t> m_appliedInitGeneration{0};
  std::uint64_t m_baselineGeneration = 0; // the one m_baseline was captured for
  bool m_hasBaseline = false;
  cue_app::SettingsBaseline m_baseline;
  std::string m_baselineLabel; // "cue 3 (name), taken 12:34:56"
  std::string m_settingsLogPath;
  std::string m_lastLogText;
  bool m_autosaveOn = true;
  std::chrono::steady_clock::time_point m_lastAutosave;

  void updateSettingsBaseline();
  void autosaveSettingsLog();
  // Header comment + block: what the console and the log file carry.
  std::string settingsReport();
  bool writeSettingsLog(const std::string &text, std::string *error = nullptr);
  void printSettings();

  // SuperCollider Configuration
  SuperColliderManager m_sc_manager;

  // Declared before the runner, which holds a callback into it (destroyed after it).
  std::unique_ptr<cue_app::StatusSender> m_status;
  // --- Core Components ---
  std::unique_ptr<CueRunner> m_show_runner;
  std::vector<std::shared_ptr<cvglCameraBase>> m_camera_providers;
  std::unique_ptr<cvglScene> m_scene;
  // After m_scene (and context): destroyed first, while the GL context lives.
  std::unique_ptr<cvglRecorder> m_recorder;
  // After m_recorder: destroyed before it, the scene and `context`.
  std::unique_ptr<cvglViews> m_views;
  // Read only by run(): whether this pass's draw() rendered a screen for the views to show.
  bool m_present_picture = false;

  // Each camera's newest frame, kept while a layer or fill names camera_<n> (m_camera_in_use,
  // published by the GL thread). Sized to m_camera_providers before the first camera starts and
  // never resized: the camera threads index them until shutdown. All under m_camera_frames_lock,
  // held only to copy a header and a count, never with another lock.
  struct CachedFrame
  {
    cv::UMat frame;
    uint64_t count = 0;
  };
  std::mutex m_camera_frames_lock;
  std::vector<CachedFrame> m_camera_frames;
  std::vector<char> m_camera_in_use;
  // GL thread only: the count last uploaded per camera, 0 = none.
  std::vector<uint64_t> m_camera_uploaded;
  // GL thread only: a new analysis frame was swapped in that the scene has not uploaded (it waits
  // for /video/enable).
  bool m_analysis_frame_pending = false;
  double m_last_draw_time = -1.0; // glfwGetTime() at the last scene render; <0 before the first

  // --- State & Configuration ---
  std::vector<std::string> m_shader_paths;
  std::string m_project_root;

  // --- Runtime Parameters ---
  std::atomic<bool> m_new_frame = false;

  std::atomic<int> m_use_camera_id{0};

  // NOTE: All m_draw_*, m_*_rgba, and m_*_line_thickness variables are removed.
  // The renderer now manages this state internally.
  bool m_draw_frame = true;
  bool m_draw_black = false;
  glm::ivec2 m_screen_size{1280, 720}; // the screen's pixels, decided at boot
  bool m_contour_analysis = true;
  // GL thread only: the contours shown came from a deselected processor (or none were made yet),
  // so they are cleared.
  bool m_contours_outdated = true;
  std::chrono::system_clock::time_point m_last_tex_time{}; // of the CV tex set last uploaded

  float m_contrast = 1.f, m_brightness = 0.f, m_saturation = 1.f, m_gamma = 1.f;
  float m_vignette_fadeSize = 0.5f;

  // --- ImGui State ---
  cvglGUI m_gui; // The new GUI manager
};
