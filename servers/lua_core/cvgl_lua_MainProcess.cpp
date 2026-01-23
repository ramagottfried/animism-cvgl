// in servers/lua_core/cvgl_lua_MainProcess.cpp

#include "cvgl_lua_MainProcess.hpp"
#include "json.hpp"

// Core CVGL includes
#include "IControllable.hpp"
#include "cvglHelperFunctions.hpp"
#include "cvglObject.hpp"
#include "cvglScene.hpp"
#include "cvglTexture.hpp"

// Camera provider headers
#include "cvglCVCamera.hpp"

#ifdef WITH_BLACKMAGIC
#include "cvglDeckLinkCamera.hpp"
#endif

#include "cvglVideoPlayer.hpp"

#include "SuperColliderManager_FFI.h"

#include <algorithm>
#include <fstream>
#include <glm/gtx/string_cast.hpp>
#include <iostream>
#include <vector>
using json = nlohmann::json;

#include <filesystem>
namespace fs = std::filesystem;

using namespace std;
using namespace cvgl;
// --- Public API Implementation ---

bool cvgl_lua_MainProcess::init(const std::string &projectRoot, const std::string &configPath)
{
  m_project_root = projectRoot;
  if (!loadConfiguration(configPath))
    return false;
  if (!setupCameraProviders())
    return false;

  m_scene = std::make_unique<cvglScene>();
  if (!m_scene->init(m_shader_dir_path))
    return false;

  initMainParamHandlers();
  cvglUDPServer::start();

  // Send /notify to SuperCollider to register for notifications (like /n_end)
  std::vector<char> notifyBuf = m_sc_manager.createNotifyMessage(true);
  cvglUDPServer::sendRawBufferTo(notifyBuf.data(), notifyBuf.size(), m_sc_ip, m_sc_port);

  // ROBUST STARTUP: Clear Default Group (1) to remove zombie nodes from previous crashes
  std::vector<char> freeAllBuf = m_sc_manager.createGroupFreeAllMessage(1);
  cvglUDPServer::sendRawBufferTo(freeAllBuf.data(), freeAllBuf.size(), m_sc_ip, m_sc_port);

  return true;
}

void cvgl_lua_MainProcess::run()
{
  while (!context.shouldClose())
  {
    draw();
  }
}

void cvgl_lua_MainProcess::stop()
{
  // Send /notify 0 (bye) to deregister from SuperCollider
  // This prevents "too many users" errors on the server if we restart frequently
  std::vector<char> notifyBuf = m_sc_manager.createNotifyMessage(false);
  cvglUDPServer::sendRawBufferTo(notifyBuf.data(), notifyBuf.size(), m_sc_ip, m_sc_port);

  for (auto &cam : m_camera_providers)
  {
    if (cam)
      cam->stop();
  }
  cvglUDPServer::close();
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
      cam->stop();
  }
  m_camera_providers.clear();

  // 2. STOP THREAD POOL.
  // Now that no new frames are coming in, we can safely shutdown the
  // analysis thread pool. Any in-flight analysis tasks will finish.
  // They might try to call processMapping, which accesses m_show_runner.
  // m_show_runner is still alive here (destroyed after this body).

  if (m_thread_pool)
  {
    m_thread_pool.reset(); // Destructor joins threads
  }
  if (m_contour_thread_pool)
  {
    m_contour_thread_pool.reset();
  }
}

// --- Core Lifecycle & Setup Methods ---

