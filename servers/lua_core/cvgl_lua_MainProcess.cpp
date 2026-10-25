// in servers/lua_core/cvgl_lua_MainProcess.cpp

#include "cvgl_lua_MainProcess.hpp"

#include "ConfigLoader.hpp"
#include "json.hpp"

// Core CVGL includes
#include "IControllable.hpp"
#include "Utility_FFI.h"
#include "cvglScene.hpp"

// Camera provider headers
#include "CameraFactory.hpp"

#include "cvglVideoPlayer.hpp"

#include <algorithm>
#include <csignal>
#include <cstring>
#include <unistd.h>

#include <glm/gtx/string_cast.hpp>
#include <iostream>
#include <vector>
using json = nlohmann::json;

using namespace std;
using namespace cvgl;

#ifdef BOOL
#undef BOOL
#endif

// --- Core Lifecycle & Setup Methods ---

bool cvgl_lua_MainProcess::init(const std::string &projectRoot, const std::string &configPath)
{
  m_project_root = projectRoot;

  // 1. Load Configuration
  AppConfig appConfig;
  if (!ConfigLoader::load(configPath, projectRoot, appConfig))
  {
    return false;
  }

  // 2. Apply Config
  m_osc_send_ip = appConfig.osc_send_ip;
  m_osc_send_port = appConfig.osc_send_port;
  m_scsynth_ip = appConfig.scsynth_ip;
  m_scsynth_port = appConfig.scsynth_port;
  m_shader_dir_path = appConfig.shader_dir_path;

  // Initialize UDP with the primary/general destination
  cvglUDPServer::init(appConfig.osc_receive_port, m_osc_send_port, m_osc_send_ip);

  // scsynth is a different destination from the general send socket, and it
  // carries the bulk of the traffic, so give it its own persistent connected
  // socket rather than building one per message.
  cvglUDPServer::openSCSendSocket(m_scsynth_ip, m_scsynth_port);

  // Inject UDP server dependency into SC Manager.
  // setSCAddress must come first: /notify is addressed to scsynth, which is a
  // different process from the UDP server's general destination (sclang).
  m_sc_manager.setUDP(this);
  m_sc_manager.setSCAddress(m_scsynth_ip, m_scsynth_port);
  m_sc_manager.setVoiceGroup(appConfig.sc_voice_group);
  m_sc_manager.init(); // Sync state with scsynth on startup

  // Clears the voice group (and registers for /notify) before anything can
  // spawn into it. The default cue's init() runs further down and spawns
  // synths, so this cannot wait until after it.
  m_sc_manager.reset();

  // Prepare MIDI devices list
  std::vector<std::string> devices;
  for (const auto &[dev, path] : appConfig.midi_mappings)
  {
    devices.push_back(dev);
  }

  // 3. Create Show Runner
  m_show_runner = std::make_unique<LuaShowRunner>(
      &m_sc_manager, appConfig.package_paths, appConfig.cue_directory, appConfig.cue_order_file,
      0, // Pass 0 to avoid starting the cue before sender is ready
      appConfig.clock_rate, devices);

  // Load mappings
  for (const auto &[dev, path] : appConfig.midi_mappings)
  {
    std::cout << "Loading MIDI mapping for " << dev << " from " << path << std::endl;
    m_show_runner->loadMidiMap(dev, path);
  }

  if (!appConfig.keyboard_map_path.empty())
  {
    std::cout << "Loading keyboard mapping from " << appConfig.keyboard_map_path << std::endl;
    m_show_runner->loadKeyboardMap(appConfig.keyboard_map_path);
  }

  // Wire up OSC sender
  m_show_runner->setOSCSender(
      [this](MapOSC &bundle)
      {
        // Centralized OSC processing for event-driven sources (MIDI, OSC, Timer)
        this->sendOSCBundle(bundle);
      });

  // 3.5 Trigger default cue manually now that the sender is wired
  if (appConfig.default_cue > 0)
  {
    MapOSC startCue;
    startCue.addMessage("/cue", appConfig.default_cue);
    m_show_runner->oscToLua(startCue);
  }

  // 4. Setup Cameras
  if (!CameraFactory::createProviders(appConfig.camera_configs, m_camera_providers))
  {
    // warning? factory handles it.
  }

  // Register callbacks and setup window
  bool window_is_setup = false;
  int id_counter = 0; // << this is the camera id used in the /use/camera OSC message
  for (auto &cam : m_camera_providers)
  {
    if (cam && cam->hasCamera())
    {
      cam->setProcessFrameCallback([this, id = id_counter](cv::UMat &mat)
                                   { this->processFrame(mat, id); });

      if (!window_is_setup)
      {
        context.setupWindow(cam->getWidth(), cam->getHeight());
        m_use_camera_id = id_counter;
        window_is_setup = true;
        installInputCallbacks();
      }
      cam->start();
    }
    id_counter++;
  }

  if (!window_is_setup)
  {
    std::cout << "Warning: No camera sources found. Starting in Headless/Dummy Mode." << std::endl;
    context.setupWindow(1280, 720);
    window_is_setup = true;
    installInputCallbacks();
  }

  m_scene = std::make_unique<cvglScene>();
  if (!m_scene->init(m_shader_dir_path))
    return false;

  // NOTE: the UDP receive loop is deliberately NOT started here -- see the end
  // of this function. The socket is already bound (cvglUDPServer::init above),
  // so anything arriving during setup is buffered by the kernel and read once
  // the loop starts. Nothing is lost by listening late.

  m_gui.init(context.getWindow());

  m_gui.init(context.getWindow());

  // Populate Config Info for GUI
  m_gui.setConfig(appConfig);

  // Register GUI Controllables (Must be done in Main Thread)
  m_gui.setCV(this);

  // 1. Register Main Control Params (Setup + Strategy Selection)
  m_gui.registerControllable("Main", this);

  // 2. Register CV Analysis Params (Tracking, Filtering + Active Processor Params)
  // Use adapter to access the analysis parameters from cvglCV base + active processor
  m_analysis_ctrl.param_cb = [this]()
  {
    std::vector<Parameter> params = cvglCV::getParameters();
    // Also include active processor's params
    if (ICVProcessor *proc = cvglCV::getActiveProcessor())
    {
      auto proc_params = proc->getParameters();
      params.insert(params.end(), proc_params.begin(), proc_params.end());
    }
    return params;
  };
  m_gui.registerControllable("CV Analysis", &m_analysis_ctrl);
  if (m_scene)
  {
    m_gui.registerControllable("Scene / Shaders", m_scene.get());
  }

  // Custom GUI Camera List
  // Sync Camera Status to GUI (Send only runtime info, GUI handles names)
  std::vector<cvglGUI::CameraRuntimeParams> camStatuses;
  for (size_t i = 0; i < m_camera_providers.size(); ++i)
  {
    cvglGUI::CameraRuntimeParams st;
    st.id = (int)i;

    bool hasProvidor = (m_camera_providers[i] != nullptr);
    if (hasProvidor)
    {
      st.found = m_camera_providers[i]->hasCamera();
      st.width = m_camera_providers[i]->getWidth();
      st.height = m_camera_providers[i]->getHeight();
      st.active = st.found;
    }
    else
    {
      st.found = false;
    }
    camStatuses.push_back(st);
  }
  m_gui.updateCameraStatus(camStatuses);

  initMainParamHandlers();

  // Only now start reading. receivedBundle -> setMainParams does an unguarded
  // find() on m_param_handlers, which initMainParamHandlers is still inserting
  // into (and rehashing) until the line above. Starting the reader earlier is a
  // data race that crashes in unordered_map::find -- rare until scsynth was
  // actually registered for /notify, which made it reply during setup.
  //
  // m_param_handlers is build-once-then-read-only, so no lock is needed as long
  // as this ordering holds. Do not move this call earlier.
  cvglUDPServer::start();

  return true;
}

