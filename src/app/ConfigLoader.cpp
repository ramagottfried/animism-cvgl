#include "app/ConfigLoader.hpp"
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <limits>
#include <map>

namespace fs = std::filesystem;
using json = nlohmann::json;

// The screen section: {"size": [width, height], "views": [...]}, both optional. size is two
// positive integers; views a non-empty array of {"name", "region", "paces", "flip"}
// (docs/output-plan.md). Prints a FATAL line naming the value and returns false on
// anything else.
bool ConfigLoader::parseScreen(const json& screen, AppConfig& out) {
    if (!screen.is_object()) {
        std::cerr << "FATAL: \"screen\" must be an object" << std::endl;
        return false;
    }
    for (const auto& [key, value] : screen.items()) {
        if (key != "size" && key != "views") {
            std::cerr << "FATAL: screen." << key
                      << " is not a known key (only \"size\", \"views\")" << std::endl;
            return false;
        }
    }
    if (screen.contains("size")) {
        const json& size = screen["size"];
        auto positiveInt = [](const json& v) {
            return v.is_number_integer() && v.get<long long>() > 0 &&
                   v.get<long long>() <= std::numeric_limits<int>::max();
        };
        if (!size.is_array() || size.size() != 2 || !positiveInt(size[0]) ||
            !positiveInt(size[1])) {
            std::cerr << "FATAL: screen.size must be [width, height], two positive integers; got "
                      << size.dump() << std::endl;
            return false;
        }
        out.screen_width = size[0].get<int>();
        out.screen_height = size[1].get<int>();
    }
    if (!screen.contains("views")) return true;

    const json& views = screen["views"];
    if (!views.is_array() || views.empty()) {
        std::cerr << "FATAL: screen.views must be a non-empty array of views; got "
                  << views.dump() << std::endl;
        return false;
    }
    std::vector<ViewConfig> parsed;
    int paces = -1;
    for (size_t i = 0; i < views.size(); ++i) {
        const json& v = views[i];
        const std::string at = "screen.views[" + std::to_string(i) + "]";
        if (!v.is_object()) {
            std::cerr << "FATAL: " << at << " must be an object; got " << v.dump() << std::endl;
            return false;
        }
        for (const auto& [key, value] : v.items()) {
            if (key != "name" && key != "region" && key != "paces" &&
                key != "flip") {
                std::cerr << "FATAL: " << at << "." << key
                          << " is not a known key (\"name\", \"region\", \"paces\", \"flip\")"
                          << std::endl;
                return false;
            }
        }
        ViewConfig view;
        if (!v.contains("name") || !v["name"].is_string() || v["name"].get<std::string>().empty()) {
            std::cerr << "FATAL: " << at << ".name is required and must be a non-empty string"
                      << std::endl;
            return false;
        }
        view.name = v["name"].get<std::string>();
        for (const ViewConfig& other : parsed) {
            if (other.name == view.name) {
                std::cerr << "FATAL: " << at << ".name \"" << view.name
                          << "\" is used by an earlier view; names must be unique" << std::endl;
                return false;
            }
        }
        if (v.contains("region")) {
            const json& r = v["region"];
            bool good = r.is_array() && r.size() == 4;
            for (size_t k = 0; good && k < 4; ++k) good = r[k].is_number();
            if (good) {
                const double x = r[0].get<double>(), y = r[1].get<double>();
                const double w = r[2].get<double>(), h = r[3].get<double>();
                constexpr double slack = 1e-6;
                good = w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= 1 + slack &&
                       y + h <= 1 + slack;
                if (good)
                    view.region = {float(x), float(y), float(w), float(h)};
            }
            if (!good) {
                std::cerr << "FATAL: " << at << " (\"" << view.name
                          << "\").region must be [x, y, w, h] in screen 0-1, w and h above 0, "
                             "inside the screen; got "
                          << r.dump() << std::endl;
                return false;
            }
        }
        if (v.contains("flip")) {
            const std::optional<Flip> flip =
                v["flip"].is_string() ? flipFromName(v["flip"].get<std::string>()) : std::nullopt;
            if (!flip) {
                std::cerr << "FATAL: " << at << " (\"" << view.name
                          << "\").flip must be \"none\", \"x\", \"y\" or \"xy\"; got "
                          << v["flip"].dump() << std::endl;
                return false;
            }
            view.flip = *flip;
        }
        if (v.contains("paces")) {
            if (!v["paces"].is_boolean()) {
                std::cerr << "FATAL: " << at << " (\"" << view.name
                          << "\").paces must be true or false; got " << v["paces"].dump()
                          << std::endl;
                return false;
            }
            view.paces = v["paces"].get<bool>();
            if (view.paces) {
                if (paces >= 0) {
                    std::cerr << "FATAL: at most one view paces; both \"" << parsed[paces].name
                              << "\" and \"" << view.name << "\" do" << std::endl;
                    return false;
                }
                paces = int(parsed.size());
            }
        }
        parsed.push_back(std::move(view));
    }
    if (paces < 0) parsed.front().paces = true;
    out.screen_views = std::move(parsed);
    return true;
}

