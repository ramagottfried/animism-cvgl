#include "cvglGUI.hpp"
#include <iostream>
#include <algorithm> // for sort

#include <GLFW/glfw3.h> // Include GLFW before ImGui impl

#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

// We need to include GLFW to access GLFWwindow definition if needed, 
// but often just the forward declaration in header + pointer here is enough 
// if we only pass it to ImGui functions.
// However, ImGui_ImplGlfw_InitForOpenGL takes GLFWwindow*.

cvglGUI::cvglGUI()
{
}

cvglGUI::~cvglGUI()
{
    shutdown();
}

void cvglGUI::init(GLFWwindow* window)
{
    if (m_initialized) return;
    
    m_window = window;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;     // Enable Keyboard Controls
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;         // Enable Docking
    // io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;    // Enable Multi-Viewport

    // Setup Dear ImGui style
    ImGui::StyleColorsDark();
    ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w = 0.75f; // Transparent background
    ImGui::GetStyle().Colors[ImGuiCol_TitleBg].w = 0.85f;


    // Setup Platform/Renderer backends
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 410");
    
    m_initialized = true;
}

void cvglGUI::shutdown()
{
    if (m_initialized) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        m_initialized = false;
    }
}

void cvglGUI::beginFrame()
{
    if (!m_initialized) return;

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    
    m_frame_count++;
}

void cvglGUI::render()
{
    if (!m_initialized) return;

    // Rendering
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    
    // Update and Render additional Platform Windows (if Viewports enabled, currently commented out in Init)
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        GLFWwindow* backup_current_context = glfwGetCurrentContext();
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
        glfwMakeContextCurrent(backup_current_context);
    }
}

