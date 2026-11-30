#include "cvglGUI.hpp"
#include <iostream>
#include <algorithm> // for sort
#include "cvglCV.hpp" // For cvglCV and IControllable (ParamType)
#include <iostream>
#include <algorithm> // for sort
#include <iomanip>
#include <sstream>
#include <chrono>
#include "cvglCV.hpp" // For cvglCV and IControllable (ParamType)
#include <GLFW/glfw3.h> // Include GLFW before ImGui impl

#include "imgui.h"
#include "implot.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#include "misc/cpp/imgui_stdlib.h"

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
    ImPlot::CreateContext();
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

bool cvglGUI::wantsKeyboard() const
{
    return m_initialized && ImGui::GetIO().WantCaptureKeyboard;
}

bool cvglGUI::wantsMouse() const
{
    return m_initialized && ImGui::GetIO().WantCaptureMouse;
}

bool cvglGUI::wantsTextInput() const
{
    return m_initialized && ImGui::GetIO().WantTextInput;
}

void cvglGUI::shutdown()
{
    if (m_initialized) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        m_initialized = false;
    }
}

void cvglGUI::setConfig(const AppConfig& config) 
{ 
    m_config = config; 
    
    m_parsed_cameras.clear();
    int c_idx = 0;
    for (const auto& element : m_config.camera_configs) {
        CameraEntry info;
        info.id = c_idx++;
        
        if (element.contains("name")) info.name = element["name"].get<std::string>();
        if (element.contains("type")) info.type = element["type"].get<std::string>();
        if (element.contains("id")) info.hw_id = element["id"].get<int>();
        if (element.contains("path")) info.path = element["path"].get<std::string>();
        
        // Fallback Name Generation
        if (info.name.empty()) {
            if (info.type == "decklink") {
                info.name = "DeckLink " + std::to_string(info.hw_id);
            } else if (info.type == "cv") {
                info.name = "OpenCV " + std::to_string(info.hw_id);
            } else if (info.type == "movie") {
                std::string p = info.path;
                size_t lastSep = p.find_last_of("/\\");
                info.name = (lastSep != std::string::npos) ? p.substr(lastSep + 1) : p;
            } else {
                info.name = info.type;
            }
        }
        
        m_parsed_cameras.push_back(info);
    }
}

void cvglGUI::updateCameraStatus(const std::vector<CameraRuntimeParams>& runtime)
{
    m_camera_statuses.clear();
    
    // We expect runtime indices to match config indices generally
    // But we'll iterate up to the max of both
    size_t count = std::max(runtime.size(), m_parsed_cameras.size());
    
    for(size_t i = 0; i < count; ++i) {
        CameraStatus st;
        st.id = (int)i;
        
        // 1. Get Static Name from Config (if available)
        if (i < m_parsed_cameras.size()) {
            st.name = m_parsed_cameras[i].name;
        } else {
            st.name = "Unknown Camera";
        }
        
        // 2. Get Runtime Info (if available)
        if (i < runtime.size()) {
            const auto& r = runtime[i];
            st.width = r.width;
            st.height = r.height;
            st.active = r.active;
            st.found = r.found;
        } else {
            st.found = false;
            st.active = false;
        }
        
        m_camera_statuses.push_back(st);
    }
}
 
void cvglGUI::beginFrame()
{
    if (!m_initialized) return;

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void cvglGUI::buildFrame()
{
    if (!m_initialized) return;

    // Rendering
    ImGui::Render();
}

void cvglGUI::drawFrame()
{
    if (!m_initialized) return;
    if (ImDrawData* draw_data = ImGui::GetDrawData())
        ImGui_ImplOpenGL3_RenderDrawData(draw_data);
}

// Window-move request set by keepInspectorOnScreen(), applied by placeInspectorWindow() next frame.
static ImVec2 target_pos = ImVec2(-1, -1);

// Sets the inspector's default and pending position/size; must be called before Begin.
void cvglGUI::placeInspectorWindow()
{
    // Initial Default Position
    ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(400, 600), ImGuiCond_FirstUseEver);
    
    // Dynamic Constraint: "Keep on screen"
    // If we detected clipping last frame, apply correction this frame.
    if (target_pos.x >= 0) {
        ImGui::SetNextWindowPos(target_pos, ImGuiCond_Always);
        target_pos = ImVec2(-1, -1); // Reset
    }
}

