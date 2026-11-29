#include "CameraFactory.hpp"
#include "cvglCVCamera.hpp"
#include "cvglVideoPlayer.hpp"
#include <iostream>

#ifdef WITH_BLACKMAGIC
#include "cvglDeckLinkCamera.hpp"
#endif



bool CameraFactory::createProviders(const nlohmann::json& cameraConfigs, 
                                    std::vector<std::shared_ptr<cvglCameraBase>>& outProviders) 
{
    int camera_instance_id = 0;
    for (const auto &cam_config : cameraConfigs)
    {
        std::shared_ptr<cvglCameraBase> cam = nullptr;
        std::string type = cam_config.value("type", "");
        
        if (type == "decklink")
        {
#ifdef WITH_BLACKMAGIC
            cam = std::make_shared<cvglDeckLinkCamera>(cam_config["id"]);
#else
            std::cout << "Warning: Decklink camera (index " << camera_instance_id << ") skipped (WITH_BLACKMAGIC not defined)." << std::endl;
#endif
        }
        else if (type == "cv")
        {
            cam = std::make_shared<cvglCVCamera>(cam_config["id"]);
        }
        else if (type == "movie")
        {
            auto player = std::make_shared<cvglVideoPlayer>();
            if (player->loadFile(cam_config["path"]))
            {
                cam = player;
            }
            else
            {
                std::cerr << "Error: Failed to load movie " << cam_config["path"] << "." << std::endl;
            }
        }
        else
        {
            std::cout << "Warning: Unknown camera type '" << type << "' at index " << camera_instance_id << ". Inserting placeholder." << std::endl;
        }

        if (cam) {
            // ConfigLoader::load has already checked the value
            const Flip flip = flipFromName(cam_config.value("flip", "none")).value_or(Flip::None);
            cam->setFlip(flip);
            if(flip != Flip::None) std::cout << "Camera " << camera_instance_id << " (" << type << ") flip " << flipName(flip) << std::endl;
            outProviders.push_back(cam);
        } else {
             outProviders.push_back(nullptr); // Placeholder
        }
        
        camera_instance_id++;
    }
    return true;
}