bool cvgl_lua_MainProcess::loadConfiguration(const std::string &configPath)
{
  std::ifstream f(configPath);
  if (!f.is_open())
  {
    std::cerr << "FATAL: Could not open configuration file: " << configPath << std::endl;
    return false;
  }

  json config;
  try
  {
    config = json::parse(f);
  }
  catch (json::parse_error &e)
  {
    std::cerr << "FATAL: Failed to parse config file: " << e.what() << std::endl;
    return false;
  }

  cvglUDPServer::init(config["osc"]["receive_port"], config["osc"]["send_port"],
                      config["osc"]["send_ip"]);

  // SuperCollider Config
  if (config["osc"].contains("sc_port"))
    m_sc_port = config["osc"]["sc_port"];
  if (config["osc"].contains("sc_ip"))
    m_sc_ip = config["osc"]["sc_ip"];

  std::string cue_directory = config["lua"].value("cue_directory", "");
  int default_cue = config["lua"].value("default_cue", 0);
  m_shader_dir_path = config["paths"].value("shader_directory", "./shaders/");

  int clockRate = 0;
  if (config.contains("lua") && config["lua"].contains("clock_rate"))
  {
    clockRate = config["lua"]["clock_rate"];
  }

  std::vector<std::string> midiDevices;
  std::unordered_map<std::string, std::string> midiMappings;
  if (config.contains("ui") && config["ui"].contains("midi") && config["ui"]["midi"].is_object())
  {
    for (auto &[device, mapPath] : config["ui"]["midi"].items())
    {
      midiDevices.push_back(device);
      if (mapPath.is_string())
      {
        midiMappings[device] = mapPath.get<std::string>();
      }
    }
  }

  // Helper to rebase paths:
  // 1. Try relative to project root.
  // 2. If valid there, use it.
  // 3. Else, try relative to repo root (derived from project root ../..).
  // 4. Else, return original (relative to CWD/executable).
  auto rebase = [&](std::string p) -> std::string
  {
    if (p.empty() || m_project_root.empty())
      return p;

    // Handle wildcards for existence check by stripping them
    std::string check_path = p;
    bool has_wildcard = false;
    size_t wildcard_pos = p.find('?');
    if (wildcard_pos != std::string::npos)
    {
      has_wildcard = true;
      // Strip from the last slash before the wildcard
      size_t last_slash = p.rfind('/', wildcard_pos);
      if (last_slash != std::string::npos)
      {
        check_path = p.substr(0, last_slash);
      }
      else
      {
        check_path = "."; // Current dir
      }
    }

    fs::path path(p);
    fs::path check_fs_path(check_path);

    if (path.is_relative())
    {
      // 1. Try Project Root
      fs::path projected = fs::path(m_project_root) / path;
      fs::path projected_check = fs::path(m_project_root) / check_fs_path;

      if (fs::exists(projected_check))
      {
        return projected.string();
      }

      // Special case: if it involves 'cues', we likely WANT it to be projected
      // even if empty (new project)
      if (p.find("cues") != std::string::npos)
      {
        return projected.string();
      }

      // 2. Try Repo Root (Project Root / ../..)
      // proj/basic-test -> proj -> root
      fs::path proj_root_fs(m_project_root);
      if (proj_root_fs.has_parent_path() && proj_root_fs.parent_path().has_parent_path())
      {
        fs::path repo_root = proj_root_fs.parent_path().parent_path();
        fs::path global_path = repo_root / path;
        fs::path global_check = repo_root / check_fs_path;

        if (fs::exists(global_check))
        {
          return global_path.string();
        }
      }

      // Fallback: Try CWD parent (old logic) if repo root calc failed
      fs::path cwd = fs::current_path();
      fs::path repo_root_cwd = cwd.parent_path();
      fs::path global_path_cwd = repo_root_cwd / path;
      fs::path global_check_cwd = repo_root_cwd / check_fs_path;
      if (fs::exists(global_check_cwd))
      {
        return global_path_cwd.string();
      }
    }
    return p;
  };

  cue_directory = rebase(cue_directory);
  m_shader_dir_path = rebase(m_shader_dir_path); // Attempt to rebase, but fallback to local if
                                                 // missing in project

  // Get cue order file from config (optional, defaults to "set-cue-order")
  std::string cue_order_file;
  if (config["lua"].contains("cue_order_file"))
  {
    cue_order_file = config["lua"]["cue_order_file"].get<std::string>();
    // Remove .lua extension if present (require doesn't use it)
    if (cue_order_file.size() > 4 && cue_order_file.substr(cue_order_file.size() - 4) == ".lua")
    {
      cue_order_file = cue_order_file.substr(0, cue_order_file.size() - 4);
    }
  }

  std::vector<std::string> package_paths;
  if (config["lua"].contains("package_paths"))
  {
    for (const auto &el : config["lua"]["package_paths"])
    {
      // Package paths are tricky. We want to add BOTH the project version and
      // the system version? Or just rely on the rebase logic. Let's add the
      // project version if it makes sense, but keep the original too? Simpler:
      // Just resolve relative to project if we are in project mode? But
      // "lua-lib/?.lua" is standard library. Let's rely on fallback: if
      // `proj/lua-lib` doesn't exist, `rebase` returns `lua-lib` (cwd).
      package_paths.push_back(rebase(el.get<std::string>()));
    }
  }

  // Create the show runner
  // Create the show runner
  m_show_runner =
      std::make_unique<LuaShowRunner>(&m_sc_manager, package_paths, cue_directory, cue_order_file,
                                      default_cue, clockRate, midiDevices);

  // Wire up the OSC output from Timer Thread
  m_show_runner->setOSCSender(
      [this](MapOSC &bundle)
      {
        if (!bundle.getMap().empty())
        {
          // 1. Process outgoing SC messages locally (Timer thread)
          std::vector<char> scBuffer;
          if (m_sc_manager.processSCMessages(bundle, scBuffer) > 0)
          {
            // Send directly to SuperCollider
            cvglUDPServer::sendRawBufferTo(scBuffer.data(), scBuffer.size(), m_sc_ip, m_sc_port);
          }

          // 2. Send remaining messages to default output (GUI/Other)
          if (!bundle.getMap().empty())
          {
            cvglUDPServer::sendBundle(bundle);
          }
        }
      });

  // Wire up Janitor to Timer Thread (runs at clock rate, e.g., 1000Hz)
  // This ensures buffer cleanup happens periodically regardless of frame rate or analysis thread.
  // m_show_runner->setTickCallback([this]() { m_sc_manager.runJanitor(); });

  // Load MIDI mappings from Lua files
  for (const auto &[device, mapPath] : midiMappings)
  {
    std::string rebased = rebase(mapPath);
    std::cout << "Loading MIDI mapping for " << device << " from " << rebased << std::endl;
    m_show_runner->loadMidiMap(rebased);
  }

  // Load keyboard mapping from config
  if (config.contains("ui") && config["ui"].contains("keyboard"))
  {
    std::string keyboardMapPath = rebase(config["ui"]["keyboard"].get<std::string>());
    std::cout << "Loading keyboard mapping from " << keyboardMapPath << std::endl;
    m_show_runner->loadKeyboardMap(keyboardMapPath);
  }

  int camera_instance_id = 0;
  for (const auto &cam_config : config["cameras"])
  {
    std::string type = cam_config["type"];
    if (type == "decklink")
    {
#ifdef WITH_BLACKMAGIC
      m_camera_providers.push_back(std::make_shared<cvglDeckLinkCamera>(cam_config["id"]));
      m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
#else
      std::cout << "Warning: Decklink camera (index " << camera_instance_id << ") skipped (WITH_BLACKMAGIC not defined)." << std::endl;
      m_camera_providers.push_back(nullptr); // Placeholder to preserve ID alignment
#endif
      camera_instance_id++;
    }
    else if (type == "cv")
    {
      m_camera_providers.push_back(std::make_shared<cvglCVCamera>(cam_config["id"]));
      m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
      cout << "flip for cv cam " << m_camera_flip_map[camera_instance_id] << endl;
      camera_instance_id++;
    }
    else if (type == "movie")
    {
      auto player = std::make_shared<cvglVideoPlayer>();
      if (player->loadFile(cam_config["path"]))
      {
        m_camera_providers.push_back(player);
        m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
      }
      else
      {
        std::cerr << "Error: Failed to load movie " << cam_config["path"] << ". Inserting placeholder." << std::endl;
        m_camera_providers.push_back(nullptr);
      }
      camera_instance_id++;
    }
    else
    {
       std::cout << "Warning: Unknown camera type '" << type << "' at index " << camera_instance_id << ". Inserting placeholder." << std::endl;
       m_camera_providers.push_back(nullptr);
       camera_instance_id++;
    }
  }
  return true;
}

