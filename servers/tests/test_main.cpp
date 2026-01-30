#include "json.hpp"
#include <cassert> // For assertions
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
using json = nlohmann::json;

// Include the headers for the classes we want to test
#include "cvglCVCamera.hpp"
#include "cvglVideoPlayer.hpp"

// Include the Lua and FFI components
#include "LuaShowRunner.h"
#include "MapOSC.hpp"
#include "SuperColliderManager.hpp"
#include "cvglAnalysisData.hpp"

// --- FFI Initialization ---
// Include the actual FFI headers directly. This is cleaner and safer.
#include "CVAnalysis_FFI.h"
#include "LuaWrapper.h"
#include "MapOSC_FFI.h"
#include "SuperColliderManager_FFI.h"

// A dummy callback function that does nothing.
void dummyFrameProcessor(cv::UMat &mat)
{
  // This function is intentionally empty for testing.
}

bool test_supercollider_manager()
{
  std::cout << "\n--- Running Test: SuperColliderManager Verification ---" << std::endl;
  bool success = true;

  SuperColliderManager scm;

  // 1. Verify ID Generation
  int id1 = scm.getNextId();
  int id2 = scm.getNextId();
  if (id2 != id1 + 1)
  {
    std::cerr << "FAILED: ID generation is not incremental." << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: ID generation is incremental." << std::endl;
  }

  // 2. Verify Node Registration & Janitor
  scm.registerNode(id1, "sine", 100); // 100ms duration
  if (scm.getActiveNodeCount() != 1)
  {
    std::cerr << "FAILED: Node count incorrectly reported after registration." << std::endl;
    success = false;
  }

  // Simulate time passing > 100ms + buffer? No, let's just check manual cleanup first.
  scm.onNodeEnd(id1);
  if (scm.getActiveNodeCount() != 0)
  {
    std::cerr << "FAILED: Node count incorrect after onNodeEnd." << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: Node lifecycle (register -> end) works." << std::endl;
  }

  // 3. Verify Janitor logic
  int id3 = scm.getNextId();
  scm.registerNode(id3, "kick", 10);                           // 10ms short life
  std::this_thread::sleep_for(std::chrono::milliseconds(600)); // Wait > 500ms safety buffer

  scm.runJanitor();
  if (scm.getActiveNodeCount() != 0)
  {
    std::cerr << "FAILED: Janitor did not clean up expired node." << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: Janitor cleanup works." << std::endl;
  }

  // 4. Verify Timestamps
  uint64_t ts = scm.getTimestamp(0.0);
  if (ts == 0)
  {
    std::cerr << "FAILED: Timestamp generation returned 0." << std::endl;
    success = false;
  }

  if (scm.getImmediateTag() != 1)
  {
    std::cerr << "FAILED: Immediate tag is not 1." << std::endl;
    success = false;
  }

  return success;
}

// Helper for FFI test
template <typename T> void pushObjectToLua(LuaWrapper &lua, T &obj, const char *metatableName)
{
  void *userdata = lua.newUserdata(sizeof(T *));
  *static_cast<T **>(userdata) = &obj;
  lua.getMetatable(metatableName);
  lua.setMetatableOnUserdata();
}

bool test_supercollider_ffi()
{
  std::cout << "\n--- Running Test: SuperColliderManager FFI ---" << std::endl;
  bool success = true;

  SuperColliderManager mgr;
  LuaWrapper lua;

  // Init FFI
  SuperColliderManager_FFI::init(lua.ptr());

  // Register global 'sc'
  pushObjectToLua(lua, mgr, "cvgl.SuperColliderManager");
  lua_setglobal(lua.ptr(), "sc");

  // Test 1: nextID
  // mgr.reset(); // No reset available, default start is 2000
  lua.evalString("return sc:nextID()");
  if (!lua.isNumber(-1))
  {
    std::cerr << "FAILED: sc:nextID() did not return a number" << std::endl;
    success = false;
  }
  else
  {
    int id = lua.getInt(-1);
    if (id != 2000)
    {
      std::cerr << "FAILED: sc:nextID() expected 2000, got " << id << std::endl;
      success = false;
    }
  }
  lua.pop(1);

  // Test 2: timestamp
  lua.evalString("return sc:timestamp(0.1)");
  if (!lua.isNumber(-1))
  {
    std::cerr << "FAILED: sc:timestamp() did not return a number" << std::endl;
    success = false;
  }
  else
  {
    double ts = lua.getDouble(-1);
    if (ts < 1000000.0)
    {
      std::cerr << "FAILED: sc:timestamp() returned suspicious value: " << ts << std::endl;
      success = false;
    }
  }
  lua.pop(1);

  // Test 3: immediate
  lua.evalString("return sc:immediate()");
  if (!lua.isNumber(-1))
  {
    std::cerr << "FAILED: sc:immediate() did not return a number" << std::endl;
    success = false;
  }
  else
  {
    double imm = lua.getDouble(-1);
    if (imm != 1.0)
    {
      std::cerr << "FAILED: sc:immediate() expected 1.0, got " << imm << std::endl;
      success = false;
    }
  }
  lua.pop(1);

  if (success)
    std::cout << "OK: SuperColliderManager FFI tests passed." << std::endl;
  return success;
}

