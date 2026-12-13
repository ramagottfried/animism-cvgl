#define GL_SILENCE_DEPRECATION
#include <glad/glad.h> // before GLFW, which would pull in the system GL header
#include "ui/GUI.hpp"
#include "params/ParameterRegistry.hpp"
#include <iostream>
#include <algorithm>
#include "cv/CVPipeline.hpp"
#include <iostream>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <chrono>
#include "cv/CVPipeline.hpp"
#include <GLFW/glfw3.h> // Include GLFW before ImGui impl

#include "imgui.h"
#include "imgui_internal.h" // ImGui::GetIO(ImGuiContext*)
#include "implot.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#include "misc/cpp/imgui_stdlib.h"


GUI::GUI()
{
}

GUI::~GUI()
{
    shutdown();
}

namespace
{
// The close button of the Analysis window hides it. GLFW's close callback carries only the window.
GUI* s_closeTarget = nullptr;

void hideAnalysisOnClose(GLFWwindow* window)
{
    glfwSetWindowShouldClose(window, GLFW_FALSE);
    if (s_closeTarget) s_closeTarget->m_show_analysis = false;
}

void setupStyle()
{
    ImGui::StyleColorsDark();
    ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w = 0.75f;
    ImGui::GetStyle().Colors[ImGuiCol_TitleBg].w = 0.85f;
}

// The monitor holding the point, else the primary one.
GLFWmonitor* monitorAt(double x, double y)
{
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        int mx = 0, my = 0, mw = 0, mh = 0;
        glfwGetMonitorWorkarea(monitors[i], &mx, &my, &mw, &mh);
        if (x >= mx && x < mx + mw && y >= my && y < my + mh) return monitors[i];
    }
    return glfwGetPrimaryMonitor();
}

// Before Begin of a free-floating window: no larger than the display.
void capWindowToDisplay()
{
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    if (d.x > 0 && d.y > 0) ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), d);
}

// After Begin: if any part of the window is off the display, move it to the nearest position
// inside. Every frame, so a startup position from imgui.ini is corrected at once, while a window
// the user drops on the display stays where it is.
void keepWindowOnDisplay()
{
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    if (d.x <= 0 || d.y <= 0) return;
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImVec2 want(std::clamp(pos.x, 0.0f, std::max(0.0f, d.x - size.x)),
                      std::clamp(pos.y, 0.0f, std::max(0.0f, d.y - size.y)));
    if (want.x != pos.x || want.y != pos.y) ImGui::SetWindowPos(want);
}
} // namespace

void GUI::useContext(const Context& c) const
{
    ImGui::SetCurrentContext(c.imgui);
    ImPlot::SetCurrentContext(c.plot);
}

void GUI::init(GLFWwindow* operatorWindow,
                   const std::function<void(GLFWwindow*)>& installAppCallbacks)
{
    if (m_initialized) return;

    m_window = operatorWindow;

    IMGUI_CHECKVERSION();

    // 1. The operator context
    m_op_ctx.imgui = ImGui::CreateContext();
    m_op_ctx.plot = ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    setupStyle();

    ImGui_ImplGlfw_InitForOpenGL(operatorWindow, true);
    ImGui_ImplOpenGL3_Init("#version 410");

    // 2. The Analysis window: hidden, sharing the operator window's GL context
    int mx = 0, my = 0, mw = 0, mh = 0;
    {
        int wx = 0, wy = 0, ww = 0, wh = 0;
        glfwGetWindowPos(operatorWindow, &wx, &wy);
        glfwGetWindowSize(operatorWindow, &ww, &wh);
        if (GLFWmonitor* mon = monitorAt(wx + ww / 2.0, wy + wh / 2.0))
            glfwGetMonitorWorkarea(mon, &mx, &my, &mw, &mh);
    }
    const int w = (mw > 0) ? std::min(900, mw) : 900;
    const int h = (mh > 0) ? std::min(700, mh) : 700;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    m_an_window = glfwCreateWindow(w, h, "Analysis", nullptr, operatorWindow);
    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
    if (!m_an_window) {
        std::cerr << "\033[1;31m[gui] could not create the Analysis window\033[0m" << std::endl;
    } else {
        // 3. Closing hides it, never ends the app
        s_closeTarget = this;
        glfwSetWindowCloseCallback(m_an_window, hideAnalysisOnClose);
        // 4. The app's callbacks before ImGui's init, which chains to them
        installAppCallbacks(m_an_window);
        // 5. Its own contexts
        glfwMakeContextCurrent(m_an_window);
        glfwSwapInterval(0); // its swap never waits
        m_an_ctx.imgui = ImGui::CreateContext();
        m_an_ctx.plot = ImPlot::CreateContext();
        // Neither CreateContext makes its context current when one already is
        useContext(m_an_ctx);
        ImGuiIO& an_io = ImGui::GetIO();
        an_io.IniFilename = nullptr; // one imgui.ini, the operator context's
        an_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        setupStyle();
        ImGui_ImplGlfw_InitForOpenGL(m_an_window, true);
        ImGui_ImplOpenGL3_Init("#version 410");
        // 6. Back to the operator
        glfwMakeContextCurrent(operatorWindow);
        useContext(m_op_ctx);
    }

    m_initialized = true;
}