bool cvgl_lua_MainProcess::setupCameraProviders()
{
  bool window_is_setup = false;
  int camera_id_counter = 0;

  for (auto &cam : m_camera_providers)
  {
    if (cam && cam->hasCamera())
    {
      std::cout << "Found a valid camera source: " << cam->getTypeName() << " with instance id "
                << camera_id_counter << std::endl;
      cam->setProcessFrameCallback([this, id = camera_id_counter](cv::UMat &mat)
                                   { this->processFrame(mat, id); });

      if (!window_is_setup)
      {
        context.setupWindow(cam->getWidth(), cam->getHeight());
        m_use_camera_id = camera_id_counter;
        window_is_setup = true;
        glfwSetWindowUserPointer(context.getWindow(), this);
        glfwSetKeyCallback(context.getWindow(), KeyCallback);
      }
      cam->start();
    }
    camera_id_counter++;
  }

  if (!window_is_setup)
  {
    std::cout << "Warning: No camera sources found. Starting in Headless/Dummy "
                 "Window mode."
              << std::endl;
    context.setupWindow(1280, 720);
    window_is_setup = true;
    glfwSetWindowUserPointer(context.getWindow(), this);
    glfwSetKeyCallback(context.getWindow(), KeyCallback);
  }
  return true;
}

