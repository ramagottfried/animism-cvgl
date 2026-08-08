// in servers/lua_core/cvgl_lua_MainProcess.hpp

#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "LuaShowRunner.h"
#include "MapOSC.hpp"
#include "SuperColliderManager.hpp"
#include "cvglAnalysisData.hpp"
#include "cvglCV.hpp"
#include "cvglContext.hpp"
#include "cvglGUI.hpp"
#include "cvglProfile.hpp"
#include "cvglRenderer.hpp"
#include "cvglScene.hpp"
#include "cvglUDPServer.hpp"

// Forward-declare some classes to keep the header clean
class cvglCameraBase;

class cvgl_lua_MainProcess : public cvglCV, public cvglUDPServer
{
public:
  // --- Public API ---
  bool init(const std::string &projectRoot, const std::string &configPath);
  void run();
  void stop() override;
  ~cvgl_lua_MainProcess();

  // Ctrl-C / SIGTERM. The handler only flips an atomic; the run loop polls it,
  // so an interrupt leaves through stop() like Cmd+Esc does instead of killing
  // the process mid-frame and orphaning SC voices (§2a).
  static void installSignalHandlers();
  static void requestShutdown();
  static bool shutdownRequested();

  // GL context - public for main to access
  cvglContext context;

private:
  // --- Core Lifecycle & Setup Methods ---
  void draw();

  // --- Input Handling (Event-driven) ---
  void onKey(int key, int scancode, int action, int mods);
  static void KeyCallback(GLFWwindow *window, int key, int scancode, int action, int mods);

  void onMouseButton(int button, int action, int mods);
  static void MouseButtonCallback(GLFWwindow *window, int button, int action, int mods);

  // Cursor position is stored, not dispatched -- see Utility_FFI::setMousePosition.
  static void CursorPosCallback(GLFWwindow *window, double xpos, double ypos);

  // Window-level shortcuts (fullscreen, quit, capture, inspector). Claimed the
  // same way keyboard_map.lua's keys are, so they never reach a cue either.
  bool isAppShortcut(int key, int mods) const;
  bool handleAppShortcut(int key, int mods);

  // Cursor position normalized 0-1 over the window, as both the poll store and
  // the click event report it.
  void normalizedCursor(double px, double py, double &nx, double &ny);

  // Registers key/mouse callbacks on the window. Called from whichever branch of
  // init() ends up creating it.
  void installInputCallbacks();

  // --- Thread Callbacks & Processing ---

  void receivedBundle(MapOSC &b) override;

  void processFrame(cv::UMat &frame, int camera_id);

  // overrides for processes receiving data from analysis thread
  void processMapping(AnalysisData data) override;
  void sendOSCBundle(MapOSC &bundle);
  void processGeometry(AnalysisData &data) override;

  void analysisToGL(const AnalysisResults &analysis);

  static std::atomic<bool> s_shutdown_requested;

  std::atomic<bool> m_has_received_first_frame = {false};

  AnalysisResults m_analysis_results_front; // For GL thread (Geometry)
  AnalysisResults m_analysis_results_back;  // For Analysis thread (Geometry)
  std::mutex m_analysis_lock;               // Dedicated mutex for the analysis results buffers.
  std::atomic<bool> m_new_analysis_ready_to_swap = {false};

  MapOSC m_unified_bundle_front; // For GL thread
  MapOSC m_unified_bundle_back;  // For Analysis thread
  std::mutex m_bundle_lock;      // Dedicated mutex for the bundle
  std::atomic<bool> m_new_bundle_ready_to_swap = {false};

  // Implementation of IControllable (For "Main" Section)
  std::vector<Parameter> getParameters() override;

  // Helper for registering separate sections
  struct LambdaControllable : public IControllable
  {
    std::function<std::vector<Parameter>()> param_cb;
    LambdaControllable(std::function<std::vector<Parameter>()> cb) : param_cb(cb)
    {
    }
    LambdaControllable() = default;
    std::vector<Parameter> getParameters() override
    {
      if (param_cb)
        return param_cb();
      return {};
    }
  };

  LambdaControllable m_analysis_ctrl; // For "CV Analysis" Section

  // --- Parameter & State Management ---
  void setMainParams(MapOSC &b);
  void setVignette(float x, float y, float r);
  void captureFrame(int camera_id = 1, const std::string &filename = "imageCap.png");
  inline void useCameraID(int i)
  {
    m_use_camera_id = i;
  }

  // The map that will replace the if/else if chain
  using ParamHandler = std::function<void(const OSCAtomVector &)>;
  std::unordered_map<std::string, std::vector<ParamHandler>> m_param_handlers;
  void initMainParamHandlers();

  // SuperCollider Configuration
  SuperColliderManager m_sc_manager;

  // --- Core Components ---
  std::unique_ptr<LuaShowRunner> m_show_runner;
  std::string m_osc_send_ip = "127.0.0.1";
  int m_osc_send_port = 9999;
  std::string m_scsynth_ip = "127.0.0.1";
  int m_scsynth_port = -1;
  std::vector<std::shared_ptr<cvglCameraBase>> m_camera_providers;
  std::unique_ptr<cvglRenderer> m_renderer; // The renderer now manages everything
  std::unique_ptr<cvglScene> m_scene;

  // --- State & Configuration ---

  AnalysisData m_data;
  cvglProfile m_profile;
  std::mutex m_gl_lock, m_osc_lock, m_cv_lock;
  std::string m_shader_dir_path;
  std::string m_project_root;

  // --- Runtime Parameters ---
  std::atomic<bool> m_new_frame = false;
  bool objects_initialized = false;

  std::atomic<int> m_use_camera_id{0};

  // NOTE: All m_draw_*, m_*_rgba, and m_*_line_thickness variables are removed.
  // The renderer now manages this state internally.
  bool m_draw_frame = true;
  bool m_draw_black = false;
  bool m_contour_analysis = true;
  bool m_geometry_is_stale = true;            // Track stale geometry for mask/overlay sync
  bool m_mask_disabled_for_staleness = false; // Track if we disabled mask due to staleness

  float m_contrast = 1.f, m_brightness = 0.f, m_saturation = 1.f, m_gamma = 1.f;
  glm::vec4 m_vignette_xyr_aspect;
  float m_vignette_fadeSize = 0.5f;

  glm::vec2 m_drawRange_y = glm::vec2(0.0f, 1.0f);
  glm::vec2 m_drawRange_x = glm::vec2(0.0f, 1.0f);

  // --- ImGui State ---
  cvglGUI m_gui; // The new GUI manager
};
