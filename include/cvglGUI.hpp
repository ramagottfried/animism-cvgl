#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <memory>
#include <cfloat> 
#include "MapOSC.hpp"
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

    // State
    bool m_show_inspector = true; // Public for now, or use getter/setter
    bool m_show_labels = false;   // Overlay object labels in scene
    bool m_autofit_y = true;      // Auto-scale plot range to signal history

private:
    bool m_initialized = false;
    GLFWwindow* m_window = nullptr;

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

    void updatePlotData(const std::string& key, float value, float minHint = 0.0f, float maxHint = 1.0f, int objectID = -1, const std::string& baseIndetifier = "");
    
    // Window management
    ImVec2 m_last_display_size = ImVec2(-1, -1);
};
