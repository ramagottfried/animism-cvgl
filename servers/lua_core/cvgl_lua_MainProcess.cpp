// in servers/lua_core/cvgl_lua_MainProcess.cpp

#include "cvgl_lua_MainProcess.hpp"

#include "ConfigLoader.hpp"
#include "json.hpp"

// Core CVGL includes
#include "IControllable.hpp"
#include "ParameterHelpers.hpp"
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

  AppConfig appConfig;
  if (!ConfigLoader::load(configPath, projectRoot, appConfig))
  {
    return false;
  }

  m_osc_send_ip = appConfig.osc_send_ip;
  m_osc_send_port = appConfig.osc_send_port;
  m_scsynth_ip = appConfig.scsynth_ip;
  m_scsynth_port = appConfig.scsynth_port;
  m_shader_dir_path = appConfig.shader_dir_path;

  // The order of these steps matters; each one says what it needs from the ones before it.
  openSockets(appConfig);
  connectSuperCollider(appConfig);
  createCueRunner(appConfig);
  startCamerasAndWindow(appConfig);

  m_scene = std::make_unique<cvglScene>();
  if (!m_scene->init(m_shader_dir_path))
    return false;

  initGui(appConfig);
  initMainParamHandlers();

  // Only now start reading. The socket has been bound since openSockets, so anything that
  // arrived during setup was buffered by the kernel and nothing is lost by listening late.
  //
  // receivedBundle -> setMainParams does an unguarded lookup in m_params, which
  // initMainParamHandlers is still inserting into (and rehashing) until the line above.
  // Starting the reader earlier is a data race that crashes in unordered_map::find -- rare
  // until scsynth was actually registered for /notify, which made it reply during setup.
  //
  // m_params is build-once-then-read-only, so no lock is needed as long as this ordering
  // holds. Do not move this call earlier.
  cvglUDPServer::start();

  return true;
}

// Binds the receive socket and opens both send sockets. Does not start the receive loop;
// init() does that last.
void cvgl_lua_MainProcess::openSockets(const AppConfig &appConfig)
{
  // The primary/general destination (sclang).
  cvglUDPServer::init(appConfig.osc_receive_port, m_osc_send_port, m_osc_send_ip);

  // scsynth is a different destination from the general send socket, and it
  // carries the bulk of the traffic, so give it its own persistent connected
  // socket rather than building one per message.
  cvglUDPServer::openSCSendSocket(m_scsynth_ip, m_scsynth_port);
}

// Needs the sockets open. Must run before the cue runner: the default cue's init() spawns
// synths into the voice group this clears.
void cvgl_lua_MainProcess::connectSuperCollider(const AppConfig &appConfig)
{
  // setSCAddress must come first: /notify is addressed to scsynth, which is a
  // different process from the UDP server's general destination (sclang).
  m_sc_manager.setUDP(this);
  m_sc_manager.setSCAddress(m_scsynth_ip, m_scsynth_port);
  m_sc_manager.setVoiceGroup(appConfig.sc_voice_group);
  m_sc_manager.init(); // Sync state with scsynth on startup

  // Clears the voice group and registers for /notify.
  m_sc_manager.reset();
}

// Creates the cue runner, loads its MIDI and keyboard maps, and starts the default cue.
void cvgl_lua_MainProcess::createCueRunner(const AppConfig &appConfig)
{
  std::vector<std::string> devices;
  for (const auto &[dev, path] : appConfig.midi_mappings)
  {
    devices.push_back(dev);
  }

  m_show_runner = std::make_unique<CueRunner>(
      &m_sc_manager, appConfig.package_paths, appConfig.cue_directory, appConfig.cue_order_file,
      0, // No start cue here: it is started below, once the OSC sender is wired.
      appConfig.clock_rate, devices);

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

  // What a cue outputs on a MIDI, OSC or timer tick leaves through here.
  m_show_runner->setOSCSender([this](MapOSC &bundle) { this->sendOSCBundle(bundle); });

  if (appConfig.default_cue > 0)
  {
    MapOSC startCue;
    startCue.addMessage("/cue", appConfig.default_cue);
    m_show_runner->oscToLua(startCue);
  }
}

// Creates the cameras, sizes the window to the first one found (1280x720 with none), and
// starts them. A camera's id is its index in the config, which is what /use/camera takes.
void cvgl_lua_MainProcess::startCamerasAndWindow(const AppConfig &appConfig)
{
  // A camera that fails to open is reported by the factory and left without a device.
  CameraFactory::createProviders(appConfig.camera_configs, m_camera_providers);

  bool window_is_setup = false;
  int id_counter = 0;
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
    installInputCallbacks();
  }
}

