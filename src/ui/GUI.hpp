#pragma once

#include <optional>
#include <utility>
#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>
#include <mutex>
#include <cfloat> 
#include <functional>
#include "io/MapOSC.hpp"
#include "lua/CueList.hpp"
#include "ui/PlotStore.hpp"

#include "utils/AppConfig.hpp"
#include <imgui.h>
#include <glm/glm.hpp>

struct GLFWwindow;
struct Parameter;
struct ImPlotContext;

class GUI
{
public:
    GUI();
    ~GUI();

    // Lifecycle. Two ImGui + ImPlot contexts: the operator window's (the picture, the inspector)
    // and the Analysis window's own OS window, which is not a view. installAppCallbacks gives
    // the Analysis window the app's key callback and user pointer; it runs before that window's
    // ImGui init, which chains to whatever callback was set first. Every public call that touches
    // ImGui sets the context it means and leaves the operator one current.
    void init(GLFWwindow* operatorWindow,
              const std::function<void(GLFWwindow*)>& installAppCallbacks);
    void shutdown();

    // Frame Loop
    void beginFrame();
    // buildFrame ends the ImGui frame; drawFrame sends the result to the bound
    // framebuffer, nothing before the first buildFrame. Draw data stays valid until the next
    // beginFrame.
    void buildFrame();
    void drawFrame();

    // True while the GUI of that window's context owns the input -- typing a value into a drag
    // field, or clicking a widget. Input handling checks these before handing a
    // key/click to a cue, so editing the GUI doesn't also fire show triggers. Read from the io of
    // the context the window belongs to; false for any other window, and after shutdown.
    bool wantsKeyboard(GLFWwindow* window) const;
    bool wantsMouse(GLFWwindow* window) const;
    // True only while a text field is being typed into (a slider in its edit box included).
    // Cue-navigation keys go to the field then, not to the cue runner.
    bool wantsTextInput(GLFWwindow* window) const;

    // UI Content
    // Data, once per frame, whichever windows are shown. fresh: the bundle is new since the last
    // call; monitored addresses are recorded only then.
    void update(MapOSC& bundle, bool fresh);
    // Operator context, between beginFrame and buildFrame.
    void drawInspector(MapOSC& bundle);
    // Analysis context: builds the frame on the CPU (no-op while hidden); presentAnalysis renders
    // it in the Analysis window's GL context and swaps (never waits), after the views' swap.
    void buildAnalysis(MapOSC& bundle);
    void presentAnalysis();

    // While set, the inspector shows red "REC m:ss" first in its window (it is the GUI, so it is
    // never in the recording or on a projector whose GUI is hidden). Main thread.
    void setRecordedSeconds(std::optional<double> seconds) { m_recorded_seconds = seconds; }

    // The inspector's "Cue" menu: the snapshot to show (per frame, before drawInspector), and
    // the entry chosen since the last call, if any. Main thread.
    void setCueList(const CueList& list) { m_cue_list = list; }
    std::optional<CuePick> takeCuePick() { return std::exchange(m_cue_pick, std::nullopt); }

    // Configuration Setter
    void setConfig(const AppConfig& config);

    // OSC Log
    void addOSCLog(const MapOSC& bundle);
    
    // CV Integration
    void setCV(class CVPipeline* cv) { m_cv = cv; }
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

    bool m_show_inspector = true; 
    bool m_show_labels = false;   
    bool m_show_analysis = false; // the Analysis window: Plots, Raw OSC, OSC log, CV Analysis
    bool m_use_lua_indices = true; // Default to Lua (1-based) indexing for display
    // Camera texcoords (top-left origin) -> window points, where the camera picture sits in the
    // window; the object labels use it. Main thread only.
    void setCameraToWindow(const glm::mat3& m) { m_camera_to_window = m; }

private:
    // The steps of drawInspector(), in call order
    void placeInspectorWindow();
    void drawConfigurationSection();
    // only: draw just the section of that name; nullptr draws every section
    void drawParameterSections(const char* only = nullptr);
    void drawParameterWidgets(const std::vector<const Parameter*>& params);
    void drawPlotControls();
    std::vector<int> extractObjectIds(MapOSC& bundle);
    void drawObjectLabels(MapOSC& bundle, const std::vector<int>& current_ids);
    void updateMonitoredData(MapOSC& bundle, const std::vector<int>& current_ids);
    void drawPlotsContent();
    void drawAnalysisWindow(MapOSC& bundle);
    void syncAnalysisVisibility();
    void placeAnalysisWindow();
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

    // The two contexts; useContext makes one current (ImGui and ImPlot together).
    struct Context {
        ImGuiContext* imgui = nullptr;
        ImPlotContext* plot = nullptr;
    };
    void useContext(const Context& c) const;
    Context m_op_ctx;
    Context m_an_ctx;
    GLFWwindow* m_an_window = nullptr; // the Analysis window; not a view
    bool m_an_placed = false;          // placed beside the operator window on this launch
    ImDrawData* m_an_draw = nullptr;   // built by buildAnalysis, rendered by presentAnalysis

    // State for String Input, one per context: the context not editing would otherwise clear the
    // address every frame. m_edit is the one of the context being drawn.
    struct StringEdit {
        std::unordered_map<std::string, std::string> buffers;
        std::string activeAddr;
    };
    StringEdit m_op_edit;
    StringEdit m_an_edit;
    StringEdit* m_edit = &m_op_edit;
    std::vector<int> m_current_ids; // the bundle's /ids, read by update()

    // Plots (Analysis window): the samples, and the window's own state (main thread)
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


    // CV Reference for the running processors
    class CVPipeline* m_cv = nullptr;
    
    std::function<void()> m_custom_config_draw;
    std::optional<double> m_recorded_seconds;
    CueList m_cue_list;
    std::optional<CuePick> m_cue_pick;
    void drawCueMenu();
};
