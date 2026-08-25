#pragma once
#include "json.hpp"
#include <string>
#include <vector>
#include <unordered_map>

// Shared Application Configuration Structure
// Used by both the Core Library components (like GUI) and the Application layer (ConfigLoader)
struct AppConfig {
    // OSC Settings
    int osc_receive_port = 8888;
    int osc_send_port = 9999; // General purpose OSC send port (e.g., sclang, Max/MSP)
    std::string osc_send_ip = "127.0.0.1";
    int scsynth_port = -1;    // Special purpose port for scsynth, -1 means disabled
    std::string scsynth_ip = "127.0.0.1";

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
    int clock_rate = 1000;
    std::vector<std::string> package_paths;

    // UI Settings
    std::unordered_map<std::string, std::string> midi_mappings;
    std::string keyboard_map_path;

    // Paths
    std::string shader_dir_path;

    // Camera Settings (Raw JSON objects to be processed by factory)
    nlohmann::json camera_configs;
};
