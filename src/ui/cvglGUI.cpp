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
#include "imgui_internal.h" // ImGuiInputEvent: mirrorQueuedMouse edits the input queue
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

void cvglGUI::shutdown()
{
    if (m_initialized) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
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
    // Before NewFrame: it picks the hovered window from the mouse position it applies.
    mirrorQueuedMouse();
    ImGui::NewFrame();

    m_frame_count++;
}

// Mirrors the mouse positions queued for ImGui, so it only ever sees positions in the mirrored
// GUI's coordinates. io.MousePos is not touched: it changes only when an event is applied, and
// flipping it in place would flip it again every frame the mouse does not move.
//
// Each event is flipped once, tracked by id, because NewFrame can leave events queued for the
// next frame (trickled behind a click). Those leftovers are already in the old mode's
// coordinates, so they are flipped again only when the mirror setting changed.
void cvglGUI::mirrorQueuedMouse()
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const float width = g.IO.DisplaySize.x;
    const bool mirror = m_mirror_x.load();
    const bool toggled = (mirror != m_mirror_applied);
    m_mirror_applied = mirror;

    bool posQueued = false;
    for (ImGuiInputEvent& e : g.InputEventsQueue) {
        const bool fresh = e.EventId > m_last_mirrored_event;
        if (fresh) m_last_mirrored_event = e.EventId;
        if (e.Type != ImGuiInputEventType_MousePos) continue;
        posQueued = true;
        // -FLT_MAX is "no mouse" (the cursor left the window), not a position.
        if ((fresh ? mirror : toggled) && e.MousePos.PosX != -FLT_MAX)
            e.MousePos.PosX = width - e.MousePos.PosX;
    }

    // On a toggle, io.MousePos is still in the old mode's coordinates. With no new position
    // queued to replace it, a click without moving the mouse first would land on the widget at
    // the unmirrored spot.
    if (toggled && !posQueued && ImGui::IsMousePosValid(&g.IO.MousePos)) {
        g.IO.AddMousePosEvent(width - g.IO.MousePos.x, g.IO.MousePos.y);
        m_last_mirrored_event = g.InputEventsNextEventId - 1;
    }
}

void cvglGUI::render()
{
    if (!m_initialized) return;

    // Rendering
    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();

    // Handle Render Mirroring
    if (m_mirror_x && draw_data)
    {
        float displayWidth = draw_data->DisplaySize.x;
        
        for (int n = 0; n < draw_data->CmdListsCount; n++)
        {
            ImDrawList* cmd_list = draw_data->CmdLists[n];
            
            // Flip Vertices
            for (int i = 0; i < cmd_list->VtxBuffer.Size; i++)
            {
                cmd_list->VtxBuffer.Data[i].pos.x = displayWidth - cmd_list->VtxBuffer.Data[i].pos.x;
            }
            
            // Flip Clip Rects
            for (int i = 0; i < cmd_list->CmdBuffer.Size; i++)
            {
                ImDrawCmd* pcmd = &cmd_list->CmdBuffer.Data[i];
                // Swap and flip X coordinates of clip rect (x=min, z=max)
                float oldMinX = pcmd->ClipRect.x;
                float oldMaxX = pcmd->ClipRect.z;
                
                pcmd->ClipRect.x = displayWidth - oldMaxX;
                pcmd->ClipRect.z = displayWidth - oldMinX;
            }
        }
    }

    ImGui_ImplOpenGL3_RenderDrawData(draw_data);
    
    // Update and Render additional Platform Windows (if Viewports enabled, currently commented out in Init)
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        GLFWwindow* backup_current_context = glfwGetCurrentContext();
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
        glfwMakeContextCurrent(backup_current_context);
    }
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
    ImGui::Checkbox("Auto-Fit Y-Range", &m_autofit_y);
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
                 // Given getPlotRange assumes 0-1 for center/x, we assume normalized.
                 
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

