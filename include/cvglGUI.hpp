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
#include "PlotStore.hpp"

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
    // buildFrame ends the ImGui frame; drawFrame sends the result to the bound
    // framebuffer, nothing before the first buildFrame. Draw data stays valid until the next
    // beginFrame.
    void buildFrame();
    void drawFrame();

    // True while the inspector owns the input -- typing a value into a drag
    // field, or clicking a widget. Input handling checks these before handing a
    // key/click to a cue, so editing the GUI doesn't also fire show triggers.
    bool wantsKeyboard() const;
    bool wantsMouse() const;
    // True only while a text field is being typed into (a slider in its edit box included).
    // Cue-navigation keys go to the field then, not to the cue runner.
    bool wantsTextInput() const;

    // UI Content
    // fresh: the bundle is new since the last call; monitored addresses are recorded only then.
    void drawInspector(MapOSC& bundle, bool fresh);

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
    bool m_show_plots = false;    // the Plots window (drawn only while the inspector is shown)
    bool m_use_lua_indices = true; // Default to Lua (1-based) indexing for display
    // Camera texcoords (top-left origin) -> window points, where the camera picture sits in the
    // window; the object labels use it. Main thread only.
    void setCameraToWindow(const glm::mat3& m) { m_camera_to_window = m; }

private:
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
    void drawPlotsWindow();
    void drawRawOscTable(MapOSC& bundle);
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

    // Plots window: the samples, and the window's own state (main thread)
    PlotStore &m_plot_store = PlotStore::global(); // process-wide: Lua's plot() writes to it
    float m_plot_window_s = 10.0f;
    bool m_plot_paused = false;
    std::vector<PlotStore::Series> m_plot_snapshot; // what is drawn; kept while paused
    struct PlotGroupUi {
        int yMode = 0;           // 0 = fit, 1 = hold
        bool hasHold = false;
        double holdMin = 0.0, holdMax = 0.0; // hold mode: every sample seen, never shrinking
    };
    std::unordered_map<std::string, PlotGroupUi> m_plot_group_ui;
    std::unordered_set<std::string> m_monitored_addresses;
    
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

    
    // Window management
    ImVec2 m_last_display_size = ImVec2(-1, -1);

    // CV Reference for Active Processor Access
    class cvglCV* m_cv = nullptr;
    
    std::function<void()> m_custom_config_draw;
    std::optional<double> m_recorded_seconds;
};
