
#include "LuaCoreProcess.hpp"

#include "app/ConfigLoader.hpp"
#include "app/CueAppSetup.hpp"
#include "app/ShutdownSignal.hpp"
#include <nlohmann/json.hpp>

#include "params/IControllable.hpp"
#include "lua/OscAutocomplete.hpp"
#include "params/ParameterHelpers.hpp"
#include "gl/Transform2D.hpp"
#include "lua/ffi/Utility_FFI.hpp"
#include "gl/scene/Scene.hpp"

#include "camera/CameraFactory.hpp"

#include "camera/VideoPlayer.hpp"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <glm/gtx/string_cast.hpp>
#include <iostream>
#include <set>
#include <unistd.h>
#include <vector>
using json = nlohmann::json;

using namespace std;

#ifdef BOOL
#undef BOOL
#endif

// --- Core Lifecycle & Setup Methods ---

bool LuaCoreProcess::init(const std::string &projectRoot, const std::string &configPath)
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

  m_cv = std::make_unique<CVPipeline>(appConfig.model_paths);
  m_shader_paths = appConfig.shader_paths;

  // The order of these steps matters; each one says what it needs from the ones before it.
  // The cue_app steps are the ones lua_cli shares (CueAppSetup.hpp).
  cue_app::openSockets(m_udp, appConfig);
  cue_app::connectSuperCollider(m_sc_manager, m_udp, appConfig);
  m_status = cue_app::newAppStatus(m_udp, appConfig, projectRoot);

  m_show_runner = cue_app::newCueRunner(
      m_sc_manager, appConfig, projectRoot, [this](MapOSC &bundle) { this->sendOSCBundle(bundle); },
      cue_app::KeyboardMap::Load);
  // Before the first cue: its ticks already read analysis through this.
  m_show_runner->setProcessorChangedFn(
      [this](const AnalysisData &data) { return m_cv->processorChanged(data); });
  // A cue's first tick resets the scene and the CV settings to their start values, then the
  // cue's own settings (already in its output) apply over that; entering also empties trails.
  m_show_runner->setCueStartFn(
      [](MapOSC &output, bool entered)
      {
        output.addMessage("/gl/reset", 1);
        output.addMessage("/cv/reset", 1);
        if (entered)
          output.addMessage("/gl/clear", 1);
      });
  cue_app::connectAppStatus(*m_status, *m_show_runner, appConfig);

  // Before the cameras start: analysis threads call these.
  m_cv->setGeometryCallback([this](AnalysisData &data) { geometryToGL(data); });
  m_cv->setMappingCallback([this](AnalysisData data) { processMapping(std::move(data)); });
  if (!startCamerasAndWindow(appConfig))
    return false;

  // Needs the window's GL context.
  m_scene = std::make_unique<Scene>();
  if (!m_scene->init(m_shader_paths, m_screen_size))
    return false;
  m_views->setSource(m_scene->screen().texture());

  m_recorder = std::make_unique<Recorder>(
      Recorder::Settings{appConfig.record_codec, appConfig.record_rate, m_screen_size,
                             std::filesystem::path(m_project_root) / "recordings"});

  initGui(appConfig);
  initMainParamHandlers();
  m_gui.registerConfigCallback(
      [this]
      {
        if (ImGui::Button("Print settings"))
          printSettings();
      });

  // The first cue's settings need the scene and m_params.
  cue_app::startDefaultCue(*m_show_runner, appConfig);

  // Start reading last. The socket has been bound since openSockets, so the kernel buffered
  // whatever arrived during setup. Do not move this earlier: receivedBundle -> m_params.apply
  // looks up m_params without a lock, which is safe only because initMainParamHandlers has
  // finished filling it (an earlier reader crashed in unordered_map::find).
  m_udp.setReceiveCallback([this](MapOSC &b) { receivedBundle(b); });
  m_udp.start();
  m_status->start();

  if (isatty(STDIN_FILENO))
  {
    m_console = std::make_unique<cue_app::CueConsole>(
        *m_show_runner, [this](MapOSC &b) { receivedBundle(b); });
    m_console->start(STDIN_FILENO);
  }
  return true;
}