// --- Thread Callbacks & Processing ---

void cvgl_lua_MainProcess::processFrame(cv::UMat &frame, int camera_id)
{
  if (frame.empty() || !m_scene)
    return;

  if (camera_id == m_use_camera_id)
  {
    // 1. Prepare the video frame for display in a local variable (thread's
    // private space).
    cv::UMat processed_display_frame;
    if (m_camera_flip_map.count(camera_id) && m_camera_flip_map[camera_id] != 0)
    {
      cv::flip(frame, processed_display_frame, m_camera_flip_map[camera_id]);
    }
    else
    {
      // Use the frame directly to avoid a copy if no flip is needed.
      // UMat is a smart pointer, so this is cheap.
      processed_display_frame = frame;
    }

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

    // 4. Create the analysis snapshot from this local data.
    cv::UMat threshold_snapshot = cvglCV::preprocess(processed_display_frame);

    // 3. Perform the single, fast, synchronized handoff to the CV back buffer.
    {
      std::unique_lock<std::mutex> lock(m_frame_lock); // Accessing protected member from cvglCV
      m_frame_back = processed_display_frame;
    }

    // 4. Signal other threads and launch analysis. This happens after the lock
    // is released.
    cvglCV::signalFrameReady();
    m_new_frame = true;

    if (m_contour_analysis)
    {
      m_thread_pool->enqueue(
          [this, img = std::move(threshold_snapshot), ts = frame_timestamp]() mutable
          { cvglCV::analyzeContour(std::move(img), ts); });
    }
  }
}

void cvgl_lua_MainProcess::receivedBundle(MapOSC &b)
{
  std::unique_lock<std::mutex> lock(m_osc_lock);

  // 1. Process System Parameters immediately (e.g. /thresh, /size/min)
  // This allows direct control even if Lua logic doesn't explicitly pass them through.
  setMainParams(b);

  // 2. Inspect input for SuperCollider notifications
  m_sc_manager.processInputBundle(b);

  // 3. Pass to Lua logic
  m_show_runner->processOSC(b);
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

  results_for_gl.hull_verts.reserve(data.contour_idx.size());

  for (size_t i = 0; i < data.contour_idx.size(); ++i)
  {
    const cv::Mat &hull_mat = data.hullP_vec[i];
    std::vector<cv::Point2f> hull_points;
    hull_points.reserve(hull_mat.total());
    for (int j = 0; j < hull_mat.total(); ++j)
    {
      hull_points.push_back(hull_mat.at<cv::Point2f>(j));
    }
    results_for_gl.hull_verts.push_back(std::move(hull_points));

    cv::Point2f rectPts[4];
    data.minRect_vec[i].points(rectPts); // minRect is already Point2f
    results_for_gl.minrect_verts.emplace_back(rectPts, rectPts + 4);

    results_for_gl.contour_verts.push_back(data.contours[data.contour_idx[i]]);
  }

  results_for_gl.data = data; // This is a shallow copy of the shared_ptr's data

  // Handoff to the main thread's back buffer
  {
    // Lock ONLY for the duration of the move operation.
    std::unique_lock<std::mutex> lock(m_analysis_lock);
    m_analysis_results_back = std::move(results_for_gl);
  }

  m_new_analysis_ready_to_swap = true;
}

