#include <iostream>
#include <thread>
#include <memory>
#include <chrono>
#include <random>
#include <cassert> // For assertions

// Include the headers for the classes we want to test
#include "cvglCVCamera.hpp"
#include "cvglVideoPlayer.hpp"

// Include the Lua and FFI components
#include "LuaManager.h"
#include "cvglAnalysisData.hpp" // Defines the AnalysisData struct
#include "MapOSC.hpp"

// A dummy callback function that does nothing.
void dummyFrameProcessor(cv::UMat& mat) {
    // This function is intentionally empty for testing.
}

// --- Test for cvglCVCamera ---
// ... (this function is unchanged)
bool test_cv_camera_atomics() {
    std::cout << "\n--- Running Test: cvglCVCamera Atomic Stress Test ---" << std::endl;
    auto camera = std::make_shared<cvglCVCamera>(0);

    if (!camera->hasCamera()) {
        std::cerr << "SKIPPED: Could not open default camera (ID 0)." << std::endl;
        return true; // Skip test if no camera
    }

    camera->setProcessFrameCallback(dummyFrameProcessor);
    camera->start();
    std::cout << "Camera thread started." << std::endl;

    // This "hammer" thread will rapidly call pause() on and off.
    std::thread hammer_thread([&camera]() {
        for (int i = 0; i < 20000; ++i) {
            camera->pause(true);
            camera->pause(false);
        }
    });

    std::cout << "Main thread: Waiting for 3 seconds while hammering..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(3));

    hammer_thread.join();
    std::cout << "Hammer thread finished." << std::endl;

    std::cout << "Main thread: Calling stop()... ";
    camera->stop(); // This is the critical part. It must not hang.
    std::cout << "OK. Program did not hang." << std::endl;

    return true;
}


// --- Test for cvglVideoPlayer ---
// ... (this function is unchanged)
bool test_video_player_atomics() {
    std::cout << "\n--- Running Test: cvglVideoPlayer Atomic Stress Test ---" << std::endl;
    auto player = std::make_shared<cvglVideoPlayer>();

    // IMPORTANT: You must change this to a valid video file path on your system.
    if (!player->loadFile("/Users/rgottfri/Documents/__rama/yarn-wire/4_moth-sun-to-end_HD.mov")) {
        std::cerr << "SKIPPED: Could not open video file. Please update path in test_main.cpp." << std::endl;
        return true; // Skip test if no video
    }

    player->setProcessFrameCallback(dummyFrameProcessor);
    player->start();
    std::cout << "Video player thread started." << std::endl;

    // This "hammer" thread will rapidly call pause() and setFrame().
    std::thread hammer_thread([&player]() {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<> distrib(0, player->getNumFrames() - 1);

        for (int i = 0; i < 10000; ++i) {
            player->pause(true);
            player->setFrame(distrib(gen)); // Hammer the frame seeking
            player->pause(false);
        }
    });

    std::cout << "Main thread: Waiting for 3 seconds while hammering..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(3));

    hammer_thread.join();
    std::cout << "Hammer thread finished." << std::endl;

    std::cout << "Main thread: Calling stop()... ";
    player->stop(); // This must not hang.
    std::cout << "OK. Program did not hang." << std::endl;

    return true;
}