// The record section: {"codec": "prores" | "h264", "rate": 1-240}, both optional. Prints a FATAL
// line naming the value and returns false on anything else.
bool ConfigLoader::parseRecord(const json& record, AppConfig& out) {
    if (!record.is_object()) {
        std::cerr << "FATAL: \"record\" must be an object" << std::endl;
        return false;
    }
    for (const auto& [key, value] : record.items()) {
        if (key != "codec" && key != "rate") {
            std::cerr << "FATAL: record." << key << " is not a known key (\"codec\", \"rate\")"
                      << std::endl;
            return false;
        }
    }
    if (record.contains("codec")) {
        const json& codec = record["codec"];
        if (!codec.is_string() || (codec.get<std::string>() != "prores" &&
                                   codec.get<std::string>() != "h264")) {
            std::cerr << "FATAL: record.codec must be \"prores\" or \"h264\"; got "
                      << codec.dump() << std::endl;
            return false;
        }
        out.record_codec = codec.get<std::string>();
    }
    if (record.contains("rate")) {
        const json& rate = record["rate"];
        if (!rate.is_number_integer() || rate.get<long long>() < 1 || rate.get<long long>() > 240) {
            std::cerr << "FATAL: record.rate must be an integer from 1 to 240; got " << rate.dump()
                      << std::endl;
            return false;
        }
        out.record_rate = rate.get<int>();
    }
    return true;
}

