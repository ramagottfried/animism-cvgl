// in servers/lua_core/cvgl_lua_MainProcess.cpp

#include "cvgl_lua_MainProcess.hpp"

#include "ConfigLoader.hpp"
#include "CueAppSetup.hpp"
#include "json.hpp"

// Core CVGL includes
#include "IControllable.hpp"
#include "OscTypes.hpp"
#include "ParameterHelpers.hpp"
#include "ScreenFit.hpp"
#include "Utility_FFI.h"
#include "cvglScene.hpp"

// Camera provider headers
#include "CameraFactory.hpp"

#include "cvglVideoPlayer.hpp"

#include <algorithm>
#include <csignal>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include <glm/gtx/string_cast.hpp>
#include <iostream>
#include <set>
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

  {
    char stamp[32];
    std::time_t now = std::time(nullptr);
    std::tm tm_local{};
    localtime_r(&now, &tm_local);
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm_local);
    m_settingsLogPath = (std::filesystem::path(projectRoot) / "logs" /
                         (std::string("cvgl-settings-") + stamp + ".txt"))
                            .string();
    m_lastAutosave = std::chrono::steady_clock::now();
  }

  AppConfig appConfig;
  if (!ConfigLoader::load(configPath, projectRoot, appConfig))
  {
    return false;
  }

  m_shader_paths = appConfig.shader_paths;

  // The order of these steps matters; each one says what it needs from the ones before it.
  // The cue_app steps are the ones lua_cli shares (CueAppSetup.hpp).
  cue_app::openSockets(m_udp, appConfig);
  cue_app::connectSuperCollider(m_sc_manager, m_udp, appConfig);
  m_status = cue_app::createStatusSender(m_udp, appConfig, projectRoot);
  m_show_runner = cue_app::createCueRunner(
      m_sc_manager, appConfig, [this](MapOSC &bundle) { this->sendOSCBundle(bundle); },
      cue_app::KeyboardMap::Load);
  // Before the first cue: its ticks already read analysis through this.
  m_show_runner->setProcessorGeneration([this] { return m_cv.processorGeneration(); });
  cue_app::wireStatus(*m_status, *m_show_runner, appConfig);
  cue_app::startDefaultCue(*m_show_runner, appConfig);
  // Before the cameras start: analysis threads call these.
  m_cv.setGeometryCallback([this](AnalysisData &data) { processGeometry(data); });
  m_cv.setMappingCallback([this](AnalysisData data) { processMapping(std::move(data)); });
  if (!startCamerasAndWindow(appConfig))
    return false;

  m_scene = std::make_unique<cvglScene>();
  if (!m_scene->init(m_shader_paths, m_screen_size))
    return false;
  m_views->setSource(m_scene->screen().texture());

  m_recorder = std::make_unique<cvglRecorder>(
      cvglRecorder::Settings{appConfig.record_codec, appConfig.record_rate, m_screen_size,
                             std::filesystem::path(m_project_root) / "recordings"});

  initGui(appConfig);
  initMainParamHandlers();
  m_gui.registerConfigCallback(
      [this]
      {
        if (ImGui::Button("Print settings"))
          printSettings();
      });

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
  m_udp.setReceiveCallback([this](MapOSC &b) { receivedBundle(b); });
  m_udp.start();
  m_status->start();

  return true;
}