// Records the inspector's bounds after a display resize; must be called between Begin and End.
void cvglGUI::keepInspectorOnScreen()
{
    ImVec2 displaySize = ImGui::GetIO().DisplaySize;

    // Check bounds for NEXT frame
    ImVec2 winPos = ImGui::GetWindowPos();
    ImVec2 winSize = ImGui::GetWindowSize();
    // ImVec2 displaySize = ImGui::GetIO().DisplaySize; // already declared above (line 99)
    
    // Only enforce constraints if the DISPLAY size changes (window resize/monitor switch)
    // OR if it's the very first run.
    // This prevents fighting the user if they move the window themselves.
    bool displayResized = (displaySize.x != m_last_display_size.x || displaySize.y != m_last_display_size.y);
    
    if (displayResized && m_last_display_size.x != -1) {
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
    }
    
    // Update state
    m_last_display_size = displaySize;
}

// Draws the widgets for a list of parameters.
void cvglGUI::drawParameterWidgets(const std::vector<const Parameter*>& params)
{
    for (const Parameter* pp : params) {
        const Parameter& p = *pp;
        // Write-only parameters have nothing to show
        if (!p.get) continue;

        // Use address as unique ID label
        // User requested using OSC names for display labels
        std::string label = p.address + "##" + p.address;

        const bool unavailable = p.available && !p.available();
        if (unavailable) ImGui::BeginDisabled();

        if (p.type == ParamType::FLOAT) {
            float val = std::get<float>(p.get());
            if (ImGui::SliderFloat(label.c_str(), &val, p.min_val, p.max_val)) {
                OSCAtomVector args;
                args.appendValue(val);
                p.set(args);
            }
        } else if (p.type == ParamType::INT) {
            int val = std::get<int>(p.get());

            // Special Handling for Camera Selection: Show Name
            if (p.address == "/video/source") {
                std::string camName = "Unknown";
                bool found = false;
                if (!m_parsed_cameras.empty()) {
                    for(const auto& c : m_parsed_cameras) {
                        if (c.id == val) { camName = c.name; found = true; break; }
                    }
                }
                
                // Construct format string: "Value [Name]"
                char fmtBuf[64];
                snprintf(fmtBuf, sizeof(fmtBuf), "%%d [%s]", camName.c_str());

                // 1. Draw Slider with custom format
                if (ImGui::SliderInt(label.c_str(), &val, (int)p.min_val, (int)p.max_val, fmtBuf)) {
                     OSCAtomVector args;
                     args.appendValue(val);
                     p.set(args);
                }
            } 
            else {
                // Standard Int Slider
                if (ImGui::SliderInt(label.c_str(), &val, (int)p.min_val, (int)p.max_val)) {
                     OSCAtomVector args;
                     args.appendValue(val);
                     p.set(args);
                }
            }
        } else if (p.type == ParamType::BOOLEAN) {
            bool bVal = std::get<bool>(p.get());
            if (ImGui::Checkbox(label.c_str(), &bVal)) {
                 OSCAtomVector args;
                 args.appendValue(bVal ? 1.0f : 0.0f);
                 p.set(args);
            }
        } else if (p.type == ParamType::STRING) {
          std::vector<std::string> choices;
          if (p.choices)
            choices = p.choices();
          if (!choices.empty())
          {
            // A parameter that lists its values: dropdown. "" is shown as (none) but sent as "".
            auto shown = [](const std::string &v) { return v.empty() ? "(none)" : v.c_str(); };
            std::string current = std::get<std::string>(p.get());
            if (ImGui::BeginCombo(label.c_str(), shown(current)))
            {
              for (const auto &choice : choices)
              {
                if (ImGui::Selectable(shown(choice), choice == current))
                {
                  OSCAtomVector args;
                  args.appendValue(choice);
                  p.set(args);
                }
              }
              ImGui::EndCombo();
            }
          }
          else
          {
            std::string &buf = m_string_buffers[p.address];

            // Sync buffer from source if we are NOT currently editing it
            bool is_active = (m_active_string_param_addr == p.address);
            if (!is_active)
            {
              buf = std::get<std::string>(p.get());
            }

            // Use EnterReturnsTrue to confirm value
            // We attach a "##" label to InputText so it doesn't show the label twice (param label
            // is usually enough?) Actually SliderXXX shows label. InputText needs label.
            if (ImGui::InputText(label.c_str(), &buf, ImGuiInputTextFlags_EnterReturnsTrue))
            {
              OSCAtomVector args;
              args.appendValue(buf);
              p.set(args);
            }

            // Track Active State to prevent overwriting while typing
            if (ImGui::IsItemActive())
            {
              m_active_string_param_addr = p.address;
            }
            else if (m_active_string_param_addr == p.address)
            {
              // Only clear if we were the one active
              m_active_string_param_addr = "";
            }
          }
        } else if (p.type == ParamType::COLOR) {
            std::vector<float> vec = std::get<std::vector<float>>(p.get());
            if (vec.size() >= 3) {
                float col[4] = {vec[0], vec[1], vec[2], vec.size() > 3 ? vec[3] : 1.0f};
                if (ImGui::ColorEdit4(label.c_str(), col, ImGuiColorEditFlags_Float)) {
                    OSCAtomVector args;
                    args.appendValue(col[0]);
                    args.appendValue(col[1]);
                    args.appendValue(col[2]);
                    args.appendValue(col[3]);
                    p.set(args);
                }
            }
        } else if (p.type == ParamType::FLOAT_ARRAY) {
            std::vector<float> vec = std::get<std::vector<float>>(p.get());
            if (vec.size() == 2) {
                float arr[2] = {vec[0], vec[1]};
                if (ImGui::SliderFloat2(label.c_str(), arr, p.min_val, p.max_val)) {
                    OSCAtomVector args;
                    args.appendValue(arr[0]); args.appendValue(arr[1]);
                    p.set(args);
                }
            } else if (vec.size() == 3) {
                float arr[3] = {vec[0], vec[1], vec[2]};
                if (ImGui::SliderFloat3(label.c_str(), arr, p.min_val, p.max_val)) {
                    OSCAtomVector args;
                    args.appendValue(arr[0]); args.appendValue(arr[1]); args.appendValue(arr[2]);
                    p.set(args);
                }
            } else if (vec.size() == 4) {
                float arr[4] = {vec[0], vec[1], vec[2], vec[3]};
                if (ImGui::SliderFloat4(label.c_str(), arr, p.min_val, p.max_val)) {
                    OSCAtomVector args;
                    args.appendValue(arr[0]); args.appendValue(arr[1]); args.appendValue(arr[2]); args.appendValue(arr[3]);
                    p.set(args);
                }
            }
        }
        
        // AllowWhenDisabled: a greyed-out widget's description is what says why.
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !p.description.empty()) {
            ImGui::SetTooltip("%s (%s)", p.description.c_str(), p.address.c_str());
        }
        if (unavailable) ImGui::EndDisabled();
    }
}