// Creates the cameras, decides the screen's size (the config's, else the first camera found's,
// else 1280x720), opens the window at that size and starts them. A camera's id is its index in the
// config, which is what /video/source takes.
bool LuaCoreProcess::startCamerasAndWindow(const AppConfig &appConfig)
{
  // A camera that fails to open is reported by the factory and left without a device.
  CameraFactory::createProviders(appConfig.camera_configs, m_camera_providers);
  // The cached frames are indexed by the camera threads started below: sized now, never resized.
  m_camera_frames.assign(m_camera_providers.size(), CachedFrame{});
  m_camera_in_use.assign(m_camera_providers.size(), 0);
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

  m_views = std::make_unique<Views>();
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
void LuaCoreProcess::initGui(const AppConfig &appConfig)
{
  m_gui.init(context.getWindow(), [this](GLFWwindow *window) { installKeyCallbacks(window); });
  m_gui.setConfig(appConfig);
  m_gui.setCV(m_cv.get());

  // Runtime status only; the GUI takes the camera names from the config.
  std::vector<GUI::CameraRuntimeParams> camStatuses;
  for (size_t i = 0; i < m_camera_providers.size(); ++i)
  {
    GUI::CameraRuntimeParams st;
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

std::vector<Parameter> LuaCoreProcess::mainParameters()
{
  float max_cam_id = m_camera_providers.empty() ? 0.0f : (float)(m_camera_providers.size() - 1);

  // The video player behind the active camera, if there is one.
  auto activePlayer = [this]() -> std::shared_ptr<VideoPlayer>
  {
    int cam_id = m_use_camera_id.load();
    if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size())
    {
      return std::dynamic_pointer_cast<VideoPlayer>(m_camera_providers[cam_id]);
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
    std::shared_ptr<CameraBase> cam = m_camera_providers[n];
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

  // The CV processor choice and its preprocessing switches.
  std::vector<Parameter> strat = m_cv->getStrategyParams();
  params.insert(params.end(), strat.begin(), strat.end());

  return params;
}

namespace
{

// Writes `text` to `path` unless the file already holds it: the project folder is watched, and a
// rewrite is a cue reload.
void writeIfChanged(const std::filesystem::path &path, const std::string &text, const char *tag)
{
  std::string existing;
  {
    std::ifstream in(path, std::ios::binary);
    if (in)
      existing.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  if (existing == text)
    return;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  std::cout << tag << " wrote " << path.string() << std::endl;
}

} // namespace

void LuaCoreProcess::initMainParamHandlers()
{
  // Every parameter in the app, collected once. Dispatch, the GUI and the printout below
  // all read m_params.
  m_params.add("Main", this->mainParameters());
  m_params.add("CV Analysis", m_cv->getParameters());
  m_params.add("CV Analysis", {param::Float("/cv/resize", "Set the CV analysis resize factor.",
                                            m_cv->resizeFactor(), 0.1f, 1.0f)});

  // Every processor's parameters are registered for OSC dispatch, but the GUI shows only the
  // running processors'.
  for (const auto &proc : m_cv->getProcessors())
  {
    if (!proc)
      continue;
    ICVProcessor *p = proc.get();
    m_params.add("CV Analysis", p->getParameters(),
                 [this, p] { return m_cv->isRunning(p); });
  }
  for (const auto &model : m_cv->getPointsModels())
  {
    PointsModel *pm = model.get();
    m_params.add("CV Analysis", pm->getParameters(), [pm] { return pm->selected(); });
  }

  if (m_scene)
  {
    // The tex choices are read by getParameters(), so the names and the camera count go first.
    m_scene->setCvTexNames(m_cv->texNames());
    m_scene->setCameraCount(int(m_camera_providers.size()));
    m_scene->loadOperations();
    m_params.add("Scene / Shaders", m_scene->getParameters());
    m_params.addReset("Scene / Shaders", "/gl/");
    m_scene->watchShaders();
  }
  m_params.addReset("CV Analysis", "/cv/");

  // The OSC API listing printed at boot: every address once, sorted.
  std::vector<const Parameter *> doc_params;
  for (const auto &section : m_params.sections())
  {
    for (const auto &p : section.params)
      doc_params.push_back(&p);
  }

  std::cout << "--- Discovered OSC API ---" << std::endl;
  std::sort(doc_params.begin(), doc_params.end(),
            [](const Parameter *a, const Parameter *b) { return a->address < b->address; });

  auto last =
      std::unique(doc_params.begin(), doc_params.end(),
                  [](const Parameter *a, const Parameter *b) { return a->address == b->address; });
  doc_params.erase(last, doc_params.end());

  for (const auto *p : doc_params)
  {
    std::cout << p->address << "\t\t" << p->description << std::endl;
  }
  std::cout << "--------------------------" << std::endl;

  // The project's osc_types.lua, for cue-editor completion.
  writeIfChanged(std::filesystem::path(m_project_root) / "osc_types.lua",
                 cue_app::formatOscAutocomplete(m_params), "[osc]");

  m_gui.setParameters(&m_params);

  m_params.rememberStartValues();
  // The addresses a cue's gl patch may set: every /gl/ setting, not the actions.
  std::vector<std::string> gl_addresses;
  for (const auto &section : m_params.sections())
    for (const auto &p : section.params)
      if (p.address.compare(0, 4, "/gl/") == 0 && p.type != ParamType::TRIGGER &&
          p.address != "/gl/chain")
        gl_addresses.push_back(p.address);
  std::sort(gl_addresses.begin(), gl_addresses.end());
  gl_addresses.erase(std::unique(gl_addresses.begin(), gl_addresses.end()), gl_addresses.end());
  m_show_runner->setGlSettings(gl_addresses,
                               m_scene ? m_scene->operationImages()
                                       : std::map<std::string, std::vector<std::string>>{});

  // The project's gl_types.lua, the editor help for a GL patch, made by lib.gl.
  if (m_scene)
  {
    const std::string info = cue_app::formatGlTypesInfo(
        m_params, gl_addresses, m_scene->sourceNames(), m_scene->operationDescriptions());
    if (auto text = m_show_runner->glTypesCode(info))
      writeIfChanged(std::filesystem::path(m_project_root) / "gl_types.lua", *text, "[gl]");
  }
  m_paramsReady = true;
}

// --- Execution Control & Cleanup ---

void LuaCoreProcess::run()
{
  while (!context.shouldClose() && !cue_app::shutdownRequested())
  {
    glfwPollEvents();
    draw();
    m_views->drawAll(m_present_picture, [this] { m_gui.drawFrame(); });
    m_views->waitForTick();
    m_views->swapAll();
    m_gui.presentAnalysis(); // after the paced swap, so it never delays it
  }
}

void LuaCoreProcess::stop()
{
  // First: a console command must not spawn a voice after the app's voices are freed.
  if (m_console)
    m_console->stop();

  // Next, while everything the getters read is still alive.
  if (m_paramsReady)
  {
    std::string error;
    if (!writeSettingsLog(settingsReport(), &error))
      std::cerr << "\033[1;31m[settings] final log write failed: " << error << "\033[0m"
                << std::endl;
  }

  // Frees the app's voices (none can be spawned after), /notify 0, /anim/bye.
  cue_app::disconnect(m_sc_manager, *m_status);

  // Closes the recording's file; the rest of the shutdown follows while ffmpeg finishes.
  if (m_recorder)
    m_recorder->finish();

  // Processors check this before queueing work.
  if (m_cv)
    m_cv->stop();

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

// Also runs when init failed and stop() never did. The cameras are stopped explicitly: clearing
// the vector does not destroy a provider something else still holds (the /video/<n>/flip
// parameters do), and its thread would go on calling processFrame.
LuaCoreProcess::~LuaCoreProcess()
{
  for (auto &cam : m_camera_providers)
  {
    if (cam)
    {
      cam->stop();
      cam->setProcessFrameCallback(nullptr);
    }
  }

  // In-flight analysis tasks finish here, and may call processMapping, which needs m_show_runner.
  if (m_cv)
    m_cv->shutdownWorkers();

  // Joins the cue's timer, MIDI and file-watch threads while everything a parameter handler
  // reaches still exists: a tick's output goes through m_params.apply, and m_scene and m_recorder,
  // declared after m_show_runner, would otherwise be destroyed first.
  m_show_runner.reset();

  m_camera_providers.clear();
}

// --- Thread Callbacks & Processing ---

void LuaCoreProcess::receivedBundle(MapOSC &b)
{
  // SuperCollider's replies and notifications (/n_end frees a node's ids and buffers).
  m_sc_manager.processInputBundle(b);

  // With /notify on, scsynth sends /n_go and /n_end for every synth: each would be a full cue
  // tick and an AnalysisData copy, and would fill the state cache, for nothing a cue uses.
  if (!m_sc_manager.stripSCInternalMessages(b))
    return;

  // /anim/query is the status protocol's (docs/app-status-protocol.md): answered and removed, so
  // it never ticks a cue or reaches state. Every other /anim/* is a parameter.
  if (!cue_app::handleAnimMessages(b, *m_status))
    return;

  // Parameters (/cv/min_size, /anim/black, ...) apply here, whatever the cue does with them.
  m_params.apply(b);

  m_gui.addOSCLog(b);

  m_show_runner->oscToLua(b);
}

// Every camera, the active one included: cache the frame while a layer or fill names it. Every
// provider hands a fresh buffer each frame, so sharing it is safe.
void LuaCoreProcess::cacheCameraFrame(const cv::UMat &frame, int camera_id)
{
  if (camera_id >= 0 && static_cast<size_t>(camera_id) < m_camera_frames.size())
  {
    std::lock_guard<std::mutex> lock(m_camera_frames_lock);
    CachedFrame &cached = m_camera_frames[camera_id];
    if (m_camera_in_use[camera_id])
    {
      cached.frame = frame;
      ++cached.count;
    }
    else
      cached.frame.release();
  }
}

void LuaCoreProcess::processFrame(cv::UMat &frame, int camera_id)
{
  if (frame.empty())
    return;

  cacheCameraFrame(frame, camera_id);

  if (!m_scene)
    return;

  if (camera_id == m_use_camera_id)
  {
    // AnalysisData::frame_time.
    auto frame_timestamp = std::chrono::system_clock::now();

    // False when the pipeline is busy and drops the frame (the gate is in CVPipeline).
    if (m_cv->processFrame(frame, camera_id, frame_timestamp, m_contour_analysis))
    {
      m_new_frame = true;
    }
    else
    {
      static int drop_count = 0;
      if (drop_count++ % 30 == 0)
        std::cout << "[WARN] Frame dropped - CV Busy" << std::endl;
    }
  }
}

// Every result is published, including one a deselected processor made: the GL thread hides it
// (updateContours).
void LuaCoreProcess::geometryToGL(AnalysisData &data)
{
  AnalysisResults results_for_gl;
  results_for_gl.data = data;
  m_analysis_results.publish(std::move(results_for_gl));
}

void LuaCoreProcess::sendOSCBundle(MapOSC &bundle)
{
  if (bundle.getMap().empty())
    return;

  // Called from multiple threads.
  m_params.apply(bundle);

  // A cue's start puts /cv/reset in its first tick's output (setCueStartFn, in init).
  if (bundle.addressExists("/cv/reset"))
    m_cueStartApplied.store(true, std::memory_order_release);

  cue_app::sendCueOutput(m_sc_manager, m_udp, bundle,
                         [this](const std::string &addr) { return m_params.has(addr); });
}

void LuaCoreProcess::processMapping(AnalysisData data)
{
  MapOSC output_bundle;

  m_show_runner->frameDataToLua(const_cast<AnalysisData &>(data), output_bundle);

  sendOSCBundle(output_bundle);

  // The inspector shows the raw analysis data and the Lua output together.
  MapOSC gui_bundle = data.getOSC();
  gui_bundle.merge(output_bundle);
  m_inspector_bundle.publish(std::move(gui_bundle));
}

// --- Rendering ---
void LuaCoreProcess::draw()
{
  updateSettingsBaseline();
  autosaveSettingsLog();

  if (m_camera_providers.empty())
  {
    // No camera means no analysis thread to call processMapping, so the cue's "frame" tick is
    // driven from here with empty analysis data, stamped current as passthrough results are.
    AnalysisData emptyData;
    emptyData.n_processor_changes = m_cv->processorChangeCount();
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

  IsNew is_new;
  if (m_new_frame.exchange(false))
    is_new = frameToGL();
  updateContours(is_new.results);

  // Lua geometry belongs to the cue, not the camera: applied at the next draw, frame or not.
  m_scene->applyLuaGeometry();

  // From here on a frame is rendered every loop from the last good data, so the display stays
  // smooth when the camera stutters.

  // m_draw_black skips the scene only; the GUI below is always drawn.
  const bool scene_drawn = !m_draw_black && m_scene;
  if (scene_drawn)
  {
    // Flow is fed from the camera frame itself, so /video/enable does not affect it.
    if (is_new.camera_frame)
    {
      const std::chrono::duration<double> seconds = m_cv->analysisFrameTime().time_since_epoch();
      m_scene->newCameraFrame(m_cv->analysisFrame(), seconds.count());
    }

    // The CV textures: a new set (made with the analysis frame) is uploaded once; what the enabled
    // layers and fills name is what the camera thread makes next. Not gated by /video/enable.
    const CvTexSet &textures = m_cv->displayTextures();
    if (textures.time != m_last_tex_time)
    {
      m_scene->setCvTextures(textures.textures);
      m_last_tex_time = textures.time;
    }
    m_cv->setTexturesInUse(m_scene->cvTexturesInUse());

    uploadCameraTextures();

    const double now = glfwGetTime();
    const float dt = m_last_draw_time < 0.0 ? 0.0f : static_cast<float>(now - m_last_draw_time);
    m_last_draw_time = now;

    m_scene->render(dt);
    Utility_FFI::setCameraToScreen(m_scene->analysisToScreen().value_or(Transform2D{}));
  }

  m_recorder->update(scene_drawn ? &m_scene->screen() : nullptr, glfwGetTime());
  m_present_picture = scene_drawn;

  // The GUI frame is built here and drawn by drawAll, on view 0.
  int window_w = 0, window_h = 0;
  glfwGetWindowSize(context.getWindow(), &window_w, &window_h);
  m_gui.setCameraToWindow(
      (m_scene ? m_scene->analysisToScreen().value_or(Transform2D{}) : Transform2D{})
          .then(screenToWindow(m_views->views().front().region, m_screen_size,
                               glm::vec2(window_w, window_h), m_views->views().front().flip)
                    .value_or(Transform2D{}))
          .matrix());
  m_gui.update(m_inspector_bundle.front(), is_new.inspector_bundle);
  m_gui.beginFrame();
  m_gui.setRecordedSeconds(m_recorder->recordedSeconds());
  if (m_show_runner)
    m_gui.setCueList(m_show_runner->cueList());
  m_gui.drawInspector(m_inspector_bundle.front());
  m_gui.buildFrame();
  if (auto pick = m_gui.takeCuePick(); pick && m_show_runner)
  {
    MapOSC b;
    if (pick->number > 0)
      b.addMessage("/cue", pick->number);
    else
      b.addMessage("/cue", pick->name);
    m_show_runner->oscToLua(b);
  }
  m_gui.buildAnalysis(m_inspector_bundle.front()); // presented after swapAll

  // The other views' contexts read the screen's texture: a change to a shared object reaches
  // another context after a flush in the context that made it.
  glFlush();
}

// Moves what the camera and analysis threads produced into the front buffers the GL thread
// reads. Runs when a camera frame was accepted since the last draw.
LuaCoreProcess::IsNew LuaCoreProcess::frameToGL()
{
  IsNew is_new;
  is_new.camera_frame = m_cv->swapFrameBuffers(); // takes m_frame_lock itself
  is_new.results = m_analysis_results.update();
  is_new.inspector_bundle = m_inspector_bundle.update();
  if (is_new.camera_frame)
  {
    m_analysis_frame_pending = true;
    const cv::UMat &frame = m_cv->analysisFrame();
    if (m_scene)
      m_scene->setAnalysisCamera(m_cv->analysisFrameCamera(), glm::ivec2(frame.cols, frame.rows));
  }
  return is_new;
}

// Geometry a deselected processor made (or none yet: change count 0) is not drawn. Other CV
// parameter and cue changes keep it: they tune the running processor. Every draw; does nothing
// unless there are new results or the shown contours became outdated.
void LuaCoreProcess::updateContours(bool new_results)
{
  const bool outdated = m_cv->processorChanged(m_analysis_results.front().data);
  if (!new_results && outdated == m_contours_outdated)
    return;
  m_contours_outdated = outdated;
  if (outdated)
  {
    m_scene->clearDynamic();
    m_scene->uploadAllDynamic();
  }
  else
    m_scene->updateFromAnalysis(m_analysis_results.front(), m_cv->resizeFactor());
}

// Uploads the analysis frame once per new frame, and each in-use camera's newest frame once.
// /video/enable only gates the analysis frame: off freezes `camera` for every reader (a swap that
// happens while it is off is uploaded when it comes back on). The analysis frame needs no lock: it
// is the front buffer, which only the GL thread touches.
void LuaCoreProcess::uploadCameraTextures()
{
  if (m_draw_frame && m_analysis_frame_pending)
  {
    const cv::UMat &analysis_frame = m_cv->analysisFrame();
    if (!analysis_frame.empty())
    {
      m_scene->setAnalysisFrame(analysis_frame.getMat(cv::ACCESS_READ));
      m_analysis_frame_pending = false;
    }
  }

  // Publish what is in use, then copy each in-use frame's header and count under the lock and
  // upload outside it.
  const std::set<int> inUse = m_scene->camerasInUse();
  for (size_t id = 0; id < m_camera_uploaded.size(); ++id)
  {
    cv::UMat frame;
    uint64_t count = 0;
    {
      std::lock_guard<std::mutex> lock(m_camera_frames_lock);
      m_camera_in_use[id] = inUse.count(int(id)) ? 1 : 0;
      if (m_camera_in_use[id])
      {
        frame = m_camera_frames[id].frame;
        count = m_camera_frames[id].count;
      }
    }
    if (inUse.count(int(id)))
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
void LuaCoreProcess::installKeyCallbacks(GLFWwindow *window)
{
  glfwSetWindowUserPointer(window, this);
  glfwSetKeyCallback(window, KeyCallback);
}

void LuaCoreProcess::installInputCallbacks()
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

  // With the cue-nav list CueRunner prints, the complete set of keys a cue never sees.
  std::string claimed;
  for (const auto &sc : kAppShortcuts)
  {
    if (!claimed.empty())
      claimed += ", ";
    claimed += sc.label;
  }
  // Not a key event: GLFW's macOS menu turns Cmd+Q into a window-close request. (Cmd+Esc never
  // reaches the key callback on macOS, so it cannot be a shortcut.)
  claimed += ", cmd+q=quit";
  std::cout << "\033[1;32mKeyboard reserved by the window: " << claimed << "\033[0m" << std::endl;
}

void LuaCoreProcess::KeyCallback(GLFWwindow *window, int key, int scancode, int action,
                                       int mods)
{
  auto *app = static_cast<LuaCoreProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onKey(window, key, scancode, action, mods);
  }
}

void LuaCoreProcess::MouseButtonCallback(GLFWwindow *window, int button, int action, int mods)
{
  auto *app = static_cast<LuaCoreProcess *>(glfwGetWindowUserPointer(window));
  if (app)
  {
    app->onMouseButton(window, button, action, mods);
  }
}

void LuaCoreProcess::CursorPosCallback(GLFWwindow *window, double xpos, double ypos)
{
  auto *app = static_cast<LuaCoreProcess *>(glfwGetWindowUserPointer(window));
  if (!app)
    return;

  // Store only -- no Lua call. This fires faster than the frame rate during a
  // drag, and cues read it when they tick (see Utility_FFI::setMousePosition).
  double nx = 0.0, ny = 0.0;
  app->normalizedCursor(window, xpos, ypos, nx, ny);
  Utility_FFI::setMousePosition(nx, ny);
}

void LuaCoreProcess::normalizedCursor(GLFWwindow *window, double px, double py, double &nx,
                                            double &ny)
{
  int w = 0, h = 0;
  glfwGetWindowSize(window, &w, &h);
  const Views::View *view = m_views->viewOf(window);
  const glm::vec4 region = view ? view->region : glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
  const Flip flip = view ? view->flip : Flip::None;
  // Read per call rather than cached: fullscreen toggling (F/W below) resizes
  // the window, and a stale size would quietly skew every subsequent position.
  const auto toWindow = screenToWindow(region, m_screen_size, glm::vec2(w, h), flip);
  const glm::dvec2 n = toWindow ? glm::dvec2(toWindow->inverse().apply(glm::vec2(px, py)))
                                : glm::dvec2(0.0);
  nx = n.x;
  ny = n.y;
}

bool LuaCoreProcess::isAppShortcut(int key, int mods) const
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

bool LuaCoreProcess::handleAppShortcut(GLFWwindow *window, int key, int mods)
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

void LuaCoreProcess::onKey(GLFWwindow *window, int key, int scancode, int action, int mods)
{
  // Auto-repeat is not trigger data: holding a key would flood the cue with presses no finger
  // made.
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

void LuaCoreProcess::onMouseButton(GLFWwindow *window, int button, int action, int mods)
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

// Writes the analysis frame (the front buffer, GL thread only), whatever camera_id says.
void LuaCoreProcess::captureFrame(int camera_id, const std::string &filename)
{
  const cv::UMat &analysis_frame = m_cv->analysisFrame();
  if (!analysis_frame.empty())
  {
    cv::imwrite(filename, analysis_frame.getMat(cv::ACCESS_READ));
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

// Once a cue's start has been applied (m_cueStartApplied), every value as it stands is the
// baseline the `-- was` marks compare against.
void LuaCoreProcess::updateSettingsBaseline()
{
  if (!m_cueStartApplied.exchange(false, std::memory_order_acquire))
    return;

  m_baseline = cue_app::valuesOf(cue_app::captureSettings(m_params));
  m_hasBaseline = true;

  const int cue = m_show_runner->currentCue();
  const std::string name = m_show_runner->currentCueName();
  if (cue >= 1)
    m_baselineLabel = "cue " + std::to_string(cue) + (name.empty() ? "" : " (" + name + ")");
  else
    m_baselineLabel = "cue " + (name.empty() ? std::to_string(cue) : name);
  m_baselineLabel += ", taken " + localClock();
}

std::string LuaCoreProcess::baselineLine() const
{
  return m_hasBaseline ? "-- changes marked against: " + m_baselineLabel + "\n"
                       : std::string("-- no baseline yet\n");
}

std::string LuaCoreProcess::settingsReport()
{
  std::string out = "-- vim: ft=lua\n";
  out += baselineLine();
  out += cue_app::formatSettingsBlock(cue_app::captureSettings(m_params),
                                      m_hasBaseline ? &m_baseline : nullptr);
  return out;
}

// Written beside the target and renamed over it, so a crash mid-write leaves the previous file.
bool LuaCoreProcess::writeSettingsLog(const std::string &text, std::string *error)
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

void LuaCoreProcess::autosaveSettingsLog()
{
  if (!m_autosaveOn || !m_paramsReady)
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

void LuaCoreProcess::printSettings()
{
  if (!m_paramsReady)
    return;

  // What a cue has to send: the console shows it under the baseline line, the clipboard alone.
  const std::string text = cue_app::formatCueSettings(
      m_params, m_hasBaseline ? &m_baseline : nullptr,
      [this](const cue_app::SettingValues &now, const cue_app::SettingValues &start,
             const cue_app::SettingValues *was)
      { return m_show_runner->patchCode(now, start, was); });
  std::cout << baselineLine() << text << std::flush;
  glfwSetClipboardString(context.getWindow(), text.c_str());

  // The log keeps the full list.
  std::string error;
  if (writeSettingsLog(settingsReport(), &error))
    std::cout << "[settings] copied to clipboard, logged to " << m_settingsLogPath << std::endl;
  else
    std::cerr << "\033[1;31m[settings] log write failed: " << error << "\033[0m" << std::endl;
}