// --- Parameter & State Management ---

void cvgl_lua_MainProcess::setMainParams(MapOSC &b)
{
  for (const auto &[addr, val] : b.getMap())
  {
    // Find the handler in our map (O(1) average time).
    auto it = m_param_handlers.find(addr);
    if (it != m_param_handlers.end())
    {
      // If found, call the associated lambda functions.
      for (const auto &handler : it->second)
      {
        handler(val);
      }
    }
  }
}

std::vector<Parameter> cvgl_lua_MainProcess::getParameters()
{
  std::vector<Parameter> params;

  // 1. Input Source Control
  float max_cam_id = m_camera_providers.empty() ? 0.0f : (float)(m_camera_providers.size() - 1);
  params.push_back({"/use/camera", "Switch to a different camera source by ID.",
                    [this](const auto &v) { useCameraID(v.getInt()); }, ParamType::INT, nullptr,
                    [this]() { return m_use_camera_id.load(); }, 0.0f, max_cam_id});

  params.push_back(
      {"/video/movie/frame", "Set frame number for the active video player.",
       [this](const auto &v)
       {
         int cam_id = m_use_camera_id.load();
         if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size())
         {
           if (auto player = std::dynamic_pointer_cast<cvglVideoPlayer>(m_camera_providers[cam_id]))
           {
             int frame = std::max(0, v.getInt());
             player->setFrame(static_cast<size_t>(frame));
           }
         }
       },
       ParamType::INT, nullptr, []() { return 0; }, 0.0f, 10000.0f});

  params.push_back(
      {"/video/loop", "Set video loop mode (0=once, 1=loop).",
       [this](const auto &v)
       {
         int cam_id = m_use_camera_id.load();
         if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size())
         {
           if (auto player = std::dynamic_pointer_cast<cvglVideoPlayer>(m_camera_providers[cam_id]))
           {
             player->setLoop(v.getInt() > 0);
           }
         }
       },
       ParamType::BOOLEAN, nullptr,
       [this]()
       {
         int cam_id = m_use_camera_id.load();
         if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size())
         {
           if (auto player = std::dynamic_pointer_cast<cvglVideoPlayer>(m_camera_providers[cam_id]))
           {
             return player->getLoop() ? 1.0f : 0.0f;
           }
         }
         return 0.0f;
       },
       0.0f, 1.0f});

  params.push_back({"/camera/flip",
                    "Set flip mode for active camera (0:None, 1:Horiz, 2:Vert, 3:Both)",
                    [this](const auto &v)
                    {
                      int cam_id = m_use_camera_id.load();
                      if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size() &&
                          m_camera_providers[cam_id])
                      {
                        m_camera_providers[cam_id]->setFlip(v.getInt());
                      }
                    },
                    ParamType::INT, nullptr,
                    [this]()
                    {
                      int cam_id = m_use_camera_id.load();
                      if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size() &&
                          m_camera_providers[cam_id])
                      {
                        return m_camera_providers[cam_id]->getFlip();
                      }
                      return 0;
                    },
                    0.0f, 3.0f});

  // 2. Global Toggles
  params.push_back({"/video/enable", "Enable/disable video frame rendering.",
                    [this](const auto &v) { m_draw_frame = v.getInt() > 0; }, ParamType::BOOLEAN,
                    [this]() { return m_draw_frame ? 1.0f : 0.0f; }, nullptr, 0.0f, 1.0f});

  params.push_back({"/video/black", "Render a black screen.",
                    [this](const auto &v) { m_draw_black = v.getInt() > 0; }, ParamType::BOOLEAN,
                    [this]() { return m_draw_black ? 1.0f : 0.0f; }, nullptr, 0.0f, 1.0f});

  params.push_back({"/video/mirror_gui", "Mirror the GUI horizontally for rear projection.",
                    [this](const auto &v) { m_gui.setMirrorX(v.getInt() > 0); }, ParamType::BOOLEAN,
                    [this]() { return m_gui.m_mirror_x ? 1.0f : 0.0f; }, nullptr, 0.0f, 1.0f});

  // 3. Analysis Configuration
  params.push_back({"/analysis/resize", "Set the CV analysis resize factor.",
                    [this](const auto &v) { m_resize = v.getFloat(); }, ParamType::FLOAT,
                    [this]() { return m_resize.load(); }, nullptr, 0.1f, 1.0f});
  /*
      // Alias for backwards compatibility
      params.push_back({"/resize_scale", "Set the CV analysis resize factor (alias).",
                        [this](const auto &v) { m_resize = v.getFloat(); },
                        ParamType::FLOAT,
                        [this]() { return m_resize.load(); }, nullptr, 0.1f, 1.0f});
  */
  // 4. Strategy Selection (from Base)
  std::vector<Parameter> strat = cvglCV::getStrategyParams();
  params.insert(params.end(), strat.begin(), strat.end());

  return params;
}