// Creates the cameras, decides the screen's size (the config's, else the first camera found's,
// else 1280x720), opens the window at that size and starts them. A camera's id is its index in the
// config, which is what /video/source takes.
bool cvgl_lua_MainProcess::startCamerasAndWindow(const AppConfig &appConfig)
{
  // A camera that fails to open is reported by the factory and left without a device.
  CameraFactory::createProviders(appConfig.camera_configs, m_camera_providers);
  // The kept frames are indexed by the camera threads started below: sized now, never resized.
  m_camera_frames.assign(m_camera_providers.size(), KeptFrame{});
  m_camera_wanted.assign(m_camera_providers.size(), 0);
  m_camera_uploaded.assign(m_camera_providers.size(), 0);

  int first_camera = -1;
  for (size_t i = 0; i < m_camera_providers.size(); ++i)
    if (m_camera_providers[i] && m_camera_providers[i]->hasCamera())
    {
      first_camera = int(i);
      break;
    }

  if (appConfig.screen_width > 0 && appConfig.screen_height > 0)
  {
    m_screen_size = glm::ivec2(appConfig.screen_width, appConfig.screen_height);
    std::cout << "[screen] " << m_screen_size.x << "x" << m_screen_size.y << " (config)"
              << std::endl;
  }
  else if (first_camera >= 0)
  {
    m_screen_size = glm::ivec2(m_camera_providers[first_camera]->getWidth(),
                               m_camera_providers[first_camera]->getHeight());
    std::cout << "[screen] " << m_screen_size.x << "x" << m_screen_size.y << " (camera "
              << first_camera << ")" << std::endl;
  }
  else
  {
    std::cout << "Warning: No camera sources found. Starting in Headless/Dummy Mode." << std::endl;
    m_screen_size = glm::ivec2(1280, 720);
    std::cout << "[screen] 1280x720 (no camera)" << std::endl;
  }

  m_views = std::make_unique<cvglViews>();
  if (!m_views->open(context, m_screen_size, appConfig.screen_views))
    return false;
  if (first_camera >= 0)
    m_use_camera_id = first_camera;
  installInputCallbacks();

  for (size_t id = 0; id < m_camera_providers.size(); ++id)
  {
    auto &cam = m_camera_providers[id];
    if (cam && cam->hasCamera())
    {
      cam->setProcessFrameCallback([this, id = int(id)](cv::UMat &mat)
                                   { this->processFrame(mat, id); });
      cam->start();
    }
  }
  return true;
}

// Needs the window. Must run on the main thread.
void cvgl_lua_MainProcess::initGui(const AppConfig &appConfig)
{
  m_gui.init(context.getWindow(), [this](GLFWwindow *window) { installKeyCallbacks(window); });
  m_gui.setConfig(appConfig);
  m_gui.setCV(&m_cv);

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

  // The same status to /anim/video/<id>; names and types come from the config.
  const auto labels = cue_app::cameraLabelsFromConfig(appConfig.camera_configs);
  for (const auto &st : camStatuses)
  {
    const cue_app::CameraLabel label =
        (size_t)st.id < labels.size() ? labels[st.id] : cue_app::CameraLabel{};
    m_status->sendCamera(st.id, label.name, label.type, st.found, st.active, st.width, st.height);
  }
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

std::vector<Parameter> cvgl_lua_MainProcess::mainParameters()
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
  // A movie parameter does nothing unless the active camera is a movie: the GUI greys it out then.
  auto movieOnly = [activePlayer](Parameter p)
  {
    p.available = [activePlayer] { return activePlayer() != nullptr; };
    return p;
  };

  std::vector<Parameter> params = {
      param::Int(
          "/video/source", "Switch to a different camera source by ID.", 
          [this](){ return m_use_camera_id.load(); }, 
          [this](int v) { useCameraID(v); }, 
          0.0f, max_cam_id),

      movieOnly(param::Int(
          "/video/movie/frame", "Seek the active movie to a frame. Movie cameras only.",
          [activePlayer]()
          {
            if (auto player = activePlayer())
              return static_cast<int>(player->getCurrentFrame());
            return 0;
          },
          [activePlayer](int v)
          {
            if (auto player = activePlayer())
            {
              int frame = std::max(0, v);
              player->setFrame(static_cast<size_t>(frame));
            }
          },
          0.0f, 10000.0f)),

      movieOnly(param::Bool(
          "/video/movie/loop", "Loop the active movie (0=stop at the end, 1=loop). Movie cameras only.",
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
          })),

      movieOnly(param::Bool(
          "/video/movie/hold",
          "Hold the active movie's frame (a seek while held shows the frame sought). Movie cameras "
          "only.",
          [activePlayer]()
          {
            if (auto player = activePlayer())
              return player->getHold();
            return false;
          },
          [activePlayer](bool v)
          {
            if (auto player = activePlayer())
              player->setHold(v);
          })),

      // 2. Global Toggles
      param::Bool("/video/enable", "Enable/disable video frame rendering.", m_draw_frame),
      param::Bool("/anim/black", "Render a black screen.", m_draw_black),
      param::Bool(
          "/anim/record", "Record the screen to the project's recordings/ folder (1 starts, 0 stops).",
          nullptr, [this](bool v) { m_recorder->request(v); }),
  };
  // How each camera's frames are flipped as they arrive. A camera that failed to open is a null
  // provider: nothing to flip, no address. The providers exist by now (init starts the cameras
  // before the handlers). The setter runs on the OSC thread; applyFlip reads the flip once a frame.
  for (size_t n = 0; n < m_camera_providers.size(); ++n)
  {
    std::shared_ptr<cvglCameraBase> cam = m_camera_providers[n];
    if (!cam)
      continue;
    const std::string address = "/video/" + std::to_string(n) + "/flip";
    params.push_back(param::Choice(
        address,
        "How camera " + std::to_string(n) +
            "'s frames are flipped as they arrive, before analysis: none, x (left-right mirror), "
            "y (upside down) or xy (both).",
        std::vector<std::string>{"none", "x", "y", "xy"},
        [cam]() { return std::string(flipName(cam->getFlip())); },
        [cam, address](const std::string &v)
        {
          const std::optional<Flip> flip = flipFromName(v);
          if (!flip)
          {
            std::cerr << "\033[1;33m[MainProcess] " << address << ": '" << v
                      << "' is not none, x, y or xy; unchanged\033[0m" << std::endl;
            return;
          }
          cam->setFlip(*flip);
        }));
  }

  // 4. Strategy Selection (from Base)
  std::vector<Parameter> strat = m_cv.getStrategyParams();
  params.insert(params.end(), strat.begin(), strat.end());

  return params;
}

