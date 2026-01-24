#pragma once

#include "json.hpp"
#include "cvglCameraBase.hpp"
#include <vector>
#include <memory>
#include <unordered_map>

class CameraFactory {
public:
    static bool createProviders(const nlohmann::json& cameraConfigs, 
                                std::vector<std::shared_ptr<cvglCameraBase>>& outProviders,
                                std::unordered_map<int, int>& outFlipMap);
};