// Feeds monitored addresses into the plot history and drops stale plots; runs every frame.
void cvglGUI::updateMonitoredData(MapOSC& bundle, const std::vector<int>& current_ids)
{
    for(const auto& addr : m_monitored_addresses) {
        if (bundle.addressExists(addr)) {
             const OSCAtomVector& val = bundle.getMessage(addr.c_str());
             
             // Heuristic: If sizes match, use ID mapping
             bool use_ids = (!current_ids.empty() && val.size() == current_ids.size());

             for(size_t i=0; i < val.size(); ++i) {
                 char t = val.typetag(i);
                 if (t == 'f' || t == 'd' || t == 'i') {
                     
                     // Generate Key: Use ID if available, else Index
                     std::string suffix;
                     int objID = -1;
                     
                     if (use_ids) {
                         objID = current_ids[i];
                         int displayID = objID + (m_use_lua_indices ? 1 : 0);
                         suffix = "[ID:" + std::to_string(displayID) + "]";
                     } else {
                         // If no ID, we can treat index as a pseudo-ID for sorting if we wanted, 
                         // but let's keep it clean.
                         // Also offset index if using Lua mode?
                         int displayIndex = (int)i + (m_use_lua_indices ? 1 : 0);
                         suffix = (val.size() == 1) ? "" : ("[" + std::to_string(displayIndex) + "]");
                         objID = (int)i; // Fallback to index as ID
                     }
                     
                     std::string key = addr + suffix;
                     float v = val[i].getFloat();
                     updatePlotData(key, v, 0.0f, 1.0f, objID, addr);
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
                        // Cleanup plots: remove exact match or array children (Index or ID style)
                        for (auto it = m_plot_history.begin(); it != m_plot_history.end(); ) {
                            // Match "addr" OR "addr[..."
                            bool match = (it->first == addr) || 
                                         (it->first.size() > addr.size() && it->first.substr(0, addr.size()) == addr && it->first[addr.size()] == '[');
                            
                            if (match) {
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

// Draws the "Live Plots" header and one plot per entry in the plot history.
void cvglGUI::drawLivePlots()
{
    if(ImGui::CollapsingHeader("Live Plots")) {
         // Iterate through active plots in sorted order (by ID)
         std::vector<std::string> plotKeys;
         for(auto& [key, pd] : m_plot_history) {
             plotKeys.push_back(key);
         }

         // Custom Sort: Base Address asc, then ID asc (using stored metadata)
         std::sort(plotKeys.begin(), plotKeys.end(), [this](const std::string& a, const std::string& b) {
             const auto& pdA = m_plot_history.at(a);
             const auto& pdB = m_plot_history.at(b);
             
             // 1. Compare cached Base Address
             if (pdA.baseAddress != pdB.baseAddress) {
                 return pdA.baseAddress < pdB.baseAddress;
             }
             
             // 2. Same base, compare stored objectIDs
             return pdA.objectID < pdB.objectID;
         });

         for(const auto& key : plotKeys) {
              PlotData& pd = m_plot_history[key];
              
              float scaleMin = 0.0f;
              float scaleMax = 1.0f;

              if (m_autofit_y) {
                  // Dynamic Mode: Scan the circular buffer for current min/max
                  // This allows zooming in on small signals and adapting to changes
                  float localMin = FLT_MAX;
                  float localMax = -FLT_MAX;
                  
                  for(int i=0; i<PLOT_HISTORY_SIZE; ++i) {
                      float v = pd.values[i];
                      if (v < localMin) localMin = v;
                      if (v > localMax) localMax = v;
                  }
                  
                  // Add 10% padding
                  float range = localMax - localMin;
                  if (range < 0.001f) range = 0.1f; // Prevent flat line zoom-in to infinity
                  
                  scaleMin = localMin - range * 0.1f;
                  scaleMax = localMax + range * 0.1f;
              } else {
                  // Stable Mode: Latch to the Preset Range, but Expand if signal goes outside.
                  scaleMin = pd.min; // Preset Min
                  scaleMax = pd.max; // Preset Max
                  
                  // Expand if history exceeds preset
                  if (pd.global_min < scaleMin) scaleMin = pd.global_min;
                  if (pd.global_max > scaleMax) scaleMax = pd.global_max;
                  
                  // Safety padding if range is zero
                  if (scaleMax - scaleMin < 0.001f) { scaleMax += 0.5f; scaleMin -= 0.5f; }
              }

              float currentVal = pd.values[(pd.offset - 1 + PLOT_HISTORY_SIZE) % PLOT_HISTORY_SIZE];

              // Construct label with stats
              // Refactored to display stats on a second line to prevent truncation
              ImGui::Text("%s", key.c_str());
              
              // Use a slightly dimmed color for stats
              ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(180, 180, 180, 255));
              ImGui::Text("Cur: %.3f | Min: %.3f | Max: %.3f", currentVal, pd.global_min, pd.global_max);
              ImGui::PopStyleColor();

              // Plot with hidden label "##Key" so it doesn't duplicate the text
              std::string hiddenLabel = "##" + key;
              ImGui::PlotLines(hiddenLabel.c_str(), pd.values, PLOT_HISTORY_SIZE, pd.offset,
                               nullptr, scaleMin, scaleMax, ImVec2(0, 80.0f));
         }
         
         if (m_plot_history.empty()) {
             ImGui::TextDisabled("No active plots. Click 'Plot' in the table above.");
         }
    }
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

void cvglGUI::drawInspector(MapOSC& bundle)
{
    if (!m_initialized || !m_show_inspector) return;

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

    // Data update (independent of UI visibility); labels draw between the ID extract and the update
    std::vector<int> current_ids = extractObjectIds(bundle);
    drawObjectLabels(bundle, current_ids);
    updateMonitoredData(bundle, current_ids);

    drawRawOscTable(bundle);
    drawLivePlots();
    drawOscLog();

    ImGui::End();
}

// Helper to determine stable plot ranges based on OSC address
static void getPlotRange(const std::string& addr, float& outMin, float& outMax) {
    // Default: 0..1 (Safe for most normalized CV data)
    outMin = 0.0f;
    outMax = 1.0f;

    // --- Normalized [0, 1] ---
    if (addr.find("/area") != std::string::npos || 
        addr.find("/eccentricity") != std::string::npos ||
        addr.find("/elongation") != std::string::npos ||
        addr.find("/verticality") != std::string::npos || 
        addr.find("/focus") != std::string::npos ||
        addr.find("/centroid/x") != std::string::npos || 
        addr.find("/centroid/y") != std::string::npos || 
        addr.find("/center/x") != std::string::npos || 
        addr.find("/center/y") != std::string::npos ||
        addr.find("/isconvex") != std::string::npos ||
        addr.find("/convex") != std::string::npos) 
    {
        outMin = 0.0f; outMax = 1.0f;
        return;
    }

    // --- Angles [0, 180/360] ---
    if (addr.find("/angle") != std::string::npos) {
        outMin = 0.0f; outMax = 360.0f; // Safe upper bound
        return;
    }

    // --- Pixel Stats [0, 255] ---
    if (addr.find("/pix/") != std::string::npos) {
        // Most channels (R,G,B, L,A,B, S) are 0-255 in 8-bit.
        // H is 0-180 but 0-255 covers it.
        // Sobel/Flow might be float and smaller/larger, but 255 is a reasonable start
        // compared to 0-1.
        outMin = 0.0f; outMax = 255.0f;
        return;
    }

    // --- Counts [0, 10+] ---
    if (addr.find("/count") != std::string::npos) {
        outMin = 0.0f; outMax = 10.0f;
        return;
    }
    
    // --- Large / Unknown (Pixels, etc.) ---
    if (addr.find("/parimeter") != std::string::npos || 
        addr.find("/dist") != std::string::npos )
    {
        outMin = 0.0f; outMax = 1000.0f; // Arbitrary starts, will expand
        return;
    }
}

void cvglGUI::updatePlotData(const std::string& key, float value, float minHint, float maxHint, int objectID, const std::string& baseAddress)
{
    PlotData& pd = m_plot_history[key];
    pd.values[pd.offset] = value;
    pd.offset = (pd.offset + 1) % PLOT_HISTORY_SIZE;
    
    // Store metadata
    if (objectID != -1) pd.objectID = objectID;
    if (!baseAddress.empty()) pd.baseAddress = baseAddress;

    // Use the preset logic if minHint/maxHint are default, or override them
    // Actually, we should just use our new helper to set the "Base" range if not set
    // But updatePlotData takes hints. Let's just calculate presets here.
    float pMin, pMax;
    getPlotRange(key, pMin, pMax);
    
    pd.min = pMin;
    pd.max = pMax;
    pd.last_update_frame = m_frame_count;
    
    // Update global stable ranges
    if (value < pd.global_min) pd.global_min = value;
    if (value > pd.global_max) pd.global_max = value;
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