void cvgl_lua_MainProcess::initMainParamHandlers()
{
  // Every parameter in the app, collected once. Dispatch, the GUI and the printout below
  // all read m_params.
  m_params.add("Main", this->mainParameters()); // Main + strategy selection
  m_params.add("CV Analysis", m_cv.getParameters());
  m_params.add("CV Analysis",
               {param::Float("/cv/resize", "Set the CV analysis resize factor.", m_cv.resizeFactor(),
                             0.1f, 1.0f)});

  // Every processor's parameters are registered for OSC dispatch, but the GUI shows only the
  // active processor's.
  for (const auto &proc : m_cv.getProcessors())
  {
    if (!proc)
      continue;
    ICVProcessor *p = proc.get();
    m_params.add("CV Analysis", p->getParameters(),
                 [this, p] { return m_cv.getActiveProcessor() == p; });
  }

  if (m_scene)
  {
    // The tex choices are read by getParameters(), so the names and the camera count go first.
    m_scene->setCvTexNames(m_cv.texNames());
    m_scene->setCameraCount(int(m_camera_providers.size()));
    m_scene->loadOperations();
    m_params.add("Scene / Shaders", m_scene->getParameters());
    m_scene->watchShaders();
  }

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
  auto last =
      std::unique(doc_params.begin(), doc_params.end(),
                  [](const Parameter *a, const Parameter *b) { return a->address == b->address; });
  doc_params.erase(last, doc_params.end());

  for (const auto *p : doc_params)
  {
    std::cout << p->address << "\t\t" << p->description << std::endl;
  }
  std::cout << "--------------------------" << std::endl;

  // The project's osc_types.lua, for cue-editor completion. Written only when it changed: the
  // project folder is the watched cue folder, and a rewrite is a cue reload.
  {
    const std::string text = cue_app::formatOscTypes(m_params);
    const auto path = std::filesystem::path(m_project_root) / "osc_types.lua";
    std::string existing;
    {
      std::ifstream in(path, std::ios::binary);
      if (in)
        existing.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (existing != text)
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << text;
      std::cout << "[osc] wrote " << path.string() << std::endl;
    }
  }

  m_gui.setParameters(&m_params);
  m_paramsReady.store(true, std::memory_order_release);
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
    glfwPollEvents();
    draw();
    m_views->drawAll(m_present_picture, [this] { m_gui.drawFrame(); });
    m_views->waitForTick();
    m_views->swapAll();
    m_gui.presentAnalysis(); // after the paced swap, so it never delays it
  }
}

void cvgl_lua_MainProcess::stop()
{
  // First, while everything the getters read is still alive.
  if (m_paramsReady.load(std::memory_order_acquire))
  {
    std::string error;
    if (!writeSettingsLog(settingsReport(), &error))
      std::cerr << "\033[1;31m[settings] final log write failed: " << error << "\033[0m"
                << std::endl;
  }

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

  // Tell status listeners we are going (/anim/bye).
  if (m_status)
    m_status->stop();

  // Closes the recording's file; the rest of the shutdown follows while ffmpeg finishes.
  if (m_recorder)
    m_recorder->finish();

  // Set the base shutdown flag so processors check it before queueing work
  m_cv.stop();

  for (auto &cam : m_camera_providers)
  {
    if (cam)
    {
      cam->stop();
      cam->setProcessFrameCallback(nullptr);
    }
  }
  m_udp.close();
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

  m_cv.shutdownWorkers();
}

