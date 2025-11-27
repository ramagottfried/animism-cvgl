// in servers/lua_core/cvgl_lua_MainProcess.cpp

#include "cvgl_lua_MainProcess.hpp"
#include "json.hpp"

// Core CVGL includes
#include "cvglObject.hpp"
#include "cvglTexture.hpp"
#include "cvglHelperFunctions.hpp"

// Camera provider headers
#include "cvglCVCamera.hpp"
#include "cvglVideoPlayer.hpp"
#ifdef WITH_BLACKMAGIC
#include "cvglDeckLinkCamera.hpp"
#endif

#include <fstream>
#include <iostream>
#include <glm/gtx/string_cast.hpp>
#include "RendererTags.h"

using json = nlohmann::json;

using namespace std;
using namespace cvgl;
// --- Public API Implementation ---

bool cvgl_lua_MainProcess::init(const std::string& configPath)
{
    if (!loadConfiguration(configPath)) return false;
    if (!setupCameraProviders()) return false;

    initMainParamHandlers();
    initCVParamHandlers();

    m_renderer = std::make_unique<cvglRenderer>();

    if (!m_renderer->init(m_shader_dir_path)) return false;

    initObjs();
    cvglUDPServer::start();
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
    for (auto& cam : m_camera_providers)
    {
        if (cam) cam->stop();
    }
    cvglUDPServer::close();
}

// --- Core Lifecycle & Setup Methods ---

bool cvgl_lua_MainProcess::loadConfiguration(const std::string& configPath)
{
    std::ifstream f(configPath);
    if (!f.is_open()) {
        std::cerr << "FATAL: Could not open configuration file: " << configPath << std::endl;
        return false;
    }

    json config;
    try {
        config = json::parse(f);
    } catch (json::parse_error& e) {
        std::cerr << "FATAL: Failed to parse config file: " << e.what() << std::endl;
        return false;
    }

    cvglUDPServer::init(config["osc"]["receive_port"], config["osc"]["send_port"], config["osc"]["send_ip"]);

    std::string cue_directory = config["lua"].value("cue_directory", "");
    int default_cue = config["lua"].value("default_cue", 0);
    m_shader_dir_path = config["paths"].value("shader_directory", "./shaders/");

    m_show_runner = std::make_unique<LuaShowRunner>(
        config["lua"]["cue_manager_script"],
        config["lua"]["package_paths"],
        cue_directory,
        default_cue
    );

    int camera_instance_id = 0;
    for (const auto& cam_config : config["cameras"])
    {
        std::string type = cam_config["type"];
        if (type == "decklink") {
            #ifdef WITH_BLACKMAGIC
            m_camera_providers.push_back(std::make_shared<cvglDeckLinkCamera>(cam_config["id"]));
            m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
            camera_instance_id++;
            #endif
        } else if (type == "cv") {
            m_camera_providers.push_back(std::make_shared<cvglCVCamera>(cam_config["id"]));
            m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
            cout << "flip for cv cam " << m_camera_flip_map[camera_instance_id] << endl;
            camera_instance_id++;
        } else if (type == "movie") {
            auto player = std::make_shared<cvglVideoPlayer>();
            if (player->loadFile(cam_config["path"])) {
                m_camera_providers.push_back(player);
                m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
                // FIX: Only increment if the load was successful
                camera_instance_id++;
            }
        }
    }
    return true;
}

