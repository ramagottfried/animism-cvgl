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

using json = nlohmann::json;

using namespace std;
// --- Public API Implementation ---

bool cvgl_lua_MainProcess::init(const std::string& configPath)
{
    if (!loadConfiguration(configPath)) return false;
    if (!setupCameraProviders()) return false;

    m_renderer = std::make_unique<cvglRenderer>();

    if (!m_renderer->init(m_shader_dir_path)) return false;

    // You could load custom shaders for MainProcess here and register them:
    // auto my_fx = std::make_unique<cvglShader>(...);
    // m_renderer->registerShader("my_fx", std::move(my_fx));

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

void cvgl_lua_MainProcess::close()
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

    // Read the default_cue from the config and pass it to the constructor.
    // We use .value() to safely provide a default of 0 if the key doesn't exist.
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
            #endif
        } else if (type == "cv") {
            m_camera_providers.push_back(std::make_shared<cvglCVCamera>(cam_config["id"]));
            m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
        } else if (type == "movie") {
            auto player = std::make_shared<cvglVideoPlayer>();
            if (player->loadFile(cam_config["path"])) {
                m_camera_providers.push_back(player);
                m_camera_flip_map[camera_instance_id] = cam_config.value("flip", 0);
            }
        }
        camera_instance_id++;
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

/*int cvgl_lua_MainProcess::loadShaders()
{
    std::string shader_path = "./shaders/";
    // FIX: We only need one shader that can sample a texture.
    if (!m_screen_shader.loadShaderFiles(shader_path + "vertex.vs", shader_path + "crop_fragment.fs")) {
        std::cerr << "Failed to load screen shader" << std::endl;
        return 0;
    }

    m_line_shader.loadShaderFiles("shaders/line/thick_line.vs", "shaders/line/thick_line.fs", "shaders/line/thick_line.gs");

    m_screen_shader.use();
    m_screen_shader.setInt("framebuffer_tex", 0); // Use texture unit 0
    setVignette(0.5, 0.5, 1); // Set a default vignette
    m_screen_shader.setVec4("vignette_xyr_aspect", m_vignette_xyr_aspect);
    m_screen_shader.setFloat("vignette_fadeSize", m_vignette_fadeSize);
    m_screen_shader.setVec2("drawRange_y", m_drawRange_y);
    m_screen_shader.setVec2("drawRange_x", m_drawRange_x);

    return 1;
}
*/

void cvgl_lua_MainProcess::initObjs()
{

    // --- Register Drawables with explicit draw order ---
    // name, style, color, enabled, is_static, draw_order

    // Background
    m_renderer->registerDrawable("frame", DrawingStyle::FILLED, {1,1,1,1}, true, true, 0);

    // Mid-ground overlays
    m_renderer->registerDrawable("auto_contour", DrawingStyle::FILLED, {0.25, 0.5, 1.0, 0.125}, false, false, 5);

    // Foreground overlays
    m_renderer->registerDrawable("auto_hull",    DrawingStyle::LINE,   {1.0, 0.0, 1.0, 1.0},   true, false, 10);
    m_renderer->registerDrawable("auto_minrect", DrawingStyle::LINE,   {1.0, 1.0, 1.0, 0.9},   true, false, 11);

    m_renderer->registerDrawable("lua_shape", DrawingStyle::LINE, {1.0, 1.0, 0.0, 1.0}, true, false, 15);
    m_renderer->registerDrawable("lua_bezier", DrawingStyle::LINE, {0.0, 1.0, 1.0, 1.0}, true, false, 16);

    // Top-most elements
    m_renderer->registerDrawable("defects", DrawingStyle::FILLED, {1.0, 1.0, 0.0, 0.5},   false, false, 20);

    objects_initialized = true;
    context.clearColor(0, 0, 0, 1);
    std::cout << "Renderer and objects initialized." << std::endl;
}