// Draws the "Configuration" header: ports, cameras and the custom config callback.
void cvglGUI::drawConfigurationSection()
{
    if (ImGui::CollapsingHeader("Configuration", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("OSC In: %d", m_config.osc_receive_port);
        for (const auto& [name, dest] : m_config.osc_destinations)
            ImGui::Text("OSC Out %s: %s:%d", name.c_str(), dest.ip.c_str(), dest.port);
        
        ImGui::Separator();
        // Start Camera List (Populated via callback for live status)

        ImGui::Separator();
        // Start Camera List (Built-in)
        ImGui::TextDisabled("Cameras:");
         for (const auto& cam : m_camera_statuses) {
            if (cam.found) {
                // White for active/found
                ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), "%d: %s (%dx%d)", 
                    cam.id, cam.name.c_str(), cam.width, cam.height);
            } else {
                // Gray for missing
                ImGui::TextDisabled("%d: %s (Not Found)", cam.id, cam.name.c_str());
            }
        }

        if (m_custom_config_draw) {
            ImGui::Separator();
            m_custom_config_draw();
        }
    }
}

// Draws one header per registered parameter section name.
void cvglGUI::drawParameterSections()
{
    // 2. Registered Sections (Main, CV Analysis, Scene, etc.)
    // Sections sharing a name are drawn under one header, in first-appearance order.
    if (m_registry) {
        std::vector<std::string> header_order;
        for (const auto& section : m_registry->sections()) {
            if (std::find(header_order.begin(), header_order.end(), section.name) ==
                header_order.end()) {
                header_order.push_back(section.name);
            }
        }

        for (const auto& header : header_order) {
            if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                continue;

            if (header == "CV Analysis" && m_cv && m_cv->getActiveProcessor()) {
                ICVProcessor* proc = m_cv->getActiveProcessor();
                ImGui::TextColored(ImVec4(0,1,1,1), "Active Processor: %s", proc->getName().c_str());
            }

            std::vector<const Parameter*> params;
            for (const auto& section : m_registry->sections()) {
                if (section.name != header) continue;
                if (section.visible && !section.visible()) continue;
                for (const auto& p : section.params) params.push_back(&p);
            }
            std::sort(params.begin(), params.end(), [](const Parameter* a, const Parameter* b) {
                return a->address < b->address;
            });
            drawParameterWidgets(params);
        }
    }
}

