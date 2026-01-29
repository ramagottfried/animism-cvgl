#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <memory>
#include <cfloat> 
#include "json.hpp"
#include "MapOSC.hpp"
#include "AppConfig.hpp"
#include <imgui.h> // Required for ImVec2

// Forward declarations
struct GLFWwindow;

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
    void render();

    // UI Content
    void drawInspector(MapOSC& bundle);

    // Configuration Setter
    // Uses the shared AppConfig struct to avoid duplication
    void setConfig(const AppConfig& config);
    
    // CV Integration
    void setCV(class cvglCV* cv) { m_cv = cv; }
    void registerControllable(const std::string& name, class IControllable* ctrl) {
        m_sections.push_back({name, ctrl});
    }

    // Public State (Flags)
    bool m_show_inspector = true; 
    bool m_show_labels = false;   
    bool m_autofit_y = true;      

private:
    bool m_initialized = false;
    GLFWwindow* m_window = nullptr;

    // Configuration Store
    AppConfig m_config;
    
    // Parsed Camera List (Internal)
    struct CameraEntry {
        int id;
        std::string name;
        std::string type;
        int hw_id = -1;
        std::string path;
    };
    std::vector<CameraEntry> m_parsed_cameras;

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
    
    // Parameter Sections
    struct Section {
        std::string name;
        class IControllable* ctrl;
    };
    std::vector<Section> m_sections;

    void updatePlotData(const std::string& key, float value, float minHint = 0.0f, float maxHint = 1.0f, int objectID = -1, const std::string& baseIndetifier = "");
    
    // Window management
    ImVec2 m_last_display_size = ImVec2(-1, -1);

    // CV Reference for Active Processor Access
    class cvglCV* m_cv = nullptr;
};