void cvgl_lua_MainProcess::processMapping(AnalysisData data)
{
  MapOSC output_bundle;

  {
    std::unique_lock<std::mutex> lock(m_osc_lock);
    // ShowRunner calls Lua cue
    m_show_runner->processFrame(const_cast<AnalysisData &>(data), output_bundle);
  }

  // --- OSC Routing for SuperCollider ---

  // 1. Run Janitor to cleanup expired nodes/buffers
  m_sc_manager.runJanitor();

  // 2. Process outgoing messages
  std::vector<char> scBuffer;
  if (m_sc_manager.processSCMessages(output_bundle, scBuffer) > 0)
  {
    // Send to configured SuperCollider port
    // std::cout << "Sending SC Bundle (" << scBuffer.size() << " bytes) to " << m_sc_ip << ":" <<
    // m_sc_port << std::endl;
    cvglUDPServer::sendRawBufferTo(scBuffer.data(), scBuffer.size(), m_sc_ip, m_sc_port);
  }

  setMainParams(output_bundle);
  cvglUDPServer::sendBundle(output_bundle);
}
/*
void cvgl_lua_MainProcess::processCommands(const AnalysisResults& results, const
std::vector<DrawCommand>& commands)
{
    // 2. Execute the drawing commands returned from Lua.
    for (const auto& cmd : commands)
    {
        if (cmd.command == "register_drawable") {
            m_renderer->registerDrawable(
                cmd.name,
                cmd.style.value_or(DrawingStyle::LINE),
                cmd.color.value_or(std::vector<float>{1.f, 1.f, 1.f, 1.f}),
                cmd.enabled.value_or(true),
                cmd.is_static.value_or(false),
                cmd.order.value_or(15)
            );
            continue;
        }

        if (cmd.enabled) m_renderer->setEnabled(cmd.name, *cmd.enabled);
        if (cmd.color) m_renderer->setColor(cmd.name, *cmd.color);
        if (cmd.width) m_renderer->setLineWidth(cmd.name, *cmd.width);
        if (cmd.style) m_renderer->setStyle(cmd.name, *cmd.style);

        if (cmd.command == "draw_line" && cmd.points) {
            bool is_closed = cmd.closed.value_or(false);
            std::vector<cv::Point2f> ndc_points;
            ndc_points.reserve(cmd.points->size());
            for (const auto& p : *cmd.points) {
                float ndc_x = p.x * 2.f - 1.f;
                float ndc_y = p.y * 2.f - 1.f;
                ndc_points.emplace_back(ndc_x, ndc_y);
            }
            m_renderer->updateNormalized(cmd.name, ndc_points, is_closed);
        }
        else if (cmd.command == "draw_bezier" && cmd.points) {
            int resolution = cmd.resolution.value_or(32);
            m_renderer->updateWithBezier(cmd.name, *cmd.points, resolution);
        }
    }

    // 1. Update the C++ defined geometry using the latest analysis data.
    analysisToGL(results);

}
*/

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

  if (!context.isActive() || !m_scene)
  {
    // Still need to poll events even if not drawing.
    context.drawAndPoll();
    return;
  }

  context.bindDefaultFramebuffer();
  context.clear();

  if (m_draw_black)
  {
    context.drawAndPoll();
    m_new_frame = false;
    return;
  }

  if (m_draw_frame)
  {
    // --- NO LOCK NEEDED FOR TEXTURE UPDATE ---
    // We are reading from the front buffer, which is now local to this thread.
    const cv::UMat &display_frame = cvglCV::getDisplayFrame();
    if (!display_frame.empty())
    {
      m_scene->setTexture(cvglScene::object::Frame, display_frame.getMat(cv::ACCESS_READ));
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
        cv::UMat display_output;
        cvglCV::getDisplayOutput(display_output);
        if (!display_output.empty())
        {
          m_scene->setTexture(cvglScene::object::Mask, display_output.getMat(cv::ACCESS_READ));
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

    m_scene->render(context.getTransform(), context.getAspectRatio(), context.getWindowHeight());
  }

  context.drawAndPoll();
  // m_new_frame = false;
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
      // If found, call the associated lambda function.
      it->second(val);
    }
  }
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

  controllables.push_back(this); // For CV params, since MainProcess inherits cvglCV

  // Discover all parameters from all subsystems and collect them.
  for (auto *controllable : controllables)
  {
    auto params = controllable->getParameters();
    all_params.insert(all_params.end(), params.begin(), params.end());
  }

  // Add handlers that are specific to MainProcess itself.
  all_params.push_back({"/video/enable", "Enable/disable video frame rendering.",
                        [this](const auto &v) { m_draw_frame = v.getInt() > 0; }});
  all_params.push_back({"/analysis/resize", "Set the CV analysis resize factor.",
                        [this](const auto &v) { m_resize = v.getFloat(); }});
  all_params.push_back({"/resize_scale", "Alias for /analysis/resize.",
                        [this](const auto &v) { m_resize = v.getFloat(); }});
  all_params.push_back({"/video/black", "Render a black screen.",
                        [this](const auto &v) { m_draw_black = v.getInt() > 0; }});
  all_params.push_back({"/use/camera", "Switch to a different camera source by ID.",
                        [this](const auto &v) { useCameraID(v.getInt()); }});
  all_params.push_back({"/video/movie/frame", "Set frame number for the active video player.",
                        [this](const auto &v) {
                          int cam_id = m_use_camera_id.load();
                          if (cam_id >= 0 && static_cast<size_t>(cam_id) < m_camera_providers.size()) {
                            if (auto player = std::dynamic_pointer_cast<cvglVideoPlayer>(
                                    m_camera_providers[cam_id])) {
                              int frame = std::max(0, v.getInt());
                              player->setFrame(static_cast<size_t>(frame));
                            }
                          }
                        }});

  // Now, build the fast lookup map for the dispatcher from the collected
  // parameters.
  for (const auto &p : all_params)
  {
    m_param_handlers[p.address] = p.setter;
  }

  // --- Automatic API Documentation (Example) ---
  std::cout << "--- Discovered OSC API ---" << std::endl;
  // Sort for a clean, alphabetical printout
  std::sort(all_params.begin(), all_params.end(),
            [](const Parameter &a, const Parameter &b) { return a.address < b.address; });
  for (const auto &p : all_params)
  {
    std::cout << p.address << "\t\t" << p.description << std::endl;
  }
  std::cout << "--------------------------" << std::endl;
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

