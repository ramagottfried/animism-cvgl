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
#include "LuaShowRunner.h"
#include "cvglAnalysisData.hpp"
#include "MapOSC.hpp"

// --- FFI Initialization ---
// Include the actual FFI headers directly. This is cleaner and safer.
#include "MapOSC_FFI.h"
#include "CVAnalysis_FFI.h"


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

// --- Test for LuaShowRunner ---
// This test verifies the full stateful cueing system.
bool test_lua_show_runner() {
    std::cout << "\n--- Running Test: LuaShowRunner State and Cueing ---" << std::endl;

    // 1. Initialize LuaManager and FFIs
    auto luaManager = std::make_unique<LuaManager>();
    // The LuaManager constructor now handles FFI init

    // 2. Define the application's Lua directory structure.
    // This configuration now lives at the top level, not inside the manager.
    std::vector<std::string> lua_paths = {
        "lua-lib/?.lua",
        "lua-lib/engine/?.lua",
        "lua-lib/cues/?.lua"
    };

    // 3. Configure the cue system via the manager
    bool success = luaManager->initializeCueSystem("lua-lib/engine/cue_manager.lua", lua_paths);
    assert(success && "Failed to initialize Lua cue system.");
    if (!success) return false;

    // 4. Create the show runner, which is now simple to construct
    LuaShowRunner showRunner(luaManager.get());

    // 5. Run the test logic...
    std::cout << ">>> Sending initial OSC command: /cue 1, /gain 0.7" << std::endl;
    MapOSC setupBundle;
    setupBundle.addMessage("/cue", 1);
    setupBundle.addMessage("/gain", 0.7);
    showRunner.processOSC(setupBundle);

    // 5. Simulate the main application loop
    AnalysisData dummyAnalysisData;

    // --- Frame 0 (Init frame) ---
    MapOSC outputBundle_frame0;
    showRunner.processFrame(dummyAnalysisData, outputBundle_frame0);
    std::cout << "Frame 0 Output: ";
    outputBundle_frame0.print();

    // --- Robust Verification ---
    // First, check if the key exists before trying to access it with .at()
    const std::string resonance_addr = "/filter/resonance";
    if (!outputBundle_frame0.addressExists(resonance_addr))
    {
        std::cerr << "FAILED (Frame 0): Key '" << resonance_addr << "' not found in output bundle. The Lua init script may have failed or is incorrect." << std::endl;
        success = false;
    }
    else
    {
        // Key exists, now we can safely access it and check the value.
        float expected_resonance = 0.7f;
        float actual_resonance = outputBundle_frame0.at(resonance_addr).getFloat();
        if (std::abs(actual_resonance - expected_resonance) > 1e-5) {
            std::cerr << "FAILED (Frame 0): Resonance mismatch. Expected " << expected_resonance << ", got " << actual_resonance << std::endl;
            success = false;
        } else {
            std::cout << "OK (Frame 0): Initial resonance is correct." << std::endl;
        }
    }

    // --- Simulate some time passing ---
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // --- Frame 1 (Update frame) ---
    std::cout << "\n>>> Sending state update OSC command: /rate 2.0\n" << std::endl;
    MapOSC updateBundle;
    updateBundle.addMessage("/rate", 2.0); // Change the animation speed
    showRunner.processOSC(updateBundle);

    MapOSC outputBundle_frame1;
    showRunner.processFrame(dummyAnalysisData, outputBundle_frame1);
    std::cout << "Frame 1 Output: ";
    outputBundle_frame1.print();

    // The rate change will affect the calculation. We can check that the update
    // function is producing the expected values.
    if (outputBundle_frame1.addressExists("/filter/resonance")) {
        std::cerr << "FAILED (Frame 1): /filter/resonance should only be in the init bundle." << std::endl;
        success = false;
    } else {
        std::cout << "OK (Frame 1): /filter/resonance not present in update, as expected." << std::endl;
    }

    if (!outputBundle_frame1.addressExists("/filter/cutoff")) {
        std::cerr << "FAILED (Frame 1): /filter/cutoff not found in update bundle." << std::endl;
        success = false;
    } else {
        std::cout << "OK (Frame 1): /filter/cutoff is present, as expected." << std::endl;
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
    all_tests_passed &= test_lua_show_runner(); // Use the new, more comprehensive test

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
