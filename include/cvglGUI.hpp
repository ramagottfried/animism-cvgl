#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <memory>
#include "MapOSC.hpp"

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
    };
    std::unordered_map<std::string, PlotData> m_plot_history;
    std::unordered_set<std::string> m_monitored_addresses;
    uint64_t m_frame_count = 0;

    void updatePlotData(const std::string& key, float value, float minHint = 0.0f, float maxHint = 1.0f);
};