void cvgl_lua_MainProcess::initMainParamHandlers()
{
  // This vector will hold the complete definition for every parameter from all
  // subsystems.
  std::vector<Parameter> all_params;

  // --- Service Discovery ---
  // Create a list of all subsystems that provide controllable parameters.
  std::vector<IControllable *> controllables;

  if (m_scene)
    controllables.push_back(m_scene.get());

  controllables.push_back(this);             // Main Params + Strategy Params
  controllables.push_back(&m_analysis_ctrl); // CV Analysis Params

  // Discover all parameters from all subsystems and collect them.
  for (auto *controllable : controllables)
  {
    auto params = controllable->getParameters();
    all_params.insert(all_params.end(), params.begin(), params.end());
  }

  // CRITICAL FIX: Ensure ALL processor parameters are registered for OSC dispatch,
  // even if they are not currently active (and thus not returned by m_analysis_ctrl).
  {
    std::vector<Parameter> proc_params = this->getAllProcessorParameters();
    all_params.insert(all_params.end(), proc_params.begin(), proc_params.end());
  }

  // Now, build the fast lookup map for the dispatcher from the collected
  // parameters.
  for (const auto &p : all_params)
  {
    m_param_handlers[p.address].push_back(p.setter);
  }

  // --- Automatic API Documentation ---
  // Re-collect full list including inactive processors for documentation purposes
  // (The GUI/dispatcher only uses active ones to avoid collisions/clutter at runtime)
  std::vector<Parameter> doc_params;
  doc_params.insert(doc_params.end(), all_params.begin(), all_params.end());

  // Simplest is to just grab them and sort/unique them for printing.
  {
    std::vector<Parameter> cv_full = this->getAllProcessorParameters();
    doc_params.insert(doc_params.end(), cv_full.begin(), cv_full.end());
  }

  std::cout << "--- Discovered OSC API ---" << std::endl;
  // Sort for a clean, alphabetical printout
  std::sort(doc_params.begin(), doc_params.end(),
            [](const Parameter &a, const Parameter &b) { return a.address < b.address; });

  // Unique (simple address check)
  auto last =
      std::unique(doc_params.begin(), doc_params.end(),
                  [](const Parameter &a, const Parameter &b) { return a.address == b.address; });
  doc_params.erase(last, doc_params.end());

  for (const auto &p : doc_params)
  {
    std::cout << p.address << "\t\t" << p.description << std::endl;
  }
  std::cout << "--------------------------" << std::endl;
}