// Needs the window. Must run on the main thread.
void cvgl_lua_MainProcess::initGui(const AppConfig &appConfig)
{
  m_gui.init(context.getWindow());
  m_gui.setConfig(appConfig);
  m_gui.setCV(this);

  // Runtime status only; the GUI takes the camera names from the config.
  std::vector<cvglGUI::CameraRuntimeParams> camStatuses;
  for (size_t i = 0; i < m_camera_providers.size(); ++i)
  {
    cvglGUI::CameraRuntimeParams st;
    st.id = (int)i;

    if (const auto &cam = m_camera_providers[i])
    {
      st.found = cam->hasCamera();
      st.width = cam->getWidth();
      st.height = cam->getHeight();
      st.active = st.found;
    }
    camStatuses.push_back(st);
  }
  m_gui.updateCameraStatus(camStatuses);
}

// --- Parameter & State Management ---

void cvgl_lua_MainProcess::setMainParams(MapOSC &b)
{
  for (const auto &[addr, val] : b.getMap())
  {
    // Find the handlers for this address (O(1) average time).
    if (const auto *handlers = m_params.handlers(addr))
    {
      // If found, call the associated lambda functions.
      for (const auto &handler : *handlers)
      {
        handler(val);
      }
    }
  }
}

std::vector<Parameter> cvgl_lua_MainProcess::getParameters()
{
  // 1. Input Source Control
  float max_cam_id = m_camera_providers.empty() ? 0.0f : (float)(m_camera_providers.size() - 1);

  // The video player behind the active camera, if there is one.
  auto activePlayer = [this]() -> std::shared_ptr<cvglVideoPlayer>
  {
    int cam_id = m_use_camera_id.load();
    if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size())
    {
      return std::dynamic_pointer_cast<cvglVideoPlayer>(m_camera_providers[cam_id]);
    }
    return nullptr;
  };

  std::vector<Parameter> params = {
      param::Int(
          "/use/camera", "Switch to a different camera source by ID.",
          [this] { return m_use_camera_id.load(); }, [this](int v) { useCameraID(v); }, 0.0f,
          max_cam_id),

      param::Int(
          "/video/movie/frame", "Set frame number for the active video player.",
          []() { return 0; },
          [activePlayer](int v)
          {
            if (auto player = activePlayer())
            {
              int frame = std::max(0, v);
              player->setFrame(static_cast<size_t>(frame));
            }
          },
          0.0f, 10000.0f),

      param::Bool(
          "/video/loop", "Set video loop mode (0=once, 1=loop).",
          [activePlayer]()
          {
            if (auto player = activePlayer())
            {
              return player->getLoop();
            }
            return false;
          },
          [activePlayer](bool v)
          {
            if (auto player = activePlayer())
            {
              player->setLoop(v);
            }
          }),

      param::Int(
          "/camera/flip", "Set flip mode for active camera (0:None, 1:Horiz, 2:Vert, 3:Both)",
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
          [this](int v)
          {
            int cam_id = m_use_camera_id.load();
            if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size() &&
                m_camera_providers[cam_id])
            {
              m_camera_providers[cam_id]->setFlip(v);
            }
          },
          0.0f, 3.0f),

      // 2. Global Toggles
      param::Bool("/video/enable", "Enable/disable video frame rendering.", m_draw_frame),
      param::Bool("/video/black", "Render a black screen.", m_draw_black),
      param::Bool(
          "/video/mirror_gui", "Mirror the GUI horizontally for rear projection.",
          [this] { return m_gui.m_mirror_x; }, [this](bool v) { m_gui.setMirrorX(v); }),

      // 3. Analysis Configuration
      param::Float("/analysis/resize", "Set the CV analysis resize factor.", m_resize, 0.1f, 1.0f),
  };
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
  // Every parameter in the app, collected once. Dispatch, the GUI and the printout below
  // all read m_params.
  m_params.add("Main", this->getParameters()); // Main + strategy selection
  m_params.add("CV Analysis", cvglCV::getParameters());

  // Every processor's parameters are registered for OSC dispatch, but the GUI shows only the
  // active processor's.
  for (const auto &proc : getProcessors())
  {
    if (!proc)
      continue;
    ICVProcessor *p = proc.get();
    m_params.add("CV Analysis", p->getParameters(),
                 [this, p] { return cvglCV::getActiveProcessor() == p; });
  }

  if (m_scene)
    m_params.add("Scene / Shaders", m_scene->getParameters());

  // --- Automatic API Documentation ---
  std::vector<const Parameter *> doc_params;
  for (const auto &section : m_params.sections())
  {
    for (const auto &p : section.params)
      doc_params.push_back(&p);
  }

  std::cout << "--- Discovered OSC API ---" << std::endl;
  // Sort for a clean, alphabetical printout
  std::sort(doc_params.begin(), doc_params.end(),
            [](const Parameter *a, const Parameter *b) { return a->address < b->address; });

  // Unique (simple address check)
  auto last = std::unique(doc_params.begin(), doc_params.end(), [](const Parameter *a, const Parameter *b)
                          { return a->address == b->address; });
  doc_params.erase(last, doc_params.end());

  for (const auto *p : doc_params)
  {
    std::cout << p->address << "\t\t" << p->description << std::endl;
  }
  std::cout << "--------------------------" << std::endl;

  m_gui.setParameters(&m_params);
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
    // No camera means no analysis thread to call processMapping, so the cue's "frame" tick is
    // driven from here with empty analysis data.
    AnalysisData emptyData;
    processMapping(emptyData);
  }

  if (!m_has_received_first_frame.load())
  {
    const bool stillWaiting = !m_new_frame.load() && !m_camera_providers.empty();
    if (stillWaiting)
    {
      context.bindDefaultFramebuffer();
      context.clear();
      context.drawAndPoll(); // Just clear, swap, and wait for VSync.
      return;
    }
    m_has_received_first_frame = true;
  }

  // Checked on every draw, not only when a frame arrives, so a draw between two frames cannot
  // flash the previous cue's geometry.
  updateGeometryStaleness();

  if (m_new_frame.exchange(false))
    takeNewFrame();

  // From here on a frame is rendered every loop from the last good data, so the display stays
  // smooth when the camera stutters.

  if (!context.isActive())
  {
    // Still need to poll events even if not drawing.
    context.drawAndPoll();
    return;
  }

  context.bindDefaultFramebuffer();
  context.clear();

  // m_draw_black skips the scene only; the GUI below is always drawn.
  if (!m_draw_black && m_scene)
  {
    if (m_draw_frame)
      uploadFrameTextures();

    m_scene->render(context.getTransform(), context.getAspectRatio(), context.getWindowHeight());
  }

  m_gui.beginFrame();
  m_gui.drawInspector(m_unified_bundle_front);
  m_gui.render();

  context.drawAndPoll();
}