// --- Test for Lua FFI Bridge ---
// This test verifies that C++ can call Lua and that Lua can correctly
// read C++ data and write to a C++ object via the FFI.
bool test_lua_ffi_bridge() {
    std::cout << "\n--- Running Test: Lua FFI Bridge Integration Test ---" << std::endl;

    // 1. Initialize the Lua Manager on the heap.
    auto luaManager = std::make_unique<LuaManager>();
    luaManager->loadScript("servers/tests/lua/test_script.lua");
    std::cout << "Lua script loaded." << std::endl;

    // 2. Create and initialize dummy C++ data with multiple contours.
    auto analysis_data = std::make_unique<AnalysisData>();
    const size_t num_test_contours = 5; // A larger number of points to test
    analysis_data->ncontours = num_test_contours;
    analysis_data->contour_area.resize(num_test_contours);
    analysis_data->center_x.resize(num_test_contours);

    // Populate with varied data so we can verify each one.
    for (size_t i = 0; i < num_test_contours; ++i) {
        analysis_data->contour_area[i] = 100.0 + (i * 10.0); // e.g., 100.0, 110.0, 120.0, ...
        analysis_data->center_x[i] = 0.5 + (i * 0.05);     // e.g., 0.5, 0.55, 0.6, ...
    }

    MapOSC bundle;

    // 3. Call the Lua function using the clean, high-level LuaManager API.
    std::cout << "Calling Lua function 'test_data_to_osc'..." << std::endl;
    luaManager->callFunctionWithDataAndBundle("test_data_to_osc", *analysis_data, bundle);
    std::cout << "Lua function returned." << std::endl;

    // 4. Verify the results in C++
    std::cout << "Verifying results..." << std::endl;
    bool success = true;

    if (!bundle.addressExists("/lua/status")) {
        std::cerr << "FAILED: OSC address '/lua/status' not found." << std::endl;
        success = false;
    } else {
        std::cout << "OK: Found /lua/status." << std::endl;
    }

    // Loop to verify the data for each of the 5 contours.
    for (size_t i = 0; i < num_test_contours; ++i) {
        // Lua index is 1-based, so we check for contour 1, 2, 3, ...
        int lua_idx = i + 1;

        // Check area for the current contour
        std::string area_address = "/lua/contour/" + std::to_string(lua_idx) + "/area";
        if (!bundle.addressExists(area_address)) {
            std::cerr << "FAILED: OSC address '" << area_address << "' not found." << std::endl;
            success = false;
        } else {
            float expected_area = 100.0f + (i * 10.0f);
            float actual_area = bundle[area_address].getFloat();
            if (std::abs(actual_area - expected_area) > 1e-5) {
                std::cerr << "FAILED: Area mismatch for contour " << lua_idx << ". Expected " << expected_area << ", got " << actual_area << std::endl;
                success = false;
            } else {
                std::cout << "OK: Area for contour " << lua_idx << " is correct." << std::endl;
            }
        }

        // Check center_x for the current contour
        std::string center_x_address = "/lua/contour/" + std::to_string(lua_idx) + "/center_x";
        if (!bundle.addressExists(center_x_address)) {
            std::cerr << "FAILED: OSC address '" << center_x_address << "' not found." << std::endl;
            success = false;
        } else {
            float expected_center_x = 0.5f + (i * 0.05f);
            float actual_center_x = bundle[center_x_address].getFloat();
            if (std::abs(actual_center_x - expected_center_x) > 1e-5) {
                std::cerr << "FAILED: Center X mismatch for contour " << lua_idx << ". Expected " << expected_center_x << ", got " << actual_center_x << std::endl;
                success = false;
            } else {
                std::cout << "OK: Center X for contour " << lua_idx << " is correct." << std::endl;
            }
        }
    }

    return success;
}


int main() {
    std::cout << "=================================" << std::endl;
    std::cout << "       RUNNING CVGL TESTS        " << std::endl;
    std::cout << "=================================" << std::endl;

    bool all_tests_passed = true;

    //all_tests_passed &= test_cv_camera_atomics();
    //all_tests_passed &= test_video_player_atomics();
    all_tests_passed &= test_lua_ffi_bridge(); // Add the new test here

    // We can add a placeholder for the DeckLink test for when you have the hardware
    // #ifdef WITH_BLACKMAGIC
    //     all_tests_passed &= test_decklink_camera_atomics();
    // #endif

    std::cout << "\n---------------------------------" << std::endl;
    if (all_tests_passed) {
        std::cout << "✅ All tests passed successfully." << std::endl;
    } else {
        std::cout << "❌ Some tests failed." << std::endl;
    }
    std::cout << "---------------------------------" << std::endl;

    return all_tests_passed ? 0 : 1;
}