// --- Execution Control & Cleanup ---

std::atomic<bool> cvgl_lua_MainProcess::s_shutdown_requested{false};

// Everything here has to be async-signal-safe: set a lock-free atomic, write a
// fixed string with write(2), nothing else. std::cout, or freeing SC nodes from
// the handler, can deadlock against whatever the main thread was holding when
// the signal arrived -- which is exactly the mess the graceful path avoids.
extern "C" void cvgl_handleShutdownSignal(int sig)
{
  if (cvgl_lua_MainProcess::shutdownRequested())
  {
    // Second Ctrl-C: the graceful path is wedged (a camera thread that will not
    // join, say). Restore the default disposition and let the signal kill us.
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    return;
  }
  cvgl_lua_MainProcess::requestShutdown();

  static const char msg[] = "\n[cvgl] interrupt -- shutting down (Ctrl-C again to force quit)\n";
  ssize_t ignored = ::write(STDERR_FILENO, msg, sizeof(msg) - 1);
  (void)ignored;
}

void cvgl_lua_MainProcess::installSignalHandlers()
{
  // sigaction rather than signal() for SA_RESTART: the UDP listener sits in a
  // blocking recvfrom, and an interrupted-and-not-restarted syscall there would
  // read as a socket error during the seconds we still need the socket for
  // /notify 0. (macOS's signal() already implies SA_RESTART; being explicit
  // means it does not depend on that.)
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_handler = cvgl_handleShutdownSignal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;

  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
}

void cvgl_lua_MainProcess::requestShutdown()
{
  s_shutdown_requested.store(true, std::memory_order_relaxed);
}

bool cvgl_lua_MainProcess::shutdownRequested()
{
  return s_shutdown_requested.load(std::memory_order_relaxed);
}

void cvgl_lua_MainProcess::run()
{
  while (!context.shouldClose() && !shutdownRequested())
  {
    draw();
  }
}

void cvgl_lua_MainProcess::stop()
{
  // Silence what we started. Synths spawned with a doneAction free themselves,
  // but a persistent voice (granubuf with loop = 1, say) runs until something
  // frees it -- so quitting the app used to leave the group playing, with no
  // client left to control it. Only the voice group is touched; group 1 keeps
  // the boot script's fx chain, which is not ours to end.
  m_sc_manager.freeVoiceGroup();

  // Send /notify 0 (bye) to deregister from SuperCollider
  // This prevents "too many users" errors on the server if we restart frequently
  // Only do this if we are in a SuperCollider configuration.
  // Must go to the scsynth port, and must come FROM THE LISTENER SOCKET:
  // scsynth matches a deregistration against the source address that
  // registered. Sending from an ephemeral socket is refused as "not
  // registered" and leaks the login until the server restarts.
  m_sc_manager.registerForNotifications(false);

  // Set the base shutdown flag so processors check it before queueing work
  cvglCV::stop();

  for (auto &cam : m_camera_providers)
  {
    if (cam)
    {
      cam->stop();
      cam->setProcessFrameCallback(nullptr);
    }
  }
  cvglUDPServer::close();
  m_gui.shutdown();
}

cvgl_lua_MainProcess::~cvgl_lua_MainProcess()
{
  // 1. STOP CAMERAS FIRST.
  // We must explicitly call stop() to force the threads to join.
  // Merely clearing the vector might not destroy the objects if external references exist (e.g. in
  // main).
  for (auto &cam : m_camera_providers)
  {
    if (cam)
    {
      cam->stop();
      cam->setProcessFrameCallback(nullptr);
    }
  }
  m_camera_providers.clear();

  // 2. STOP THREAD POOL.
  // Now that no new frames are coming in, we can safely shutdown the
  // analysis thread pool. Any in-flight analysis tasks will finish.
  // They might try to call processMapping, which accesses m_show_runner.
  // m_show_runner is still alive here (destroyed after this body).

  // Nullify thread pools in processors so they don't use dangling pointers to the pool
  // while we are destroying it.
  for (auto &p : m_processors)
  {
    if (p)
      p->setThreadPools(nullptr, nullptr);
  }

  if (m_thread_pool)
  {
    m_thread_pool.reset(); // Destructor joins threads
  }
  if (m_contour_thread_pool)
  {
    m_contour_thread_pool.reset();
  }
}

// --- Thread Callbacks & Processing ---