// --- Thread Callbacks & Processing ---

void cvgl_lua_MainProcess::receivedBundle(MapOSC &b)
{
  // 1. Inspect input for SuperCollider notifications
  m_sc_manager.processInputBundle(b);

  // 2. Drop scsynth's internal chatter before it reaches anything else.
  // With /notify registered, scsynth sends /n_go and /n_end for every synth --
  // driving a full cue tick (and an AnalysisData copy) per message, and
  // polluting the state cache, for messages no cue should ever see.
  if (!m_sc_manager.stripSCInternalMessages(b))
    return;

  // 2b. /anim/query is for the status protocol (docs/app-status-protocol.md): removed here so it
  // never fires a cue tick or reaches state, and answered. Every other /anim/* is a parameter.
  if (!cue_app::handleAnimMessages(b, *m_status))
    return;

  // 3. Process System Parameters immediately (e.g. /cv/thresh, /anim/black)
  // This allows direct control even if Lua logic doesn't explicitly pass them through.
  setMainParams(b);

  // 4. Add to GUI Log
  m_gui.addOSCLog(b);

  // 5. Pass to Lua logic
  m_show_runner->oscToLua(b);
}

void cvgl_lua_MainProcess::processFrame(cv::UMat &frame, int camera_id)
{
  if (frame.empty())
    return;

  // Every camera, the active one included: keep the frame while a layer or fill names it. Every
  // provider hands a fresh buffer each frame, so sharing it is safe.
  if (camera_id >= 0 && static_cast<size_t>(camera_id) < m_camera_frames.size())
  {
    std::lock_guard<std::mutex> lock(m_camera_frames_lock);
    KeptFrame &kept = m_camera_frames[camera_id];
    if (m_camera_wanted[camera_id])
    {
      kept.frame = frame;
      ++kept.count;
    }
    else
      kept.frame.release();
  }

  if (!m_scene)
    return;

  if (camera_id == m_use_camera_id)
  {
    // 1. Prepare the video frame for display in a local variable (thread's
    // private space).
    cv::UMat processed_display_frame = frame;

    // 2. Capture timestamp (AnalysisData::frame_time).
    auto frame_timestamp = std::chrono::system_clock::now();

    // 3. Apply any pending CV settings from cue init before preprocessing
    // This ensures new cue's CV params take effect for this frame's analysis
    // Held back until m_params is built: the settings wait rather than being lost.
    if (m_show_runner && m_paramsReady.load(std::memory_order_acquire))
    {
      // Read BEFORE consuming: every init up to this number has its settings pending already,
      // so the baseline is never labelled with a cue whose settings are not yet applied.
      const std::uint64_t generation = m_show_runner->cueInitGeneration();
      if (m_show_runner->hasPendingCVSettings())
      {
        MapOSC cvSettings = m_show_runner->consumePendingCVSettings();
        setMainParams(cvSettings);
      }
      m_appliedInitGeneration.store(generation, std::memory_order_release);
    }

    // 4. Preprocess and Analyze (the frame gate lives in cvglCV)
    if (m_cv.submitFrame(processed_display_frame, camera_id, frame_timestamp, m_contour_analysis))
    {
      m_new_frame = true;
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

// Every result is published, including one a deselected processor made: the GL thread decides
// staleness against the processor generation (updateGeometryStaleness).
void cvgl_lua_MainProcess::processGeometry(AnalysisData &data)
{
  AnalysisResults results_for_gl;
  results_for_gl.data = data;
  m_analysis_results.publish(std::move(results_for_gl));
}

void cvgl_lua_MainProcess::sendOSCBundle(MapOSC &bundle)
{
  if (bundle.getMap().empty())
    return;

  // This function can be called from multiple threads.
  // We assume setMainParams is internally thread-safe or its effects are non-critical.
  setMainParams(bundle);

  cue_app::sendCueOutput(m_sc_manager, m_udp, bundle, [this](const std::string &addr)
                         { return m_params.handlers(addr) != nullptr; });
}

void cvgl_lua_MainProcess::processMapping(AnalysisData data)
{
  MapOSC output_bundle;

  m_show_runner->frameDataToLua(const_cast<AnalysisData &>(data), output_bundle);

  // Centralized OSC processing for the frame-driven bundle
  sendOSCBundle(output_bundle);

  // The inspector shows the raw analysis data and the Lua output together.
  MapOSC gui_bundle = data.getOSC();
  gui_bundle.merge(output_bundle);
  m_inspector_bundle.publish(std::move(gui_bundle));
}

// --- Rendering ---
void cvgl_lua_MainProcess::draw()
{
  updateSettingsBaseline();
  autosaveSettingsLog();

  if (m_camera_providers.empty())
  {
    // No camera means no analysis thread to call processMapping, so the cue's "frame" tick is
    // driven from here with empty analysis data, stamped current as passthrough results are.
    AnalysisData emptyData;
    emptyData.processor_generation = m_cv.processorGeneration();
    processMapping(emptyData);
  }

  if (!m_has_received_first_frame.load())
  {
    const bool stillWaiting = !m_new_frame.load() && !m_camera_providers.empty();
    if (stillWaiting)
    {
      // The windows show black here, so the recording does too.
      m_recorder->update(nullptr, glfwGetTime());
      m_present_picture = false;
      return;
    }
    m_has_received_first_frame = true;
  }

  // takeNewFrame decides staleness from the result it takes. Between camera frames it is still
  // checked, so a processor change hides the mask at the next draw.
  bool new_camera_frame = false;
  if (m_new_frame.exchange(false))
  {
    new_camera_frame = takeNewFrame();
    if (new_camera_frame)
    {
      m_display_frame_pending = true;
      const cv::UMat &display = m_cv.getDisplayFrame();
      if (m_scene)
        m_scene->setAnalysedSource(m_cv.displayFrameCamera(),
                                   glm::ivec2(display.cols, display.rows));
    }
  }
  else
    updateGeometryStaleness();

  // Lua geometry belongs to the cue, not the camera: applied at the next draw, frame or not.
  m_scene->applyLuaGeometry();

  // From here on a frame is rendered every loop from the last good data, so the display stays
  // smooth when the camera stutters.

  // m_draw_black skips the scene only; the GUI below is always drawn.
  const bool scene_drawn = !m_draw_black && m_scene;
  if (scene_drawn)
  {
    // Flow is fed from the camera frame itself, so /video/enable does not affect it.
    if (new_camera_frame)
    {
      const std::chrono::duration<double> seconds = m_cv.displayFrameTime().time_since_epoch();
      m_scene->newCameraFrame(m_cv.getDisplayFrame(), seconds.count());
    }

    // The CV textures: a new set (made with the display frame) is uploaded once; what the enabled
    // layers and fills name is what the camera thread makes next. Not gated by /video/enable.
    const CvTexSet &textures = m_cv.displayTextures();
    if (textures.time != m_last_tex_time)
    {
      m_scene->setCvTextures(textures.textures);
      m_last_tex_time = textures.time;
    }
    m_cv.setWantedTextures(m_scene->wantedCvTextures());

    uploadCameraTextures();

    const double now = glfwGetTime();
    const float dt = m_last_draw_time < 0.0 ? 0.0f : static_cast<float>(now - m_last_draw_time);
    m_last_draw_time = now;

    m_scene->render(dt);
    Utility_FFI::setCameraToScreen(m_scene->analysedPlacement().to_screen);
  }

  m_recorder->update(scene_drawn ? &m_scene->screen() : nullptr, glfwGetTime());
  m_present_picture = scene_drawn;

  // The GUI frame is built here and drawn by drawAll, on view 0.
  int window_w = 0, window_h = 0;
  glfwGetWindowSize(context.getWindow(), &window_w, &window_h);
  m_gui.setCameraToWindow(
      cameraToWindow(m_scene ? m_scene->analysedPlacement().transform : glm::mat4(1.0f),
                     glm::vec2(m_screen_size), glm::vec2(window_w, window_h),
                     m_views->views().front().region, m_views->views().front().flip));
  m_gui.update(m_inspector_bundle.front(), m_inspector_fresh);
  m_inspector_fresh = false;
  m_gui.beginFrame();
  m_gui.setRecordedSeconds(m_recorder->recordedSeconds());
  m_gui.drawInspector(m_inspector_bundle.front());
  m_gui.buildFrame();
  m_gui.buildAnalysis(m_inspector_bundle.front()); // presented after swapAll

  // The other views' contexts read the screen's texture: a change to a shared object reaches
  // another context after a flush in the context that made it.
  glFlush();
}

// Geometry a deselected processor made (or none yet: generation 0) is not drawn. Other CV
// parameter and cue changes keep it: they tune the running processor.
void cvgl_lua_MainProcess::updateGeometryStaleness()
{
  m_geometry_is_stale =
      m_analysis_results.front().data.processor_generation != m_cv.processorGeneration();
}

// Moves what the camera and analysis threads produced into the front buffers the GL thread
// reads, then rebuilds the scene geometry from it.
bool cvgl_lua_MainProcess::takeNewFrame()
{
  const bool swapped = m_cv.swapFrameBuffers(); // takes m_frame_lock itself

  m_analysis_results.takeLatest();
  // Stays set until drawInspector has seen it, since a draw can come with no new frame taken.
  if (m_inspector_bundle.takeLatest())
    m_inspector_fresh = true;

  updateGeometryStaleness();
  if (m_geometry_is_stale)
  {
    m_scene->clearDynamic();
    m_scene->uploadAllDynamic();
  }
  else
  {
    m_scene->updateFromAnalysis(m_analysis_results.front(), m_cv.resizeFactor());
  }

  return swapped;
}

// Uploads the display frame once per new frame, and each wanted camera's newest frame once.
// /video/enable only gates the display frame: off freezes `camera` for every reader (a swap that
// happens while it is off is uploaded when it comes back on). The display frame needs no lock: it
// is the front buffer, which only the GL thread touches.
void cvgl_lua_MainProcess::uploadCameraTextures()
{
  if (m_draw_frame && m_display_frame_pending)
  {
    const cv::UMat &display_frame = m_cv.getDisplayFrame();
    if (!display_frame.empty())
    {
      m_scene->setDisplayFrame(display_frame.getMat(cv::ACCESS_READ));
      m_display_frame_pending = false;
    }
  }

  // Publish what is wanted, then copy each wanted frame's header and count under the lock and
  // upload outside it.
  const std::set<int> wanted = m_scene->wantedCameras();
  for (size_t id = 0; id < m_camera_uploaded.size(); ++id)
  {
    cv::UMat frame;
    uint64_t count = 0;
    {
      std::lock_guard<std::mutex> lock(m_camera_frames_lock);
      m_camera_wanted[id] = wanted.count(int(id)) ? 1 : 0;
      if (m_camera_wanted[id])
      {
        frame = m_camera_frames[id].frame;
        count = m_camera_frames[id].count;
      }
    }
    if (wanted.count(int(id)))
    {
      if (count != m_camera_uploaded[id] && !frame.empty())
      {
        m_scene->setCameraFrame(int(id), frame.getMat(cv::ACCESS_READ));
        m_camera_uploaded[id] = count;
      }
    }
    else if (m_camera_uploaded[id] != 0)
    {
      // No longer named: it shows nothing until its next frame.
      m_scene->setCameraFrame(int(id), cv::Mat());
      m_camera_uploaded[id] = 0;
    }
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
    {GLFW_KEY_I, GLFW_MOD_SUPER, "cmd+i=inspector"},
    {GLFW_KEY_A, GLFW_MOD_SUPER, "cmd+a=analysis window"},
    {GLFW_KEY_F, GLFW_MOD_SUPER, "cmd+f=fullscreen"},
    {GLFW_KEY_W, GLFW_MOD_SUPER, "cmd+w=exit fullscreen"},
    {GLFW_KEY_P, GLFW_MOD_SUPER, "cmd+p=print settings"},
    {GLFW_KEY_R, GLFW_MOD_SUPER, "cmd+r=record"},
};
} // namespace

// The part every window with key input gets. The Analysis window gets only this: a click or the
// cursor there has no place on the screen picture.
void cvgl_lua_MainProcess::installKeyCallbacks(GLFWwindow *window)
{
  glfwSetWindowUserPointer(window, this);
  glfwSetKeyCallback(window, KeyCallback);
}

void cvgl_lua_MainProcess::installInputCallbacks()
{
  for (const auto &view : m_views->views())
  {
    installKeyCallbacks(view.window);
    glfwSetMouseButtonCallback(view.window, MouseButtonCallback);
    glfwSetCursorPosCallback(view.window, CursorPosCallback);
  }

  // Seed the poll store: the cursor callback does not fire until the mouse
  // actually moves over the window, and until then mouseX()/mouseY() would
  // report 0,0 rather than where the cursor really is.
  double px = 0.0, py = 0.0;
  glfwGetCursorPos(context.getWindow(), &px, &py);
  double nx = 0.0, ny = 0.0;
  normalizedCursor(context.getWindow(), px, py, nx, ny);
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
  // Not a key event: GLFW's macOS menu turns Cmd+Q into a window-close request. (Cmd+Esc never
  // reaches the key callback on macOS, measured, so it cannot be a shortcut.)
  claimed += ", cmd+q=quit";
  std::cout << "\033[1;32mKeyboard reserved by the window: " << claimed << "\033[0m" << std::endl;
}

void cvgl_lua_MainProcess::KeyCallback(GLFWwindow *window, int key, int scancode, int action,
                                       int mods)
{
  auto *app = static_cast<cvgl_lua_MainProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onKey(window, key, scancode, action, mods);
  }
}

void cvgl_lua_MainProcess::MouseButtonCallback(GLFWwindow *window, int button, int action, int mods)
{
  auto *app = static_cast<cvgl_lua_MainProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onMouseButton(window, button, action, mods);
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
  app->normalizedCursor(window, xpos, ypos, nx, ny);
  Utility_FFI::setMousePosition(nx, ny);
}

void cvgl_lua_MainProcess::normalizedCursor(GLFWwindow *window, double px, double py, double &nx,
                                            double &ny)
{
  int w = 0, h = 0;
  glfwGetWindowSize(window, &w, &h);
  const cvglViews::View *view = m_views->viewOf(window);
  const glm::vec4 region = view ? view->region : glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
  const Flip flip = view ? view->flip : Flip::None;
  // Read per call rather than cached: fullscreen toggling (F/W below) resizes
  // the window, and a stale size would quietly skew every subsequent position.
  const glm::dvec2 n =
      cursorToScreen(glm::dvec2(px, py), glm::dvec2(w, h), glm::dvec2(m_screen_size), region, flip);
  nx = n.x;
  ny = n.y;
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

bool cvgl_lua_MainProcess::handleAppShortcut(GLFWwindow *window, int key, int mods)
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
  case GLFW_KEY_I:
    m_gui.m_show_inspector = !m_gui.m_show_inspector;
    return true;
  case GLFW_KEY_A:
    m_gui.m_show_analysis = !m_gui.m_show_analysis;
    return true;
  case GLFW_KEY_F:
    if (m_views->viewOf(window))
      m_views->enterFullScreen(window);
    return true;
  case GLFW_KEY_W:
    if (m_views->viewOf(window))
      m_views->exitFullScreen(window);
    return true;
  case GLFW_KEY_P:
    printSettings();
    return true;
  case GLFW_KEY_R:
    // Toggles the request, not the state: two presses before the next update cancel out.
    if (m_recorder)
      m_recorder->request(!m_recorder->requested());
    return true;
  }
  return false;
}

void cvgl_lua_MainProcess::onKey(GLFWwindow *window, int key, int scancode, int action, int mods)
{  // Auto-repeat is not trigger data -- holding a key would otherwise flood the
  // cue with presses that no finger actually made.
  if (action == GLFW_REPEAT)
    return;

  // Reserved keys are eaten on release as well as press, so a cue never sees a
  // release with no matching press. Checked before acting, since the cue-nav
  // actions below tear down the very cue the event would have gone to.
  // While an inspector field is being typed into, a cue-navigation key (a digit, say) is part of
  // the value: it is not reserved then. The Cmd chords stay the app's.
  const bool typing = m_gui.wantsTextInput(window);
  bool reserved = (m_show_runner && !typing && m_show_runner->isReservedKey(key)) ||
                  isAppShortcut(key, mods);

  if (reserved)
  {
    if (action == GLFW_PRESS)
    {
      if (m_show_runner && m_show_runner->processKeyPress(key, mods))
        return;
      handleAppShortcut(window, key, mods);
    }
    return;
  }

  // Everything else is the cue's, press and release alike -- unless the
  // inspector is being typed into, where the keystroke is an edit, not a cue.
  if (m_show_runner && !m_gui.wantsKeyboard(window))
    m_show_runner->keyToLua(key, action, mods);
}

void cvgl_lua_MainProcess::onMouseButton(GLFWwindow *window, int button, int action, int mods)
{
  // A click on an inspector widget is aimed at the GUI, not the show.
  if (!m_show_runner || m_gui.wantsMouse(window))
    return;

  double px = 0.0, py = 0.0;
  glfwGetCursorPos(window, &px, &py);
  double nx = 0.0, ny = 0.0;
  normalizedCursor(window, px, py, nx, ny);

  m_show_runner->mouseToLua(button, action, mods, nx, ny, nx * m_screen_size.x,
                            ny * m_screen_size.y);
}

// --- Helper Methods ---
void cvgl_lua_MainProcess::captureFrame(int camera_id, const std::string &filename)
{
  // Capture from the thread-safe display buffer.
  // The camera_id parameter is now ignored to guarantee safety.
  const cv::UMat &display_frame = m_cv.getDisplayFrame();
  if (!display_frame.empty())
  {
    cv::imwrite(filename, display_frame.getMat(cv::ACCESS_READ));
    std::cout << "Captured frame to " << filename << std::endl;
  }
}

// --- Settings dump and log ---

namespace
{
std::string localClock()
{
  char buf[16];
  std::time_t now = std::time(nullptr);
  std::tm tm_local{};
  localtime_r(&now, &tm_local);
  std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_local);
  return buf;
}
} // namespace

