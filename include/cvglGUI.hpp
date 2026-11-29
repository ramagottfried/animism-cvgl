#pragma once

#include <optional>
#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>
#include <mutex>
#include <cfloat> 
#include "MapOSC.hpp"

#include "AppConfig.hpp"
#include <imgui.h> // Required for ImVec2
#include <glm/glm.hpp>

// Forward declarations
struct GLFWwindow;
struct Parameter;

class cvglGUI
{
public:
    cvglGUI();
    ~cvglGUI();

    // Lifecycle
    void init(GLFWwindow* window);
    void shutdown();

    // Frame Loop
    void beginFrame();
    // buildFrame ends the ImGui frame (and mirrors it); drawFrame sends the result to the bound
    // framebuffer, nothing before the first buildFrame. Draw data stays valid until the next
    // beginFrame.
    void buildFrame();
    void drawFrame();

    // True while the inspector owns the input -- typing a value into a drag
    // field, or clicking a widget. Input handling checks these before handing a
    // key/click to a cue, so editing the GUI doesn't also fire show triggers.
    bool wantsKeyboard() const;
    bool wantsMouse() const;

    // UI Content
    void drawInspector(MapOSC& bundle);

    // While set, the inspector shows red "REC m:ss" first in its window (it is the GUI, so it is
    // never in the recording or on a projector whose GUI is hidden). Main thread.
    void setRecordedSeconds(std::optional<double> seconds) { m_recorded_seconds = seconds; }

    // Configuration Setter
    // Uses the shared AppConfig struct to avoid duplication
    void setConfig(const AppConfig& config);

    // OSC Log
    void addOSCLog(const MapOSC& bundle);
    
    // CV Integration
    void setCV(class cvglCV* cv) { m_cv = cv; }
    // The registry is read every frame and must outlive the GUI's use of it.
    void setParameters(const class ParameterRegistry* registry) { m_registry = registry; }
    
    // Custom Callback for inserting app-specific UI into the Config section
    void registerConfigCallback(std::function<void()> cb) { m_custom_config_draw = cb; }

    // Camera Status for Display
    struct CameraStatus {
        std::string name;
        int width = 0;
        int height = 0;
        bool found = false;
        bool active = false;
        int id = 0;
    };
    std::vector<CameraStatus> m_camera_statuses;
    // Camera Runtime Info (Pushed from Main Process)
    struct CameraRuntimeParams {
        int id = 0;
        int width = 0;
        int height = 0;
        bool active = false;
        bool found = false;
    };
    void updateCameraStatus(const std::vector<CameraRuntimeParams>& runtime);

    // Public State (Flags)

    // Public State (Flags)
    bool m_show_inspector = true; 
    bool m_show_labels = false;   
    bool m_autofit_y = true;      
    bool m_use_lua_indices = true; // Default to Lua (1-based) indexing for display
    // Horizontal flip for rear projection. Atomic: /video/mirror_gui also arrives on the OSC thread.
    std::atomic<bool> m_mirror_x{false};

    void setMirrorX(bool mirror) { m_mirror_x = mirror; }

    // Camera texcoords (top-left origin) -> window points, where the camera picture sits in the
    // window; the object labels use it. Main thread only.
    void setCameraToWindow(const glm::mat3& m) { m_camera_to_window = m; }

private:
    void mirrorQueuedMouse();
    bool m_mirror_applied = false;         // m_mirror_x as the previous frame's input saw it
    unsigned int m_last_mirrored_event = 0; // newest ImGui input event mirrorQueuedMouse has seen

    // The steps of drawInspector(), in call order
    void placeInspectorWindow();
    void keepInspectorOnScreen();
    void drawConfigurationSection();
    void drawParameterSections();
    void drawParameterWidgets(const std::vector<const Parameter*>& params);
    void drawPlotControls();
    std::vector<int> extractObjectIds(MapOSC& bundle);
    void drawObjectLabels(MapOSC& bundle, const std::vector<int>& current_ids);
    void updateMonitoredData(MapOSC& bundle, const std::vector<int>& current_ids);
    void drawRawOscTable(MapOSC& bundle);
    void drawLivePlots();
    void drawOscLog();

    glm::mat3 m_camera_to_window{1.0f};

    bool m_initialized = false;
    GLFWwindow* m_window = nullptr;

    // Configuration Store
    AppConfig m_config;

    // Parsed Camera List (Internal for Slider Labels)
    struct CameraEntry {
        int id;
        std::string name;
        std::string type;
        int hw_id = -1;
        std::string path;
    };
    std::vector<CameraEntry> m_parsed_cameras;

    // State for String Input
    std::unordered_map<std::string, std::string> m_string_buffers;
    std::string m_active_string_param_addr;

    // ImGui plotting buffers (Ring Buffers)
    static const int PLOT_HISTORY_SIZE = 90; // 90 Frames
    struct PlotData {
        float values[PLOT_HISTORY_SIZE];
        int offset = 0;
        float min = 0.0f;
        float max = 1.0f;
        uint64_t last_update_frame = 0;
        // Tracking lifetime min/max for stable scaling
        float global_min = FLT_MAX;
        float global_max = -FLT_MAX;
        
        // Metadata for sorting
        int objectID = -1;
        std::string baseAddress; // Cached base address for sorting (e.g. "/area")
    };
    std::unordered_map<std::string, PlotData> m_plot_history;
    std::unordered_set<std::string> m_monitored_addresses;
    uint64_t m_frame_count = 0;
    
    // --- OSC Log ---
    struct OSCLogItem {
        std::string timestamp;
        std::string address;
        std::string args;
    };
    std::deque<OSCLogItem> m_osc_log;
    std::mutex m_log_mutex;
    bool m_freeze_log = false;
    char m_log_filter[128] = "";


    const class ParameterRegistry* m_registry = nullptr;

    void updatePlotData(const std::string& key, float value, float minHint = 0.0f, float maxHint = 1.0f, int objectID = -1, const std::string& baseIndetifier = "");
    
    // Window management
    ImVec2 m_last_display_size = ImVec2(-1, -1);

    // CV Reference for Active Processor Access
    class cvglCV* m_cv = nullptr;
    
    std::function<void()> m_custom_config_draw;
    std::optional<double> m_recorded_seconds;
};