void cvgl_lua_MainProcess::receivedBundle(MapOSC &b)
{
  std::unique_lock<std::mutex> lock(m_osc_lock);

  // 1. Inspect input for SuperCollider notifications
  m_sc_manager.processInputBundle(b);

  // 2. Drop scsynth's internal chatter before it reaches anything else.
  // With /notify registered, scsynth sends /n_go and /n_end for every synth --
  // driving a full cue tick (and an AnalysisData copy) per message, and
  // polluting the state cache, for messages no cue should ever see.
  if (!m_sc_manager.stripSCInternalMessages(b))
    return;

  // 3. Process System Parameters immediately (e.g. /thresh, /size/min)
  // This allows direct control even if Lua logic doesn't explicitly pass them through.
  setMainParams(b);

  // 4. Add to GUI Log
  m_gui.addOSCLog(b);

  // 5. Pass to Lua logic
  m_show_runner->oscToLua(b);
}

void cvgl_lua_MainProcess::processFrame(cv::UMat &frame, int camera_id)
{
  if (frame.empty() || !m_scene)
    return;

  if (camera_id == m_use_camera_id)
  {
    // 1. Prepare the video frame for display in a local variable (thread's
    // private space).
    cv::UMat processed_display_frame = frame;

    // 2. Capture timestamp FIRST, before any processing that could race with cue switch.
    // This ensures frames captured before a cue switch are correctly identified as stale,
    // even if the pending settings are consumed afterward.
    auto frame_timestamp = std::chrono::system_clock::now();

    // 3. Apply any pending CV settings from cue init before preprocessing
    // This ensures new cue's CV params take effect for this frame's analysis
    if (m_show_runner && m_show_runner->hasPendingCVSettings())
    {
      MapOSC cvSettings = m_show_runner->consumePendingCVSettings();
      setMainParams(cvSettings);
    }

    // 4. Preprocess and Analyze (Protected by CV Mutex)
    // using try_to_lock ensures we simply drop frames if the CV engine is busy,
    // rather than blocking the camera driver or causing race conditions.
    std::unique_lock<std::mutex> cv_lock(m_cv_lock, std::try_to_lock);
    if (cv_lock.owns_lock())
    {
      cvglCV::preprocess(processed_display_frame);

      // 5. Update Back Buffer (Locked - fast)
      // We do this inside the CV lock to ensure the displayed frame matches analysis input
      if (!processed_display_frame.empty())
      {
        std::unique_lock<std::mutex> lock(m_frame_lock);
        m_frame_back = processed_display_frame;
      }

      m_new_frame = true;
      signalFrameReady();

      if (m_contour_analysis)
      {
        triggerAnalysis(frame_timestamp);
      }
    }
    else
    {
      // Log dropped frame?
      static int drop_count = 0;
      if (drop_count++ % 30 == 0)
        std::cout << "[WARN] Frame dropped - CV Busy" << std::endl;
    }
  }
}

void cvgl_lua_MainProcess::processGeometry(AnalysisData &data)
{
  AnalysisResults results_for_gl;

  // Cross-Cue Consistency Check (Visuals):
  // Ensure we don't flash stale geometry (e.g. Canny edges) from a previous cue.
  if (m_show_runner)
  {
    // Helper to push empty geometry and signal swap
    auto clearStaleGeometry = [this]()
    {
      std::unique_lock<std::mutex> lock(m_analysis_lock);
      m_analysis_results_back = AnalysisResults{};
      m_new_analysis_ready_to_swap = true;
    };

    // 1. If we are in the middle of a cue switch (Init hasn't run yet)
    if (m_show_runner->isNewCue())
    {
      clearStaleGeometry();
      return;
    }

    // 2. If Init ran, but new CV settings (e.g. Canny/Basic) haven't been applied yet
    if (m_show_runner->hasPendingCVSettings())
    {
      clearStaleGeometry();
      return;
    }

    // 3. If settings are applied, but this specific frame was captured BEFORE the switch
    auto cueStartTime = m_show_runner->getCueStartTime();
    if (data.frame_time < cueStartTime)
    {
      clearStaleGeometry();
      return;
    }
  }

  // No more geometry processing loops!
  // All vectors (contours, hullP_vec, defects_vec, minRect_vec) are taken directly from data.

  results_for_gl.data = data; // This is a shallow copy of the shared_ptr's data

  // Handoff to the main thread's back buffer
  {
    // Lock ONLY for the duration of the move operation.
    std::unique_lock<std::mutex> lock(m_analysis_lock);
    m_analysis_results_back = std::move(results_for_gl);
  }

  m_new_analysis_ready_to_swap = true;
}

