#pragma once

#include "json.hpp"
#include "CameraBase.hpp"
#include <vector>
#include <memory>
#include <unordered_map>

class CameraFactory {
public:
    static bool createProviders(const nlohmann::json& cameraConfigs, 
                                std::vector<std::shared_ptr<CameraBase>>& outProviders);
};
