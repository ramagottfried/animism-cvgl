#pragma once

#include "json.hpp"
#include <string>
#include <vector>
#include <memory>
#include <filesystem>
#include <unordered_map>

// Forward declarations
class IControllable;
namespace cvgl {
    class CameraProvider;
}

struct AppConfig {
    // OSC Settings
    int osc_receive_port = 8888;
    int osc_send_port = 9999;
    std::string osc_send_ip = "127.0.0.1";
    int sc_port = 57120;
    std::string sc_ip = "127.0.0.1";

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

class ConfigLoader {
public:
    static bool load(const std::string& configPath, const std::string& projectRoot, AppConfig& outConfig);
    
    // Helper to rebase paths relative to project root
    static std::string rebasePath(const std::string& path, const std::string& projectRoot);
};