void cvgl_lua_MainProcess::sendOSCBundle(MapOSC &bundle)
{
  if (bundle.getMap().empty())
    return;

  // This function can be called from multiple threads.
  // We assume setMainParams is internally thread-safe or its effects are non-critical.
  setMainParams(bundle);

  // --- 1. Handle special scsynth messages ---
  // If scsynth_port is configured, process and send /sc/ messages to it.
  if (m_scsynth_port > 0)
  {
    std::vector<char> scsynth_buffer;
    // processSCMessages modifies the bundle, removing /sc/ messages.
    if (m_sc_manager.processSCMessages(bundle, scsynth_buffer) > 0)
    {
      cvglUDPServer::sendRawBufferToSC(scsynth_buffer.data(), scsynth_buffer.size());
    }

    // `bundle` now contains everything that was not for scsynth.

    // --- 2. Handle general destination messages (sclang, Max, etc.) ---
    MapOSC sclang_bundle;
    bool has_sclang_msgs = false;

    for (const auto &[addr, val] : bundle.getMap())
    {
      if (addr.rfind("/sclang/", 0) == 0)
      {
        has_sclang_msgs = true;
        cout << "[DEBUG] Routing to sclang: " << addr << " " << addr.substr(sizeof("/sclang") - 1)
             << endl;
        sclang_bundle[addr.substr(sizeof("/sclang") - 1)] = val;
      }
    }

    if (has_sclang_msgs)
    {
      sclang_bundle.setTimetag(bundle.getTimetag());
      cvglUDPServer::sendBundle(sclang_bundle);
      cout << "[DEBUG] sent bundle?" << endl;
    }
  }
  else
  {
    // If no specific scsynth port is configured, send everything to the general destination.
    cvglUDPServer::sendBundle(bundle);
  }
}

void cvgl_lua_MainProcess::processMapping(AnalysisData data)
{
  MapOSC output_bundle;

  {
    std::unique_lock<std::mutex> lock(m_osc_lock);
    m_show_runner->frameDataToLua(const_cast<AnalysisData &>(data), output_bundle);
  }

  // Centralized OSC processing for the frame-driven bundle
  sendOSCBundle(output_bundle);

  // --- Handoff to GUI (Producer) ---
  {
    // Create a combined bundle for the GUI: Raw Analysis Data + Lua Output
    MapOSC gui_bundle = data.getOSC();
    gui_bundle.merge(output_bundle);

    std::unique_lock<std::mutex> lock(m_bundle_lock);
    m_unified_bundle_back = std::move(gui_bundle);
  }
  m_new_bundle_ready_to_swap = true;
}

// --- Rendering ---
void cvgl_lua_MainProcess::draw()
{
  if (m_camera_providers.empty())
  {
    // Headless/Dummy mode: Trigger mapping loop manually
    // Create a dummy AnalysisData
    auto dummyData = std::make_shared<AnalysisData>();
    // Call processMapping with the data
    processMapping(*dummyData);
  }

  if (!m_has_received_first_frame.load())
  {
    if (!m_new_frame.load() && !m_camera_providers.empty())
    { // Check providers to avoid blocking in headless
      context.bindDefaultFramebuffer();
      context.clear();
      context.drawAndPoll(); // Just clear, swap, and wait for VSync.
      return;
    }
    else
    {
      // The first frame has arrived! Transition to the main rendering state.
      m_has_received_first_frame = true;
    }
  }

  // CHECK STALENESS ON EVERY DRAW CALL, not just when there's a new frame.
  // This prevents flash on draw calls that happen between frame arrivals.
  if (m_show_runner)
  {
    auto cueStartTime = m_show_runner->getCueStartTime();
    auto epochTime = std::chrono::time_point<std::chrono::system_clock>{};
    m_geometry_is_stale = (m_analysis_results_front.data.frame_time == epochTime ||
                           m_analysis_results_front.data.frame_time < cueStartTime);
  }

  if (m_new_frame.exchange(false))
  {
    // 1. Swap video frame buffer (already correctly locked).
    {
      std::unique_lock<std::mutex> lock(m_gl_lock);
      cvglCV::swapFrameBuffers();
    }

    // 2. Swap analysis results buffer (now correctly locked).
    if (m_new_analysis_ready_to_swap.exchange(false))
    {
      // Lock ONLY for the duration of the swap operation.
      std::unique_lock<std::mutex> lock(m_analysis_lock);
      std::swap(m_analysis_results_front, m_analysis_results_back);
    }

    // 2b. Swap OSC Bundle for GUI (Consumer)
    if (m_new_bundle_ready_to_swap.exchange(false))
    {
      std::unique_lock<std::mutex> lock(m_bundle_lock);
      // std::swap is explicit for MapOSC if we want, or just assignment if swap not specialized?
      // MapOSC has unordered_map member, default std::swap should move the map efficiently.
      using std::swap;
      swap(m_unified_bundle_front, m_unified_bundle_back);
    }

    // 3. Update geometry based on staleness (already checked above)
    if (m_geometry_is_stale)
    {
      // Clear stale geometry - don't render old analysis with new cue settings
      m_scene->clearDynamic();
      m_scene->uploadAllDynamic();
    }
    else
    {
      m_scene->updateFromAnalysis(m_analysis_results_front, m_resize);
    }

    // Apply any pending Lua-driven geometry updates
    m_scene->applyLuaGeometry();
  }

  // --- ALWAYS RENDER A FRAME ---
  // This part now runs every single loop, ensuring a smooth display
  // even if the camera stutters. It uses the last-known good data.

  if (!context.isActive())
  {
    // Still need to poll events even if not drawing.
    context.drawAndPoll();
    return;
  }

  // NOTE: m_scene check moved inside generic render block below to prevent skipping GUI

  context.bindDefaultFramebuffer();
  context.clear();

  if (m_draw_black)
  {
    // Skip scene rendering, but continue to GUI
  }
  else if (m_scene)
  {
    if (m_draw_frame)
    {
      // --- NO LOCK NEEDED FOR TEXTURE UPDATE ---
      // We are reading from the front buffer, which is now local to this thread.
      const cv::UMat &display_frame = cvglCV::getDisplayFrame();
      if (!display_frame.empty())
      {
        // static int draw_count = 0;
        // if(draw_count++ % 60 == 0) std::cout << "[DEBUG] Draw: Uploading Texture " <<
        // display_frame.size() << std::endl;
        m_scene->setTexture(cvglScene::object::Frame, display_frame.getMat(cv::ACCESS_READ));
      }
      else
      {
        // static int empty_count = 0;
        // if(empty_count++ % 60 == 0) std::cout << "[DEBUG] Draw: Display Frame Empty!" <<
        // std::endl;
      }

      // Handle mask texture based on geometry freshness
      if (!m_geometry_is_stale)
      {
        // Geometry is fresh - re-enable mask if we disabled it due to staleness
        if (m_mask_disabled_for_staleness)
        {
          m_scene->setEnabled(cvglScene::object::Mask, true);
          m_mask_disabled_for_staleness = false;
        }

        // Update mask texture if mask is enabled
        if (m_scene->isMaskEnabled())
        {
          cv::UMat mask_frame_local;
          cvglCV::getMaskFrame(mask_frame_local);
          if (!mask_frame_local.empty())
          {
            m_scene->setTexture(cvglScene::object::Mask, mask_frame_local.getMat(cv::ACCESS_READ));
          }
        }
      }
      else
      {
        // Geometry is stale - temporarily disable mask to prevent flash
        if (m_scene->isMaskEnabled())
        {
          m_scene->setEnabled(cvglScene::object::Mask, false);
          m_mask_disabled_for_staleness = true;
        }
      }
    }

    if (m_scene)
    {
      m_scene->render(context.getTransform(), context.getAspectRatio(), context.getWindowHeight());
    }

  } // End of !m_draw_black

  m_gui.beginFrame();
  m_gui.drawInspector(m_unified_bundle_front);
  m_gui.render();

  context.drawAndPoll();
  // m_new_frame = false;
}

