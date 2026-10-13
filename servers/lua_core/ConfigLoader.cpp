#include "ConfigLoader.hpp"
#include <fstream>
#include <iostream>
#include <cstdlib>

namespace fs = std::filesystem;
using json = nlohmann::json;

bool ConfigLoader::load(const std::string& configPath, const std::string& projectRoot, AppConfig& outConfig) {
    std::ifstream f(configPath);
    if (!f.is_open()) {
        std::cerr << "FATAL: Could not open configuration file: " << configPath << std::endl;
        return false;
    }

    json config;
    try {
        config = json::parse(f);
    } catch (json::parse_error& e) {
        std::cerr << "FATAL: Failed to parse config file: " << e.what() << std::endl;
        return false;
    }

    // OSC
    if (config.contains("osc")) {
        outConfig.osc_receive_port = config["osc"].value("receive_port", 8888);
        outConfig.osc_send_port = config["osc"].value("send_port", 9999);
        outConfig.osc_send_ip = config["osc"].value("send_ip", "127.0.0.1");
        // Special port for scsynth, with backward compatibility for "sc_port"
        outConfig.scsynth_port = config["osc"].value("scsynth_port", config["osc"].value("sc_port", -1));
        outConfig.scsynth_ip = config["osc"].value("scsynth_ip", config["osc"].value("sc_ip", "127.0.0.1"));
        // Deliberately still read, and deliberately no longer written in any
        // shipped config: the SC boot script assigns this ID (~groups pins
        // \source) and sends the clearable list with /sc/reset, which corrects
        // whatever we started with. Mirroring it here made it a number that had
        // to match on both sides. Kept as the value used before that message
        // arrives, and as an override for a server booted without a script.
        outConfig.sc_voice_group = config["osc"].value("voice_group", 1500);
    }

    // Lua
    if (config.contains("lua")) {
        outConfig.cue_directory = rebasePath(config["lua"].value("cue_directory", ""), projectRoot);
        outConfig.default_cue = config["lua"].value("default_cue", 0);
        outConfig.clock_rate = config["lua"].value("clock_rate", 1000);
        
        if (config["lua"].contains("cue_order_file")) {
            std::string f = config["lua"]["cue_order_file"].get<std::string>();
            if (f.size() > 4 && f.substr(f.size() - 4) == ".lua") {
                f = f.substr(0, f.size() - 4);
            }
            outConfig.cue_order_file = f;
        }

        if (config["lua"].contains("package_paths")) {
            for (const auto& el : config["lua"]["package_paths"]) {
                outConfig.package_paths.push_back(rebasePath(el.get<std::string>(), projectRoot));
            }
        }
    }

    // Paths
    if (config.contains("paths")) {
        outConfig.shader_dir_path = rebasePath(config["paths"].value("shader_directory", "./shaders/"), projectRoot);
    }

    // UI (MIDI/Keyboard)
    if (config.contains("ui")) {
        if (config["ui"].contains("midi") && config["ui"]["midi"].is_object()) {
            for (auto& [device, mapPath] : config["ui"]["midi"].items()) {
                if (mapPath.is_string()) {
                    outConfig.midi_mappings[device] = rebasePath(mapPath.get<std::string>(), projectRoot);
                }
            }
        }
        if (config["ui"].contains("keyboard")) {
            outConfig.keyboard_map_path = rebasePath(config["ui"]["keyboard"].get<std::string>(), projectRoot);
        }
    }

    // Cameras
    if (config.contains("cameras")) {
        outConfig.camera_configs = config["cameras"];
    }

    return true;
}

std::string ConfigLoader::animismRoot() {
    const char* env = std::getenv("ANIMISM_ROOT");
    if (!env || !*env) return "";
    std::error_code ec;
    if (!fs::is_directory(fs::path(env), ec)) return "";
    return env;
}

std::string ConfigLoader::rebasePath(const std::string& p, const std::string& projectRoot) {
    if (p.empty() || projectRoot.empty()) return p;

    // Handle wildcards for existence check by stripping them
    std::string check_path = p;
    size_t wildcard_pos = p.find('?');
    if (wildcard_pos != std::string::npos) {
        size_t last_slash = p.rfind('/', wildcard_pos);
        if (last_slash != std::string::npos) {
            check_path = p.substr(0, last_slash);
        } else {
            check_path = ".";
        }
    }

    fs::path path(p);
    fs::path check_fs_path(check_path);

    if (path.is_relative()) {
        // 1. Try Project Root
        fs::path projected = fs::path(projectRoot) / path;
        fs::path projected_check = fs::path(projectRoot) / check_fs_path;

        if (fs::exists(projected_check)) return projected.string();

        // Special case: 'cues' likely wants projection even if empty
        if (p.find("cues") != std::string::npos) return projected.string();

        // 2. Try Repo Root
        fs::path proj_root_fs(projectRoot);
        if (proj_root_fs.has_parent_path() && proj_root_fs.parent_path().has_parent_path()) {
            fs::path repo_root = proj_root_fs.parent_path().parent_path();
            fs::path global_path = repo_root / path;
            fs::path global_check = repo_root / check_fs_path;
            if (fs::exists(global_check)) return global_path.string();
        }

        // 3. Try ANIMISM_ROOT (repo source tree, set by launch_animism.sh)
        std::string animRoot = animismRoot();
        if (!animRoot.empty()) {
            fs::path anim_path = fs::path(animRoot) / path;
            if (fs::exists(fs::path(animRoot) / check_fs_path)) {
                std::cout << "[ConfigLoader] '" << p << "' resolved via ANIMISM_ROOT -> " << anim_path.string() << std::endl;
                return anim_path.string();
            }
        }

        // 4. Fallback to CWD
        fs::path cwd = fs::current_path();
        if (fs::exists(cwd / check_fs_path)) {
            std::cout << "[ConfigLoader] '" << p << "' resolved via cwd -> " << (cwd / path).string() << std::endl;
            return (cwd / path).string();
        }
    }
    return p;
}