// Once the camera thread has applied a cue's init settings (m_appliedInitGeneration moved on),
// every value as it stands is the baseline the `-- was` marks compare against.
void cvgl_lua_MainProcess::updateSettingsBaseline()
{
  if (!m_paramsReady.load(std::memory_order_acquire) || !m_show_runner)
    return;
  const std::uint64_t applied = m_appliedInitGeneration.load(std::memory_order_acquire);
  if (applied == m_baselineGeneration)
    return;

  m_baseline = cue_app::baselineOf(cue_app::captureSettings(m_params));
  m_baselineGeneration = applied;
  m_hasBaseline = true;

  const int cue = m_show_runner->currentCue();
  const auto names = m_show_runner->cueNames();
  const std::string name = (cue >= 1 && (size_t)cue <= names.size()) ? names[cue - 1] : "";
  m_baselineLabel = "cue " + std::to_string(cue) + (name.empty() ? "" : " (" + name + ")") +
                    ", taken " + localClock();
}

std::string cvgl_lua_MainProcess::settingsReport()
{
  std::string out = "-- vim: ft=lua\n";
  out += m_hasBaseline ? "-- changes marked against: " + m_baselineLabel + "\n"
                       : std::string("-- no baseline yet\n");
  out += cue_app::formatSettingsBlock(cue_app::captureSettings(m_params),
                                      m_hasBaseline ? &m_baseline : nullptr);
  return out;
}

