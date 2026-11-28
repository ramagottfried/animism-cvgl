#pragma once

#include "json.hpp"
#include <string>
#include <vector>


#include <unordered_map>

// Forward declarations
class IControllable;
namespace cvgl {
    class CameraProvider;
}

#include "AppConfig.hpp"

class ConfigLoader {
public:
    // Parses the "osc" section into outConfig; false (with a FATAL line) on an error.
    static bool parseOsc(const nlohmann::json& osc, AppConfig& outConfig);
    // Parses the "screen" section into outConfig; false (with a FATAL line) on an error.
    static bool parseScreen(const nlohmann::json& screen, AppConfig& outConfig);
    // Parses the "record" section into outConfig; false (with a FATAL line) on an error.
    static bool parseRecord(const nlohmann::json& record, AppConfig& outConfig);
    static bool load(const std::string& configPath, const std::string& projectRoot, AppConfig& outConfig);
    
    // Helper to rebase paths relative to project root
    // $ANIMISM_ROOT (set by launch_animism.sh) if it is an existing directory, else "".
    static std::string animismRoot();
    static std::string rebasePath(const std::string& path, const std::string& projectRoot);
};