// The osc section. Prints a FATAL line naming the fix and returns false on anything wrong:
// the app must not run with routing different from what the file says.
bool ConfigLoader::parseOsc(const json& osc, AppConfig& out) {
    if (!osc.is_object()) {
        std::cerr << "FATAL: \"osc\" must be an object" << std::endl;
        return false;
    }

    // Replaced keys are errors, not fallbacks (docs/osc-routing-plan.md).
    static const std::pair<const char*, const char*> oldKeys[] = {
        {"send_ip", "destinations.sclang"},   {"send_port", "destinations.sclang"},
        {"scsynth_ip", "destinations.scsynth"}, {"scsynth_port", "destinations.scsynth"},
        {"sc_ip", "destinations.scsynth"},    {"sc_port", "destinations.scsynth"},
    };
    bool bad = false;
    for (const auto& [key, replacement] : oldKeys) {
        if (osc.contains(key)) {
            std::cerr << "FATAL: osc." << key << " is no longer supported; use osc." << replacement
                      << " ({\"ip\": ..., \"port\": ...}) instead" << std::endl;
            bad = true;
        }
    }
    if (bad) return false;

    out.osc_receive_port = osc.value("receive_port", 8888);

    if (osc.contains("destinations")) {
        const json& dests = osc["destinations"];
        if (!dests.is_object()) {
            std::cerr << "FATAL: osc.destinations must be an object of name -> {ip, port}" << std::endl;
            return false;
        }
        for (const auto& [name, d] : dests.items()) {
            if (!d.is_object()) {
                std::cerr << "FATAL: osc.destinations." << name << " must be an object {ip, port}" << std::endl;
                return false;
            }
            // A root the engine owns always means that subsystem, and a name is matched as one
            // address segment.
            if (name.empty() || name.find('/') != std::string::npos) {
                std::cerr << "FATAL: osc.destinations." << name
                          << ": a destination name must be one non-empty address segment"
                          << std::endl;
                return false;
            }
            static const std::map<std::string, std::string> reserved = {
                {"sc", "scsynth's"},
                {"cv", "CV analysis's"},
                {"gl", "the scene's"},
                {"video", "the video source's"},
                {"anim", "the app's"}};
            if (auto r = reserved.find(name); r != reserved.end()) {
                std::cerr << "FATAL: osc.destinations." << name << ": /" << name << "/ is "
                          << r->second << " root, so no destination can use that name"
                          << (name == "sc" ? " (name that destination \"scsynth\")" : "")
                          << std::endl;
                return false;
            }
            AppConfig::OscDestination dest;
            if (d.contains("ip")) {
                if (!d["ip"].is_string() || d["ip"].get<std::string>().empty()) {
                    std::cerr << "FATAL: osc.destinations." << name << ".ip must be a non-empty string" << std::endl;
                    return false;
                }
                dest.ip = d["ip"].get<std::string>();
            }
            if (!d.contains("port") || !d["port"].is_number_integer() || d["port"].get<int>() <= 0 ||
                d["port"].get<int>() > 65535) {
                std::cerr << "FATAL: osc.destinations." << name << ".port must be an integer 1-65535" << std::endl;
                return false;
            }
            dest.port = d["port"].get<int>();
            out.osc_destinations[name] = dest;
        }
    }

    if (osc.contains("status")) {
        const json& st = osc["status"];
        if (!st.is_array()) {
            std::cerr << "FATAL: osc.status must be a list of destination names" << std::endl;
            return false;
        }
        for (const auto& el : st) {
            if (!el.is_string()) {
                std::cerr << "FATAL: osc.status must contain only destination names (strings)" << std::endl;
                return false;
            }
            const std::string name = el.get<std::string>();
            if (!out.osc_destinations.count(name)) {
                std::cerr << "FATAL: osc.status names \"" << name
                          << "\", which is not in osc.destinations" << std::endl;
                return false;
            }
            out.osc_status.push_back(name);
        }
    }

    // The SC boot script assigns this ID (~groups pins \source) and sends the clearable list
    // with /sc/reset, which corrects it. This is the value used before that message arrives,
    // and an override for a server booted without a script.
    out.sc_voice_group = osc.value("voice_group", 1500);
    return true;
}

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
        try {
            if (!parseOsc(config["osc"], outConfig)) return false;
        } catch (json::exception& e) {
            std::cerr << "FATAL: bad \"osc\" section in " << configPath << ": " << e.what() << std::endl;
            return false;
        }
    }

    // Screen
    if (config.contains("screen")) {
        if (!parseScreen(config["screen"], outConfig)) return false;
    }

    // Record
    if (config.contains("record")) {
        if (!parseRecord(config["record"], outConfig)) return false;
    }

    // Lua
    if (config.contains("lua")) {
        const std::string cueDir = config["lua"].value("cue_directory", "");
        outConfig.cue_directory = rebasePath(cueDir, projectRoot);
        // A cue folder named "...cues..." that does not exist yet still belongs to the project.
        if (!cueDir.empty() && !projectRoot.empty() && fs::path(cueDir).is_relative() &&
            cueDir.find("cues") != std::string::npos &&
            !fs::exists(fs::path(projectRoot) / cueDir)) {
            outConfig.cue_directory = (fs::path(projectRoot) / cueDir).string();
        }
        if (config["lua"].contains("default_cue") && config["lua"]["default_cue"].is_string()) {
            outConfig.default_cue_name = config["lua"]["default_cue"].get<std::string>();
        } else {
            outConfig.default_cue = config["lua"].value("default_cue", 0);
        }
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
    if (config.contains("paths") && config["paths"].contains("shader_directory")) {
        std::cerr << "[ConfigLoader] paths.shader_directory is no longer used; list shader folders in paths.shaders" << std::endl;
    }
    if (config.contains("paths") && config["paths"].contains("shaders")) {
        const auto& shaders = config["paths"]["shaders"];
        if (!shaders.is_array()) {
            std::cerr << "FATAL: paths.shaders must be an array of strings" << std::endl;
            return false;
        }
        for (const auto& el : shaders) {
            if (!el.is_string()) {
                std::cerr << "FATAL: paths.shaders must be an array of strings" << std::endl;
                return false;
            }
            outConfig.shader_paths.push_back(rebasePath(el.get<std::string>(), projectRoot));
        }
    } else {
        outConfig.shader_paths = { rebasePath("shader-lib/", projectRoot) };
    }
    if (config.contains("paths") && config["paths"].contains("models")) {
        const auto& models = config["paths"]["models"];
        if (!models.is_array()) {
            std::cerr << "FATAL: paths.models must be an array of strings" << std::endl;
            return false;
        }
        for (const auto& el : models) {
            if (!el.is_string()) {
                std::cerr << "FATAL: paths.models must be an array of strings" << std::endl;
                return false;
            }
            outConfig.model_paths.push_back(rebasePath(el.get<std::string>(), projectRoot));
        }
    } else {
        outConfig.model_paths = { rebasePath("models/", projectRoot) };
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
        if (outConfig.camera_configs.is_array()) {
            for (size_t i = 0; i < outConfig.camera_configs.size(); ++i) {
                json& cam = outConfig.camera_configs[i];
                // A movie's path resolves like every other config path (project folder first).
                if (cam.is_object() && cam.value("type", "") == "movie" && cam.contains("path") &&
                    cam["path"].is_string()) {
                    cam["path"] = rebasePath(cam["path"].get<std::string>(), projectRoot);
                }
                if (!cam.is_object() || !cam.contains("flip")) continue;
                const json& f = cam["flip"];
                if (!f.is_string() || !flipFromName(f.get<std::string>())) {
                    std::cerr << "FATAL: cameras[" << i
                              << "].flip must be \"none\", \"x\", \"y\" or \"xy\"; got "
                              << f.dump() << std::endl;
                    return false;
                }
            }
        }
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