void cvgl_lua_MainProcess::analysisToGL(const AnalysisData &analysis)
{
    // Only clear the dynamic geometry.
    m_renderer->clearDynamic();

    // Dispatch analysis data to the renderer to build the dynamic geometry
    for (size_t i = 0; i < analysis.contour_idx.size(); ++i)
    {
        m_renderer->update("auto_hull", analysis.hullP_vec[i], analysis.halfW, analysis.halfH, m_resize, context.getAspectRatio(), true);        cv::Point2f rectPts[4];
        analysis.minRect_vec[i].points(rectPts);
        std::vector<cv::Point2f> rectVec(rectPts, rectPts + 4);
        m_renderer->update("auto_minrect", rectVec, analysis.halfW, analysis.halfH, m_resize, context.getAspectRatio(), true);
        m_renderer->update("auto_contour", analysis.hullP_vec[i], analysis.halfW, analysis.halfH, m_resize, context.getAspectRatio(), true);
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
        cv::UMat processed_frame;
        frame.copyTo(processed_frame);

        if (m_camera_flip_map.count(camera_id) && m_camera_flip_map[camera_id] != 0) {
            cv::flip(frame, processed_frame, m_camera_flip_map[camera_id]);
        }

        cvglCV::setFrame(processed_frame);
        m_new_frame = true;

        if (m_contour_analysis) {
            //cout << " preprocessing mode " << m_use_preprocess << endl;

            cvglCV::preprocess();
            m_data = cvglCV::analyzeContour();

            /*
            if(m_data.ncontours > 0)
            {
                cout << "Contours found: " << m_data.ncontours << endl;
            }
            */
            processAnalysis(m_data);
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
void cvgl_lua_MainProcess::processAnalysis(const AnalysisData& data)
{
    MapOSC output_bundle;
    // 1. Create the vector to hold our commands.
    std::vector<DrawCommand> draw_commands;

    {
        std::unique_lock<std::mutex> lock(m_osc_lock);
        // 2. Call the NEW processFrame overload, passing the vector to be filled.
        m_show_runner->processFrame(const_cast<AnalysisData&>(data), output_bundle, draw_commands);
    }

    // Send OSC bundles as before
    cvglUDPServer::sendBundle(output_bundle);
    //cvglUDPServer::sendBundle(dataToMap(data));

    // --- Safely hand off the results to the main rendering thread ---
    {
        std::unique_lock<std::mutex> lock(m_gl_lock);
        m_draw_commands = std::move(draw_commands); // Efficiently move the commands
        m_last_data = data;                               // Copy the latest analysis data
        m_new_analysis_data = true;                       // Signal that new data is ready
    }

}
void cvgl_lua_MainProcess::processCommands()
{
    // This block is moved directly from the draw() method.
    // Its only job is to update the renderer's state based on new data.

    // 1. Update the C++ defined geometry using the latest analysis data.
    analysisToGL(m_last_data);

    // 2. Execute the drawing commands returned from Lua.
    for (const auto& cmd : m_draw_commands)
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

        // --- Property Setters ---
        if (cmd.enabled) m_renderer->setEnabled(cmd.name, *cmd.enabled);
        if (cmd.color) m_renderer->setColor(cmd.name, *cmd.color);
        if (cmd.width) m_renderer->setLineWidth(cmd.name, *cmd.width);
        if (cmd.style) m_renderer->setStyle(cmd.name, *cmd.style);

        // --- Command Handlers ---
        if (cmd.command == "draw_line" && cmd.points) {
            bool is_closed = cmd.closed.value_or(false);
            std::vector<cv::Point2f> ndc_points;
            ndc_points.reserve(cmd.points->size());
            for (const auto& p : *cmd.points) {
                float ndc_x = p.x * 2.f - 1.f;
                // This formula inverts the Y-axis, making y=0 the bottom of the screen.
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

    // 3. Reset the flag.
    m_new_analysis_data = false;
}

void cvgl_lua_MainProcess::draw()
{
    if (!m_new_frame.load()) return;

    std::unique_lock<std::mutex> lock(m_gl_lock);
    if (!context.isActive() || !objects_initialized || cvglCV::getFrame().empty()) return;

    // If new data is available, process it now.
    if (m_new_analysis_data.load())
    {
        processCommands(); // Call the new helper function
    }

    context.bindDefaultFramebuffer();
    context.clear();

    if (m_draw_black) {
        context.drawAndPoll();
        m_new_frame = false;
        return;
    }

    if (m_draw_frame) {
        // 1. Update the renderer's "frame" texture.
        m_renderer->setTexture("frame", cvglCV::getFrame().getMat(cv::ACCESS_READ));

        // 2. Get the screen shader and set high-level uniforms.
        if (auto* screen_shader = m_renderer->getShader("screen"))
        {
            screen_shader->use();
            screen_shader->setFloat("contrast", m_contrast);
            screen_shader->setFloat("brightness", m_brightness);
            screen_shader->setFloat("saturation", m_saturation);
            screen_shader->setFloat("gamma", m_gamma);
            screen_shader->setVec4("vignette_xyr_aspect", m_vignette_xyr_aspect);
            screen_shader->setFloat("vignette_fadeSize", m_vignette_fadeSize);
            screen_shader->setVec2("drawRange_y", m_drawRange_y);
            screen_shader->setVec2("drawRange_x", m_drawRange_x);
        }

        // 3. Tell the renderer to draw everything.
        m_renderer->draw(context.getTransform(), context.getWindowHeight());
    }

    context.drawAndPoll();
    m_new_frame = false;
}

// --- Parameter & State Management ---

void cvgl_lua_MainProcess::setMainParams(MapOSC& b)
{
    for (const auto& [addr, val] : b.getMap())
    {
        if (addr == "/video/enable") m_draw_frame = val.getInt() > 0;
        else if (addr == "/analysis/resize") m_resize = val.getFloat();
        else if (addr == "/video/black") m_draw_black = val.getInt() > 0;
        else if (addr == "/use/camera") useCameraID(val.getInt());
        else if (addr == "/brightness") m_brightness = val.getFloat();
        else if (addr == "/contrast") m_contrast = val.getFloat();
        else if (addr == "/saturation") m_saturation = val.getFloat();
        else if (addr == "/gamma") m_gamma = val.getFloat();
        else if (addr == "/vignette/xyr") setVignette(val.get<float>(0), val.get<float>(1), val.get<float>(2));
        else if (addr == "/vignette/fadeSize") m_vignette_fadeSize = val.getFloat();
        else if (addr == "/camera/cutoff") {
            if (val.size() == 2) {
                m_drawRange_y.x = val.get<float>(0);
                m_drawRange_y.y = val.get<float>(1);
            }
        }
        // --- Renderer-based parameter handling ---
        else if (addr == "/contour/enable") { m_renderer->setEnabled("auto_contour", val.getInt() > 0); }
        else if (addr == "/contour/color") { m_renderer->setColor("auto_contour", cvgl::getRGBA(const_cast<OSCAtomVector &>(val))); }

        else if (addr == "/hull/enable") { m_renderer->setEnabled("auto_hull", val.getInt() > 0); }
        else if (addr == "/hull/color") { m_renderer->setColor("auto_hull", cvgl::getRGBA(const_cast<OSCAtomVector &>(val))); }
        else if (addr == "/hull/width") { m_renderer->setLineWidth("auto_hull", val.getFloat()); }

        else if (addr == "/minrect/enable") { m_renderer->setEnabled("auto_minrect", val.getInt() > 0); }
        else if (addr == "/minrect/color") { m_renderer->setColor("auto_minrect", cvgl::getRGBA(const_cast<OSCAtomVector &>(val))); }
        else if (addr == "/minrect/width") { m_renderer->setLineWidth("auto_minrect", val.getFloat()); }

        else if (addr == "/defects/enable") { m_renderer->setEnabled("auto_defects", val.getInt() > 0); }
        else if (addr == "/defects/color") { m_renderer->setColor("auto_defects", cvgl::getRGBA(const_cast<OSCAtomVector &>(val))); }
    }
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
        m_vignette_xyr_aspect = glm::vec4(1.f - x, y / context.getAspectRatio(), r / context.getAspectRatio(), context.getAspectRatio() );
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
    // Add any other data points you need to send via OSC
    return osc;
}