// --- Input Handling ---

namespace
{
// The window's own keys, in one place so the claimed set, the membership test
// and the boot print cannot drift apart. The actions themselves stay in
// handleAppShortcut -- only what is claimed, and what to call it, lives here.
struct AppShortcut
{
  int key;
  int requiredMods; // 0 = claimed whatever the modifiers
  const char *label;
};

// All chorded with Cmd, so the bare letters stay available to cues -- c, f, w
// and esc are too useful as show triggers to spend on window management.
const AppShortcut kAppShortcuts[] = {
    {GLFW_KEY_C, GLFW_MOD_SUPER, "cmd+c=capture frame"},
    {GLFW_KEY_A, GLFW_MOD_SUPER, "cmd+a=inspector"},
    {GLFW_KEY_F, GLFW_MOD_SUPER, "cmd+f=fullscreen"},
    {GLFW_KEY_W, GLFW_MOD_SUPER, "cmd+w=exit fullscreen"},
    {GLFW_KEY_ESCAPE, GLFW_MOD_SUPER, "cmd+esc=quit"},
};
} // namespace

void cvgl_lua_MainProcess::installInputCallbacks()
{
  glfwSetWindowUserPointer(context.getWindow(), this);
  glfwSetKeyCallback(context.getWindow(), KeyCallback);
  glfwSetMouseButtonCallback(context.getWindow(), MouseButtonCallback);
  glfwSetCursorPosCallback(context.getWindow(), CursorPosCallback);

  // Seed the poll store: the cursor callback does not fire until the mouse
  // actually moves over the window, and until then mouseX()/mouseY() would
  // report 0,0 rather than where the cursor really is.
  double px = 0.0, py = 0.0;
  glfwGetCursorPos(context.getWindow(), &px, &py);
  double nx = 0.0, ny = 0.0;
  normalizedCursor(px, py, nx, ny);
  Utility_FFI::setMousePosition(nx, ny);

  // Companion to the cue-nav list LuaShowRunner prints: between them they are
  // the complete set of keys a cue will never see. Each layer prints what it
  // claims, so neither has to know about the other's map.
  std::string claimed;
  for (const auto &sc : kAppShortcuts)
  {
    if (!claimed.empty())
      claimed += ", ";
    claimed += sc.label;
  }
  std::cout << "\033[1;32mKeyboard reserved by the window: " << claimed << "\033[0m" << std::endl;
}

void cvgl_lua_MainProcess::KeyCallback(GLFWwindow *window, int key, int scancode, int action,
                                       int mods)
{
  auto *app = static_cast<cvgl_lua_MainProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onKey(key, scancode, action, mods);
  }
}

