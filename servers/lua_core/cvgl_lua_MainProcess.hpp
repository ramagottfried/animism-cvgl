// in servers/lua_core/cvgl_lua_MainProcess.hpp

#pragma once

#include <future>
#include <memory>
#include <vector>
#include <string>
#include <unordered_map>

#include "cvglContext.hpp"
#include "cvglCV.hpp"
#include "cvglUDPServer.hpp"
#include "LuaShowRunner.h"
#include "MapOSC.hpp"
#include "cvglProfile.hpp"
#include "cvglShader.hpp"
#include "cvglRenderer.hpp"
#include "MapOSC.hpp"
#include "cvglScene.hpp"


// Forward-declare some classes to keep the header clean
class cvglCameraBase;

class cvgl_lua_MainProcess : public cvglCV, public cvglUDPServer
{
public:
    // --- Public API ---
    bool init(const std::string& configPath);
    void run();
    void stop();

    // GL context - public for main to access
    cvglContext context;

private:
    // --- Core Lifecycle & Setup Methods ---
    bool loadConfiguration(const std::string& configPath);
    bool setupCameraProviders();
    void initObjs();

    void draw();
    std::atomic<bool> m_has_received_first_frame = {false};

    // --- Input Handling (Event-driven) ---
    void onKey(int key, int scancode, int action, int mods);
    static void KeyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);

    // --- Thread Callbacks & Processing ---
    void processFrame(cv::UMat& frame, int camera_id);
    void receivedBundle(MapOSC& b) override;
    void processMapping(AnalysisData data) override;

    struct AnalysisResults {
        AnalysisData data;
        std::vector<std::vector<cv::Point2f>> hull_verts;
        std::vector<std::vector<cv::Point2f>> minrect_verts;
        std::vector<std::vector<cv::Point2f>> contour_verts;
    };

    AnalysisResults m_analysis_results_front; // For GL thread (Geometry)
    AnalysisResults m_analysis_results_back;  // For Analysis thread (Geometry)
    std::mutex m_analysis_lock; // Dedicated mutex for the analysis results buffers.
    std::atomic<bool> m_new_analysis_ready_to_swap = {false};


   // void processCommands(const AnalysisResults& results, const std::vector<DrawCommand>& commands);

    MapOSC m_unified_bundle_front; // For GL thread
    MapOSC m_unified_bundle_back;  // For Analysis thread
    std::mutex m_bundle_lock;      // Dedicated mutex for the bundle
    std::atomic<bool> m_new_bundle_ready_to_swap = {false};

    void processGeometry(AnalysisData& data) override;

    void analysisToGL(const AnalysisResults& analysis);

    // --- Parameter & State Management ---
    void setMainParams(MapOSC& b);
    void setVignette(float x, float y, float r);
    void captureFrame(int camera_id = 1, const std::string& filename = "imageCap.png");
    inline void useCameraID(int i) { m_use_camera_id = i; }
    MapOSC dataToMap(const AnalysisData& data);


    // The map that will replace the if/else if chain
    using ParamHandler = std::function<void(const OSCAtomVector&)>;
    std::unordered_map<std::string, ParamHandler> m_param_handlers;
    void initMainParamHandlers();

    // --- Core Components ---
    std::unique_ptr<LuaShowRunner> m_show_runner;
    std::vector<std::shared_ptr<cvglCameraBase>> m_camera_providers;
    std::unique_ptr<cvglRenderer> m_renderer; // The renderer now manages everything
    std::unique_ptr<cvglScene> m_scene;

    // --- State & Configuration ---

    std::unordered_map<int, int> m_camera_flip_map;
    AnalysisData m_data;
    cvglProfile m_profile;
    std::mutex m_gl_lock, m_osc_lock;
    std::string m_shader_dir_path;

    // --- Runtime Parameters ---
    std::atomic<bool> m_new_frame = false;
    bool objects_initialized = false;
    int m_use_camera_id = 0;

    // NOTE: All m_draw_*, m_*_rgba, and m_*_line_thickness variables are removed.
    // The renderer now manages this state internally.
    bool m_draw_frame = true;
    bool m_draw_black = false;
    bool m_contour_analysis = true;

    float m_contrast = 1.f, m_brightness = 0.f, m_saturation = 1.f, m_gamma = 1.f;
    glm::vec4 m_vignette_xyr_aspect;
    float m_vignette_fadeSize = 0.5f;

    glm::vec2 m_drawRange_y = glm::vec2(0.0f, 1.0f);
    glm::vec2 m_drawRange_x = glm::vec2(0.0f, 1.0f);


};