bool GUI::wantsKeyboard(GLFWwindow* window) const
{
    ImGuiContext* c = !m_initialized ? nullptr
                      : (window == m_window)    ? m_op_ctx.imgui
                      : (window == m_an_window) ? m_an_ctx.imgui
                                                : nullptr;
    return c && window && ImGui::GetIO(c).WantCaptureKeyboard;
}

bool GUI::wantsMouse(GLFWwindow* window) const
{
    ImGuiContext* c = !m_initialized ? nullptr
                      : (window == m_window)    ? m_op_ctx.imgui
                      : (window == m_an_window) ? m_an_ctx.imgui
                                                : nullptr;
    return c && window && ImGui::GetIO(c).WantCaptureMouse;
}

bool GUI::wantsTextInput(GLFWwindow* window) const
{
    ImGuiContext* c = !m_initialized ? nullptr
                      : (window == m_window)    ? m_op_ctx.imgui
                      : (window == m_an_window) ? m_an_ctx.imgui
                                                : nullptr;
    return c && window && ImGui::GetIO(c).WantTextInput;
}

void GUI::shutdown()
{
    if (!m_initialized) return;

    // The Analysis context first, with its own GL context current
    if (m_an_window) {
        s_closeTarget = nullptr;
        glfwMakeContextCurrent(m_an_window);
        useContext(m_an_ctx);
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImPlot::DestroyContext(m_an_ctx.plot);
        ImGui::DestroyContext(m_an_ctx.imgui);
        m_an_ctx = Context();
        m_an_draw = nullptr;
        glfwMakeContextCurrent(m_window);
        glfwDestroyWindow(m_an_window);
        m_an_window = nullptr;
    }

    useContext(m_op_ctx);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    m_op_ctx = Context();
    m_initialized = false;
}

void GUI::setConfig(const AppConfig& config) 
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

void GUI::updateCameraStatus(const std::vector<CameraRuntimeParams>& runtime)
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
 
void GUI::beginFrame()
{
    if (!m_initialized) return;

    useContext(m_op_ctx);
    m_edit = &m_op_edit;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void GUI::buildFrame()
{
    if (!m_initialized) return;

    useContext(m_op_ctx);
    ImGui::Render();
}

void GUI::drawFrame()
{
    if (!m_initialized) return;
    useContext(m_op_ctx);
    if (ImDrawData* draw_data = ImGui::GetDrawData())
        ImGui_ImplOpenGL3_RenderDrawData(draw_data);
}

// Sets the inspector's default position/size and its display cap; must be called before Begin.
void GUI::placeInspectorWindow()
{
    ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(400, 600), ImGuiCond_FirstUseEver);
    capWindowToDisplay();
}