bool cvgl_lua_MainProcess::setupCameraProviders()
{
    bool window_is_setup = false;
    int camera_id_counter = 0;

    for (auto& cam : m_camera_providers)
    {
        if (cam && cam->hasCamera())
        {
            std::cout << "Found a valid camera source: " << cam->getTypeName() << " with instance id " << camera_id_counter << std::endl;
            cam->setProcessFrameCallback([this, id = camera_id_counter](cv::UMat& mat) {
                this->processFrame(mat, id);
            });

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

    if (!window_is_setup) {
        std::cerr << "Error: No valid camera or video sources found in config.json. Exiting." << std::endl;
        return false;
    }
    return true;
}

void cvgl_lua_MainProcess::initObjs()
{
    // Register Drawables with explicit draw order
    m_renderer->registerDrawable(tag::Frame, DrawingStyle::FILLED, {1,1,1,1}, true, true, 0, tag::Screen);
    m_renderer->registerDrawable(tag::TexturedContour, DrawingStyle::FILLED, {1,1,1,1}, false, false, 6, tag::Screen);
    m_renderer->registerDrawable(tag::AutoContour, DrawingStyle::FILLED, {0.25, 0.5, 1.0, 0.125}, false, false, 5);
    m_renderer->registerDrawable(tag::AutoHull, DrawingStyle::LINE, {1.0, 0.0, 1.0, 1.0}, true, false, 10, tag::LineExtrude);
    m_renderer->registerDrawable(tag::AutoMinRect, DrawingStyle::LINE,   {1.0, 1.0, 1.0, 0.9}, true, false, 11, tag::LineExtrude);
    m_renderer->registerDrawable(tag::LuaShape, DrawingStyle::LINE, {1.0, 1.0, 0.0, 1.0}, true, false, 15);
    m_renderer->registerDrawable(tag::LuaBezier, DrawingStyle::LINE, {0.0, 1.0, 1.0, 1.0}, true, false, 16);
    m_renderer->registerDrawable(tag::Defects, DrawingStyle::FILLED, {1.0, 1.0, 0.0, 0.5}, false, false, 20);

    objects_initialized = true;
    context.clearColor(0, 0, 0, 1);
    std::cout << "Renderer and objects initialized." << std::endl;
}

void cvgl_lua_MainProcess::analysisToGL(const AnalysisData &analysis)
{
    m_renderer->clearDynamic();

    for (size_t i = 0; i < analysis.contour_idx.size(); ++i)
    {
        // --- High-Quality Hull Rendering ---
        const cv::Mat& hull_mat = analysis.hullP_vec[i];
        std::vector<cv::Point2f> hull_points;
        hull_points.reserve(hull_mat.total());

        for(int j = 0; j < hull_mat.total(); ++j) {
            hull_points.push_back(hull_mat.at<cv::Point2f>(j));
        }

        m_renderer->update(tag::AutoHull, hull_points, analysis.halfW, analysis.halfH, m_resize, true);

        // --- Standard Rendering for Other Shapes ---
        cv::Point2f rectPts[4];
        analysis.minRect_vec[i].points(rectPts);
        std::vector<cv::Point2f> rectVec(rectPts, rectPts + 4);
        m_renderer->update(tag::AutoMinRect, rectVec, analysis.halfW, analysis.halfH, m_resize, true);
        m_renderer->update(tag::AutoContour, analysis.contours[i], analysis.halfW, analysis.halfH, m_resize, true);

        if (m_frames.count(1) && !m_frames[1].empty())
        {
            m_renderer->setTexture(tag::TexturedContour, m_frames[1].getMat(cv::ACCESS_READ));
            m_renderer->update(tag::TexturedContour, analysis.contours[i], analysis.halfW, analysis.halfH, m_resize, true);
            m_renderer->setEnabled(tag::TexturedContour, true);
        }
        else
        {
            m_renderer->setEnabled(tag::TexturedContour, false);
        }
    }

    if (analysis.contour_idx.empty())
    {
        m_renderer->setEnabled(tag::TexturedContour, false);
    }
}


// --- Thread Callbacks & Processing ---

void cvgl_lua_MainProcess::processFrame(cv::UMat& frame, int camera_id)
{
    if (frame.empty() || !objects_initialized) return;

    {
        std::unique_lock<std::mutex> lock(m_gl_lock);
        frame.copyTo(m_frames[camera_id]);
    }

    if (camera_id == m_use_camera_id)
    {
        // --- NO LOCKS NEEDED HERE ---
        // 1. Get a reference to the back buffer.
        cv::UMat& capture_frame = cvglCV::getCaptureFrame();

        // 2. Process the frame into the back buffer.
        if (m_camera_flip_map.count(camera_id) && m_camera_flip_map[camera_id] != 0)
        {
            cv::flip(frame, capture_frame, m_camera_flip_map[camera_id]);
        }
        else
        {
            frame.copyTo(capture_frame);
        }

        // --- FIX: The Correct, Synchronized Data Handoff ---

        // 1. Create a stable data snapshot on the camera thread.
        cv::UMat threshold_snapshot = cvglCV::preprocess();

        // 2. Signal that the video frame is ready for swapping.
        cvglCV::signalFrameReady();
        m_new_frame = true; // Wake up the GL thread.

        // 3. Launch the analysis, MOVING the snapshot into the background thread.
        if (m_contour_analysis)
        {
            if (!m_analysis_future.valid() || m_analysis_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                m_analysis_future = std::async(std::launch::async, [this, img = std::move(threshold_snapshot)]() mutable {
                    // The lambda now owns its own copy of the data.
                    cvglCV::analyzeContour(std::move(img));
                });
            }
        }
    }
}

void cvgl_lua_MainProcess::receivedBundle(MapOSC& b)
{
    std::unique_lock<std::mutex> lock(m_osc_lock);
    m_show_runner->processOSC(b);
    setMainParams(b);
    setCVParams(b);
}

void cvgl_lua_MainProcess::processAnalysis(AnalysisData data)
{
    MapOSC output_bundle;
    std::vector<DrawCommand> draw_commands;

    {
        std::unique_lock<std::mutex> lock(m_osc_lock);
        // NOTE: We have to cast away const here because the Lua wrapper wasn't written
        // with const-correctness in mind. This is a pre-existing issue.
        m_show_runner->processFrame(const_cast<AnalysisData&>(data), output_bundle, draw_commands);
    }


    setMainParams(output_bundle);
    setCVParams(output_bundle);
    cvglUDPServer::sendBundle(output_bundle);

    // --- NO LOCKS NEEDED HERE ---
    // 1. Move the received data directly into the back buffer. This is very fast.
    m_analysis_results_back.data = std::move(data);
    m_analysis_results_back.commands = std::move(draw_commands);

    // 2. Signal that the back buffer is ready for swapping (lock-free).
    m_new_analysis_ready_to_swap = true;
}

void cvgl_lua_MainProcess::processCommands(const AnalysisResults& results)
{
    // 1. Update the C++ defined geometry using the latest analysis data.
    analysisToGL(results.data);

    // 2. Execute the drawing commands returned from Lua.
    for (const auto& cmd : results.commands)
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
}

void cvgl_lua_MainProcess::draw()
{
    if (!m_new_frame.load()) return;

    // --- A SINGLE, BRIEF, LOCKED SWAP AT THE START OF THE FRAME ---
    {
        std::unique_lock<std::mutex> lock(m_gl_lock);

        // Swap video frame buffers
        cvglCV::swapFrameBuffers();

        // Swap analysis result buffers if new data is ready
        if (m_new_analysis_ready_to_swap.exchange(false)) {
            std::swap(m_analysis_results_front, m_analysis_results_back);
        }
    } // --- LOCK IS RELEASED. ALL THREADS ARE NOW FREE. ---

    // The GL thread now owns m_analysis_results_front and can process it without blocking anyone.
    processCommands(m_analysis_results_front);

    if (!context.isActive() || !objects_initialized) return;

    m_renderer->uploadAllDynamic();

    context.bindDefaultFramebuffer();
    context.clear();

    if (m_draw_black) {
        context.drawAndPoll();
        m_new_frame = false;
        return;
    }

    if (m_draw_frame) {
        // --- NO LOCK NEEDED FOR TEXTURE UPDATE ---
        // We are reading from the front buffer, which is now local to this thread.
        const cv::UMat& display_frame = cvglCV::getDisplayFrame();
        if (!display_frame.empty()) {
            m_renderer->setTexture("frame", display_frame.getMat(cv::ACCESS_READ));
        }

        if (auto* screen_shader = m_renderer->getShader("screen"))
        {
            screen_shader->use();
            screen_shader->setBool("is_video_frame", true);
            screen_shader->setFloat("contrast", m_contrast);
            screen_shader->setFloat("brightness", m_brightness);
            screen_shader->setFloat("saturation", m_saturation);
            screen_shader->setFloat("gamma", m_gamma);
            screen_shader->setVec4("vignette_xyr_aspect", m_vignette_xyr_aspect);
            screen_shader->setFloat("vignette_fadeSize", m_vignette_fadeSize);
            screen_shader->setVec2("drawRange_y", m_drawRange_y);
            screen_shader->setVec2("drawRange_x", m_drawRange_x);
        }

        m_renderer->draw(context.getTransform(), context.getAspectRatio(), context.getWindowHeight());
    }

    context.drawAndPoll();
    m_new_frame = false;
}

// --- Parameter & State Management ---

void cvgl_lua_MainProcess::setMainParams(MapOSC& b)
{
    for (const auto& [addr, val] : b.getMap())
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
    m_param_handlers["/video/enable"] = [this](const auto& v){ m_draw_frame = v.getInt() > 0; };
    m_param_handlers["/analysis/resize"] = [this](const auto& v){ m_resize = v.getFloat(); };
    m_param_handlers["/video/black"] = [this](const auto& v){ m_draw_black = v.getInt() > 0; };
    m_param_handlers["/use/camera"] = [this](const auto& v){ useCameraID(v.getInt()); };
    m_param_handlers["/brightness"] = [this](const auto& v){ m_brightness = v.getFloat(); };
    m_param_handlers["/contrast"] = [this](const auto& v){ m_contrast = v.getFloat(); };
    m_param_handlers["/saturation"] = [this](const auto& v){ m_saturation = v.getFloat(); };
    m_param_handlers["/gamma"] = [this](const auto& v){ m_gamma = v.getFloat(); };
    m_param_handlers["/vignette/xyr"] = [this](const auto& v){ setVignette(v.template get<float>(0), v.template get<float>(1), v.template get<float>(2)); };
    m_param_handlers["/vignette/fadeSize"] = [this](const auto& v){ m_vignette_fadeSize = v.getFloat(); };
    m_param_handlers["/camera/cutoff"] = [this](const auto& v){ if (v.size() == 2) { m_drawRange_y.x = v.template get<float>(0); m_drawRange_y.y = v.template get<float>(1); } };

    m_param_handlers["/contour/enable"] = [this](const auto& v){ m_renderer->setEnabled(tag::AutoContour, v.getInt() > 0); };
    m_param_handlers["/contour/color"] = [this](const auto& v){ m_renderer->setColor(tag::AutoContour, cvgl::getRGBA(const_cast<OSCAtomVector&>(v))); };
    m_param_handlers["/hull/enable"] = [this](const auto& v){ m_renderer->setEnabled(tag::AutoHull, v.getInt() > 0); };
    m_param_handlers["/hull/color"] = [this](const auto& v){ m_renderer->setColor(tag::AutoHull, cvgl::getRGBA(const_cast<OSCAtomVector&>(v))); };
    m_param_handlers["/hull/width"] = [this](const auto& v){ m_renderer->setLineWidth(tag::AutoHull, v.getFloat()); };
    m_param_handlers["/minrect/enable"] = [this](const auto& v){ m_renderer->setEnabled(tag::AutoMinRect, v.getInt() > 0); };
    m_param_handlers["/minrect/color"] = [this](const auto& v){ m_renderer->setColor(tag::AutoMinRect, cvgl::getRGBA(const_cast<OSCAtomVector&>(v))); };
    m_param_handlers["/minrect/width"] = [this](const auto& v){ m_renderer->setLineWidth(tag::AutoMinRect, v.getFloat()); };
    m_param_handlers["/defects/enable"] = [this](const auto& v){ m_renderer->setEnabled(tag::Defects, v.getInt() > 0); };
    m_param_handlers["/defects/color"] = [this](const auto& v){ m_renderer->setColor(tag::Defects, cvgl::getRGBA(const_cast<OSCAtomVector&>(v))); };
}

void cvgl_lua_MainProcess::KeyCallback(GLFWwindow* window, int key, int scancode, int action, int mods)
{
    auto* app = static_cast<cvgl_lua_MainProcess*>(glfwGetWindowUserPointer(window));
    if (app) {
        app->onKey(key, scancode, action, mods);
    }
}

void cvgl_lua_MainProcess::onKey(int key, int scancode, int action, int mods)
{
    if (action == GLFW_PRESS)
    {
        switch (key)
        {
            case GLFW_KEY_C: captureFrame(m_use_camera_id); break;
            case GLFW_KEY_F: context.enterFullScreen(); break;
            case GLFW_KEY_W: context.exitFullScreen(); break;
            case GLFW_KEY_ESCAPE: glfwSetWindowShouldClose(context.getWindow(), true); break;
        }
    }
}

void cvgl_lua_MainProcess::setVignette(float x, float y, float r)
{
    if( r > 0 )
    {
        m_vignette_xyr_aspect = glm::vec4(x, y / context.getAspectRatio(), r / context.getAspectRatio(), context.getAspectRatio() );
    }
}

void cvgl_lua_MainProcess::captureFrame( int camera_id, const std::string& filename )
{
    if(m_frames.count(camera_id))
    {
        cv::imwrite(filename, m_frames[camera_id]);
        std::cout << "Captured frame to " << filename << std::endl;
    }
}

MapOSC cvgl_lua_MainProcess::dataToMap(const AnalysisData& data)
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
