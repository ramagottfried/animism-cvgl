#include "CameraFactory.hpp"
#include "cvglCVCamera.hpp"
#include "cvglVideoPlayer.hpp"
#include <iostream>

#ifdef WITH_BLACKMAGIC
#include "cvglDeckLinkCamera.hpp"
#endif



bool CameraFactory::createProviders(const nlohmann::json& cameraConfigs, 
                                    std::vector<std::shared_ptr<cvglCameraBase>>& outProviders,
                                    std::unordered_map<int, int>& outFlipMap) 
{
    int camera_instance_id = 0;
    for (const auto &cam_config : cameraConfigs)
    {
        std::string type = cam_config.value("type", "");
        if (type == "decklink")
        {
#ifdef WITH_BLACKMAGIC
            outProviders.push_back(std::make_shared<cvglDeckLinkCamera>(cam_config["id"]));
            outFlipMap[camera_instance_id] = cam_config.value("flip", 0);
#else
            std::cout << "Warning: Decklink camera (index " << camera_instance_id << ") skipped (WITH_BLACKMAGIC not defined)." << std::endl;
            outProviders.push_back(nullptr); 
#endif
            camera_instance_id++;
        }
        else if (type == "cv")
        {
            outProviders.push_back(std::make_shared<cvglCVCamera>(cam_config["id"]));
            outFlipMap[camera_instance_id] = cam_config.value("flip", 0);
            std::cout << "flip for cv cam " << outFlipMap[camera_instance_id] << std::endl;
            camera_instance_id++;
        }
        else if (type == "movie")
        {
            auto player = std::make_shared<cvglVideoPlayer>();
            if (player->loadFile(cam_config["path"]))
            {
                outProviders.push_back(player);
                outFlipMap[camera_instance_id] = cam_config.value("flip", 0);
            }
            else
            {
                std::cerr << "Error: Failed to load movie " << cam_config["path"] << ". Inserting placeholder." << std::endl;
                outProviders.push_back(nullptr);
            }
            camera_instance_id++;
        }
        else
        {
            std::cout << "Warning: Unknown camera type '" << type << "' at index " << camera_instance_id << ". Inserting placeholder." << std::endl;
            outProviders.push_back(nullptr);
            camera_instance_id++;
        }
    }
    return true;
}