// Draws the widgets for a list of parameters.
void GUI::drawParameterWidgets(const std::vector<const Parameter*>& params)
{
    for (const Parameter* pp : params) {
        const Parameter& p = *pp;
        // Write-only parameters have nothing to show
        if (!p.get) continue;

        // Use address as unique ID label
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
                
                char fmtBuf[64];
                snprintf(fmtBuf, sizeof(fmtBuf), "%%d [%s]", camName.c_str());

                if (ImGui::SliderInt(label.c_str(), &val, (int)p.min_val, (int)p.max_val, fmtBuf)) {
                     OSCAtomVector args;
                     args.appendValue(val);
                     p.set(args);
                }
            } 
            else {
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
            std::string &buf = m_edit->buffers[p.address];

            // Sync buffer from source if we are NOT currently editing it
            bool is_active = (m_edit->activeAddr == p.address);
            if (!is_active)
            {
              buf = std::get<std::string>(p.get());
            }

            // Use EnterReturnsTrue to confirm value
            if (ImGui::InputText(label.c_str(), &buf, ImGuiInputTextFlags_EnterReturnsTrue))
            {
              OSCAtomVector args;
              args.appendValue(buf);
              p.set(args);
            }

            // Track Active State to prevent overwriting while typing
            if (ImGui::IsItemActive())
            {
              m_edit->activeAddr = p.address;
            }
            else if (m_edit->activeAddr == p.address)
            {
              // Only clear if we were the one active
              m_edit->activeAddr = "";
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
void GUI::drawConfigurationSection()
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

// Draws one header per registered parameter section name (only that one, when `only` is given).
void GUI::drawParameterSections(const char* only)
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
            if (only && header != only) continue;
            if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                continue;

            if (header == "CV Analysis" && m_cv) {
                ImGui::TextColored(ImVec4(0,1,1,1), "Processors: %s", m_cv->processNames().c_str());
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
void GUI::drawPlotControls()
{
    ImGui::Separator();

    // --- Controls ---
    ImGui::Checkbox("Show Object Labels", &m_show_labels);
    ImGui::SameLine();
    ImGui::Checkbox("Lua Indices (+1)", &m_use_lua_indices);
    if (ImGui::Button("Analysis window (Cmd+A)")) m_show_analysis = !m_show_analysis;
    ImGui::Separator();

    float frame_time_ms = 1000.0f / ImGui::GetIO().Framerate;
    ImGui::Text("Application average %.3f ms/frame (%.1f FPS)", frame_time_ms, ImGui::GetIO().Framerate);
}

// Returns the persistent object IDs in the bundle's /ids message, or an empty vector.
std::vector<int> GUI::extractObjectIds(MapOSC& bundle)
{
    std::vector<int> current_ids;
    if (bundle.addressExists("/ids")) {
        const OSCAtomVector& idVal = bundle.getMessage("/ids");
        for(size_t i=0; i<idVal.size(); ++i) {
            if (idVal.typetag(i) == 'i') current_ids.push_back(idVal[i].getInt());
            else if (idVal.typetag(i) == 'f') current_ids.push_back((int)idVal[i].getFloat());
        }
    }
    return current_ids;
}

// Draws object ID labels over the background at each /center or /centroid position.
void GUI::drawObjectLabels(MapOSC& bundle, const std::vector<int>& current_ids)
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
                 
                 // Center/x are assumed normalized 0-1.
                 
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
void GUI::updateMonitoredData(MapOSC& bundle, const std::vector<int>& current_ids)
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
void GUI::drawRawOscTable(MapOSC& bundle)
{
    if(ImGui::CollapsingHeader("Raw OSC Data")) {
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
                        m_show_analysis = true;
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

// Draws the plots: one ImPlot plot per monitored address with a stats table under it. The caller
// owns the window.
void GUI::drawPlotsContent()
{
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
        ImGui::TextDisabled("No active plots. Click 'Plot' in the Raw OSC Data table.");
        m_plot_group_ui.clear();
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
            // X inverted: the newest sample is at the left edge and the trace moves rightward
            ImPlot::SetupAxes("t (s)", nullptr, ImPlotAxisFlags_Invert, yflags);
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
}

// Draws the "OSC Log" header with its freeze/clear/filter controls and table.
void GUI::drawOscLog()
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
            ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Args", ImGuiTableColumnFlags_WidthStretch);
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

void GUI::update(MapOSC& bundle, bool fresh)
{
    // A plot name seen for the first time (Lua's plot()) opens the Analysis window
    if (m_plot_store.getNewGroup()) m_show_analysis = true;

    if (!m_initialized) return;

    m_current_ids = extractObjectIds(bundle);
    if (fresh) updateMonitoredData(bundle, m_current_ids);
    if (!m_plot_paused) m_plot_store.prune(m_plot_store.now() - m_plot_window_s);
}

// The cue rows: the current cue when it is in neither list, the cue order, then lua-lib/cues.
// Clicking a row but the highlighted one records a pick.
void GUI::drawCueList()
{
    if (!ImGui::CollapsingHeader("Cues", ImGuiTreeNodeFlags_DefaultOpen)) return;

    const CueList& list = m_cue_list;
    const bool unlisted =
        list.number == 0 && !list.name.empty() &&
        std::find(list.shared.begin(), list.shared.end(), list.name) == list.shared.end();
    const size_t rows = list.order.size() + list.shared.size() + (unlisted ? 1 : 0);
    const size_t shown = std::min<size_t>(rows, 12);
    const float height = shown * ImGui::GetTextLineHeightWithSpacing() +
                         (list.shared.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing()) +
                         ImGui::GetStyle().WindowPadding.y * 2;

    ImGui::BeginChild("##cuelist", ImVec2(0, height), ImGuiChildFlags_Borders);
    int id = 0;
    if (unlisted)
    {
        ImGui::PushID(id++);
        ImGui::Selectable(("0  " + list.name).c_str(), true); // the current cue: a click does nothing
        ImGui::PopID();
    }
    for (size_t i = 0; i < list.order.size(); ++i)
    {
        const int n = static_cast<int>(i) + 1;
        const bool current = list.number > 0 ? n == list.number
                                             : (!list.name.empty() && list.order[i] == list.name);
        ImGui::PushID(id++);
        if (ImGui::Selectable((std::to_string(n) + "  " + list.order[i]).c_str(), current) &&
            !current)
            m_cue_pick = CuePick{n, ""};
        ImGui::PopID();
    }
    if (!list.shared.empty()) ImGui::SeparatorText("lua-lib/cues");
    for (const std::string& name : list.shared)
    {
        const bool current = list.number == 0 && name == list.name;
        ImGui::PushID(id++);
        if (ImGui::Selectable(name.c_str(), current) && !current)
            m_cue_pick = CuePick{0, name};
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void GUI::drawInspector(MapOSC& bundle)
{
    if (!m_initialized) return;

    useContext(m_op_ctx);
    m_edit = &m_op_edit;

    if (m_show_inspector) {
        placeInspectorWindow();
        ImGui::Begin("Analysis Inspector", &m_show_inspector);
        keepWindowOnDisplay();

        if (m_recorded_seconds)
        {
            const long s = static_cast<long>(*m_recorded_seconds);
            ImGui::TextColored(ImVec4(1.0f, 0.2f, 0.2f, 1.0f), "REC %ld:%02ld", s / 60, s % 60);
        }

        drawCueList();

        // --- Parameter Sections ---
        ImGui::SeparatorText("Parameters");

        drawConfigurationSection();
        drawParameterSections();
        drawPlotControls();
        drawObjectLabels(bundle, m_current_ids);

        ImGui::End();
    }
}

// Shows or hides the Analysis window to match m_show_analysis; the first show of a launch places it.
void GUI::syncAnalysisVisibility()
{
    const bool visible = glfwGetWindowAttrib(m_an_window, GLFW_VISIBLE) == GLFW_TRUE;
    if (m_show_analysis == visible) return;
    if (m_show_analysis) {
        if (!m_an_placed) {
            placeAnalysisWindow();
            m_an_placed = true;
        }
        glfwShowWindow(m_an_window);
    } else {
        glfwHideWindow(m_an_window);
    }
}

// To the right of the operator window's frame if that fits its monitor's work area, else to the
// left, else top-left of the work area.
void GUI::placeAnalysisWindow()
{
    constexpr int kGap = 8;
    int wx = 0, wy = 0, ww = 0, wh = 0, fl = 0, ft = 0, fr = 0, fb = 0;
    glfwGetWindowPos(m_window, &wx, &wy);
    glfwGetWindowSize(m_window, &ww, &wh);
    glfwGetWindowFrameSize(m_window, &fl, &ft, &fr, &fb);
    const int x0 = wx - fl, y0 = wy - ft, x1 = wx + ww + fr;

    int ax = 0, ay = 0, aw = 0, ah = 0;
    glfwGetWindowSize(m_an_window, &aw, &ah);
    const int outer_w = aw + fl + fr, outer_h = ah + ft + fb; // its frame, as the operator's

    int mx = 0, my = 0, mw = 0, mh = 0;
    if (GLFWmonitor* mon = monitorAt(wx + ww / 2.0, wy + wh / 2.0))
        glfwGetMonitorWorkarea(mon, &mx, &my, &mw, &mh);

    int ox = mx, oy = my; // outer top-left of the Analysis window
    if (x1 + kGap + outer_w <= mx + mw) {
        ox = x1 + kGap;
        oy = y0;
    } else if (x0 - kGap - outer_w >= mx) {
        ox = x0 - kGap - outer_w;
        oy = y0;
    }
    oy = std::max(my, std::min(oy, my + mh - outer_h));
    ax = ox + fl;
    ay = oy + ft;
    glfwSetWindowPos(m_an_window, ax, ay);
}

// The one ImGui window filling the OS window: a resizable two-column table, the parameter and data
// sections on the left, the plots on the right.
void GUI::drawAnalysisWindow(MapOSC& bundle)
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##analysis", nullptr, flags)) {
        const float avail_h = ImGui::GetContentRegionAvail().y;
        const float child_h = std::max(0.0f, avail_h - 2.0f * ImGui::GetStyle().CellPadding.y);
        if (ImGui::BeginTable("##analysis_cols", 2,
                              ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_NoSavedSettings)) {
            ImGui::TableSetupColumn("Data", ImGuiTableColumnFlags_WidthStretch, 0.4f);
            ImGui::TableSetupColumn("Plots", ImGuiTableColumnFlags_WidthStretch, 0.6f);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, avail_h);

            ImGui::TableSetColumnIndex(0);
            if (ImGui::BeginChild("##analysis_left", ImVec2(0, child_h))) {
                drawParameterSections("CV Analysis");
                drawRawOscTable(bundle);
                drawOscLog();
            }
            ImGui::EndChild();

            ImGui::TableSetColumnIndex(1);
            if (ImGui::BeginChild("##analysis_right", ImVec2(0, child_h)))
                drawPlotsContent();
            ImGui::EndChild();

            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void GUI::buildAnalysis(MapOSC& bundle)
{
    m_an_draw = nullptr;
    if (!m_initialized || !m_an_window) return;

    syncAnalysisVisibility();
    if (!m_show_analysis) return;

    // The backend's NewFrame may create GL objects: in this window's GL context
    glfwMakeContextCurrent(m_an_window);
    useContext(m_an_ctx);
    m_edit = &m_an_edit;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    drawAnalysisWindow(bundle);
    ImGui::Render();
    m_an_draw = ImGui::GetDrawData();

    m_edit = &m_op_edit;
    useContext(m_op_ctx);
    glfwMakeContextCurrent(m_window);
}

void GUI::presentAnalysis()
{
    if (!m_initialized || !m_an_window || !m_an_draw || !m_show_analysis) return;
    ImDrawData* draw = m_an_draw;
    m_an_draw = nullptr;

    glfwMakeContextCurrent(m_an_window);
    useContext(m_an_ctx);
    int fw = 0, fh = 0;
    glfwGetFramebufferSize(m_an_window, &fw, &fh);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, fw, fh);
    glClearColor(0.08f, 0.08f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(draw);
    glfwSwapBuffers(m_an_window); // interval 0: does not wait

    useContext(m_op_ctx);
    glfwMakeContextCurrent(m_window); // what swapAll leaves
}

void GUI::addOSCLog(const MapOSC& bundle)
{
    if (m_freeze_log) return;

    {
        std::lock_guard<std::mutex> lock(m_log_mutex);
        
        
        auto now = std::chrono::system_clock::now();
        std::time_t in_time_t = std::chrono::system_clock::to_time_t(now);
        std::stringstream ss;
        ss << std::put_time(std::localtime(&in_time_t), "%H:%M:%S");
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