// Written beside the target and renamed over it, so a crash mid-write leaves the previous file.
bool cvgl_lua_MainProcess::writeSettingsLog(const std::string &text, std::string *error)
{
  namespace fs = std::filesystem;
  try
  {
    const fs::path path(m_settingsLogPath);
    fs::create_directories(path.parent_path());
    const fs::path tmp = path.string() + ".tmp";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      f << text;
      f.flush();
      if (!f)
        throw std::runtime_error("cannot write " + tmp.string());
    }
    fs::rename(tmp, path);
  }
  catch (const std::exception &e)
  {
    if (error)
      *error = e.what();
    return false;
  }
  m_lastLogText = text;
  return true;
}

void cvgl_lua_MainProcess::autosaveSettingsLog()
{
  if (!m_autosaveOn || !m_paramsReady.load(std::memory_order_acquire))
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - m_lastAutosave < std::chrono::seconds(2))
    return;
  m_lastAutosave = now;

  const std::string text = settingsReport();
  if (text == m_lastLogText)
    return;

  std::string error;
  if (!writeSettingsLog(text, &error))
  {
    std::cerr << "\033[1;31m[settings] log write failed, autosave off: " << error << "\033[0m"
              << std::endl;
    m_autosaveOn = false;
  }
}

void cvgl_lua_MainProcess::printSettings()
{
  if (!m_paramsReady.load(std::memory_order_acquire))
    return;

  const std::string report = settingsReport();
  std::cout << report << std::flush;

  // The clipboard carries the block alone, ready to paste into an init.
  const auto blockStart = report.find("outputBundle:set(");
  glfwSetClipboardString(context.getWindow(), report.c_str() + blockStart);

  std::string error;
  if (writeSettingsLog(report, &error))
    std::cout << "[settings] copied to clipboard, logged to " << m_settingsLogPath << std::endl;
  else
    std::cerr << "\033[1;31m[settings] log write failed: " << error << "\033[0m" << std::endl;
}