// Analysis older than the current cue (or never produced) must not be drawn with the new cue's
// settings.
void cvgl_lua_MainProcess::updateGeometryStaleness()
{
  if (!m_show_runner)
    return;

  auto cueStartTime = m_show_runner->getCueStartTime();
  auto epochTime = std::chrono::time_point<std::chrono::system_clock>{};
  m_geometry_is_stale = (m_analysis_results_front.data.frame_time == epochTime ||
                         m_analysis_results_front.data.frame_time < cueStartTime);
}

// Moves what the camera and analysis threads produced into the front buffers the GL thread
// reads, then rebuilds the scene geometry from it.
void cvgl_lua_MainProcess::takeNewFrame()
{
  cvglCV::swapFrameBuffers(); // takes m_frame_lock itself

  if (m_new_analysis_ready_to_swap.exchange(false))
  {
    std::unique_lock<std::mutex> lock(m_analysis_lock);
    std::swap(m_analysis_results_front, m_analysis_results_back);
  }

  // The bundle the inspector displays.
  if (m_new_bundle_ready_to_swap.exchange(false))
  {
    std::unique_lock<std::mutex> lock(m_bundle_lock);
    using std::swap;
    swap(m_unified_bundle_front, m_unified_bundle_back);
  }

  if (m_geometry_is_stale)
  {
    m_scene->clearDynamic();
    m_scene->uploadAllDynamic();
  }
  else
  {
    m_scene->updateFromAnalysis(m_analysis_results_front, m_resize);
  }

  m_scene->applyLuaGeometry();
}

// Uploads the camera frame and, while the geometry is fresh, the mask. No lock: the display
// frame is the front buffer, which only the GL thread touches.
void cvgl_lua_MainProcess::uploadFrameTextures()
{
  const cv::UMat &display_frame = cvglCV::getDisplayFrame();
  if (!display_frame.empty())
    m_scene->setTexture(cvglScene::object::Frame, display_frame.getMat(cv::ACCESS_READ));

  if (m_geometry_is_stale)
  {
    // Hide the mask until fresh geometry arrives, to prevent a flash of the old one.
    if (m_scene->isMaskEnabled())
    {
      m_scene->setEnabled(cvglScene::object::Mask, false);
      m_mask_disabled_for_staleness = true;
    }
    return;
  }

  if (m_mask_disabled_for_staleness)
  {
    m_scene->setEnabled(cvglScene::object::Mask, true);
    m_mask_disabled_for_staleness = false;
  }

  if (m_scene->isMaskEnabled())
  {
    cv::UMat mask_frame_local;
    cvglCV::getMaskFrame(mask_frame_local);
    if (!mask_frame_local.empty())
      m_scene->setTexture(cvglScene::object::Mask, mask_frame_local.getMat(cv::ACCESS_READ));
  }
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

  // Companion to the cue-nav list CueRunner prints: between them they are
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