void cvgl_lua_MainProcess::onKey(int key, int scancode, int action, int mods)
{
  if (action == GLFW_PRESS)
  {
    // First try configured keyboard shortcuts via LuaShowRunner
    if (m_show_runner && m_show_runner->processKeyPress(key, mods))
    {
      return; // Action was handled by configured shortcut
    }

    // Fall back to hardcoded shortcuts
    switch (key)
    {
    case GLFW_KEY_C:
      captureFrame(m_use_camera_id);
      break;
    case GLFW_KEY_F:
      context.enterFullScreen();
      break;
    case GLFW_KEY_W:
      context.exitFullScreen();
      break;
    case GLFW_KEY_ESCAPE:
      glfwSetWindowShouldClose(context.getWindow(), true);
      break;
    }
  }
}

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

MapOSC cvgl_lua_MainProcess::dataToMap(const AnalysisData &data)
{
  MapOSC osc;
  osc.addMessage("/count", data.ncontours);
  osc.addMessage("/ids", data.id);
  osc.addMessage("/center/x", data.center_x);
  osc.addMessage("/center/y", data.center_y);
  osc.addMessage("/size/x", data.size_x);
  osc.addMessage("/size/y", data.size_y);
  osc.addMessage("/centroid/x", data.centroid_x);
  osc.addMessage("/centroid/y", data.centroid_y);
  osc.addMessage("/angle", data.angle);
  osc.addMessage("/area", data.contour_area);
  osc.addMessage("/hull/area", data.hull_area);
  osc.addMessage("/parimeter", data.parimeter);
  osc.addMessage("/isconvex", data.convex);
  osc.addMessage("/parent", data.parent);
  osc.addMessage("/defect/count", data.defect_count);
  osc.addMessage("/hull/count", data.hull_count);
  return osc;
}