// --- Test for cvglCVCamera ---
// ... (this function is unchanged)
bool test_cv_camera_atomics()
{
  std::cout << "\n--- Running Test: cvglCVCamera Atomic Stress Test ---" << std::endl;
  auto camera = std::make_shared<cvglCVCamera>(0);

  if (!camera->hasCamera())
  {
    std::cerr << "SKIPPED: Could not open default camera (ID 0)." << std::endl;
    return true; // Skip test if no camera
  }

  camera->setProcessFrameCallback(dummyFrameProcessor);
  camera->start();
  std::cout << "Camera thread started." << std::endl;

  // This "hammer" thread will rapidly call pause() on and off.
  std::thread hammer_thread(
      [&camera]()
      {
        for (int i = 0; i < 20000; ++i)
        {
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
bool test_video_player_atomics()
{
  std::cout << "\n--- Running Test: cvglVideoPlayer Atomic Stress Test ---" << std::endl;
  auto player = std::make_shared<cvglVideoPlayer>();

  // IMPORTANT: You must change this to a valid video file path on your system.
  if (!player->loadFile("/Users/rgottfri/Documents/__rama/yarn-wire/"
                        "4_moth-sun-to-end_HD.mov"))
  {
    std::cerr << "SKIPPED: Could not open video file. Please update path in "
                 "test_main.cpp."
              << std::endl;
    return true; // Skip test if no video
  }

  player->setProcessFrameCallback(dummyFrameProcessor);
  player->start();
  std::cout << "Video player thread started." << std::endl;

  // This "hammer" thread will rapidly call pause() and setFrame().
  std::thread hammer_thread(
      [&player]()
      {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<> distrib(0, player->getNumFrames() - 1);

        for (int i = 0; i < 10000; ++i)
        {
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
bool test_lua_show_runner()
{
  std::cout << "\n--- Running Test: LuaShowRunner State and Cueing ---" << std::endl;

  // 1. Load configuration
  std::ifstream f("test_config.json");
  if (!f.is_open())
  {
    std::cerr << "FAILED: Could not open test_config.json. Ensure it is in the working directory."
              << std::endl;
    return false;
  }

  json config;
  try
  {
    config = json::parse(f);
  }
  catch (json::parse_error &e)
  {
    std::cerr << "FAILED: JSON parse error: " << e.what() << std::endl;
    return false;
  }

  std::vector<std::string> lua_paths;
  if (config["lua"].contains("package_paths"))
  {
    for (const auto &p : config["lua"]["package_paths"])
    {
      lua_paths.push_back(p.get<std::string>());
    }
  }

  std::string cue_dir = config["lua"].value("cue_directory", "fixtures/");
  std::string cue_order = config["lua"].value("cue_order_file", "set-cue-order");
  int default_cue = config["lua"].value("default_cue", 1);

  SuperColliderManager scm;

  // 2. Create the show runner
  LuaShowRunner showRunner(&scm, lua_paths, cue_dir, cue_order, default_cue, 0, {});

  // 3. Run the test logic...
  std::cout << ">>> Sending initial OSC command: /cue 1, /gain 0.7" << std::endl;
  MapOSC setupBundle;
  setupBundle.addMessage("/cue", 1);
  setupBundle.addMessage("/gain", 0.7);
  showRunner.oscToLua(setupBundle);

  // Wait a bit for cue load and time progression
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  // 5. Simulate the main application loop
  AnalysisData dummyAnalysisData;
  dummyAnalysisData.frame_time =
      std::chrono::system_clock::now(); // Fix: Prevent staleness check failure
  bool success = true;

  // --- Frame 0 (Init frame) ---
  MapOSC outputBundle_frame0;
  showRunner.frameDataToLua(dummyAnalysisData, outputBundle_frame0);
  std::cout << "Frame 0 Output: ";
  outputBundle_frame0.print();

  // --- Robust Verification ---
  // The 'init' function runs during the first tick, which happened during processOSC.
  // The output from 'init' is stored in pendingCVSettings.
  MapOSC pendingSettings = showRunner.consumePendingCVSettings();
  const std::string resonance_addr = "/filter/resonance";

  if (!pendingSettings.addressExists(resonance_addr))
  {
    std::cerr << "FAILED (Frame 0): Key '" << resonance_addr
              << "' not found in pending settings. The Lua init script may have "
                 "failed or is incorrect."
              << std::endl;
    // Debug print keys
    std::cerr << "Available keys in pending: ";
    for (auto &p : pendingSettings.getMap())
      std::cerr << p.first << " ";
    std::cerr << std::endl;
    success = false;
  }
  else
  {
    // Key exists, now we can safely access it and check the value.
    float expected_resonance = 0.7f;
    float actual_resonance = pendingSettings.at(resonance_addr).getFloat();
    if (std::abs(actual_resonance - expected_resonance) > 1e-5)
    {
      std::cerr << "FAILED (Frame 0): Resonance mismatch. Expected " << expected_resonance
                << ", got " << actual_resonance << std::endl;
      success = false;
    }
    else
    {
      std::cout << "OK (Frame 0): Initial resonance is correct (found in pending settings)."
                << std::endl;
    }
  }

  // --- Simulate some time passing ---
  std::this_thread::sleep_for(std::chrono::milliseconds(500));

  // --- Frame 1 (Update frame) ---
  std::cout << "\n>>> Sending state update OSC command: /rate 2.0\n" << std::endl;
  MapOSC updateBundle;
  updateBundle.addMessage("/rate", 2.0); // Change the animation speed
  showRunner.oscToLua(updateBundle);

  MapOSC outputBundle_frame1;
  dummyAnalysisData.frame_time = std::chrono::system_clock::now(); // Update time for next frame
  showRunner.frameDataToLua(dummyAnalysisData, outputBundle_frame1);
  std::cout << "Frame 1 Output: ";
  outputBundle_frame1.print();

  // The rate change will affect the calculation. We can check that the update
  // function is producing the expected values.
  if (outputBundle_frame1.addressExists("/filter/resonance"))
  {
    std::cerr << "FAILED (Frame 1): /filter/resonance should only be in the "
                 "init bundle."
              << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK (Frame 1): /filter/resonance not present in update, as expected." << std::endl;
  }

  if (!outputBundle_frame1.addressExists("/filter/cutoff"))
  {
    std::cerr << "FAILED (Frame 1): /filter/cutoff not found in update bundle." << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK (Frame 1): /filter/cutoff is present, as expected." << std::endl;
  }

  return success;
}

bool test_timetags()
{
  std::cout << "\n--- Running Test: OSC Timetag Verification ---" << std::endl;
  bool success = true;

  // 1. Verify OSC_TIME_IMMEDIATE value
  if (OSC_TIME_IMMEDIATE != 1ULL)
  {
    std::cerr << "FAILED: OSC_TIME_IMMEDIATE is not 1." << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: OSC_TIME_IMMEDIATE is 1." << std::endl;
  }

  // 2. Verify Timetag Generation
  uint64_t now = MapOSC::computeTimetag(0.0);
  uint64_t later = MapOSC::computeTimetag(1.0);

  // High 32 bits = seconds. Difference should be roughly 1 second * 2^32.
  // Actually, just check that later > now.
  if (later <= now)
  {
    std::cerr << "FAILED: computeTimetag(1.0) <= computeTimetag(0.0)" << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: Timetag increases with time/offset." << std::endl;
  }

  // 3. Verify Serialization/Deserialization
  MapOSC bundle;
  uint64_t expectedTag = MapOSC::computeTimetag(0.5);
  bundle.setTimetag(expectedTag);
  bundle.addMessage("/test", 123);

  std::string serialized = bundle.getSerializedString();

  MapOSC deserialized(serialized.size(), (char *)serialized.data());
  uint64_t actualTag = deserialized.getTimetag();

  if (actualTag != expectedTag)
  {
    std::cerr << "FAILED: Timetag mismatch after serialization." << std::endl;
    std::cerr << "Expected: " << expectedTag << ", Got: " << actualTag << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: Timetag preserved through serialization." << std::endl;
  }

  return success;
}

bool test_manual_bundle_construction()
{
  std::cout << "\n--- Running Test: Manual Bundle Construction ---" << std::endl;
  bool success = true;

  // 1. Setup simulated data
  MapOSC bundle;
  bundle.addMessage("/sc/01/s_new", 100);
  bundle.addMessage("/sc/02/s_new", 200);
  // Add timetag
  // MapOSC doesn't easily let us add a timetag message with a double that gets read as uint64
  // unless we mimic the Lua behavior or just trust the default.
  // For the test, let's skip explicit timetag message and rely on default immediate or check logic
  // separately. Actually, let's add it to verify extraction. We need to add a double that
  // represents our uint64 if that's what the logic expects? Logic: if (typetag == 'd') scTimetag =
  // (uint64_t)atom.getFloat(); So:
  bundle.addMessage("/sc/sc_timetag", (double)123456789.0);

  // 2. Call Manager
  SuperColliderManager scm;
  std::vector<char> buffer;
  scm.processSCMessages(bundle, buffer);

  // 3. Verification
  // Check Header
  if (strncmp(buffer.data(), "#bundle", 8) != 0)
  {
    std::cerr << "FAILED: Bundle header invalid." << std::endl;
    success = false;
  }

  // Check Timetag (network order!)
  // Note: double 123456789.0 -> uint64 123456789
  uint64_t expectedTag = 123456789;
  uint64_t tagInBuf = *((uint64_t *)(buffer.data() + 8));
  if (tagInBuf != MapOSC::hostToNet64(expectedTag))
  {
    std::cerr << "FAILED: Timetag mismatch. Got: " << MapOSC::hostToNet64(tagInBuf)
              << " Expected: " << expectedTag << std::endl;
    success = false;
  }

  // Check Messages
  std::string bufStr(buffer.data(), buffer.size());
  int count = 0;
  size_t pos = 0;
  while ((pos = bufStr.find("/s_new", pos)) != std::string::npos)
  {
    count++;
    pos += 6;
  }

  if (count != 2)
  {
    std::cerr << "FAILED: Expected 2 occurrences of /s_new, found " << count << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: Correctly generated multiple /s_new messages." << std::endl;
  }

  return success;
}

int main()
{
  std::cout << "=================================" << std::endl;
  std::cout << "       RUNNING CVGL TESTS        " << std::endl;
  std::cout << "=================================" << std::endl;

  bool all_tests_passed = true;

  // all_tests_passed &= test_cv_camera_atomics();
  // all_tests_passed &= test_video_player_atomics();
  all_tests_passed &= test_lua_show_runner();            // Use the new, more comprehensive test
  all_tests_passed &= test_timetags();                   // Verify timetag functionality
  all_tests_passed &= test_supercollider_manager();      // Verify SuperColliderManager
  all_tests_passed &= test_supercollider_ffi();          // Verify SC FFI
  all_tests_passed &= test_manual_bundle_construction(); // Verify manual construction

  // We can add a placeholder for the DeckLink test for when you have the
  // hardware #ifdef WITH_BLACKMAGIC
  //     all_tests_passed &= test_decklink_camera_atomics();
  // #endif

  std::cout << "\n---------------------------------" << std::endl;
  if (all_tests_passed)
  {
    std::cout << "✅ All tests passed successfully." << std::endl;
  }
  else
  {
    std::cout << "❌ Some tests failed." << std::endl;
  }
  std::cout << "---------------------------------" << std::endl;

  return all_tests_passed ? 0 : 1;
}