// Draws the Separator, the label/plot option checkboxes and the frame-time line.
void cvglGUI::drawPlotControls()
{
    ImGui::Separator();

    // --- Controls ---
    ImGui::Checkbox("Show Object Labels", &m_show_labels);
    ImGui::SameLine();
    ImGui::Checkbox("Show Plots window", &m_show_plots);
    ImGui::SameLine();
    ImGui::Checkbox("Lua Indices (+1)", &m_use_lua_indices);
    ImGui::Separator();
    
    float frame_time_ms = 1000.0f / ImGui::GetIO().Framerate;
    ImGui::Text("Application average %.3f ms/frame (%.1f FPS)", frame_time_ms, ImGui::GetIO().Framerate);
}

// Returns the persistent object IDs in the bundle's /ids message, or an empty vector.
std::vector<int> cvglGUI::extractObjectIds(MapOSC& bundle)
{
    std::vector<int> current_ids;
    if (bundle.addressExists("/ids")) {
        const OSCAtomVector& idVal = bundle.getMessage("/ids");
        for(size_t i=0; i<idVal.size(); ++i) {
            if (idVal.typetag(i) == 'i') current_ids.push_back(idVal[i].getInt());
            else if (idVal.typetag(i) == 'f') current_ids.push_back((int)idVal[i].getFloat()); // Just in case
        }
    }
    return current_ids;
}

// Draws object ID labels over the background at each /center or /centroid position.
void cvglGUI::drawObjectLabels(MapOSC& bundle, const std::vector<int>& current_ids)
{
    if (m_show_labels && !current_ids.empty()) {
        // Try to find center or centroid
        const OSCAtomVector* xVal = nullptr;
        const OSCAtomVector* yVal = nullptr;
        
        if (bundle.addressExists("/center/x") && bundle.addressExists("/center/y")) {
            xVal = &bundle.getMessage("/center/x");
            yVal = &bundle.getMessage("/center/y");
        } else if (bundle.addressExists("/centroid/x") && bundle.addressExists("/centroid/y")) {
            xVal = &bundle.getMessage("/centroid/x");
            yVal = &bundle.getMessage("/centroid/y");
        }
        
        if (xVal && yVal && xVal->size() == current_ids.size() && yVal->size() == current_ids.size()) {
            ImDrawList* drawList = ImGui::GetBackgroundDrawList();
            for(size_t i = 0; i < current_ids.size(); ++i) {
                 float x = (*xVal)[i].getFloat();
                 float y = 1.0f - (*yVal)[i].getFloat();
                 
                 // Assume normalized [0,1]. Flip Y if needed? Usually ImGui Y is top-down. 
                 // CV usually is top-down too. 
                 // But if X/Y are not normalized, this will be wrong. 
                 // Center/x are assumed normalized.
                 
                 const glm::vec3 w = m_camera_to_window * glm::vec3(x, y, 1.0f);
                 float screenX = w.x;
                 float screenY = w.y;
                 
                 int id = current_ids[i];
                 if (m_use_lua_indices) id += 1; // Lua 1-based indexing
                 char label[32];
                 snprintf(label, sizeof(label), "ID: %d", id);
                 
                 drawList->AddText(ImGui::GetFont(), 24.0f, ImVec2(screenX, screenY), IM_COL32(255, 255, 0, 255), label);
            }
        }
    }
}

