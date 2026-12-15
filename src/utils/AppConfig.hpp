#pragma once
#include "gl/Transform2D.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <map>
#include <string>
#include <vector>
#include <unordered_map>

// One window of the screen's output (docs/output-plan.md): `name` is its title, `region` the
// part of the screen it shows as [x, y, w, h] in screen 0-1 (top-left origin, Y down), `paces`
// whether its display paces the loop, `flip` how its copy of the screen is turned.
struct ViewConfig {
    std::string name;
    std::array<float, 4> region{0, 0, 1, 1};
    bool paces = false;
    Flip flip = Flip::None;
};

// Shared Application Configuration Structure
// Used by both the Core Library components (like GUI) and the Application layer (ConfigLoader)
struct AppConfig {
    // The screen's size in pixels from "screen.size"; 0, 0 when the key is absent.
    int screen_width = 0, screen_height = 0;

    // The views from "screen.views". Never empty, and exactly one paces: the default is one view
    // of the whole screen, and the loader sets `paces` on the first when none does. Read only by
    // Views::open.
    std::vector<ViewConfig> screen_views{{"cvgl", {0, 0, 1, 1}, true}};

    // The "record" section: the preset ("prores" or "h264") and the output rate in frames per
    // second (1-240). Read only by the recorder's constructor.
    std::string record_codec = "prores";
    int record_rate = 60;

    // OSC Settings
    int osc_receive_port = 8888;

    // Named send destinations (docs/osc-routing-plan.md). Each is one persistent connected
    // socket. "scsynth" is reserved (cue output /sc/*, /notify); "sclang" is where /getBuffers
    // goes. Any destination may be absent; there is no default.
    struct OscDestination {
        std::string ip = "127.0.0.1";
        int port = -1;
    };
    std::map<std::string, OscDestination> osc_destinations;

    // Names of destinations that receive the app's /anim/* status messages. Validated against
    // osc_destinations at load; nothing sends status yet (docs/app-status-protocol.md).
    std::vector<std::string> osc_status;

    // Node ID of the group every dynamic voice is spawned into, and the only
    // group the app is allowed to clear at startup. Must not collide with a
    // synth node ID (the boot script's ~nodes, exported to
    // proj/<name>/sc_send_map.lua) and must be outside
    // SuperColliderManager's allocator range.
    int sc_voice_group = 1500;

    // Lua Settings
    std::string cue_directory;
    std::string cue_order_file;
    int default_cue = 0;
    // lua.default_cue given as a cue name instead of a number; empty when it is a number.
    std::string default_cue_name;
    int clock_rate = 1000;
    std::vector<std::string> package_paths;

    // UI Settings
    std::unordered_map<std::string, std::string> midi_mappings;
    std::string keyboard_map_path;

    // Paths
    std::vector<std::string> shader_paths;
    std::vector<std::string> model_paths;

    // Camera Settings (Raw JSON objects to be processed by factory)
    nlohmann::json camera_configs;
};