void cvgl_lua_MainProcess::MouseButtonCallback(GLFWwindow *window, int button, int action, int mods)
{
  auto *app = static_cast<cvgl_lua_MainProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onMouseButton(button, action, mods);
  }
}

void cvgl_lua_MainProcess::CursorPosCallback(GLFWwindow *window, double xpos, double ypos)
{
  auto *app = static_cast<cvgl_lua_MainProcess *>(glfwGetWindowUserPointer(window));
  if (!app)
    return;

  // Store only -- no Lua call. This fires faster than the frame rate during a
  // drag, and cues read it when they tick (see Utility_FFI::setMousePosition).
  double nx = 0.0, ny = 0.0;
  app->normalizedCursor(xpos, ypos, nx, ny);
  Utility_FFI::setMousePosition(nx, ny);
}

void cvgl_lua_MainProcess::normalizedCursor(double px, double py, double &nx, double &ny)
{
  int w = 0, h = 0;
  glfwGetWindowSize(context.getWindow(), &w, &h);
  // Read per call rather than cached: fullscreen toggling (F/W below) resizes
  // the window, and a stale size would quietly skew every subsequent position.
  nx = (w > 0) ? (px / (double)w) : 0.0;
  ny = (h > 0) ? (py / (double)h) : 0.0;
}

bool cvgl_lua_MainProcess::isAppShortcut(int key, int mods) const
{
  for (const auto &sc : kAppShortcuts)
  {
    if (sc.key != key)
      continue;
    // A shortcut needing a modifier claims only that chord -- a bare "a" stays
    // the cue's to use, while Cmd+A is the window's.
    if (sc.requiredMods == 0 || (mods & sc.requiredMods) != 0)
      return true;
  }
  return false;
}

bool cvgl_lua_MainProcess::handleAppShortcut(int key, int mods)
{
  // The chord check lives in one place. Without this the bare letter would fire
  // the window action whenever it reached here by the other route -- a key
  // keyboard_map.lua claims but whose action name went unrecognized.
  if (!isAppShortcut(key, mods))
    return false;

  switch (key)
  {
  case GLFW_KEY_C:
    captureFrame(m_use_camera_id);
    return true;
  case GLFW_KEY_A:
    m_gui.m_show_inspector = !m_gui.m_show_inspector;
    return true;
  case GLFW_KEY_F:
    context.enterFullScreen();
    return true;
  case GLFW_KEY_W:
    context.exitFullScreen();
    return true;
  case GLFW_KEY_ESCAPE:
    glfwSetWindowShouldClose(context.getWindow(), true);
    return true;
  }
  return false;
}

void cvgl_lua_MainProcess::onKey(int key, int scancode, int action, int mods)
{
  // Auto-repeat is not trigger data -- holding a key would otherwise flood the
  // cue with presses that no finger actually made.
  if (action == GLFW_REPEAT)
    return;

  // Reserved keys are eaten on release as well as press, so a cue never sees a
  // release with no matching press. Checked before acting, since the cue-nav
  // actions below tear down the very cue the event would have gone to.
  bool reserved = (m_show_runner && m_show_runner->isReservedKey(key)) || isAppShortcut(key, mods);

  if (reserved)
  {
    if (action == GLFW_PRESS)
    {
      if (m_show_runner && m_show_runner->processKeyPress(key, mods))
        return;
      handleAppShortcut(key, mods);
    }
    return;
  }

  // Everything else is the cue's, press and release alike -- unless the
  // inspector is being typed into, where the keystroke is an edit, not a cue.
  if (m_show_runner && !m_gui.wantsKeyboard())
    m_show_runner->keyToLua(key, action, mods);
}

void cvgl_lua_MainProcess::onMouseButton(int button, int action, int mods)
{
  // A click on an inspector widget is aimed at the GUI, not the show.
  if (!m_show_runner || m_gui.wantsMouse())
    return;

  double px = 0.0, py = 0.0;
  glfwGetCursorPos(context.getWindow(), &px, &py);
  double nx = 0.0, ny = 0.0;
  normalizedCursor(px, py, nx, ny);

  m_show_runner->mouseToLua(button, action, mods, nx, ny, px, py);
}

// --- Helper Methods ---
void cvgl_lua_MainProcess::setVignette(float x, float y, float r)
{
  if (r > 0)
  {
    m_vignette_xyr_aspect = glm::vec4(x, y / context.getAspectRatio(), r / context.getAspectRatio(),
                                      context.getAspectRatio());
  }
}

void cvgl_lua_MainProcess::captureFrame(int camera_id, const std::string &filename)
{
  // Capture from the thread-safe display buffer.
  // The camera_id parameter is now ignored to guarantee safety.
  const cv::UMat &display_frame = cvglCV::getDisplayFrame();
  if (!display_frame.empty())
  {
    cv::imwrite(filename, display_frame.getMat(cv::ACCESS_READ));
    std::cout << "Captured frame to " << filename << std::endl;
  }
}