// Records every numeric element of each monitored address into the plot store. Called once per
// new bundle, not per render frame.
void cvglGUI::updateMonitoredData(MapOSC& bundle, const std::vector<int>& current_ids)
{
    for(const auto& addr : m_monitored_addresses) {
        if (!bundle.addressExists(addr)) continue;
        const OSCAtomVector& val = bundle.getMessage(addr.c_str());

        // Heuristic: if the size matches /ids, the elements are per object
        const bool use_ids = (!current_ids.empty() && val.size() == current_ids.size());

        for(size_t i=0; i < val.size(); ++i) {
            const char t = val.typetag(i);
            if (t != 'f' && t != 'd' && t != 'i') continue;

            PlotStore::Kind kind;
            int order;
            if (use_ids) {
                kind = PlotStore::Kind::ObjectID;
                order = current_ids[i];
            } else if (val.size() == 1) {
                kind = PlotStore::Kind::Scalar;
                order = 0;
            } else {
                kind = PlotStore::Kind::Index;
                order = (int)i;
            }
            m_plot_store.push(addr, kind, order, val[i].getFloat());
        }
    }
}

// Draws the "Raw OSC Data" header and its table with Plot/Stop buttons.
void cvglGUI::drawRawOscTable(MapOSC& bundle)
{
    if(ImGui::CollapsingHeader("Raw OSC Data")) {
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
                        m_plot_store.removeGroup(addr);
                    }
                    ImGui::PopStyleColor();
                } else {
                    if (ImGui::SmallButton(("Plot##" + addr).c_str())) {
                        m_monitored_addresses.insert(addr);
                        m_show_plots = true;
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
                        else if (t == 'T') valStr += "True";
                        else if (t == 'F') valStr += "False";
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
}

// Text of a series' label; built at draw time so the Lua-indices toggle relabels in place.
static std::string plotSeriesText(const PlotStore::Series& s, bool lua_indices)
{
    const int shown = s.order + (lua_indices ? 1 : 0);
    switch (s.kind) {
        case PlotStore::Kind::ObjectID: return "ID:" + std::to_string(shown);
        case PlotStore::Kind::Index:    return "[" + std::to_string(shown) + "]";
        case PlotStore::Kind::Scalar:   break;
    }
    return s.group;
}

// Draws the "Plots" window: one ImPlot plot per monitored address with a stats table under it.
void cvglGUI::drawPlotsWindow()
{
    ImGui::SetNextWindowSize(ImVec2(520, 480), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Plots", &m_show_plots)) {
        ImGui::End();
        return;
    }

    ImGui::SetNextItemWidth(160);
    ImGui::SliderFloat("Window (s)", &m_plot_window_s, 2.0f, 60.0f, "%.0f");
    ImGui::SameLine();
    ImGui::Checkbox("Pause", &m_plot_paused);
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        m_plot_store.clear();
        m_plot_snapshot.clear();
    }

    const double now = m_plot_store.now();
    // Paused keeps the last snapshot, so panning does not lose what was on screen.
    if (!m_plot_paused) m_plot_snapshot = m_plot_store.snapshot(now - m_plot_window_s);

    if (m_plot_snapshot.empty()) {
        ImGui::TextDisabled("No active plots. Click 'Plot' in the inspector's Raw OSC Data table.");
        m_plot_group_ui.clear();
        ImGui::End();
        return;
    }

    // Groups, in snapshot order (sorted by address): [begin, end) ranges of series
    std::vector<std::pair<size_t, size_t>> groups;
    for (size_t i = 0; i < m_plot_snapshot.size();) {
        size_t j = i;
        while (j < m_plot_snapshot.size() && m_plot_snapshot[j].group == m_plot_snapshot[i].group) ++j;
        groups.push_back({i, j});
        i = j;
    }
    for (auto it = m_plot_group_ui.begin(); it != m_plot_group_ui.end();) {
        const std::string& g = it->first;
        const bool alive = std::any_of(groups.begin(), groups.end(), [&](const auto& r) {
            return m_plot_snapshot[r.first].group == g;
        });
        it = alive ? std::next(it) : m_plot_group_ui.erase(it);
    }

    for (const auto& [begin, end] : groups) {
        const std::string& group = m_plot_snapshot[begin].group;
        PlotGroupUi& ui = m_plot_group_ui[group];

        ImGui::PushID(group.c_str());
        ImGui::SeparatorText(group.c_str());

        // Y mode: fit (autofit to the visible data) or hold (every sample seen, never shrinking)
        int mode = ui.yMode;
        ImGui::RadioButton("fit", &mode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("hold", &mode, 1);
        if (mode != ui.yMode) {
            ui.yMode = mode;
            ui.hasHold = false;
        }
        if (ui.yMode == 1) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) ui.hasHold = false;
            for (size_t k = begin; k < end; ++k) {
                for (float v : m_plot_snapshot[k].v) {
                    if (!ui.hasHold) {
                        ui.holdMin = ui.holdMax = v;
                        ui.hasHold = true;
                    } else {
                        ui.holdMin = std::min(ui.holdMin, (double)v);
                        ui.holdMax = std::max(ui.holdMax, (double)v);
                    }
                }
            }
        }

        if (ImPlot::BeginPlot("##plot", ImVec2(-1, 160))) {
            ImPlotAxisFlags yflags = ImPlotAxisFlags_None;
            if (ui.yMode == 0) yflags |= ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit;
            ImPlot::SetupAxes("t (s)", nullptr, ImPlotAxisFlags_None, yflags);
            if (!m_plot_paused)
                ImPlot::SetupAxisLimits(ImAxis_X1, now - m_plot_window_s, now, ImPlotCond_Always);
            if (ui.yMode == 1 && ui.hasHold) {
                double range = ui.holdMax - ui.holdMin;
                if (range < 1e-6) range = 1e-3; // a flat line still gets a visible axis
                const double pad = range * 0.05;
                ImPlot::SetupAxisLimits(ImAxis_Y1, ui.holdMin - pad, ui.holdMax + pad,
                                        ImPlotCond_Always);
            }
            std::vector<double> y_values;
            for (size_t k = begin; k < end; ++k) {
                const PlotStore::Series& s = m_plot_snapshot[k];
                // Text after ### is the item's identity, so a relabel keeps its hidden state
                const std::string label =
                    plotSeriesText(s, m_use_lua_indices) + "###" + std::to_string(s.order);
                // PlotLine wants both axes one type; the store keeps values as float
                y_values.assign(s.v.begin(), s.v.end());
                ImPlot::PlotLine(label.c_str(), s.t.data(), y_values.data(), (int)s.t.size());
            }
            ImPlot::EndPlot();
        }

        // Stats over the samples in the snapshot (the window; the frozen one while paused)
        if (ImGui::BeginTable("##stats", 6, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
            const char* heads[] = {"Series", "cur", "min", "max", "p5", "p95"};
            for (const char* h : heads) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            std::vector<float> sorted;
            for (size_t k = begin; k < end; ++k) {
                const PlotStore::Series& s = m_plot_snapshot[k];
                sorted = s.v;
                auto percentile = [&](float p) {
                    const size_t n = (size_t)(p * (float)(sorted.size() - 1) + 0.5f);
                    std::nth_element(sorted.begin(), sorted.begin() + n, sorted.end());
                    return sorted[n];
                };
                const auto [mn, mx] = std::minmax_element(s.v.begin(), s.v.end());
                const float p5 = percentile(0.05f);
                const float p95 = percentile(0.95f);

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(plotSeriesText(s, m_use_lua_indices).c_str());
                const float vals[] = {s.v.back(), *mn, *mx, p5, p95};
                for (int c = 0; c < 5; ++c) {
                    ImGui::TableSetColumnIndex(c + 1);
                    ImGui::Text("%.4g", vals[c]);
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }

    ImGui::End();
}

// Draws the "OSC Log" header with its freeze/clear/filter controls and table.
void cvglGUI::drawOscLog()
{
    if (ImGui::CollapsingHeader("OSC Log")) {
        ImGui::Checkbox("Freeze", &m_freeze_log);
        ImGui::SameLine();
        if (ImGui::Button("Clear")) {
            std::lock_guard<std::mutex> lock(m_log_mutex);
            m_osc_log.clear();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150);
        ImGui::InputText("Filter", m_log_filter, sizeof(m_log_filter));

        if (ImGui::BeginTable("OSCLogTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY, ImVec2(0, 200))) {
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthStretch); // Stretch
            ImGui::TableSetupColumn("Args", ImGuiTableColumnFlags_WidthStretch);    // Stretch
            ImGui::TableHeadersRow();

            std::lock_guard<std::mutex> lock(m_log_mutex);
            std::string filterStr = m_log_filter;

            for (const auto& item : m_osc_log) {
                if (!filterStr.empty() && item.address.find(filterStr) == std::string::npos) {
                    continue;
                }

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%s", item.timestamp.c_str());

                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%s", item.address.c_str());

                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%s", item.args.c_str());
            }
            ImGui::EndTable();
        }
    }
}

void cvglGUI::drawInspector(MapOSC& bundle, bool fresh)
{
    // A plot name seen for the first time (Lua's plot()) opens the Plots window
    if (m_plot_store.takeNewGroup()) m_show_plots = true;

    if (!m_initialized) return;

    // Data update, independent of which windows are open
    std::vector<int> current_ids = extractObjectIds(bundle);
    if (fresh) updateMonitoredData(bundle, current_ids);
    if (!m_plot_paused) m_plot_store.prune(m_plot_store.now() - m_plot_window_s);

    if (m_show_inspector) {
        placeInspectorWindow();
        ImGui::Begin("Analysis Inspector", &m_show_inspector);
        keepInspectorOnScreen();

        if (m_recorded_seconds)
        {
            const long s = static_cast<long>(*m_recorded_seconds);
            ImGui::TextColored(ImVec4(1.0f, 0.2f, 0.2f, 1.0f), "REC %ld:%02ld", s / 60, s % 60);
        }

        // --- Parameter Sections ---
        ImGui::SeparatorText("Parameters");

        drawConfigurationSection();
        drawParameterSections();
        drawPlotControls();
        drawObjectLabels(bundle, current_ids);

        drawRawOscTable(bundle);
        drawOscLog();

        ImGui::End();
    }

    // The inspector toggle hides the whole GUI, so the Plots window goes with it
    if (m_show_inspector && m_show_plots) drawPlotsWindow();
}

void cvglGUI::addOSCLog(const MapOSC& bundle)
{
    if (m_freeze_log) return;

    {
        std::lock_guard<std::mutex> lock(m_log_mutex);
        
        // Use a static buffer or stream to avoid heavy reallocation if possible,
        // but std::deque push is relatively cheap.
        
        // Get timestamp string
        auto now = std::chrono::system_clock::now();
        std::time_t in_time_t = std::chrono::system_clock::to_time_t(now);
        std::stringstream ss;
        ss << std::put_time(std::localtime(&in_time_t), "%H:%M:%S");
        // Add milliseconds
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
        ss << "." << std::setfill('0') << std::setw(3) << ms.count();
        std::string ts = ss.str();

        auto& map = bundle.getMap();
        for (const auto& [addr, val] : map)
        {
            OSCLogItem item;
            item.timestamp = ts;
            item.address = addr;

            // Simple format for Args
            std::string argsStr;
            for(size_t i=0; i < val.size(); ++i) {
                if (i > 0) argsStr += " ";
                char t = val.typetag(i);
                if (t == 'f' || t == 'd') argsStr += std::to_string(val[i].getFloat());
                else if (t == 'i' || t == 'h') argsStr += std::to_string(val[i].getInt());
                else if (t == 's') argsStr += "\"" + val[i].get<std::string>() + "\"";
                else argsStr += "?";
            }
            item.args = argsStr;

            m_osc_log.push_front(item);
        }
        
        // Limit log size
        while (m_osc_log.size() > 100) {
            m_osc_log.pop_back();
        }
    }
}