void cvglGUI::drawInspector(MapOSC& bundle)
{
    if (!m_initialized || !m_show_inspector) return;

    // --- OSC Data Inspector ---
    {

        // 0. Window Constraints & Recovery
        ImGuiIO& io = ImGui::GetIO();
        ImVec2 displaySize = io.DisplaySize;
        
        // Initial Default Position
        ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(400, 600), ImGuiCond_FirstUseEver);
        
        // Dynamic Constraint: "Keep on screen"
        // If we detected clipping last frame, apply correction this frame.
        static ImVec2 target_pos = ImVec2(-1, -1);
        if (target_pos.x >= 0) {
            ImGui::SetNextWindowPos(target_pos, ImGuiCond_Always);
            target_pos = ImVec2(-1, -1); // Reset
        }

        ImGui::Begin("Analysis Inspector", &m_show_inspector);

        // Check bounds for NEXT frame
        ImVec2 winPos = ImGui::GetWindowPos();
        ImVec2 winSize = ImGui::GetWindowSize();
        
        bool clipped = false;
        float newX = winPos.x;
        float newY = winPos.y;

        // Stick to Right Edge if clipped
        if (winPos.x + winSize.x > displaySize.x) {
            newX = std::max(0.0f, displaySize.x - winSize.x);
            clipped = true;
        }
        // Stick to Bottom Edge if clipped
        if (winPos.y + winSize.y > displaySize.y) {
            newY = std::max(0.0f, displaySize.y - winSize.y);
            clipped = true;
        }
        // Stick to Left/Top if off-screen (Rescue)
        if (winPos.x < 0) { newX = 20; clipped = true; }
        if (winPos.y < 0) { newY = 20; clipped = true; }

        if (clipped) {
            target_pos = ImVec2(newX, newY);
        }

        // --- Data Update Loop (Independent of UI visibility) ---
        // Iterate over monitored addresses to update plot history
        for(const auto& addr : m_monitored_addresses) {
            // Check if address exists in current bundle
            if (bundle.addressExists(addr)) {
                 const OSCAtomVector& val = bundle.getMessage(addr.c_str());
                 for(size_t i=0; i < val.size(); ++i) {
                     char t = val.typetag(i);
                     if (t == 'f' || t == 'd' || t == 'i') {
                         std::string key = (val.size() == 1) ? addr : (addr + "[" + std::to_string(i) + "]");
                         
                         float v = val[i].getFloat();
                         
                         // Heuristic max range
                         float maxRange = 1.0f;
                         if (addr.find("area") != std::string::npos) maxRange = 50000.0f;
                         if (addr.find("size") != std::string::npos) maxRange = 50000.0f;
                         
                         updatePlotData(key, v, 0.0f, maxRange);
                     }
                 }
            }
        }
        
        // --- Cleanup Stale Plots ---
        // Moved here so it runs every frame regardless of table visibility
        for(auto it = m_plot_history.begin(); it != m_plot_history.end(); ) {
              auto& [key, pd] = *it;
              
              // Cleanup stale plots (not updated for > 5 frames)
              if (m_frame_count > pd.last_update_frame + 5) {
                  it = m_plot_history.erase(it);
                  continue;
              }
              ++it;
         }

        float frame_time_ms = 1000.0f / ImGui::GetIO().Framerate;
        ImGui::Text("Application average %.3f ms/frame (%.1f FPS)", frame_time_ms, ImGui::GetIO().Framerate);
        
        if(ImGui::CollapsingHeader("Raw OSC Data", ImGuiTreeNodeFlags_DefaultOpen)) {
            // Use 3 columns: Address, Plot Controls, Value
            if (ImGui::BeginTable("OSC Table", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
                ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Plot", ImGuiTableColumnFlags_WidthFixed, 50.0f);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();

                // Sort keys for stable display
                std::vector<std::string> keys;
                auto& map = bundle.getMap();
                for(const auto& [addr, val] : map) {
                    keys.push_back(addr);
                }
                std::sort(keys.begin(), keys.end());

                if (keys.empty()) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextDisabled("No OSC data in bundle...");
                }

                for (const auto& addr : keys) {
                    const auto& val = map.at(addr);
                    ImGui::TableNextRow();
                    
                    // --- Column 0: Address ---
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%s", addr.c_str());

                    // --- Column 1: Plot Controls ---
                    ImGui::TableSetColumnIndex(1);
                    bool is_monitored = m_monitored_addresses.count(addr);
                    if (is_monitored) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.7f, 0.2f, 1.0f));
                        if (ImGui::SmallButton(("Stop##" + addr).c_str())) {
                            m_monitored_addresses.erase(addr);
                            // Cleanup plots: remove exact match or array children
                            for (auto it = m_plot_history.begin(); it != m_plot_history.end(); ) {
                                if (it->first == addr || it->first.find(addr + "[") == 0) {
                                    it = m_plot_history.erase(it);
                                } else {
                                    ++it;
                                }
                            }
                        }
                        ImGui::PopStyleColor();
                    } else {
                        if (ImGui::SmallButton(("Plot##" + addr).c_str())) {
                            m_monitored_addresses.insert(addr);
                        }
                    }

                    // --- Column 2: Value Display ---
                    ImGui::TableSetColumnIndex(2);
                    std::string valStr;
                    if (val.size() > 0) {
                        for(size_t i=0; i < std::min((size_t)8, val.size()); ++i) {
                            if (i > 0) valStr += ", ";
                            char t = val.typetag(i);
                            if (t == 'f' || t == 'd') valStr += std::to_string(val[i].getFloat());
                            else if (t == 'i' || t == 'h') valStr += std::to_string(val[i].getInt());
                            else if (t == 's') valStr += val[i].get<std::string>();
                            else valStr += "?";
                        }
                        if (val.size() > 8) valStr += " ...";
                    } else {
                        valStr = "(empty)";
                    }
                    ImGui::Text("%s", valStr.c_str());

                    // --- Logic Updated: Removed plot update from here as it's done above ---
                }
                ImGui::EndTable();
            }
        }
        
        // --- 2. Live Plots ---
        if(ImGui::CollapsingHeader("Live Plots", ImGuiTreeNodeFlags_DefaultOpen)) {
             // Iterate through active plots
             // We need to use a separate list of keys to avoid iterator invalidation 
             // if we decided to delete while iterating (though Stop button is above).
             // PlotData update happens in the table loop above. Here we just draw.
             
             for(auto& [key, pd] : m_plot_history) {
                  float minV = *std::min_element(std::begin(pd.values), std::end(pd.values));
                  float maxV = *std::max_element(std::begin(pd.values), std::end(pd.values));
                  
                  // Auto-scale with some padding
                  float scaleMin = minV;
                  float scaleMax = maxV;
                  if (scaleMax - scaleMin < 0.001f) { scaleMax += 0.5f; scaleMin -= 0.5f; } // Prevent flatline errors

                  std::string label = key + " [" + std::to_string(pd.values[(pd.offset - 1 + PLOT_HISTORY_SIZE) % PLOT_HISTORY_SIZE]) + "]";
                  ImGui::PlotLines(label.c_str(), pd.values, PLOT_HISTORY_SIZE, pd.offset, nullptr, scaleMin, scaleMax, ImVec2(0, 80.0f));
             }
             
             if (m_plot_history.empty()) {
                 ImGui::TextDisabled("No active plots. Click 'Plot' in the table above.");
             }
        }

        ImGui::End();
    }
}

void cvglGUI::updatePlotData(const std::string& key, float value, float minHint, float maxHint)
{
    PlotData& pd = m_plot_history[key];
    pd.values[pd.offset] = value;
    pd.offset = (pd.offset + 1) % PLOT_HISTORY_SIZE;
    pd.min = minHint;
    pd.max = maxHint;
    pd.last_update_frame = m_frame_count;
}
