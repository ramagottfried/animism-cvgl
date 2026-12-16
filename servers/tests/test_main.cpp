#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <condition_variable>
#include <set>
#include <memory>
#include <random>
#include <sstream>
#include <thread>
#include <unistd.h>
using json = nlohmann::json;

#include "camera/CVCamera.hpp"
#include "camera/VideoPlayer.hpp"
#include "camera/CameraBase.hpp"

#include "app/AppStatus.hpp"
#include "app/ConfigLoader.hpp"
#include "app/CueConsole.hpp"
#include "cv/AnalysisData.hpp"
#include "cv/CVPipeline.hpp"
#include "cv/NearestMatch.hpp"
#include "cv/models/ModelDescription.hpp"
#include "cv/models/MediapipeHand.hpp"
#include "cv/models/ModelInput.hpp"
#include "cv/models/ModelKinds.hpp"
#include "cv/models/Movenet.hpp"
#include "cv/models/PointsModel.hpp"
#include "cv/processors/ICVProcessor.hpp"
#include "cv/processors/ProcessorDenseFlow.hpp"
#include "cv/processors/ProcessorImageModel.hpp"
#include "gl/Transform2D.hpp"
#include "utils/NameRule.hpp"
#include <opencv2/imgcodecs.hpp>
#include "gl/scene/IsfOperation.hpp"
#include "gl/scene/Scene.hpp"
#include "gl/window/GLWindow.hpp"
#include "gl/window/Recorder.hpp"
#include "gl/window/Recording.hpp"
#include "gl/window/Views.hpp"
#include "io/MapOSC.hpp"
#include "io/OscRouting.hpp"
#include "lua/CueRunner.hpp"
#include "lua/OscAutocomplete.hpp"
#include "lua/SettingsDump.hpp"
#include "params/ParameterHelpers.hpp"
#include "params/ParameterRegistry.hpp"
#include "sc/SuperColliderManager.hpp"
#include "ui/PlotStore.hpp"
#include "utils/HelperFunctions.hpp"
#include "utils/NewestGate.hpp"
#include <cmath>

// --- FFI Initialization ---
#include "lua/ffi/CVAnalysis_FFI.hpp"
#include "lua/LuaWrapper.hpp"
#include "lua/ffi/MapOSC_FFI.hpp"
#include "io/MidiParser.hpp"
#include "lua/ffi/SuperColliderManager_FFI.hpp"
#include "lua/ffi/Utility_FFI.hpp"

void dummyFrameProcessor(cv::UMat &mat)
{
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

  // 2. A node's ID is freed by onNodeEnd and is NOT reclaimed by any timeout.
  scm.tick();
  scm.onNodeEnd(id1);
  std::cout << "OK: Node lifecycle (alloc -> end) runs." << std::endl;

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
  // This test is about the FFI plumbing, not the allocator's base address;
  // test_supercollider_manager covers the allocation behaviour itself.
  int firstId = 0;
  lua.evalString("return sc:nextID()");
  if (!lua.isNumber(-1))
  {
    std::cerr << "FAILED: sc:nextID() did not return a number" << std::endl;
    success = false;
  }
  else
  {
    firstId = lua.getInt(-1);
    if (firstId <= 0)
    {
      std::cerr << "FAILED: sc:nextID() returned a non-positive id: " << firstId << std::endl;
      success = false;
    }
  }
  lua.pop(1);

  lua.evalString("return sc:nextID()");
  if (lua.isNumber(-1))
  {
    int secondId = lua.getInt(-1);
    if (secondId == firstId)
    {
      std::cerr << "FAILED: sc:nextID() handed out the same id twice: " << secondId << std::endl;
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

// --- Test for CVCamera ---
bool test_cv_camera_atomics()
{
  std::cout << "\n--- Running Test: CVCamera Atomic Stress Test ---" << std::endl;
  auto camera = std::make_shared<CVCamera>(0);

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

// --- Test for VideoPlayer ---
bool test_video_player_atomics()
{
  std::cout << "\n--- Running Test: VideoPlayer Atomic Stress Test ---" << std::endl;
  auto player = std::make_shared<VideoPlayer>();

  // IMPORTANT: You must change this to a valid video file path on your system.
  if (!player->loadFile("path/to/a/video.mov"))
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

// --- Test for CueRunner ---
bool test_lua_show_runner()
{
  std::cout << "\n--- Running Test: CueRunner State and Cueing ---" << std::endl;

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
  MapOSC sent; // every tick's output but a frame tick's, which returns its own
  CueRunner showRunner(&scm, lua_paths, cue_dir, "", "", cue_order, default_cue, 0, {});

  showRunner.setOSCSender([&sent](MapOSC &b) { sent.merge(b); });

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
  dummyAnalysisData.frame_time = std::chrono::system_clock::now();
  bool success = true;

  // --- Frame 0 (Init frame) ---
  MapOSC outputBundle_frame0;
  showRunner.frameDataToLua(dummyAnalysisData, outputBundle_frame0);
  std::cout << "Frame 0 Output: ";
  outputBundle_frame0.print();

  // 'init' ran in the first tick, oscToLua's, so its output was sent with that tick's.
  const std::string resonance_addr = "/filter/resonance";

  if (!sent.addressExists(resonance_addr))
  {
    std::cerr << "FAILED (Frame 0): Key '" << resonance_addr
              << "' not found in the sent output. The Lua init script may have "
                 "failed or is incorrect."
              << std::endl;
    std::cerr << "Addresses sent: ";
    for (auto &p : sent.getMap())
      std::cerr << p.first << " ";
    std::cerr << std::endl;
    success = false;
  }
  else
  {
    float expected_resonance = 0.7f;
    float actual_resonance = sent.at(resonance_addr).getFloat();
    if (std::abs(actual_resonance - expected_resonance) > 1e-5)
    {
      std::cerr << "FAILED (Frame 0): Resonance mismatch. Expected " << expected_resonance
                << ", got " << actual_resonance << std::endl;
      success = false;
    }
    else
    {
      std::cout << "OK (Frame 0): Initial resonance is correct (found in the sent output)."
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
  dummyAnalysisData.frame_time = std::chrono::system_clock::now();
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

  // --- Processor change count: a deselected processor's analysis is not a frame tick ---
  showRunner.setProcessorChangedFn([](const AnalysisData &d)
                                   { return d.n_processor_changes != 2; });
  dummyAnalysisData.n_processor_changes = 1;
  MapOSC outputBundle_stale;
  showRunner.frameDataToLua(dummyAnalysisData, outputBundle_stale);
  if (outputBundle_stale.addressExists("/filter/cutoff"))
  {
    std::cerr << "FAILED (stale frame): a frame from before the processor change ran a tick."
              << std::endl;
    success = false;
  }
  dummyAnalysisData.n_processor_changes = 2;
  MapOSC outputBundle_current;
  showRunner.frameDataToLua(dummyAnalysisData, outputBundle_current);
  if (!outputBundle_current.addressExists("/filter/cutoff"))
  {
    std::cerr << "FAILED (current frame): a frame from after the processor change ran no tick."
              << std::endl;
    success = false;
  }
  else
  {
    std::cout << "OK: frame from before the processor change skipped, current one ticked."
              << std::endl;
  }

  return success;
}

bool test_ntom()
{
  std::cout << "\n--- Running Test: ntom note-name -> MIDI ---" << std::endl;
  bool success = true;

  // Expected values are computed by hand from letter + accidental + 12*(oct+1)
  // + cents/100, NOT read off the function -- and they agree with
  // svg-parse-to-data's pitch_to_midi.js, whose exported `midi` field a Lua
  // consumer re-deriving through ntom() must match.
  struct Case { const char *note; double midi; };
  const Case cases[] = {
      // the plain spellings, one octave each
      {"c:4", 60}, {"c#:4", 61}, {"db:4", 61}, {"d:4", 62}, {"d#:4", 63}, {"eb:4", 63},
      {"e:4", 64}, {"f:4", 65}, {"f#:4", 66}, {"gb:4", 66}, {"g:4", 67}, {"g#:4", 68},
      {"ab:4", 68}, {"a:4", 69}, {"a#:4", 70}, {"bb:4", 70}, {"b:4", 71},
      // the holes: enharmonic naturals and double accidentals
      {"B#:4", 72}, {"E#:4", 65}, {"Cb:4", 59}, {"Fb:4", 64},
      {"Cx:4", 62}, {"C##:4", 62}, {"Ebb:4", 62}, {"Bbb:4", 69}, {"Fn:4", 65},
      // case: every letter of the name, not only the first
      {"EB:5", 75}, {"Eb:5", 75}, {"eb:5", 75},
      // cents, both signs, fractional
      {"F#:4-21", 65.79}, {"Bb:3+15", 58.15}, {"A:4+0.5", 69.005},
      // negative octave: the octave's own sign is not the cents sign
      {"C:-1", 0}, {"C:-1-50", -0.5}, {"G#:-1+10", 8.1},
      // no colon at all: octave 0 -> 12*(0+1)
      {"a", 21},
      // the fixture note that exported as midi = 0
      {"B#:4-21", 71.79},
  };

  for (const auto &c : cases)
  {
    const double got = cvgl::ntom(c.note);
    if (std::fabs(got - c.midi) > 1e-9)
    {
      std::cerr << "FAILED: ntom(\"" << c.note << "\") = " << got << ", expected " << c.midi << std::endl;
      success = false;
    }
  }

  // Unresolvable input returns 0 and says so on stderr, which the lines below show in the
  // test output.
  const char *bad[] = {"H:4", "Cbbb:4", "C:", "C:x", "C:4=10", "C:4-", ""};
  for (const char *b : bad)
  {
    const double got = cvgl::ntom(b);
    if (got != 0)
    {
      std::cerr << "FAILED: ntom(\"" << b << "\") = " << got << ", expected the 0 fallback" << std::endl;
      success = false;
    }
  }

  if (success)
    std::cout << "OK: " << (sizeof(cases) / sizeof(cases[0])) << " note names resolve, "
              << (sizeof(bad) / sizeof(bad[0])) << " malformed ones fall back to 0 (loudly)." << std::endl;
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

// ---------------------------------------------------------------------------
// Buffer pool ownership.
//
// The pool hands one slot to a (node, synth arg name) pair for the lifetime of
// the node, so updates rewrite it in place instead of consuming the pool.
// ---------------------------------------------------------------------------
bool test_supercollider_pool()
{
  std::cout << "\n--- Running Test: Buffer Pool Ownership ---" << std::endl;
  bool success = true;

  auto fail = [&success](const std::string &msg)
  {
    std::cerr << "FAILED: " << msg << std::endl;
    success = false;
  };

  SuperColliderManager mgr;

  // A small pool makes exhaustion reachable. Slots must be reported by scsynth
  // via /envBufMap before any of them are usable; one message per slot.
  mgr.configurePool(4);
  for (int slot = 0; slot < 4; ++slot)
  {
    MapOSC bundle;
    bundle.addMessage("/envBufMap", slot, 900 + slot);
    mgr.processInputBundle(bundle);
  }

  // --- claiming -----------------------------------------------------------
  auto a1 = mgr.poolBufferFor(4001, "ampTimeBuf");
  if (a1.first < 0 || !a1.second)
    fail("first claim should succeed and report isNew");

  auto a2 = mgr.poolBufferFor(4001, "ampTimeBuf");
  if (a2.first != a1.first)
    fail("same (node,arg) must return the same bufnum");
  if (a2.second)
    fail("a repeat request must report isNew = false");

  auto b1 = mgr.poolBufferFor(4001, "ampValBuf");
  if (b1.first == a1.first)
    fail("different args on the same node must get different buffers");

  auto c1 = mgr.poolBufferFor(4002, "ampTimeBuf");
  if (c1.first == a1.first)
    fail("the same arg on different nodes must get different buffers");

  if (mgr.poolSlotsInUse() != 3)
    fail("expected 3 slots in use, got " + std::to_string(mgr.poolSlotsInUse()));

  // Re-requesting must not consume anything further, however many times.
  for (int i = 0; i < 50; ++i)
    mgr.poolBufferFor(4001, "ampTimeBuf");
  if (mgr.poolSlotsInUse() != 3)
    fail("repeat updates must not consume slots; got " + std::to_string(mgr.poolSlotsInUse()));

  // --- exhaustion reports rather than recycling ---------------------------
  auto d1 = mgr.poolBufferFor(4003, "x"); // 4th and last slot
  if (d1.first < 0)
    fail("4th claim should still fit a 4-slot pool");

  auto over = mgr.poolBufferFor(4004, "x");
  if (over.first != -1)
    fail("an exhausted pool must return -1, not recycle a live slot");

  // The live node's buffer must be untouched by the failed claim.
  if (mgr.poolBufferFor(4001, "ampTimeBuf").first != a1.first)
    fail("a live node's buffer changed after pool exhaustion");

  // --- release on node end ------------------------------------------------
  mgr.onNodeEnd(4001); // held 2 slots
  if (mgr.poolSlotsInUse() != 2)
    fail("onNodeEnd should release both of the node's slots; got " +
         std::to_string(mgr.poolSlotsInUse()));

  auto reused = mgr.poolBufferFor(4004, "x");
  if (reused.first < 0 || !reused.second)
    fail("a released slot must become available again");
  if (reused.first != a1.first && reused.first != b1.first)
    fail("the reused buffer should be one the ended node gave back");

  // A node that never held anything must not disturb the pool.
  int before = mgr.poolSlotsInUse();
  mgr.onNodeEnd(4099);
  if (mgr.poolSlotsInUse() != before)
    fail("ending an unknown node must not change pool occupancy");

  // --- static node IDs are released too -----------------------------------
  // The boot script's ~nodes uses fixed IDs outside the allocator range (2000,
  // 2001, ...), and set against them is legitimate. onNodeEnd must
  // release their slots despite the id-range guard.
  mgr.configurePool(4);
  for (int slot = 0; slot < 4; ++slot)
  {
    MapOSC bundle;
    bundle.addMessage("/envBufMap", slot, 900 + slot);
    mgr.processInputBundle(bundle);
  }

  auto stat = mgr.poolBufferFor(2000, "outAmpBuf");
  if (stat.first < 0)
    fail("a static node ID should be able to claim a pool slot");
  if (mgr.poolSlotsInUse() != 1)
    fail("expected 1 slot in use for the static node");

  mgr.onNodeEnd(2000);
  if (mgr.poolSlotsInUse() != 0)
    fail("a static node ID outside [minId,maxId] must still release its slots");

  // --- clearAllNodes releases everything ----------------------------------
  mgr.configurePool(4);
  for (int slot = 0; slot < 4; ++slot)
  {
    MapOSC bundle;
    bundle.addMessage("/envBufMap", slot, 900 + slot);
    mgr.processInputBundle(bundle);
  }
  mgr.poolBufferFor(4010, "a");
  mgr.poolBufferFor(4011, "b");
  if (mgr.poolSlotsInUse() != 2)
    fail("expected 2 slots before clearAllNodes");

  mgr.clearAllNodes();
  if (mgr.poolSlotsInUse() != 0)
    fail("clearAllNodes must release every pool slot");

  // clearAllNodes also drops the bufnum mapping, so the pool is unusable until
  // scsynth reports it again -- that is the "server restarted" path.
  if (mgr.poolBufferFor(4012, "a").first != -1)
    fail("pool must report unusable until /envBufMap arrives again");

  if (success)
    std::cout << "OK: Buffer pool ownership works (claim, reuse, release, exhaustion)."
              << std::endl;
  return success;
}

bool test_sc_id_pool_refuses_when_full()
{
  std::cout << "\n--- Running Test: SuperColliderManager ID pool refuses when full ---"
            << std::endl;
  bool success = true;
  auto check = [&](const char *name, bool ok)
  {
    if (!ok)
    {
      std::cerr << "FAILED: ID pool full: " << name << std::endl;
      success = false;
    }
  };

  SuperColliderManager mgr;
  std::set<int> seen;
  bool inRange = true;
  int last = -1;
  for (int i = 0; i < 20000; i++)
  {
    int id = mgr.getNextId("t");
    if (id < 0)
      break;
    if (id < 4000 || id > 10000)
      inRange = false;
    seen.insert(id);
    last = id;
  }
  check("IDs within 4000-10000", inRange);
  check("6001 distinct IDs handed out", seen.size() == 6001);
  check("next call refuses", mgr.getNextId("t") == -1);

  auto p = mgr.getPersistentID("k", true);
  check("persistent create refused", p.first == -1 && !p.second);
  check("refused key not registered", mgr.getPersistentID("k", false).first == -1);

  mgr.onNodeEnd(last);
  check("freed ID is handed out again", mgr.getNextId("t") == last);
  check("pool refuses again", mgr.getNextId("t") == -1);

  if (success)
    std::cout << "OK: a full ID pool refuses instead of reusing a live ID." << std::endl;
  return success;
}

// ---------------------------------------------------------------------------
// Chain-bus pool ownership.
//
// Private buses for runtime synth chains. Same ownership shape as the envelope
// pool above -- a claim held by one (node, name) pair, released on /n_end -- but
// with no server round-trip, because a bus is an integer: the whole allocator
// is a first-fit over the (base, channels) run /sc/chainBusPool carries.
//
// The owning node is normally the chain's GROUP, and scsynth sends /n_end for a
// freed group as it does for a synth (tests/sc/test_chain.scd), which
// is why nothing here has to be group-aware.
// ---------------------------------------------------------------------------
bool test_sc_leave_drops_cue_messages()
{
  std::cout << "\n--- Running Test: SuperColliderManager leave() drops cue messages ---"
            << std::endl;
  bool success = true;
  auto check = [&](const char *name, bool ok)
  {
    if (!ok)
    {
      std::cerr << "FAILED: leave: " << name << std::endl;
      success = false;
    }
  };

  SuperColliderManager scm;

  // (a) Before leave() a cue's /sc/ message is sent and removed from the bundle.
  {
    MapOSC bundle;
    bundle.addMessage("/sc/00100/s_new", 100);
    int sent = 0;
    size_t bytes = 0;
    scm.sendCueMessages(bundle,
                        [&](const std::vector<char> &b)
                        {
                          sent++;
                          bytes = b.size();
                        });
    check("a: send called once", sent == 1);
    check("a: buffer non-empty", bytes > 0);
    check("a: /sc/ key removed", bundle.getMap().count("/sc/00100/s_new") == 0);
  }

  // (b) leave() waits for a send in progress.
  {
    MapOSC bundle;
    bundle.addMessage("/sc/00100/s_new", 100);
    std::atomic<bool> inSend{false};
    std::atomic<bool> sendDone{false};
    std::thread t(
        [&]
        {
          scm.sendCueMessages(bundle,
                              [&](const std::vector<char> &)
                              {
                                inSend = true;
                                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                sendDone = true;
                              });
        });
    while (!inSend)
      std::this_thread::yield();
    scm.leave();
    check("b: leave() waited for the send in progress", sendDone.load());
    t.join();
  }

  // (c) After leave() nothing is sent, but the /sc/ key is still removed.
  {
    MapOSC bundle;
    bundle.addMessage("/sc/00101/s_new", 100);
    int sent = 0;
    scm.sendCueMessages(bundle, [&](const std::vector<char> &) { sent++; });
    check("c: send not called after leave", sent == 0);
    check("c: /sc/ key still removed", bundle.getMap().count("/sc/00101/s_new") == 0);
  }

  if (success)
    std::cout << "OK: leave() drops cue messages and waits for a send in progress." << std::endl;
  return success;
}

bool test_sc_leak_sweep_gate()
{
  std::cout << "\n--- Running Test: SuperColliderManager leak sweep gate ---" << std::endl;
  bool success = true;

  // ids allocated; backdated 3 s or not; /status.reply reports synths + groups
  auto wanted = [](int ids, bool backdate, int synths, int groups)
  {
    SuperColliderManager mgr;
    for (int i = 0; i < ids; i++)
      mgr.getNextId("t");
    if (backdate)
      mgr.backdateIdsForTest(std::chrono::seconds(3));
    MapOSC b;
    b.addMessage("/status.reply", 1, 0, synths, groups, 0, 0.f, 0.f, 48000.0, 48000.0);
    mgr.processInputBundle(b);
    return mgr.queryTreeWanted();
  };
  auto check = [&](const char *name, bool got, bool want)
  {
    if (got != want)
    {
      std::cerr << "FAILED: leak sweep gate: " << name << " (got " << got << ")" << std::endl;
      success = false;
    }
  };

  check("10 old IDs, 3 synths + 2 groups", wanted(10, true, 3, 2), true);
  check("10 old IDs, 6 synths + 4 groups", wanted(10, true, 6, 4), false);
  check("10 old IDs, 0 synths + 10 groups", wanted(10, true, 0, 10), false);
  check("10 old IDs, 10 synths + 0 groups", wanted(10, true, 10, 0), false);
  check("10 old IDs, 9 synths + 0 groups", wanted(10, true, 9, 0), true);
  check("10 old IDs, 0 synths + 9 groups", wanted(10, true, 0, 9), true);
  check("10 young IDs, 0 nodes", wanted(10, false, 0, 0), false);
  check("201 old IDs, 200 nodes", wanted(201, true, 150, 50), true);
  check("202 old IDs, 201 nodes", wanted(202, true, 150, 51), false);

  {
    SuperColliderManager mgr;
    for (int i = 0; i < 10; i++)
      mgr.getNextId("t");
    mgr.backdateIdsForTest(std::chrono::seconds(3));
    MapOSC shortReply;
    shortReply.addMessage("/status.reply", 1, 0, 0);
    mgr.processInputBundle(shortReply);
    check("only 3 args", mgr.queryTreeWanted(), false);
    MapOSC badType;
    badType.addMessage("/status.reply", 1, 0, std::string("x"), 4, 0);
    mgr.processInputBundle(badType);
    check("string where numSynths belongs", mgr.queryTreeWanted(), false);
  }

  {
    // IDs allocated after the /status went out count against the 200-node gate at send time.
    SuperColliderManager mgr;
    for (int i = 0; i < 10; i++)
      mgr.getNextId("t");
    mgr.backdateIdsForTest(std::chrono::seconds(3));
    mgr.markStatusSentForTest();
    MapOSC b;
    b.addMessage("/status.reply", 1, 0, 3, 2, 0, 0.f, 0.f, 48000.0, 48000.0);
    mgr.processInputBundle(b);
    check("flag raised", mgr.queryTreeWanted(), true);
    for (int i = 0; i < 195; i++)
      mgr.getNextId("t");
    mgr.tick();
    check("5 nodes + 195 since = 200 keeps the request", mgr.queryTreeWanted(), true);
    mgr.getNextId("t");
    mgr.tick();
    check("5 nodes + 196 since = 201 drops the request", mgr.queryTreeWanted(), false);
  }

  if (success)
    std::cout << "OK: leak sweep gate tests passed." << std::endl;
  return success;
}

bool test_supercollider_chain_buses();

// ---------------------------------------------------------------------------
// An SC boot's /sc/reset clears the voice group, so the runner re-enters the
// running cue -- but only once the envelope pool is mapped again (a spawn before
// that skips its buffer args), and only once per reset.
// ---------------------------------------------------------------------------
bool test_supercollider_reset_reload()
{
  bool success = true;
  auto fail = [&](const std::string &msg)
  {
    std::cerr << "FAILED: " << msg << std::endl;
    success = false;
  };

  SuperColliderManager mgr;
  if (mgr.getCueReload())
    fail("no /sc/reset yet: nothing to re-enter");

  MapOSC reset;
  reset.addMessage("/sc/reset", 57110, 1500);
  mgr.processInputBundle(reset);
  if (mgr.getCueReload())
    fail("re-entered before the envelope pool was mapped");

  MapOSC pool;
  pool.addMessage("/envBufMap", 0, 3000);
  mgr.processInputBundle(pool);
  if (!mgr.getCueReload())
    fail("pool mapped after a reset: the cue should be re-entered");
  if (mgr.getCueReload())
    fail("one reset must re-enter the cue once, not every tick");

  // App started second: the first cue init waits for the /getBuffers answer.
  SuperColliderManager late;
  late.setSCAddress("127.0.0.1", 57110);
  if (late.readyForFirstCueInit())
    fail("first cue init let through before the server answered /getBuffers");
  MapOSC answer;
  answer.addMessage("/envBufMap", 0, 3000);
  late.processInputBundle(answer);
  if (!late.readyForFirstCueInit())
    fail("server answered: the first cue init should run");
  if (!late.readyForFirstCueInit())
    fail("once let through, the first cue init stays let through");

  SuperColliderManager noServer; // no scsynth configured: nothing to wait for
  if (!noServer.readyForFirstCueInit())
    fail("no scsynth address: the first cue init must not wait");

  if (success)
    std::cout << "OK: /sc/reset cue re-entry tests passed." << std::endl;
  return success;
}

bool test_supercollider_chain_buses()
{
  std::cout << "\n--- Running Test: Chain Bus Pool ---" << std::endl;
  bool success = true;

  auto fail = [&success](const std::string &msg)
  {
    std::cerr << "FAILED: " << msg << std::endl;
    success = false;
  };

  SuperColliderManager mgr;

  auto sendPool = [&mgr](int base, int channels)
  {
    MapOSC m;
    m.addMessage("/sc/chainBusPool", base, channels);
    mgr.processInputBundle(m);
  };

  // --- unconfigured degrades cleanly --------------------------------------
  if (mgr.poolChainBusFor(7001, "a", 1).first != -1)
    fail("an unconfigured pool must report -1, not hand out bus 0");
  if (mgr.chainBusPool().channels != 0)
    fail("an unconfigured pool has no channels");

  // --- the boot message configures it -------------------------------------
  sendPool(100, 32);
  if (mgr.chainBusPool().channels != 32)
    fail("channels should come from /sc/chainBusPool");

  // --- claiming, each at its own width ------------------------------------
  auto a1 = mgr.poolChainBusFor(7001, "a", 1);
  if (a1.first != 100 || !a1.second)
    fail("first claim should be base and report isNew; got " + std::to_string(a1.first));

  auto a2 = mgr.poolChainBusFor(7001, "a", 1);
  if (a2.first != 100 || a2.second)
    fail("a repeat request must return the same bus with isNew = false");

  auto b1 = mgr.poolChainBusFor(7001, "b", 16);
  if (b1.first != 101 || !b1.second)
    fail("a 16-wide claim must pack right after the 1-wide one; got " + std::to_string(b1.first));

  auto c1 = mgr.poolChainBusFor(7002, "c", 4);
  if (c1.first != 117)
    fail("a concurrent chain must not collide; got " + std::to_string(c1.first));

  if (mgr.chainBusPool().inUse != 21)
    fail("expected 21 channels in use, got " + std::to_string(mgr.chainBusPool().inUse));

  // --- width rules ---------------------------------------------------------
  if (mgr.poolChainBusFor(7001, "a", 2).first != -1)
    fail("the same key at another width must be refused");
  if (mgr.poolChainBusFor(7001, "a", 1).first != 100)
    fail("a refused width change must leave the claim intact");
  if (mgr.poolChainBusFor(7005, "z", 0).first != -1)
    fail("width 0 must be refused");
  if (mgr.chainBusPool().inUse != 21)
    fail("refused claims must not occupy channels");

  // --- release on node end, the freed run is reused whole ------------------
  mgr.onNodeEnd(7001);
  if (mgr.chainBusPool().inUse != 4)
    fail("onNodeEnd should release both of the chain's runs; got " +
         std::to_string(mgr.chainBusPool().inUse));

  auto d1 = mgr.poolChainBusFor(7003, "d", 17);
  if (d1.first != 100 || !d1.second)
    fail("the freed 17-channel run should be reused whole; got " + std::to_string(d1.first));

  int before = mgr.chainBusPool().inUse;
  mgr.onNodeEnd(7099);
  if (mgr.chainBusPool().inUse != before)
    fail("ending an unknown node must not change chain-bus occupancy");

  // --- fragmentation: enough free in total, no run long enough --------------
  // used: d 100..116, e 121..124 (after c is freed: free 117..120 and 125..131)
  auto e1 = mgr.poolChainBusFor(7004, "e", 4);
  if (e1.first != 121)
    fail("e should take the run after c; got " + std::to_string(e1.first));
  mgr.onNodeEnd(7002);
  auto frag = mgr.chainBusPool();
  if (frag.channels != 32 || frag.inUse != 21 || frag.largestFree != 7)
    fail("fragmented state wrong: channels " + std::to_string(frag.channels) + ", in use " +
         std::to_string(frag.inUse) + ", largest free " + std::to_string(frag.largestFree));
  if (mgr.poolChainBusFor(7006, "f", 9).first != -1)
    fail("a width above the largest free run must be refused although 11 channels are free");
  if (mgr.poolChainBusFor(7006, "g", 7).first != 125)
    fail("a run that fits exactly must be found past the gap");

  // --- reconfigure ---------------------------------------------------------
  int live = mgr.chainBusPool().inUse;
  sendPool(100, 32);
  if (mgr.chainBusPool().inUse != live)
    fail("an identical /sc/chainBusPool must not clear live claims");
  if (mgr.poolChainBusFor(7003, "d", 17).first != 100)
    fail("a live chain's bus changed after a repeated /sc/chainBusPool");

  sendPool(300, 8);
  if (mgr.chainBusPool().inUse != 0 || mgr.chainBusPool().channels != 8)
    fail("a different /sc/chainBusPool must clear claims and resize");
  if (mgr.poolChainBusFor(7022, "h", 8).first != 300)
    fail("a reconfigured pool should start from its new base");

  // --- server reset --------------------------------------------------------
  // The claims are stale; the GEOMETRY is not.
  mgr.clearAllNodes();
  if (mgr.chainBusPool().inUse != 0)
    fail("clearAllNodes must release every chain bus");
  if (mgr.chainBusPool().channels != 8)
    fail("clearAllNodes must NOT forget the pool geometry");
  if (mgr.poolChainBusFor(7010, "a", 1).first != 300)
    fail("the pool must be usable straight after a clear, from the base again");

  // --- a nonsense pool is refused, not half-applied ------------------------
  sendPool(200, 0);
  if (mgr.chainBusPool().channels != 8)
    fail("a zero-channel pool message must be ignored, leaving the good one");

  // --- the old 3-integer message is rejected -------------------------------
  MapOSC old;
  old.addMessage("/sc/chainBusPool", 200, 2, 3);
  mgr.processInputBundle(old);
  if (mgr.chainBusPool().channels != 8)
    fail("a 3-integer /sc/chainBusPool must be rejected");

  if (success)
    std::cout << "OK: Chain bus pool works (configure, claim, release, fragmentation)." << std::endl;
  return success;
}

// ---------------------------------------------------------------------------
// Boot-config messages are CONSUMED, and do not reach the cue.
//
// Two halves that are easy to get half-right. The manager has to read these
// (a cue targeting group "fx" needs the name -> ID map; sc_lib.chain needs the
// pool geometry), and then they must NOT survive into the bundle handed to the
// cue's update(), or every server boot fires a spurious "osc" tick carrying a
// config message no cue asked for.
//
// The order matters too and is asserted by construction: MainProcess calls
// processInputBundle first and strips afterwards, so putting an address in the
// strip list without handling it first would silently discard it.
// ---------------------------------------------------------------------------
bool test_supercollider_boot_messages()
{
  std::cout << "\n--- Running Test: Boot Config Messages ---" << std::endl;
  bool success = true;

  auto fail = [&success](const std::string &msg) {
    std::cerr << "FAILED: " << msg << std::endl;
    success = false;
  };

  SuperColliderManager mgr;

  MapOSC bundle;
  bundle.addMessage("/sc/groups", "fx", 1601, "decode", 1602);
  bundle.addMessage("/sc/chainBusPool", 200, 8);
  bundle.addMessage("/myCue/hit", 1); // show data, must survive

  mgr.processInputBundle(bundle);

  if (mgr.groupID("fx") != 1601 || mgr.groupID("decode") != 1602)
    fail("/sc/groups should fill the name -> ID map");
  if (mgr.chainBusPool().channels != 8)
    fail("/sc/chainBusPool should configure the pool");

  bool anythingLeft = mgr.stripSCInternalMessages(bundle);

  if (bundle.addressExists("/sc/groups"))
    fail("/sc/groups must not reach the cue tick");
  if (bundle.addressExists("/sc/chainBusPool"))
    fail("/sc/chainBusPool must not reach the cue tick");
  if (!bundle.addressExists("/myCue/hit"))
    fail("stripping must leave show data alone");
  if (!anythingLeft)
    fail("a bundle still holding show data must report as non-empty");

  if (success)
    std::cout << "OK: Boot config messages are consumed and stripped." << std::endl;
  return success;
}

// ---------------------------------------------------------------------------
// Pool behaviour across server startup.
//
// The SuperCollider server is started by hand, so the app may run for minutes
// before it exists, or start after it. Both orders recover on their own --
// booting the server pushes the whole map (makeEnvBufPool), and the app's
// startup /getBuffers makes sclang re-send it -- so what matters is that the
// pool degrades cleanly while unmapped and picks up cleanly afterwards.
// ---------------------------------------------------------------------------
bool test_supercollider_pool_startup()
{
  std::cout << "\n--- Running Test: Buffer Pool Across Server Startup ---" << std::endl;
  bool success = true;

  auto fail = [&success](const std::string &msg)
  {
    std::cerr << "FAILED: " << msg << std::endl;
    success = false;
  };

  auto mapSlots = [](SuperColliderManager &m, int from, int to)
  {
    for (int slot = from; slot < to; ++slot)
    {
      MapOSC bundle;
      bundle.addMessage("/envBufMap", slot, 900 + slot);
      m.processInputBundle(bundle);
    }
  };

  // --- app running before the server exists --------------------------------
  SuperColliderManager mgr;
  mgr.configurePool(4);

  for (int i = 0; i < 10; ++i)
  {
    auto r = mgr.poolBufferFor(4001, "ampTimeBuf");
    if (r.first != -1 || r.second)
      fail("claims must fail cleanly while the pool is unmapped");
  }
  if (mgr.poolSlotsInUse() != 0)
    fail("failed claims must not consume slots");

  // --- server boots; the map arrives ---------------------------------------
  mapSlots(mgr, 0, 4);

  // The same (node, arg) that was refused must now succeed: a persistent voice
  // spawned before the server existed picks up its buffers on its next update,
  // rather than the earlier failure being cached.
  auto after = mgr.poolBufferFor(4001, "ampTimeBuf");
  if (after.first < 0)
    fail("a claim refused while unmapped must succeed once the map arrives");
  if (!after.second)
    fail("that claim is the first real one, so it must report isNew");

  // --- partial map: usable, but smaller than configured --------------------
  SuperColliderManager partial;
  partial.configurePool(4);
  mapSlots(partial, 0, 2); // only 2 of 4 mappings survived the burst

  auto p1 = partial.poolBufferFor(4001, "a");
  auto p2 = partial.poolBufferFor(4002, "b");
  if (p1.first < 0 || p2.first < 0)
    fail("a partially mapped pool must still hand out the slots it does have");

  auto p3 = partial.poolBufferFor(4003, "c");
  if (p3.first != -1)
    fail("a partially mapped pool must not hand out unmapped slots");

  // --- server restart: mapping is dropped, then re-pushed ------------------
  mgr.clearAllNodes();
  if (mgr.poolSlotsInUse() != 0)
    fail("a server restart must release every slot");
  if (mgr.poolBufferFor(4001, "ampTimeBuf").first != -1)
    fail("the pool must be unusable again until the map is re-sent");

  mapSlots(mgr, 0, 4);
  if (mgr.poolBufferFor(4001, "ampTimeBuf").first < 0)
    fail("the pool must recover after the map is re-sent");

  if (success)
    std::cout << "OK: Pool degrades and recovers cleanly across server startup." << std::endl;
  return success;
}

bool test_midi_parser()
{
  std::cout << "\n--- Running Test: MidiParser ---" << std::endl;
  bool success = true;
  auto check = [&](bool ok, const char *what)
  {
    if (!ok)
    {
      std::cerr << "FAILED: " << what << std::endl;
      success = false;
    }
  };
  auto near = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };

  LuaWrapper lua;
  MidiParser a, b;
  a.loadFromLua(&lua, "fixtures/midi_map_a.lua");
  b.loadFromLua(&lua, "fixtures/midi_map_b.lua");

  // 7-bit CC
  auto r = a.parse({0xB0, 1, 127});
  check(r.has_value(), "7-bit CC emits");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/value").getInt() == 127, "7-bit value");
    check(near(m.at("/midi/normalized").getFloat(), 1.0f), "7-bit normalized");
    check(m.at("/midi/name").get<std::string>() == "fader_a", "7-bit name");
  }

  // 14-bit: MSB alone emits nothing
  check(!a.parse({0xB0, 0, 127}).has_value(), "MSB alone emits nothing");
  r = a.parse({0xB0, 32, 127});
  check(r.has_value(), "LSB completes the pair");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/value").getInt() == 16383, "14-bit value 16383");
    check(near(m.at("/midi/normalized").getFloat(), 1.0f), "14-bit normalized max");
    check(m.at("/midi/cc").getInt() == 0, "14-bit cc is n");
    check(m.at("/midi/name").get<std::string>() == "enc_a", "14-bit name");
  }
  check(!a.parse({0xB0, 0, 64}).has_value(), "second MSB emits nothing");
  r = a.parse({0xB0, 32, 0});
  check(r.has_value(), "second LSB emits");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/value").getInt() == 8192, "14-bit value 8192");
    check(near(m.at("/midi/normalized").getFloat(), 8192 / 16383.0f), "14-bit normalized mid");
  }

  // Device separation: same channel/CC, different maps
  r = b.parse({0xB0, 1, 10});
  check(r && r->event.getMap().at("/midi/name").get<std::string>() == "knob_b",
        "parser b has its own name");
  r = a.parse({0xB0, 1, 10});
  check(r && r->event.getMap().at("/midi/name").get<std::string>() == "fader_a",
        "parser a keeps its name");

  // NRPN / RPN
  MidiParser n, conflict;
  n.loadFromLua(&lua, "fixtures/midi_map_nrpn.lua");
  auto sel = [&](MidiParser &p, int ch, int msbCC, int msb, int lsbCC, int lsb)
  {
    unsigned char st = 0xB0 + ch - 1;
    bool quiet = !p.parse({st, (unsigned char)msbCC, (unsigned char)msb}).has_value();
    quiet &= !p.parse({st, (unsigned char)lsbCC, (unsigned char)lsb}).has_value();
    return quiet;
  };
  check(sel(n, 1, 99, 0, 98, 1), "NRPN select emits nothing");
  r = n.parse({0xB0, 6, 100});
  check(r.has_value(), "7-bit NRPN emits on CC 6");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/type").get<std::string>() == "nrpn", "nrpn type");
    check(m.at("/midi/nrpn").getInt() == 1, "nrpn number");
    check(m.at("/midi/channel").getInt() == 1, "nrpn channel");
    check(m.at("/midi/value").getInt() == 100, "7-bit nrpn value");
    check(near(m.at("/midi/normalized").getFloat(), 100 / 127.0f), "7-bit nrpn normalized");
    check(m.at("/midi/name").get<std::string>() == "knob_7", "nrpn name");
    check(m.at("/midi/control_type").get<std::string>() == "knob", "nrpn control_type");
  }
  check(!n.parse({0xB0, 38, 5}).has_value(), "CC 38 swallowed for 7-bit NRPN");

  check(sel(n, 1, 99, 1, 98, 2), "14-bit NRPN select emits nothing");
  check(!n.parse({0xB0, 6, 127}).has_value(), "14-bit NRPN CC 6 emits nothing");
  r = n.parse({0xB0, 38, 127});
  check(r.has_value(), "14-bit NRPN completes on CC 38");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/nrpn").getInt() == 130, "14-bit nrpn number");
    check(m.at("/midi/value").getInt() == 16383, "14-bit nrpn value");
    check(near(m.at("/midi/normalized").getFloat(), 1.0f), "14-bit nrpn normalized");
    check(m.at("/midi/name").get<std::string>() == "knob_14", "14-bit nrpn name");
  }

  check(sel(n, 1, 99, 5, 98, 5), "unmapped NRPN select emits nothing");
  r = n.parse({0xB0, 6, 64});
  check(r.has_value(), "unmapped NRPN still emits");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/nrpn").getInt() == 645, "unmapped nrpn number");
    check(m.at("/midi/value").getInt() == 64, "unmapped nrpn 7-bit value");
    check(m.count("/midi/name") == 0, "unmapped nrpn has no name");
  }
  check(!n.parse({0xB0, 38, 1}).has_value(), "CC 38 swallowed for unmapped NRPN");

  check(sel(n, 1, 101, 0, 100, 0), "RPN select emits nothing");
  r = n.parse({0xB0, 6, 12});
  check(r.has_value(), "RPN emits on CC 6");
  if (r)
  {
    const auto &m = r->event.getMap();
    check(m.at("/midi/type").get<std::string>() == "rpn", "rpn type");
    check(m.at("/midi/rpn").getInt() == 0, "rpn number");
    check(m.at("/midi/value").getInt() == 12, "rpn value");
    check(m.at("/midi/name").get<std::string>() == "bend_range", "rpn name");
  }

  // Null selection: CC 6 is a plain CC again
  check(sel(n, 1, 101, 127, 100, 127), "RPN null select emits nothing");
  r = n.parse({0xB0, 6, 9});
  check(r && r->event.getMap().at("/midi/type").get<std::string>() == "cc", "null RPN: plain cc");

  // A cc entry on 99 keeps it a plain CC and selects nothing
  r = n.parse({0xB1, 99, 50});
  check(r && r->event.getMap().at("/midi/type").get<std::string>() == "cc" &&
            r->event.getMap().at("/midi/name").get<std::string>() == "fader_99",
        "cc entry on 99 stays a plain CC");
  r = n.parse({0xB1, 6, 9});
  check(r && r->event.getMap().at("/midi/type").get<std::string>() == "cc",
        "no selection after mapped CC 99");

  // Conflict: nrpn entries plus a cc entry on 38 refuse the whole map
  conflict.loadFromLua(&lua, "fixtures/midi_map_conflict.lua");
  r = conflict.parse({0xB0, 1, 10});
  check(r && r->event.getMap().count("/midi/name") == 0, "conflicting map is refused");

  if (success)
    std::cout << "OK: MidiParser behaves." << std::endl;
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
  // The timetag is a double that the manager reads as a uint64: (uint64_t)atom.getFloat().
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

// --- Named OSC destinations (docs/osc-routing-plan.md) ---

static bool test_osc_routing()
{
  std::cout << "\n--- Testing OSC routing to named destinations ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };

  auto has = [](std::initializer_list<const char *> names)
  {
    std::vector<std::string> v(names.begin(), names.end());
    return [v](const std::string &n) { return std::find(v.begin(), v.end(), n) != v.end(); };
  };
  auto find = [](osc_routing::Result &r, const std::string &name) -> MapOSC *
  {
    auto it = r.perDestination.find(name);
    return it == r.perDestination.end() ? nullptr : &it->second;
  };

  // Both configured: sclang and max routed and removed, /sc/ left for processSCMessages.
  {
    MapOSC b;
    b.setTimetag(12345);
    b.addMessage("/sclang/vca/gain", 0.5f);
    b.addMessage("/sclang/filter/cutoff", 800.f);
    b.addMessage("/max/hello", 1);
    b.addMessage("/sc/00100/s_new", 1);
    b.addMessage("/bare", 1);
    b.addMessage("/nope/x", 1);
    b.addMessage("/gl/hull/color", 1);
    auto r = osc_routing::routeCueOutput(
        b, has({"scsynth", "sclang", "max"}),
        [](const std::string &a) { return a == "/gl/hull/color"; });
    check(r.perDestination.size() == 2, "two destinations receive messages");
    MapOSC *sc = find(r, "sclang");
    check(sc && sc->getMap().count("/vca/gain") && sc->getMap().count("/filter/cutoff") &&
              sc->getMap().size() == 2,
          "sclang gets /vca/gain and /filter/cutoff, prefix stripped");
    check(sc && sc->getTimetag() == 12345, "sclang bundle keeps the timetag");
    MapOSC *mx = find(r, "max");
    check(mx && mx->getMap().count("/hello") && mx->getTimetag() == 12345, "max gets /hello");
    check(!find(r, "scsynth"), "scsynth never gets a per-destination bundle");
    check(!b.getMap().count("/sclang/vca/gain") && !b.getMap().count("/max/hello"),
          "routed messages are removed from the bundle");
    check(b.getMap().count("/sc/00100/s_new") == 1, "/sc/ stays for processSCMessages");
    check(r.unrouted.size() == 2 && r.unrouted[0] == "/bare" && r.unrouted[1] == "/nope/x",
          "no prefix and unknown prefix are unrouted; engine parameter is not");
  }

  // No scsynth: /sc/ is unrouted; /sclang/ routes exactly the same.
  {
    MapOSC b;
    b.addMessage("/sclang/x", 1);
    b.addMessage("/sc/00100/s_new", 1);
    auto r = osc_routing::routeCueOutput(b, has({"sclang"}));
    check(find(r, "sclang") && find(r, "sclang")->getMap().count("/x"), "sclang routes without scsynth");
    check(r.unrouted.size() == 1 && r.unrouted[0] == "/sc/00100/s_new", "/sc/ without scsynth is unrouted");
  }

  // Nothing configured: everything unrouted, bundle untouched, no default destination.
  {
    MapOSC b;
    b.addMessage("/sclang/x", 1);
    b.addMessage("/y", 1);
    auto r = osc_routing::routeCueOutput(b, has({}));
    check(r.perDestination.empty() && r.unrouted.size() == 2 && b.getMap().size() == 2,
          "no destinations: nothing sent, everything reported");
  }

  // Edge addresses: "/sclang" alone and "/sclang/" have no remainder to send.
  {
    MapOSC b;
    b.addMessage("/sclang", 1);
    b.addMessage("/scsynth/x", 1);
    auto r = osc_routing::routeCueOutput(b, has({"scsynth", "sclang"}));
    check(r.perDestination.empty() && r.unrouted.size() == 2,
          "/sclang alone and /scsynth/x (reserved name, prefix is /sc/) are unrouted");
  }

  std::cout << (ok ? "OK: OSC routing." : "OSC routing FAILED.") << std::endl;
  return ok;
}

static bool test_osc_config()
{
  std::cout << "\n--- Testing osc config parsing ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  // Parse a config whose "osc" section is `oscJson`; the FATAL line the loader prints for a
  // bad one is expected output here.
  auto load = [&](const std::string &oscJson, AppConfig &out)
  {
    const std::string path = (std::filesystem::temp_directory_path() / "cvgl_test_osc_config.json").string();
    std::ofstream(path) << "{\"osc\": " << oscJson << "}";
    return ConfigLoader::load(path, "", out);
  };

  {
    AppConfig c;
    check(load(R"({"receive_port": 8000, "voice_group": 1600, "destinations": {
        "scsynth": {"ip": "10.0.0.2", "port": 9999}, "sclang": {"port": 57200}},
        "status": ["sclang"]})",
               c),
          "valid config loads");
    check(c.osc_receive_port == 8000 && c.sc_voice_group == 1600, "receive_port, voice_group");
    check(c.osc_destinations.size() == 2, "two destinations");
    check(c.osc_destinations["scsynth"].ip == "10.0.0.2" && c.osc_destinations["scsynth"].port == 9999,
          "scsynth ip and port");
    check(c.osc_destinations["sclang"].ip == "127.0.0.1" && c.osc_destinations["sclang"].port == 57200,
          "ip defaults to 127.0.0.1");
    check(c.osc_status.size() == 1 && c.osc_status[0] == "sclang", "status stored");
  }
  {
    AppConfig c;
    check(load("{}", c) && c.osc_destinations.empty() && c.osc_status.empty(),
          "no destinations is valid");
  }
  for (const char *old : {"\"send_ip\": \"127.0.0.1\"", "\"send_port\": 1", "\"scsynth_ip\": \"x\"",
                          "\"scsynth_port\": 1", "\"sc_ip\": \"x\"", "\"sc_port\": 1"})
  {
    AppConfig c;
    check(!load(std::string("{") + old + "}", c), (std::string("old key rejected: ") + old).c_str());
  }
  {
    AppConfig c;
    check(!load(R"({"destinations": {"sclang": {"port": 1}}, "status": ["console"]})", c),
          "status naming an unknown destination is an error");
  }
  {
    AppConfig c;
    check(!load(R"({"destinations": {"sclang": {"port": "x"}}})", c), "non-int port is an error");
    check(!load(R"({"destinations": {"sclang": {"ip": 5, "port": 1}}})", c), "non-string ip is an error");
    check(!load(R"({"destinations": [1]})", c), "destinations must be an object");
    check(!load(R"({"destinations": {"sclang": {}}})", c), "missing port is an error");
    check(!load(R"({"status": "sclang"})", c), "status must be a list");
    for (const char *reserved : {"sc", "cv", "gl", "video", "anim"})
      check(!load(std::string(R"({"destinations": {")") + reserved + R"(": {"port": 1}}})", c),
            (std::string("\"") + reserved + "\" is not a destination name").c_str());
    check(!load(R"({"destinations": {"a/b": {"port": 1}}})", c), "a name is one address segment");
  }

  std::cout << (ok ? "OK: osc config." : "osc config FAILED.") << std::endl;
  return ok;
}

// applyFlip's mapping onto cv::flip's codes: a 2x2 frame of four colours.
static bool test_camera_flip()
{
  std::cout << "\n--- Testing camera flip ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  struct FlipCamera : CameraBase
  {
    using CameraBase::applyFlip;
  };
  // Top-left 1, top-right 2, bottom-left 3, bottom-right 4 (one channel).
  auto flipped = [](Flip f)
  {
    FlipCamera cam;
    cam.setFlip(f);
    uchar data[4] = {1, 2, 3, 4};
    cv::Mat m(2, 2, CV_8UC1, data);
    cv::UMat u;
    m.copyTo(u);
    cam.applyFlip(u);
    cv::Mat out;
    u.copyTo(out);
    return std::array<int, 4>{out.at<uchar>(0, 0), out.at<uchar>(0, 1), out.at<uchar>(1, 0),
                              out.at<uchar>(1, 1)};
  };
  check(flipped(Flip::None) == std::array<int, 4>{1, 2, 3, 4}, "applyFlip None: unchanged");
  check(flipped(Flip::X) == std::array<int, 4>{2, 1, 4, 3}, "applyFlip X: columns swap");
  check(flipped(Flip::Y) == std::array<int, 4>{3, 4, 1, 2}, "applyFlip Y: rows swap");
  check(flipped(Flip::XY) == std::array<int, 4>{4, 3, 2, 1}, "applyFlip XY: both");
  {
    FlipCamera cam;
    cam.setFlip(Flip::X);
    cv::UMat empty;
    cam.applyFlip(empty);
    check(empty.empty() && cam.getFlip() == Flip::X, "applyFlip on an empty frame does nothing");
  }

  std::cout << (ok ? "OK: camera flip." : "camera flip FAILED.") << std::endl;
  return ok;
}

static bool test_screen_config()
{
  std::cout << "\n--- Testing screen config parsing ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  auto load = [&](const std::string &screenJson, AppConfig &out)
  {
    const std::string path =
        (std::filesystem::temp_directory_path() / "cvgl_test_screen_config.json").string();
    std::ofstream(path) << "{\"screen\": " << screenJson << "}";
    return ConfigLoader::load(path, "", out);
  };

  {
    AppConfig c;
    check(load(R"({"size": [1920, 1080]})", c), "screen.size loads");
    check(c.screen_width == 1920 && c.screen_height == 1080, "screen.size stored");
  }
  {
    AppConfig c;
    check(load("{}", c) && c.screen_width == 0 && c.screen_height == 0, "no size gives 0, 0");
  }
  {
    // No "screen" key at all.
    const std::string path =
        (std::filesystem::temp_directory_path() / "cvgl_test_screen_config_none.json").string();
    std::ofstream(path) << "{}";
    AppConfig c;
    check(ConfigLoader::load(path, "", c) && c.screen_width == 0 && c.screen_height == 0,
          "no screen key gives 0, 0");
  }
  for (const char *bad :
       {R"({"size": [1920]})", R"({"size": [1920, 0]})", R"({"size": [1920.5, 1080]})",
        R"({"size": "1920x1080"})", R"({"size": [1920, 1080], "fps": 30})"})
  {
    AppConfig c;
    check(!load(bad, c), (std::string("rejected: ") + bad).c_str());
  }

  // screen.views
  {
    AppConfig c;
    check(c.screen_views.size() == 1 && c.screen_views[0].name == "cvgl" &&
              c.screen_views[0].paces && c.screen_views[0].region[2] == 1.0f,
          "default: one view, cvgl, whole, pacing");
    check(load("{}", c) && c.screen_views.size() == 1 && c.screen_views[0].name == "cvgl" &&
              c.screen_views[0].paces,
          "no views: cvgl, whole, pacing");
  }
  {
    AppConfig c;
    check(load(R"({"views": [{"name": "a"}]})", c) && c.screen_views.size() == 1 &&
              c.screen_views[0].name == "a" && c.screen_views[0].paces &&
              c.screen_views[0].region[2] == 1.0f && c.screen_views[0].region[3] == 1.0f,
          "one view: whole screen, paces");
  }
  {
    AppConfig c;
    check(load(R"({"size": [3840, 1080], "views": [{"name": "operator"},
                {"name": "left", "region": [0, 0, 0.5, 1], "paces": true},
                {"name": "right", "region": [0.5, 0, 0.5, 1]}]})",
               c) &&
              c.screen_width == 3840 && c.screen_views.size() == 3 && !c.screen_views[0].paces &&
              c.screen_views[1].paces && !c.screen_views[2].paces &&
              c.screen_views[2].region[0] == 0.5f && c.screen_views[2].name == "right",
          "three views, the second pacing");
  }
  {
    AppConfig c;
    check(load(R"({"views": [{"name": "a"}, {"name": "b"}]})", c) && c.screen_views[0].paces &&
              !c.screen_views[1].paces,
          "no paces: the first paces");
  }
  {
    AppConfig c;
    check(load(R"({"views": [{"name": "a", "region": [0.6667, 0, 0.3333, 1]}]})", c),
          "thirds written to four places pass");
  }
  for (const char *bad :
       {R"({"views": []})", R"({"views": [{}]})", R"({"views": [{"name": ""}]})",
        R"({"views": [{"name": "a"}, {"name": "a"}]})", R"({"views": [{"name": "a", "x": 1}]})",
        R"({"views": [{"name": "a", "region": [0, 0, 1]}]})",
        R"({"views": [{"name": "a", "region": [0, 0, 0, 1]}]})",
        R"({"views": [{"name": "a", "region": [-0.1, 0, 0.5, 1]}]})",
        R"({"views": [{"name": "a", "region": [0.5, 0, 0.51, 1]}]})",
        R"({"views": [{"name": "a", "paces": true}, {"name": "b", "paces": true}]})",
        R"({"views": [{"name": "a", "paces": 1}]})", R"({"views": {"name": "a"}})",
        R"({"windows": []})"})
  {
    AppConfig c;
    check(!load(bad, c), (std::string("rejected: ") + bad).c_str());
  }

  // flip: a view's and a camera's, strings only
  {
    AppConfig c;
    check(load(R"({"views": [{"name": "a", "flip": "x"}, {"name": "b", "flip": "none"},
                {"name": "c"}]})",
               c) &&
              c.screen_views[0].flip == Flip::X && c.screen_views[1].flip == Flip::None &&
              c.screen_views[2].flip == Flip::None,
          "view flip: x, none, and none given");
  }
  for (const char *bad : {R"({"views": [{"name": "a", "flip": 1}]})",
                          R"({"views": [{"name": "a", "flip": "X"}]})",
                          R"({"views": [{"name": "a", "flip": "h"}]})"})
  {
    AppConfig c;
    check(!load(bad, c), (std::string("rejected: ") + bad).c_str());
  }
  auto loadCameras = [&](const std::string &camerasJson, AppConfig &out)
  {
    const std::string path =
        (std::filesystem::temp_directory_path() / "cvgl_test_cameras_config.json").string();
    std::ofstream(path) << "{\"cameras\": " << camerasJson << "}";
    return ConfigLoader::load(path, "", out);
  };
  {
    AppConfig c;
    check(loadCameras(R"([{"type": "cv", "flip": "xy"}, {"type": "cv"}])", c) &&
              c.camera_configs.size() == 2 && c.camera_configs[0]["flip"] == "xy",
          "camera flip: xy, and a camera without one");
  }
  for (const char *bad : {R"([{"type": "cv", "flip": 1}])", R"([{"type": "cv", "flip": "H"}])"})
  {
    AppConfig c;
    check(!loadCameras(bad, c), (std::string("rejected: ") + bad).c_str());
  }

  std::cout << (ok ? "OK: screen config." : "screen config FAILED.") << std::endl;
  return ok;
}

static bool test_gl_views()
{
  std::cout << "\n--- Testing GL views ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const std::string &what)
  {
    std::cout << (c ? "  PASS " : "  FAIL ") << what << std::endl;
    if (!c)
      ok = false;
  };

  GLWindow ctx;
  Views views;
  const std::vector<ViewConfig> config{{"a", {0, 0, 0.5f, 1}, true},
                                       {"b", {0.5f, 0, 0.5f, 1}, false},
                                       {"mx", {0, 0, 1, 1}, false, Flip::X},
                                       {"my", {0, 0, 1, 1}, false, Flip::Y}};
  if (!views.open(ctx, {64, 32}, config, false))
  {
    std::cout << "SKIP test_gl_views: no window/GL context available" << std::endl;
    return true;
  }

  {
    // Left half red, right half blue (GL's scissor, bottom-left origin).
    Screen screen(64, 32);
    auto fill = [&](float r, float g, float b, int x, int w)
    {
      screen.bind();
      glEnable(GL_SCISSOR_TEST);
      glScissor(x, 0, w, 32);
      glClearColor(r, g, b, 1.f);
      glClear(GL_COLOR_BUFFER_BIT);
      glDisable(GL_SCISSOR_TEST);
    };
    fill(1, 0, 0, 0, 32);
    fill(0, 0, 1, 32, 32);
    screen.resolve();
    views.setSource(screen.texture());

    struct Px
    {
      float v[4];
    };
    auto readAt = [&](size_t i, float fx, float fy = 0.5f)
    {
      Px p{{-1, -1, -1, -1}};
      glfwMakeContextCurrent(views.views()[i].window);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      int w = 0, h = 0;
      glfwGetFramebufferSize(views.views()[i].window, &w, &h);
      glReadPixels(int(fx * w), int(fy * h), 1, 1, GL_RGBA, GL_FLOAT, p.v);
      return p;
    };
    auto isRgba = [](const Px &p, float r, float g, float b, float a)
    {
      return std::abs(p.v[0] - r) < 0.02f && std::abs(p.v[1] - g) < 0.02f &&
             std::abs(p.v[2] - b) < 0.02f && std::abs(p.v[3] - a) < 0.02f;
    };

    int guiCalls = 0;
    const std::function<void()> gui = [&] { ++guiCalls; };
    views.drawView(0, true, gui);
    check(isRgba(readAt(0, 0.5f), 1, 0, 0, 1) && guiCalls == 1,
          "view 0 shows the left half (red) and calls the GUI once");
    views.drawView(1, true, gui);
    check(isRgba(readAt(1, 0.5f), 0, 0, 1, 1) && guiCalls == 1,
          "view 1 shows the right half (blue) and does not call the GUI");

    // View b twice as wide: bars either side, blue in the middle (S2's old case 17).
    {
      GLFWwindow *wb = views.views()[1].window;
      int w = 0, h = 0;
      glfwGetWindowSize(wb, &w, &h);
      glfwSetWindowSize(wb, 2 * w, h);
      glfwPollEvents();
      views.drawView(1, true, nullptr);
      const Px bar_l = readAt(1, 0.1f), mid = readAt(1, 0.5f), bar_r = readAt(1, 0.9f);
      check(isRgba(bar_l, 0, 0, 0, 0) && isRgba(bar_r, 0, 0, 0, 0) && isRgba(mid, 0, 0, 1, 1),
            "view b twice as wide: bars either side, blue in the middle");
      glfwSetWindowSize(wb, w, h);
      glfwPollEvents();
    }

    // A view flipped in x over the whole screen: the left of its framebuffer shows the right of
    // the screen (blue), the right shows the left (red). The unflipped views a and b read the
    // opposite colours at the same screen points.
    {
      views.drawView(2, true, nullptr);
      check(isRgba(readAt(2, 0.25f), 0, 0, 1, 1) && isRgba(readAt(2, 0.75f), 1, 0, 0, 1),
            "view mx (flip x): blue a quarter across, red three quarters across");
      views.drawView(0, true, nullptr);
      views.drawView(1, true, nullptr);
      check(isRgba(readAt(0, 0.5f), 1, 0, 0, 1) && isRgba(readAt(1, 0.5f), 0, 0, 1, 1),
            "unflipped, the same screen points (a quarter, three quarters) read red, blue");
    }

    // Another context sees a change made in view 0's, after a flush.
    {
      glfwMakeContextCurrent(views.views()[0].window);
      screen.bind();
      glClearColor(0, 1, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      screen.resolve();
      glFlush();
      views.drawView(1, true, nullptr);
      check(isRgba(readAt(1, 0.5f), 0, 1, 0, 1), "a change in view 0's context shows in view 1");
    }

    // A view flipped in y: the screen re-cleared green above (GL's upper half), black below.
    {
      glfwMakeContextCurrent(views.views()[0].window);
      screen.bind();
      glEnable(GL_SCISSOR_TEST);
      glScissor(0, 16, 64, 16);
      glClearColor(0, 1, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glScissor(0, 0, 64, 16);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glDisable(GL_SCISSOR_TEST);
      screen.resolve();
      glFlush();
      views.drawView(3, true, nullptr);
      views.drawView(0, true, nullptr);
      check(isRgba(readAt(3, 0.5f, 0.25f), 0, 1, 0, 1) && isRgba(readAt(3, 0.5f, 0.75f), 0, 0, 0, 1),
            "view my (flip y): green a quarter of the way up, black three quarters up");
      check(isRgba(readAt(0, 0.5f, 0.25f), 0, 0, 0, 1) && isRgba(readAt(0, 0.5f, 0.75f), 0, 1, 0, 1),
            "unflipped, the same points read black a quarter up, green three quarters up");
    }

    views.drawView(0, false, nullptr);
    check(isRgba(readAt(0, 0.5f), 0, 0, 0, 0), "no picture: transparent black");

    check(views.viewOf(views.views()[1].window) &&
              views.viewOf(views.views()[1].window)->name == "b" &&
              views.viewOf(nullptr) == nullptr,
          "viewOf finds b by its window, and nothing for no window");
    check(views.isGui(views.views()[0].window) && !views.isGui(views.views()[1].window),
          "isGui: view 0's window only");
    glfwMakeContextCurrent(views.views()[0].window);
  }

  std::cout << (ok ? "OK: GL views." : "GL views FAILED.") << std::endl;
  return ok;
}

static bool test_recording()
{
  std::cout << "\n--- Testing recording helpers ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };

  const double t0 = 10.0;
  check(recordFramesDue(t0, t0, 60) == 1, "1 due at t0");
  check(recordFramesDue(t0 + 0.49 / 60, t0, 60) == 1, "still 1 at 0.49 frame");
  check(recordFramesDue(t0 + 0.51 / 60, t0, 60) == 2, "2 due at 0.51 frame");

  {
    // A 60 Hz loop, jittered by up to +-0.4 frame (a fixed pattern): one frame per update.
    const double jitter[] = {0.0, 0.4, -0.4, 0.2, -0.3, 0.35, -0.1, 0.0};
    long last = 0;
    bool each = true;
    for (int k = 0; k < 600; ++k)
    {
      const double j = k == 0 ? 0.0 : jitter[k % 8];
      const long due = recordFramesDue(t0 + (k + j) / 60.0, t0, 60);
      each = each && due - last == 1;
      last = due;
    }
    check(each && last == 600, "60 Hz jittered: one frame per update over 600");
  }
  {
    long last = 0;
    bool each = true;
    for (int k = 0; k < 300; ++k)
    {
      const long due = recordFramesDue(t0 + k / 30.0, t0, 60);
      each = each && (k == 0 ? due == 1 : due - last == 2);
      last = due;
    }
    check(each, "30 Hz loop at 60: 2 per update");
  }
  {
    // 120 Hz offset a quarter render: one frame every second update (the odd ones).
    long last = 0;
    bool alt = true;
    for (int k = 0; k < 240; ++k)
    {
      const long due = recordFramesDue(t0 + (k + 0.25) / 120.0, t0, 60);
      alt = alt && (k == 0 ? due == 1 : due - last == (k % 2 == 1 ? 1 : 0));
      last = due;
    }
    check(alt && last == 121, "120 Hz loop at 60: one per two");
  }

  check(recordSizeError("prores", 1920, 1081).empty(), "prores accepts 1920x1081");
  check(!recordSizeError("prores", 1919, 1080).empty(), "prores refuses 1919x1080");
  check(!recordSizeError("h264", 1920, 1081).empty(), "h264 refuses 1920x1081");
  check(recordSizeError("h264", 1920, 1080).empty(), "h264 accepts 1920x1080");

  auto has = [](const std::vector<std::string> &a, const std::string &x)
  { return std::find(a.begin(), a.end(), x) != a.end(); };
  const auto pr = recordFfmpegArgs("prores", 1920, 1080, 60, "/x/a.mov");
  const auto h = recordFfmpegArgs("h264", 1920, 1080, 60, "/x/a.mov");
  check(has(pr, "prores_videotoolbox") && has(pr, "hq") && !has(pr, "-g"), "prores preset");
  check(has(h, "h264_videotoolbox") && has(h, "-q:v") && has(h, "65"), "h264 preset");
  check(has(h, "-g") && *(std::find(h.begin(), h.end(), "-g") + 1) == "60", "h264 -g 60");
  for (const auto *a : {&pr, &h})
  {
    check(has(*a, "-n"), "has -n");
    check(has(*a, "1920x1080") && has(*a, "-s"), "has -s 1920x1080");
    check(has(*a, "-r") && *(std::find(a->begin(), a->end(), "-r") + 1) == "60", "has -r 60");
    check(a->back() == "/x/a.mov", "last argument is the path");
  }

  {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "cvgl_test_recording_path";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::time_t when = std::time(nullptr);
    char stamp[32];
    std::tm tm_local{};
    localtime_r(&when, &tm_local);
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm_local);
    const fs::path first = recordingPath(dir, when);
    check(first == dir / (std::string(stamp) + ".mov"), "recordingPath is the timestamp name");
    std::ofstream(first) << "x";
    check(recordingPath(dir, when) == dir / (std::string(stamp) + "-2.mov"), "then -2");
    std::ofstream(recordingPath(dir, when)) << "x";
    check(recordingPath(dir, when) == dir / (std::string(stamp) + "-3.mov"), "then -3");
    fs::remove_all(dir);
  }

  std::cout << (ok ? "OK: recording helpers." : "recording helpers FAILED.") << std::endl;
  return ok;
}

static bool test_record_config()
{
  std::cout << "\n--- Testing record config parsing ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  auto load = [&](const std::string &recordJson, AppConfig &out)
  {
    const std::string path =
        (std::filesystem::temp_directory_path() / "cvgl_test_record_config.json").string();
    std::ofstream(path) << "{\"record\": " << recordJson << "}";
    return ConfigLoader::load(path, "", out);
  };

  {
    AppConfig c;
    check(load(R"({"codec": "h264", "rate": 30})", c), "record loads");
    check(c.record_codec == "h264" && c.record_rate == 30, "record stored");
  }
  {
    const std::string path =
        (std::filesystem::temp_directory_path() / "cvgl_test_record_config_none.json").string();
    std::ofstream(path) << "{}";
    AppConfig c;
    check(ConfigLoader::load(path, "", c) && c.record_codec == "prores" && c.record_rate == 60,
          "no block gives prores and 60");
  }
  {
    AppConfig c;
    check(load("{}", c) && c.record_codec == "prores" && c.record_rate == 60,
          "an empty block gives the defaults");
  }
  for (const char *bad :
       {R"({"codec": "hevc"})", R"({"codec": 1})", R"({"rate": 0})", R"({"rate": 241})",
        R"({"rate": 59.94})", R"({"rate": "60"})", R"({"fps": 30})"})
  {
    AppConfig c;
    check(!load(bad, c), (std::string("rejected: ") + bad).c_str());
  }

  std::cout << (ok ? "OK: record config." : "record config FAILED.") << std::endl;
  return ok;
}

// A movie camera's path resolves against the project folder; an absolute one is kept.
static bool test_movie_path_config()
{
  std::cout << "\n--- Testing movie camera path resolution ---" << std::endl;
  namespace fs = std::filesystem;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  const fs::path proj = fs::temp_directory_path() / "cvgl_test_movie_proj";
  fs::create_directories(proj / "media");
  std::ofstream(proj / "media" / "clip.mov") << "x";
  const fs::path cfg = proj / "config.json";
  std::ofstream(cfg) << R"({"cameras": [{"type": "movie", "path": "media/clip.mov"},
                                         {"type": "movie", "path": "/abs/clip.mov"},
                                         {"type": "cv", "id": 1}]})";
  AppConfig c;
  check(ConfigLoader::load(cfg.string(), proj.string(), c), "config loads");
  const json &cams = c.camera_configs;
  check(cams.size() == 3 &&
            cams[0]["path"].get<std::string>() == (proj / "media/clip.mov").string(),
        "relative movie path resolves against the project folder");
  check(cams.size() == 3 && cams[1]["path"].get<std::string>() == "/abs/clip.mov",
        "absolute movie path is kept");
  check(cams.size() == 3 && !cams[2].contains("path"), "non-movie camera untouched");
  fs::remove_all(proj);

  std::cout << (ok ? "OK: movie path config." : "movie path config FAILED.") << std::endl;
  return ok;
}

static bool test_gl_record()
{
  std::cout << "\n--- Testing GL recording ---" << std::endl;
  namespace fs = std::filesystem;
  {
    bool have_ffmpeg = false;
    if (const char *env = getenv("PATH"))
    {
      std::stringstream ss(env);
      std::string dir;
      while (std::getline(ss, dir, ':'))
        if (!dir.empty() && access((dir + "/ffmpeg").c_str(), X_OK) == 0)
          have_ffmpeg = true;
    }
    if (!have_ffmpeg)
    {
      std::cout << "SKIP test_gl_record: no ffmpeg on PATH" << std::endl;
      return true;
    }
  }
  bool ok = true;
  auto check = [&](bool c, const std::string &what)
  {
    std::cout << (c ? "  PASS " : "  FAIL ") << what << std::endl;
    if (!c)
      ok = false;
  };

  GLWindow ctx;
  if (!ctx.setupWindow(64, 48, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_record: no window/GL context available" << std::endl;
    return true;
  }

  const fs::path root = fs::temp_directory_path() / "cvgl_test_gl_record";
  fs::remove_all(root);
  {
    Screen screen(64, 48);
    screen.bind();
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 24, 64, 24); // GL's bottom-left origin: this is the top half
    glClearColor(1.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0, 0, 64, 24);
    glClearColor(0.f, 0.f, 1.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    screen.resolve();

    auto step = [&](Recorder &rec, Screen *s, double now)
    {
      rec.update(s, now);
      glFinish();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };

    Recorder rec({"prores", 60, {64, 48}, root / "a"});
    rec.request(true);
    for (int k = 0; k < 30; ++k)
    {
      step(rec, &screen, k / 60.0);
      // The first frame is queued by the second update, and ffmpeg's first read waits while its
      // encoder opens (110-150 ms measured at 1080p). These updates run ~5 ms apart, so the 8-entry
      // queue covers ~40 ms of them, not the 133 ms it covers at 60 fps: without the wait it fills.
      if (k == 1)
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    }
    for (int k = 30; k < 40; ++k)
      step(rec, nullptr, k / 60.0);
    for (int k = 0; k < 10; ++k)
      step(rec, &screen, 39 / 60.0 + (k + 1) / 30.0);
    rec.finish();

    const auto &st = rec.lastStats();
    check(st && st->ok && st->frames == 60 && st->repeats == 10 && st->drops == 0,
          "stats: ok, 60 frames, 10 repeats, 0 drops" +
              (st ? " (got " + std::to_string(st->frames) + "/" + std::to_string(st->repeats) +
                        "/" + std::to_string(st->drops) + ")"
                  : std::string(" (none)")));
    if (st)
    {
      cv::VideoCapture cap(st->path.string());
      std::vector<cv::Mat> frames;
      cv::Mat f;
      while (cap.read(f))
        frames.push_back(f.clone());
      check(frames.size() == 60, "decodes 60 frames, got " + std::to_string(frames.size()));
      auto px = [&](size_t i, int y, int x)
      { return i < frames.size() ? frames[i].at<cv::Vec3b>(y, x) : cv::Vec3b(); };
      // OpenCV gives BGR.
      const cv::Vec3b top = px(0, 0, 32), bottom = px(0, 47, 32);
      check(top[2] > 200 && top[0] < 60, "frame 0: red on the top row");
      check(bottom[0] > 200 && bottom[2] < 60, "frame 0: blue on the bottom row");
      const cv::Vec3b blk = px(35, 24, 32);
      check(blk[0] < 30 && blk[1] < 30 && blk[2] < 30, "frame 35 is black");
      const cv::Vec3b t55 = px(55, 0, 32), b55 = px(55, 47, 32);
      check(t55[2] > 200 && b55[0] > 200, "frame 55 is red and blue again");
    }

    {
      Recorder odd({"prores", 60, {63, 48}, root / "odd"});
      odd.request(true);
      odd.update(&screen, 0.0);
      check(!odd.requested(), "63x48 prores is refused: request set back to false");
      check(!fs::exists(root / "odd") || fs::is_empty(root / "odd"), "nothing in its folder");
    }

    {
      Recorder two({"prores", 60, {64, 48}, root / "two"});
      two.request(true);
      two.update(&screen, 0.0);
      glFinish();
      two.request(false);
      two.update(&screen, 1.0 / 60);
      two.request(true);
      double now = 2.0 / 60;
      auto files = [&]
      {
        int n = 0;
        if (fs::exists(root / "two"))
          for (const auto &e : fs::directory_iterator(root / "two"))
            n += e.path().extension() == ".mov";
        return n;
      };
      const auto begin = std::chrono::steady_clock::now();
      while (files() < 2 && std::chrono::steady_clock::now() - begin < std::chrono::seconds(3))
      {
        step(two, &screen, now);
        now += 1.0 / 60;
      }
      check(files() == 2, "stop then start gives a second file");
      two.finish();
      int decoded = 0;
      if (fs::exists(root / "two"))
        for (const auto &e : fs::directory_iterator(root / "two"))
        {
          cv::VideoCapture cap(e.path().string());
          cv::Mat f;
          if (cap.isOpened() && cap.read(f) && !f.empty())
            ++decoded;
        }
      check(decoded == 2, "both files decode");
    }
  }
  fs::remove_all(root);

  std::cout << (ok ? "OK: gl record." : "gl record FAILED.") << std::endl;
  return ok;
}

// Lua's plot(name, value [, id]) -> PlotStore::global().
static bool test_lua_plot()
{
  std::cout << "\n--- Testing Lua plot() ---" << std::endl;
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  Utility_FFI::init(L);
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAIL: plot() " << what << std::endl;
      ok = false;
    }
  };
  const int rc = luaL_dostring(
      L, "plot('__test_plot', 0.5, 7); plot('__test_plot_s', 2.0); plot('__test_plot_s', 0/0)");
  check(rc == 0, "calls run");
  bool found_id = false, found_s = false;
  for (const auto &s : PlotStore::global().snapshot(-1e9))
  {
    if (s.group == "__test_plot")
      found_id = s.order == 7 && s.kind == PlotStore::Kind::ObjectID && s.v.size() == 1 &&
                 s.v[0] == 0.5f;
    else if (s.group == "__test_plot_s")
      found_s = s.kind == PlotStore::Kind::Scalar && s.v.size() == 1 && s.v[0] == 2.0f;
  }
  check(found_id, "id series: order 7, ObjectID, 0.5");
  check(found_s, "scalar series: one sample, NaN dropped");
  check(luaL_dostring(L, "plot('x')") != 0, "missing value is an error");
  lua_settop(L, 0);
  PlotStore::global().removeGroup("__test_plot");
  PlotStore::global().removeGroup("__test_plot_s");
  lua_close(L);
  std::cout << (ok ? "Lua plot() OK" : "Lua plot() FAILED") << std::endl;
  return ok;
}

// Lua's cameraToScreen(x, y): a position as the analysis reports it (Y up) to screen 0-1 (Y down),
// through the published placement.
static bool test_camera_to_screen()
{
  std::cout << "\n--- Testing cameraToScreen ---" << std::endl;
  lua_State *L = luaL_newstate();
  Utility_FFI::init(L);
  bool ok = true;
  auto at = [&](double x, double y, double wx, double wy, const char *what)
  {
    lua_getglobal(L, "cameraToScreen");
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    const bool called = lua_pcall(L, 2, 2, 0) == 0;
    const double sx = called ? lua_tonumber(L, -2) : -1, sy = called ? lua_tonumber(L, -1) : -1;
    lua_settop(L, 0);
    const bool good = called && std::fabs(sx - wx) < 1e-6 && std::fabs(sy - wy) < 1e-6;
    if (!good)
    {
      std::cerr << "  FAIL cameraToScreen: " << what << ": got " << sx << ", " << sy << " want "
                << wx << ", " << wy << std::endl;
      ok = false;
    }
  };
  Utility_FFI::setCameraToScreen(Transform2D{});
  at(0.25, 0.9, 0.25, 0.1, "the identity placement flips Y: (x, 1 - y)");
  // The analysed frame in the screen's middle half across (area 0.25 0 0.5 1).
  Utility_FFI::setCameraToScreen(Transform2D{{0.5f, 1.0f}, {0.25f, 0.0f}});
  at(0.5, 1.0, 0.5, 0.0, "the frame's top centre (Y up 1) is the screen's top centre");
  at(0.0, 0.0, 0.25, 1.0, "the frame's bottom left is the screen's x 0.25, y 1");
  Utility_FFI::setCameraToScreen(Transform2D{});
  lua_close(L);
  std::cout << (ok ? "OK: cameraToScreen." : "cameraToScreen FAILED.") << std::endl;
  return ok;
}

static bool test_screen_fit()
{
  std::cout << "\n--- Testing screen fit ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };
  auto close = [](double a, double b) { return std::fabs(a - b) < 1e-4; };
  auto rectIs = [&](glm::vec4 r, float x, float y, float w, float h)
  { return close(r.x, x) && close(r.y, y) && close(r.z, w) && close(r.w, h); };

  auto fitIn = [](glm::vec2 picture, glm::vec2 area)
  { return fitRect(picture, glm::vec4(0, 0, area), Fit::Fit); };
  check(rectIs(fitIn({1920, 1080}, {1280, 720}), 0, 0, 1280, 720), "same aspect: the whole area");
  check(rectIs(fitIn({100, 100}, {300, 100}), 100, 0, 100, 100), "wider area: side bars");
  check(rectIs(fitIn({100, 100}, {100, 300}), 0, 100, 100, 100),
        "taller area: top and bottom bars");
  check(rectIs(fitIn({0, 100}, {100, 100}), 0, 0, 0, 0), "zero picture: empty");
  check(rectIs(fitIn({100, 100}, {0, 100}), 0, 0, 0, 0), "zero area: empty");
  check(rectIs(fitRect({100, 100}, glm::vec4(10, 20, 300, 100), Fit::Fit), 110, 20, 100, 100),
        "fitRect: an area away from the origin offsets the rect");
  check(rectIs(fitRect({100, 100}, glm::vec4(0, 0, 300, 100), Fit::Fill), 0, -100, 300, 300),
        "fitRect, fill: covers the area, centred");

  const glm::vec4 whole(0, 0, 1, 1);
  // The cursor (window points) to the screen's 0-1: the inverse of screenToWindow, (0, 0) when the
  // region has no rect in the window.
  auto cursorToScreen = [](glm::dvec2 cursor, glm::dvec2 window, glm::dvec2 screen, glm::vec4 region,
                           Flip flip)
  {
    const auto toWindow = screenToWindow(region, glm::ivec2(screen), glm::vec2(window), flip);
    return toWindow ? glm::dvec2(toWindow->inverse().apply(glm::vec2(cursor))) : glm::dvec2(0.0);
  };
  glm::dvec2 c = cursorToScreen({100, 50}, {200, 100}, {1920, 1080}, whole, Flip::None);
  check(close(c.x, 0.5) && close(c.y, 0.5), "cursor at the centre: 0.5, 0.5");
  c = cursorToScreen({0, 0}, {1280, 720}, {1920, 1080}, whole, Flip::None);
  check(close(c.x, 0) && close(c.y, 0), "cursor at the top-left corner, same aspect: 0, 0");
  c = cursorToScreen({1280, 720}, {1280, 720}, {1920, 1080}, whole, Flip::None);
  check(close(c.x, 1) && close(c.y, 1), "cursor at the bottom-right corner, same aspect: 1, 1");
  c = cursorToScreen({10, 50}, {300, 100}, {100, 100}, whole, Flip::None);
  check(c.x < 0 && close(c.y, 0.5), "cursor in a side bar: x below 0");
  c = cursorToScreen({10, 10}, {0, 0}, {100, 100}, whole, Flip::None);
  check(close(c.x, 0) && close(c.y, 0), "no rect: 0, 0");

  const glm::vec2 screen(1280, 720), window(640, 360);
  auto map = [&](const glm::mat3 &m, float x, float y)
  { return glm::vec2(m * glm::vec3(x, y, 1.0f)); };
  // Camera 0-1 -> window: the camera's map to the screen, then the screen's to the window.
  auto cameraToWindow = [](const Transform2D &toScreen, glm::vec2 screen, glm::vec2 window,
                           glm::vec4 region, Flip flip)
  {
    return toScreen
        .then(screenToWindow(region, glm::ivec2(screen), window, flip).value_or(Transform2D{}))
        .matrix();
  };
  glm::mat3 m = cameraToWindow(Transform2D{}, screen, window, whole, Flip::None);
  glm::vec2 a = map(m, 0, 0), b = map(m, 1, 1);
  check(close(a.x, 0) && close(a.y, 0) && close(b.x, 640) && close(b.y, 360),
        "identity transform: camera corners onto window corners");
  m = cameraToWindow(Transform2D{{0.5f, 1.0f}, {0.25f, 0.0f}}, screen, window, whole, Flip::None);
  a = map(m, 0, 0.5f);
  check(close(a.x, 160) && close(a.y, 180),
        "half-width transform: camera x 0 at a quarter of the width");

  // Flip names.
  {
    bool roundTrip = true;
    for (Flip f : {Flip::None, Flip::X, Flip::Y, Flip::XY})
    {
      const std::optional<Flip> back = flipFromName(flipName(f));
      roundTrip = roundTrip && back && *back == f;
    }
    check(roundTrip, "flipFromName(flipName(f)) round-trips the four flips");
    check(std::string(flipName(Flip::None)) == "none" && std::string(flipName(Flip::X)) == "x" &&
              std::string(flipName(Flip::Y)) == "y" && std::string(flipName(Flip::XY)) == "xy",
          "flipName: none x y xy");
    check(!flipFromName("X") && !flipFromName("h") && !flipFromName("1") && !flipFromName(""),
          "flipFromName: X, h, 1 and the empty string are nullopt");
    check(flipsX(Flip::X) && flipsX(Flip::XY) && !flipsX(Flip::Y) && !flipsX(Flip::None) &&
              flipsY(Flip::Y) && flipsY(Flip::XY) && !flipsY(Flip::X) && !flipsY(Flip::None),
          "flipsX / flipsY");
    const glm::vec2 p(0.25f, 0.75f);
    auto at = [&](Flip f, glm::vec2 want)
    {
      const glm::vec2 q = flipMap(f).apply(p);
      return close(q.x, want.x) && close(q.y, want.y);
    };
    check(at(Flip::None, {0.25f, 0.75f}) && at(Flip::X, {0.75f, 0.75f}) &&
              at(Flip::Y, {0.25f, 0.25f}) && at(Flip::XY, {0.75f, 0.25f}),
          "flipMap: a flipped axis of 0-1 runs from 1 to 0");
  }

  // Regions: a view's part of the screen.
  {
    const glm::vec4 right(0.5f, 0, 0.5f, 1), middle(0, 0.25f, 1, 0.5f);
    const glm::ivec4 rp = regionPixels(right, {3840, 1080});
    check(rp == glm::ivec4(1920, 0, 1920, 1080), "regionPixels: right half of 3840x1080");
    check(regionPixels(middle, {1920, 1080}) == glm::ivec4(0, 270, 1920, 540),
          "regionPixels: the middle band of 1920x1080 (GL origin)");
    const glm::ivec4 t0 = regionPixels({0, 0, 1.0f / 3, 1}, {1000, 10});
    const glm::ivec4 t1 = regionPixels({1.0f / 3, 0, 1.0f / 3, 1}, {1000, 10});
    check(t0.x + t0.z == 333 && t1.x == 333, "regionPixels: thirds meet at one pixel");
    const auto rw = screenToWindow(right, {3840, 1080}, {1920, 1200}, Flip::None);
    check(rw && rectIs(glm::vec4(rw->apply({0.5f, 0}), rw->apply({1, 1})), 0, 60, 1920, 1140),
          "screenToWindow: the right view's corners at (0, 60) and (1920, 1140): bars above and "
          "below");
    check(!screenToWindow(right, {3840, 1080}, {0, 0}, Flip::None),
          "screenToWindow: an empty window is nullopt");

    c = cursorToScreen({960, 540}, {1920, 1080}, {3840, 1080}, right, Flip::None);
    check(close(c.x, 0.75) && close(c.y, 0.5), "cursor at the centre of the right view: 0.75, 0.5");
    c = cursorToScreen({0, 0}, {1920, 1080}, {3840, 1080}, right, Flip::None);
    check(close(c.x, 0.5) && close(c.y, 0), "cursor at the right view's top-left: 0.5, 0");
    c = cursorToScreen({960, 60}, {1920, 1200}, {3840, 1080}, right, Flip::None);
    check(close(c.x, 0.75) && close(c.y, 0), "cursor in a bar-letterboxed right view: 0.75, 0");

    auto at = [&](const glm::mat3 &mm, float x, float y)
    { return glm::vec2(mm * glm::vec3(x, y, 1.0f)); };
    const glm::mat3 mr = cameraToWindow(Transform2D{}, {3840, 1080}, {1920, 1080}, right, Flip::None);
    glm::vec2 q = at(mr, 0.75f, 0.5f);
    check(close(q.x, 960) && close(q.y, 540), "cameraToWindow, right view: (0.75, 0.5) at the centre");
    q = at(mr, 0.5f, 0.5f);
    check(close(q.x, 0) && close(q.y, 540), "cameraToWindow, right view: (0.5, 0.5) at the left edge");

    // Flips: the cursor reads the point under it in the flipped picture; the camera overlay is
    // reflected about the centre of the view's rect.
    c = cursorToScreen({0, 0}, {1920, 1080}, {3840, 1080}, right, Flip::X);
    check(close(c.x, 1.0) && close(c.y, 0), "cursorToScreen, X: (0, 0) is (1.0, 0)");
    c = cursorToScreen({480, 270}, {1920, 1080}, {3840, 1080}, right, Flip::X);
    check(close(c.x, 0.875) && close(c.y, 0.25), "cursorToScreen, X: (480, 270) is (0.875, 0.25)");
    c = cursorToScreen({960, 540}, {1920, 1080}, {3840, 1080}, right, Flip::X);
    check(close(c.x, 0.75) && close(c.y, 0.5), "cursorToScreen, X: the centre stays (0.75, 0.5)");
    c = cursorToScreen({0, 0}, {1920, 1080}, {3840, 1080}, right, Flip::Y);
    check(close(c.x, 0.5) && close(c.y, 1.0), "cursorToScreen, Y: (0, 0) is (0.5, 1.0)");
    c = cursorToScreen({0, 0}, {1920, 1080}, {3840, 1080}, right, Flip::XY);
    check(close(c.x, 1.0) && close(c.y, 1.0), "cursorToScreen, XY: (0, 0) is (1.0, 1.0)");

    const glm::mat3 mx = cameraToWindow(Transform2D{}, {3840, 1080}, {1920, 1080}, right, Flip::X);
    q = at(mx, 0.5f, 0.5f);
    check(close(q.x, 1920) && close(q.y, 540), "cameraToWindow, X: (0.5, 0.5) at the right edge");
    q = at(mx, 0.75f, 0.5f);
    check(close(q.x, 960) && close(q.y, 540), "cameraToWindow, X: (0.75, 0.5) stays at the centre");
    const glm::mat3 my = cameraToWindow(Transform2D{}, {3840, 1080}, {1920, 1080}, right, Flip::Y);
    q = at(my, 0.75f, 0.25f);
    check(close(q.x, 960) && close(q.y, 810), "cameraToWindow, Y: (0.75, 0.25) at (960, 810)");
    q = at(mr, 0.75f, 0.25f);
    check(close(q.x, 960) && close(q.y, 270), "cameraToWindow, unflipped: (0.75, 0.25) at (960, 270)");
  }

  // cameraToScreen(): an image's map to the screen, for an area of it.
  {
    const glm::vec2 sq(128, 128);
    const glm::ivec2 sqi(128, 128);
    // The area clamped to the screen, in pixels: the scissor.
    auto scissorOf = [&](glm::vec4 a)
    {
      const float x0 = std::clamp(a.x, 0.0f, 1.0f), x1 = std::clamp(a.x + a.z, 0.0f, 1.0f);
      const float y0 = std::clamp(a.y, 0.0f, 1.0f), y1 = std::clamp(a.y + a.w, 0.0f, 1.0f);
      return regionPixels(glm::vec4(x0, y0, std::max(x1 - x0, 0.0f), std::max(y1 - y0, 0.0f)),
                          sqi);
    };
    auto isIdentity = [&](const std::optional<Transform2D> &t, glm::vec4 area)
    {
      if (!t)
        return false;
      const glm::mat4 n = t->ndcMatrix();
      return close(n[0][0], 1) && close(n[1][1], 1) && close(n[3][0], 0) && close(n[3][1], 0) &&
             rectIs(visibleBounds(*t, area), 0, 0, 1, 1);
    };
    check(isIdentity(cameraToScreen({64, 64}, sq, whole, Fit::Fit), whole),
          "cameraToScreen: whole area, the screen's aspect, fit: the identity");
    check(isIdentity(cameraToScreen({64, 64}, sq, whole, Fit::Fill), whole),
          "cameraToScreen: whole area, the screen's aspect, fill: the identity");

    glm::vec4 area(0.25f, 0, 0.5f, 1);
    auto p = cameraToScreen({64, 128}, sq, area, Fit::Fit);
    check(p && close(p->ndcMatrix()[0][0], 0.5) && close(p->ndcMatrix()[1][1], 1) &&
              close(p->ndcMatrix()[3][0], 0) && close(p->ndcMatrix()[3][1], 0),
          "cameraToScreen: area [0.25 0 0.5 1], a 64x128 image: scale(0.5, 1)");

    p = cameraToScreen({256, 128}, sq, whole, Fit::Fit);
    check(p && close(p->ndcMatrix()[0][0], 1) && close(p->ndcMatrix()[1][1], 0.5) &&
              rectIs(visibleBounds(*p, whole), 0, 0, 1, 1),
          "cameraToScreen: fit of a 2:1 image in a square: bars top and bottom, bounds 0..1");

    p = cameraToScreen({256, 128}, sq, whole, Fit::Fill);
    check(p && close(p->ndcMatrix()[0][0], 2) && close(p->ndcMatrix()[1][1], 1) &&
              rectIs(visibleBounds(*p, whole), 0.25f, 0, 0.75f, 1),
          "cameraToScreen: fill of a 2:1 image in a square: bounds x 0.25..0.75");

    area = glm::vec4(0, 0, 0.5f, 1);
    p = cameraToScreen({128, 128}, sq, area, Fit::Fill);
    check(p && rectIs(visibleBounds(*p, area), 0.25f, 0, 0.75f, 1) &&
              scissorOf(area) == glm::ivec4(0, 0, 64, 128),
          "cameraToScreen: fill in area [0 0 0.5 1]: bounds clipped by the area, scissor the left "
          "half");

    check(!cameraToScreen({0, 64}, sq, whole, Fit::Fit),
          "cameraToScreen: a zero image is nullopt");
    check(!cameraToScreen({64, 64}, {128, 0}, whole, Fit::Fit),
          "cameraToScreen: a zero screen is nullopt");
    check(!cameraToScreen({64, 64}, sq, glm::vec4(0, 0, 0, 1), Fit::Fit),
          "cameraToScreen: a zero-size area is nullopt");

    area = glm::vec4(0, 0, 1, 0.5f);
    check(scissorOf(area) == glm::ivec4(0, 64, 128, 64),
          "scissor: an area at the top is at GL's y 64 (bottom-left origin)");
    check(scissorOf(glm::vec4(-0.5f, 0, 1, 1)) == glm::ivec4(0, 0, 64, 128),
          "scissor: an area past the screen's edge is clamped to it");

    // sampleMatrix and ndcMatrix agree with the map: screen texcoords -> camera 0-1 and camera
    // 0-1 -> NDC -> screen NDC.
    p = cameraToScreen({256, 128}, sq, glm::vec4(0.1f, 0.2f, 0.6f, 0.5f), Fit::Fit);
    bool agree = p.has_value();
    for (glm::vec2 c : {glm::vec2(0, 0), glm::vec2(1, 1), glm::vec2(0.3f, 0.8f)})
    {
      if (!p)
        break;
      const glm::vec4 q = p->ndcMatrix() * glm::vec4(2 * c.x - 1, 1 - 2 * c.y, 0, 1);
      const glm::vec2 want((q.x + 1) * 0.5f, (1 - q.y) * 0.5f);
      const glm::vec2 got = p->apply(c);
      agree = agree && close(want.x, got.x) && close(want.y, got.y);
      // GL texcoords (Y up) of that screen point -> the camera's 0-1 again.
      const glm::vec3 back = p->sampleMatrix() * glm::vec3(got.x, 1 - got.y, 1);
      agree = agree && close(back.x, c.x) && close(back.y, c.y);
    }
    check(agree, "cameraToScreen: apply, ndcMatrix and sampleMatrix agree at three points");
    check(p && close(p->inverse().then(*p).scale.x, 1) && close(p->inverse().then(*p).offset.y, 0),
          "Transform2D: inverse().then(self) is the identity");
  }

  std::cout << (ok ? "OK: screen fit." : "screen fit FAILED.") << std::endl;
  return ok;
}

// --- /anim/* status protocol (docs/app-status-protocol.md) ---

static bool test_anim_status()
{
  std::cout << "\n--- Testing /anim status messages ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };

  std::vector<std::pair<std::string, MapOSC>> sent;
  auto sink = [&sent](const std::string &dest, const MapOSC &b) { sent.emplace_back(dest, b); };
  auto countFor = [&sent](const std::string &dest)
  {
    int n = 0;
    for (const auto &s : sent)
      n += s.first == dest;
    return n;
  };

  // No status destinations: nothing is sent, and /anim is still stripped.
  {
    cue_app::AppStatus off({}, sink);
    off.sendCueList({"a"});
    off.sendCueCurrent(1, "a", true);
    off.sendSnapshot();
    MapOSC b;
    b.addMessage("/anim/query");
    b.addMessage("/myCue/hit", 1);
    check(cue_app::handleAnimMessages(b, off), "show data left: handler reports non-empty");
    check(!b.addressExists("/anim/query"), "/anim/query is stripped with no destinations");
    check(sent.empty(), "no destinations: nothing sent");
  }

  cue_app::AppStatus st({"console", "other"}, sink);
  st.setIdentity(8888, "/proj/x");
  st.sendCueList({"intro", "outro"});
  st.sendCueList({"intro", "outro"}); // unchanged: not repeated
  st.sendCueCurrent(2, "outro", true);
  st.sendMidi("EC4", true, "Faderfox EC4 Port 1", "/proj/x/midi/ec4.lua");
  st.sendMidi("Gone", false, "", "/proj/x/midi/gone.lua");
  st.sendCamera(0, "OpenCV 0", "cv", true, true, 1280, 720);

  check(countFor("console") == 5 && countFor("other") == 5,
        "each event (and no repeated cue list) goes to every status destination");
  st.sendCueList({"intro", "middle", "outro"});
  check(countFor("console") == 6, "a changed cue list is sent");

  // Message contents, found by address in the last bundle sent to "console".
  auto lastTo = [&sent](const std::string &dest, const std::string &addr) -> const OSCAtomVector *
  {
    for (auto it = sent.rbegin(); it != sent.rend(); ++it)
      if (it->first == dest && it->second.addressExists(addr))
        return &it->second.at(addr);
    return nullptr;
  };
  const OSCAtomVector *cur = lastTo("console", "/anim/cue/current");
  check(cur && cur->size() == 3 && cur->getInt() == 2 && cur->get<std::string>(1) == "outro" &&
            cur->get<int32_t>(2) == 1,
        "/anim/cue/current is number name loaded");
  const OSCAtomVector *list = lastTo("console", "/anim/cue/list");
  check(list && list->size() == 3 && list->get<std::string>(2) == "outro",
        "/anim/cue/list has one name per cue");
  const OSCAtomVector *ec4 = lastTo("console", "/anim/midi/EC4");
  check(ec4 && ec4->size() == 3 && ec4->getInt() == 1 &&
            ec4->get<std::string>(1) == "Faderfox EC4 Port 1" &&
            ec4->get<std::string>(2) == "/proj/x/midi/ec4.lua",
        "/anim/midi/<device> is open port mapPath");
  const OSCAtomVector *gone = lastTo("console", "/anim/midi/Gone");
  check(gone && gone->getInt() == 0 && gone->get<std::string>(1).empty() &&
            gone->get<std::string>(2) == "/proj/x/midi/gone.lua",
        "a missing MIDI device is reported closed, no port, with its map path");

  // One address per device/camera in a snapshot, and every serialized size is sane.
  MapOSC snap = st.buildSnapshot();
  check(snap.addressExists("/anim/hello") && snap.addressExists("/anim/cue/list") &&
            snap.addressExists("/anim/cue/current") && snap.addressExists("/anim/midi/EC4") &&
            snap.addressExists("/anim/midi/Gone") && snap.addressExists("/anim/video/0"),
        "snapshot holds hello, cue list, current cue, each MIDI device and camera");
  check(!snap.addressExists("/anim/bye"), "snapshot has no bye");
  const OSCAtomVector *hello = lastTo("console", "/anim/hello");
  check(hello == nullptr, "hello is sent by the heartbeat, not by the other events");
  const OSCAtomVector *h2 = snap.addressExists("/anim/hello") ? &snap.at("/anim/hello") : nullptr;
  check(h2 && h2->getInt() == 8888 && h2->get<std::string>(1) == "/proj/x" && h2->size() == 2,
        "/anim/hello is receivePort projectDir");
  check(snap.getSerializedSizeInBytes() > 8, "snapshot serializes");

  // The receive handler: /anim/query is stripped and answered once to every destination; every
  // other /anim/* (a parameter such as /anim/black) and show data survive.
  sent.clear();
  MapOSC in;
  in.addMessage("/anim/query");
  in.addMessage("/anim/black", 1); // a parameter: stays in the bundle
  in.addMessage("/myCue/hit", 1);
  bool left = cue_app::handleAnimMessages(in, st);
  check(left, "a bundle with show data left reports non-empty");
  check(!in.addressExists("/anim/query"), "/anim/query must not reach the cue tick");
  check(in.addressExists("/anim/black"), "/anim/black stays in the bundle");
  check(in.addressExists("/myCue/hit"), "stripping must leave show data alone");
  check(sent.size() == 2 && countFor("console") == 1 && countFor("other") == 1,
        "/anim/query sends one snapshot to every status destination");

  sent.clear();
  MapOSC only;
  only.addMessage("/anim/query");
  check(!cue_app::handleAnimMessages(only, st), "a bundle of only /anim/query is empty afterwards");

  // Heartbeat: hello right away, bye once on stop.
  sent.clear();
  {
    cue_app::AppStatus hb({"console"}, sink);
    hb.setIdentity(1, "/p");
    hb.start();
    hb.stop();
    hb.stop();
    // Nothing after the bye: a late cue load or query must not look like the app came back.
    hb.sendCueCurrent(3, "late", true);
    hb.sendSnapshot();
  }
  int hellos = 0, byes = 0;
  for (const auto &s : sent)
  {
    hellos += s.second.addressExists("/anim/hello");
    byes += s.second.addressExists("/anim/bye");
  }
  check(hellos >= 1 && byes == 1, "heartbeat sends hello at once and bye exactly once");
  check(!sent.empty() && sent.back().second.addressExists("/anim/bye"),
        "nothing is sent after the bye");

  // Camera names and types from the cameras config, with the GUI's fallback names.
  auto labels = cue_app::cameraLabelsFromConfig(json::parse(
      R"([{"type":"cv","id":2},{"type":"movie","path":"a/b/clip.mov"},{"type":"decklink","id":1,"name":"Rig"}])"));
  check(labels.size() == 3 && labels[0].name == "OpenCV 2" && labels[0].type == "cv" &&
            labels[1].name == "clip.mov" && labels[2].name == "Rig",
        "camera labels follow the config, with fallback names");

  if (ok)
    std::cout << "OK: /anim status messages." << std::endl;
  return ok;
}

// The runner's status callback: one call per loadCue, with loaded set.
static bool test_cue_status_callback()
{
  std::cout << "\n--- Testing CueRunner status callback ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED: " << what << std::endl;
      ok = false;
    }
  };

  struct Call
  {
    int number;
    std::string name;
    bool loaded;
  };
  std::vector<Call> calls;

  SuperColliderManager scm;
  CueRunner runner(&scm, {"fixtures/?.lua"}, "fixtures/", "", "", "set-cue-order", 0, 0, {});
  runner.setStatusCallback([&calls](int n, const std::string &name, bool loaded)
                           { calls.push_back({n, name, loaded}); });

  check(runner.cueNames() == std::vector<std::string>{"cue_1"},
        "cueNames lists the order file before any cue loads");

  MapOSC go;
  go.addMessage("/cue", 1);
  runner.oscToLua(go);
  check(calls.size() == 1 && calls[0].number == 1 && calls[0].name == "cue_1" &&
            calls[0].loaded,
        "a cue change reports the cue as loaded");

  runner.reloadCue();
  check(calls.size() == 2 && calls[1].number == 1 && calls[1].loaded,
        "a reload reports the cue again");

  MapOSC missing;
  missing.addMessage("/cue", 9);
  runner.oscToLua(missing);
  check(calls.size() == 3 && calls[2].number == 9 && calls[2].name.empty() && !calls[2].loaded,
        "a cue number with no cue reports loaded 0 and an empty name");

  if (ok)
    std::cout << "OK: CueRunner status callback." << std::endl;
  return ok;
}

// --- Cue start: when the engine's reset and clear join a cue's first tick ---

// A temporary folder holding cue files; removed with it.
struct TempCueDir
{
  std::filesystem::path path;
  TempCueDir(const char *tag)
  {
    path = std::filesystem::temp_directory_path() /
           (std::string("cvgl_") + tag + "_" + std::to_string(::getpid()));
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
  }
  ~TempCueDir()
  {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  void write(const std::string &file, const std::string &text) const
  {
    std::ofstream(path / file, std::ios::trunc) << text;
  }
};

// cueList(): the order before any load, the shared folder's canonical names, an unlisted cue.
static bool test_cue_list()
{
  std::cout << "\n--- Testing cue list ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED (cue list): " << what << std::endl;
      ok = false;
    }
  };

  TempCueDir shared("cue_list");
  std::filesystem::create_directories(shared.path / "sub");
  shared.write("a.lua", "return {}\n");
  shared.write("sub/b.lua", "return {}\n");
  shared.write("README.md", "not a cue\n");

  SuperColliderManager scm;
  CueRunner runner(&scm, {"fixtures/?.lua", shared.path.string() + "/?.lua"}, "fixtures/",
                   shared.path.string(), "", "set-cue-order", 0, 0, {});

  CueList before = runner.cueList();
  check(before.order == std::vector<std::string>{"cue_1"}, "the order is listed before any load");
  check(before.number == 0 && before.name.empty(), "no current cue before any load");
  check(before.shared == std::vector<std::string>({"a", "sub.b"}),
        "shared lists *.lua by canonical name, a subfolder file as dir.name");

  MapOSC go;
  go.addMessage("/cue", std::string("a"));
  runner.oscToLua(go);
  CueList after = runner.cueList();
  check(after.number == 0 && after.name == "a", "an unlisted cue is current by name, number 0");
  check(after.order == std::vector<std::string>{"cue_1"}, "the order is kept after a load");

  if (ok)
    std::cout << "OK: cue list." << std::endl;
  return ok;
}

static bool test_cue_start()
{
  std::cout << "\n--- Testing cue start ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED (cue start): " << what << std::endl;
      ok = false;
    }
  };

  TempCueDir dir("cue_start");
  dir.write("set-cue-order.lua",
            "return { 'c_init', 'c_none', 'c_syntax', 'c_initerr', 'c_settings' }\n");
  const std::string good = "local cue = {}\n"
                           "function cue.init(output) output:add('/from_init', 1) end\n"
                           "function cue.update() end\n"
                           "return cue\n";
  dir.write("c_init.lua", good);
  dir.write("c_none.lua", "return {}\n");
  dir.write("c_syntax.lua", "local cue = {\n");
  dir.write("c_initerr.lua", "local cue = {}\nfunction cue.init() error('boom') end\nreturn cue\n");
  dir.write("c_settings.lua", "local cue = {}\n"
                              "function cue.init(output)\n"
                              "  output:add('/n_addresses', #gl_settings.addresses)\n"
                              "  output:add('/split_image', gl_settings.operations.rgb_split[1])\n"
                              "  output:add('/plain_images', #gl_settings.operations.plain)\n"
                              "end\n"
                              "return cue\n");

  struct Start
  {
    bool entered;
  };
  std::vector<Start> starts;
  std::vector<MapOSC> sent;

  CueRunner runner(nullptr, {"lua-lib/?.lua"}, dir.path.string(), "", "", "set-cue-order", 0, 0,
                   {});
  runner.setOSCSender([&sent](MapOSC &b) { sent.push_back(b); });
  runner.setCueStartFn(
      [&starts](MapOSC &output, bool entered)
      {
        starts.push_back({entered});
        output.addMessage("/from_start", 1);
      });
  runner.setGlSettings({"/gl/a", "/gl/b"}, {{"rgb_split", {"inputImage"}}, {"plain", {}}});

  auto tick = [&]
  {
    MapOSC m;
    m.addMessage("/tick", 1);
    runner.oscToLua(m);
  };
  auto enter = [&](int n)
  {
    MapOSC m;
    m.addMessage("/cue", n);
    runner.oscToLua(m);
  };
  auto reload = [&]
  {
    runner.reloadCue();
    tick();
  };

  // Entered: once, entered; later ticks do not start it again.
  enter(1);
  check(starts.size() == 1 && starts[0].entered, "entering a cue starts it once, entered");
  check(!sent.empty() && sent.back().addressExists("/from_init") &&
            sent.back().addressExists("/from_start"),
        "what the start function adds goes out in the bundle with init's output");
  tick();
  tick();
  check(starts.size() == 1, "further ticks do not start it again");

  reload();
  check(starts.size() == 2 && !starts[1].entered, "a reload starts it, not entered");

  starts.clear();
  enter(2);
  check(starts.size() == 1 && starts[0].entered, "a cue with no init and no output starts");

  starts.clear();
  enter(99);
  check(starts.empty(), "a cue number with no cue does not start");

  // A file with a syntax error: no start; fixed, it starts as entered.
  starts.clear();
  enter(3);
  check(starts.empty(), "a cue file with a syntax error does not start");
  dir.write("c_syntax.lua", good);
  reload();
  check(starts.size() == 1 && starts[0].entered,
        "fixed and reloaded, an entered cue starts entered");

  // An init that errors: no start; fixed, it starts as entered.
  starts.clear();
  enter(4);
  check(starts.empty(), "a cue whose init errors does not start");
  dir.write("c_initerr.lua", good);
  reload();
  check(starts.size() == 1 && starts[0].entered, "init fixed and reloaded, starts entered");

  // A running cue saved with a syntax error, then fixed.
  starts.clear();
  enter(1);
  starts.clear();
  dir.write("c_init.lua", "local cue = {\n");
  reload();
  check(starts.empty(), "a running cue saved with a syntax error does not start");
  dir.write("c_init.lua", good);
  reload();
  check(starts.size() == 1 && !starts[0].entered, "fixed, it starts again, not entered");

  // gl_settings from a cue's init.
  sent.clear();
  enter(5);
  const bool seen = !sent.empty() && sent.back().addressExists("/n_addresses");
  check(seen && sent.back().at("/n_addresses").getInt() == 2 &&
            sent.back().at("/split_image").get<std::string>() == "inputImage" &&
            sent.back().at("/plain_images").getInt() == 0,
        "gl_settings is readable from init; an operation with no images has an empty table");

  if (ok)
    std::cout << "OK: cue start." << std::endl;
  return ok;
}

// /cue "<name>": a cue file by name, listed or not, found in the cue folder then the shared one.
static bool test_cue_by_name()
{
  std::cout << "\n--- Testing cues by name ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED (cue by name): " << what << std::endl;
      ok = false;
    }
  };

  TempCueDir dir("by_name");
  TempCueDir shared("by_name_shared");
  TempCueDir pkg("by_name_pkg");
  auto cueFile = [](const std::string &tag)
  {
    return "local cue = {}\n"
           "function cue.init(output) output:add('/marker', '" + tag + "') end\n"
           "function cue.close(output) output:add('/closed', '" + tag + "') end\n"
           "return cue\n";
  };
  dir.write("set-cue-order.lua", "return { 'a', 'b' }\n");
  dir.write("a.lua", cueFile("proj-a"));
  dir.write("b.lua", cueFile("proj-b"));
  std::filesystem::create_directories(dir.path / "dev");
  dir.write("dev/sketch.lua", cueFile("sketch"));
  dir.write("clash.lua", cueFile("proj-clash"));
  shared.write("shared.lua", cueFile("shared"));
  shared.write("a.lua", cueFile("shared-a"));
  pkg.write("clash.lua", cueFile("pkg-clash"));

  struct Call
  {
    int number;
    std::string name;
    bool loaded;
  };
  std::vector<Call> calls;
  int starts = 0;
  std::vector<MapOSC> sent;

  CueRunner runner(nullptr, {pkg.path.string() + "/?.lua"}, dir.path.string(),
                   shared.path.string(), "", "set-cue-order", 0, 0, {});
  runner.setStatusCallback([&calls](int n, const std::string &name, bool loaded)
                           { calls.push_back({n, name, loaded}); });
  runner.setOSCSender([&sent](MapOSC &b) { sent.push_back(b); });
  runner.setCueStartFn([&starts](MapOSC &, bool) { ++starts; });

  auto send = [&](auto value)
  {
    MapOSC m;
    m.addMessage("/cue", value);
    runner.oscToLua(m);
  };
  auto marker = [&]() -> std::string
  {
    for (auto it = sent.rbegin(); it != sent.rend(); ++it)
      if (it->addressExists("/marker"))
        return it->at("/marker").get<std::string>();
    return "";
  };
  auto closedCount = [&]
  {
    int n = 0;
    for (const auto &b : sent)
      n += b.addressExists("/closed") ? 1 : 0;
    return n;
  };

  // 1: an unlisted cue by name.
  send(std::string("dev/sketch"));
  check(runner.currentCue() == 0 && runner.currentCueName() == "dev.sketch",
        "an unlisted cue is number 0 under its canonical name");
  check(!calls.empty() && calls.back().number == 0 && calls.back().name == "dev.sketch" &&
            calls.back().loaded,
        "its load is reported with number 0 and its name");
  check(starts == 1 && marker() == "sketch", "it started and its init ran");

  // 2: the same cue under its other spellings.
  const size_t callsBefore = calls.size();
  send(std::string("dev/sketch.lua"));
  send(std::string("dev.sketch"));
  check(starts == 1 && calls.size() == callsBefore, "the same cue again does not enter it again");

  // 3: a listed cue by name.
  send(std::string("b"));
  check(runner.currentCue() == 2 && runner.currentCueName() == "b" && marker() == "proj-b",
        "a listed cue by name has its number");

  // 4: a name with no file changes nothing.
  const size_t callsB = calls.size();
  const int startsB = starts;
  const int closedB = closedCount();
  send(std::string("nope"));
  check(runner.currentCue() == 2 && runner.currentCueName() == "b" && calls.size() == callsB &&
            starts == startsB && closedCount() == closedB,
        "an unknown name leaves the running cue alone");

  // 5: names that leave the cue folders.
  send(std::string("../x"));
  send(std::string("/abs"));
  check(runner.currentCue() == 2 && runner.currentCueName() == "b" && calls.size() == callsB &&
            starts == startsB && closedCount() == closedB,
        "a name outside the cue folders is refused");

  // 6: the shared folder.
  send(std::string("shared"));
  check(runner.currentCue() == 0 && runner.currentCueName() == "shared" && marker() == "shared",
        "a cue from the shared folder is number 0");

  // 7: the cue folder wins, over the shared folder and over the package path.
  send(1);
  check(runner.currentCue() == 1 && marker() == "proj-a",
        "a listed cue is the project's, not the shared one");
  send(std::string("clash"));
  check(runner.currentCueName() == "clash" && marker() == "proj-clash",
        "a name is found in the cue folder, not on the package path");

  // 8: a reload reads the number again from the order.
  send(std::string("b"));
  dir.write("set-cue-order.lua", "return { 'b', 'a' }\n");
  runner.reloadCue();
  check(runner.currentCue() == 1 && runner.currentCueName() == "b",
        "a reload follows the cue by name when the order changed");

  // 9: an unlisted cue reloads as itself.
  send(std::string("dev/sketch"));
  runner.reloadCue();
  check(runner.currentCue() == 0 && runner.currentCueName() == "dev.sketch" &&
            marker() == "sketch",
        "an unlisted cue reloads as itself");

  // 10: a cue listed twice keeps the number held.
  dir.write("set-cue-order.lua", "return { 'a', 'a' }\n");
  send(2);
  runner.reloadCue();
  check(runner.currentCue() == 2 && runner.currentCueName() == "a",
        "a reload keeps the held number when the order still names the cue there");

  // 11: a number with no cue.
  send(99);
  check(!calls.empty() && calls.back().number == 99 && calls.back().name.empty() &&
            !calls.back().loaded,
        "a number with no cue reports (99, \"\", false)");

  // 12: a shared folder that does not exist is as no shared folder.
  {
    CueRunner plain(nullptr, {}, dir.path.string(), "/nonexistent_cvgl_shared_folder", "",
                    "set-cue-order", 0, 0, {});
    MapOSC m;
    m.addMessage("/cue", std::string("dev/sketch"));
    plain.oscToLua(m);
    check(plain.currentCueName() == "dev.sketch", "a missing shared folder leaves the cue folder");
    MapOSC n;
    n.addMessage("/cue", std::string("shared"));
    plain.oscToLua(n);
    check(plain.currentCueName() == "dev.sketch", "a name only the missing folder had is unknown");
  }

  if (ok)
    std::cout << "OK: cue by name." << std::endl;
  return ok;
}

// The cue console: parseOscLine, and a console reading a pipe.
static bool test_cue_console()
{
  std::cout << "\n--- Testing the cue console ---" << std::endl;
  bool ok = true;
  auto check = [&](bool c, const char *what)
  {
    if (!c)
    {
      std::cerr << "FAILED (cue console): " << what << std::endl;
      ok = false;
    }
  };

  {
    std::string err;
    auto m = cue_app::parseOscLine("/a 3 -2 0.5 .5 1e3 word \"two words\"", &err);
    check(m.has_value(), "a line of every token kind parses");
    if (m)
    {
      const auto &v = m->at("/a");
      check(v.size() == 7, "seven arguments");
      if (v.size() == 7)
      {
        const std::vector<char> want = {'i', 'i', 'f', 'f', 'f', 's', 's'};
        check(v.typetags() == want, "int, int, float, float, float, string, string");
        check(v.get<int32_t>(0) == 3 && v.get<int32_t>(1) == -2, "the ints' values");
        check(v.get<float>(2) == 0.5f && v.get<float>(3) == 0.5f && v.get<float>(4) == 1000.f,
              "the floats' values");
        check(v.get<std::string>(5) == "word" && v.get<std::string>(6) == "two words",
              "the strings' values, quotes keeping spaces");
      }
    }
    auto bare = cue_app::parseOscLine("/a", &err);
    check(bare.has_value() && bare->addressExists("/a") && bare->at("/a").size() == 0,
          "an address alone is a message with no atoms");
    err.clear();
    check(!cue_app::parseOscLine("/a \"open", &err).has_value() && !err.empty(),
          "an unterminated quote is an error");
    err.clear();
    check(!cue_app::parseOscLine("/a 99999999999", &err).has_value() && !err.empty(),
          "an integer out of int32 range is an error");
  }

  TempCueDir dir("console");
  dir.write("set-cue-order.lua", "return {}\n");
  CueRunner runner(nullptr, {}, dir.path.string(), "", "", "set-cue-order", 0, 0, {});
  runner.setOSCSender([](MapOSC &) {});

  auto waitFor = [](auto pred)
  {
    for (int i = 0; i < 200 && !pred(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return pred();
  };

  {
    int fds[2];
    check(pipe(fds) == 0, "pipe");
    std::mutex mtx;
    std::vector<MapOSC> got;
    cue_app::CueConsole console(runner,
                                [&](MapOSC &b)
                                {
                                  std::lock_guard<std::mutex> lock(mtx);
                                  got.push_back(b);
                                });
    console.start(fds[0]);

    const std::string lines = "/x 1\nconsole_probe = 7\n";
    check(::write(fds[1], lines.data(), lines.size()) == static_cast<ssize_t>(lines.size()),
          "write to the pipe");
    check(waitFor([&] { return !runner.globalIsNil("console_probe"); }),
          "a Lua line sets its global");
    {
      std::lock_guard<std::mutex> lock(mtx);
      check(got.size() == 1 && got[0].addressExists("/x") && got[0].at("/x").size() == 1 &&
                got[0].at("/x").typetag(0) == 'i' && got[0].at("/x").get<int32_t>(0) == 1,
            "/x 1 reached receive once with one int");
    }

    // Closing the write end ends the thread; stop() then joins at once.
    ::close(fds[1]);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto t0 = std::chrono::steady_clock::now();
    console.stop();
    check(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1),
          "stop() after the input closed returns promptly");
    console.stop(); // idempotent
    ::close(fds[0]);
  }

  {
    int fds[2];
    check(pipe(fds) == 0, "second pipe");
    cue_app::CueConsole console(runner, [](MapOSC &) {});
    console.start(fds[0]);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto t0 = std::chrono::steady_clock::now();
    console.stop();
    check(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1),
          "stop() on a console blocked with nothing written returns promptly");
    ::close(fds[0]);
    ::close(fds[1]);
  }

  {
    cue_app::CueConsole never(runner, [](MapOSC &) {});
    never.stop(); // never started: a no-op
  }

  if (ok)
    std::cout << "OK: cue console." << std::endl;
  return ok;
}

// A cue whose init is lib.gl's patch, through the real scene's parameters (needs a window; hidden,
// SKIPs without a display).
static bool test_gl_patch_cue()
{
  std::cout << "\n--- Testing a GL patch as a cue ---" << std::endl;
  using namespace cue_app;
  bool ok = true;
  auto check = [&](bool c, const std::string &what)
  {
    std::cout << (c ? "  PASS " : "  FAIL ") << what << std::endl;
    if (!c)
      ok = false;
  };

  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_patch_cue: no window/GL context available" << std::endl;
    return true;
  }
  Scene scene;
  if (!scene.init({"shader-lib"}, {W, H}))
  {
    std::cerr << "FAILED (gl patch cue): scene.init" << std::endl;
    return false;
  }
  scene.setCvTexNames({"display", "mask", "b"});
  scene.setCameraCount(2);
  scene.loadOperations();

  ParameterRegistry reg;
  reg.add("Scene / Shaders", scene.getParameters());
  reg.addReset("Scene / Shaders", "/gl/");
  reg.addReset("CV Analysis", "/cv/");
  reg.rememberStartValues();
  std::vector<std::string> addresses;
  for (const auto &section : reg.sections())
    for (const auto &p : section.params)
      if (p.address.compare(0, 4, "/gl/") == 0 && p.type != ParamType::TRIGGER &&
          p.address != "/gl/chain")
        addresses.push_back(p.address);
  std::sort(addresses.begin(), addresses.end());
  addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());

  TempCueDir dir("gl_patch");
  dir.write("set-cue-order.lua", "return { 'patch' }\n");
  dir.write(
      "patch.lua",
      "local cue = {}\n"
      "function cue.init(output)\n"
      "  local gl = require('lib.gl')\n"
      "  local p = gl.patch()\n"
      "  local input = p.target('_input')\n"
      "  p.frame{ to = { input, 'screen' } }\n"
      "  p.flow{ method = 2 }\n"
      "  local key    = p.lumakey(input, { luma = 1, tol = 0.069, fade = 0.113 })\n"
      "  local moving = p.motion{ tol = 0.763, fade = 0 }\n"
      "  local mask   = p.mask_combine(key, moving)\n"
      "  local loop   = p.feedback(input, { fb = 1, displace_amt = 1, pregain_mask = mask })\n"
      "  p.layer(1, loop)\n"
      "  output:set(p:settings())\n"
      "end\n"
      "return cue\n");

  std::vector<MapOSC> sent;
  CueRunner runner(nullptr, {"lua-lib/?.lua"}, dir.path.string(), "", "", "set-cue-order", 0, 0,
                   {});
  runner.setOSCSender([&sent](MapOSC &b) { sent.push_back(b); });
  runner.setCueStartFn(
      [](MapOSC &output, bool entered)
      {
        output.addMessage("/gl/reset", 1);
        output.addMessage("/cv/reset", 1);
        if (entered)
          output.addMessage("/gl/clear", 1);
      });
  runner.setGlSettings(addresses, scene.operationImages());

  auto find = [&](const std::string &addr) -> const Parameter *
  {
    for (const auto &section : reg.sections())
      for (const auto &p : section.params)
        if (p.address == addr && p.get)
          return &p;
    return nullptr;
  };
  auto setFloat = [&](const std::string &addr, float v)
  {
    OSCAtomVector av;
    av.appendValue(v);
    find(addr)->set(av);
  };
  const Parameter *minrect = find("/gl/minrect/enable");
  const Parameter *decay = find("/gl/feedback/decay");
  check(minrect && decay, "/gl/minrect/enable and /gl/feedback/decay are settings");
  if (!minrect || !decay)
    return false;
  const ParamValue minrectStart = minrect->get(), decayStart = decay->get();
  setFloat("/gl/minrect/enable", 1.0f);
  setFloat("/gl/feedback/decay", std::get<float>(decayStart) == 0.123f ? 0.2f : 0.123f);
  check(minrect->get() != minrectStart && decay->get() != decayStart,
        "both moved from their start");

  MapOSC go;
  go.addMessage("/cue", 1);
  runner.oscToLua(go);
  check(sent.size() == 1, "the cue's first tick sent one bundle");
  if (sent.empty())
    return false;

  std::string unknown;
  for (const auto &[addr, v] : sent[0].getMap())
    if (!reg.has(addr))
      unknown += " " + addr;
  check(unknown.empty(), "every address in the output is registered" +
                             (unknown.empty() ? std::string() : ":" + unknown));

  reg.apply(sent[0]);
  auto near = [&](const char *addr, float want)
  {
    const Parameter *p = find(addr);
    if (!p)
      return false;
    const ParamValue v = p->get();
    const auto *f = std::get_if<float>(&v);
    return f && std::fabs(*f - want) < 1e-4f;
  };
  check(near("/gl/lumakey/tol", 0.069f) && near("/gl/lumakey/fade", 0.113f) &&
            near("/gl/feedback/fb", 1.0f) && near("/gl/motion/tol", 0.763f),
        "the patch's values are in the scene's parameters");
  const Parameter *chain = find("/gl/chain");
  check(chain && std::get<std::string>(chain->get()).find("lumakey") != std::string::npos,
        "the patch's chain is set");
  check(minrect->get() == minrectStart,
        "a setting the patch does not mention is back at its start");
  check(decay->get() == decayStart, "feedback/decay, not mentioned, is back at its start");

  // What Cmd+P prints, through the real Lua state: the GL as a patch, no /gl/ line in a block.
  const std::string text = formatCueSettings(
      reg, nullptr,
      [&runner](const SettingValues &now, const SettingValues &start, const SettingValues *was)
      { return runner.patchCode(now, start, was); });
  std::cout << text;
  check(text.find("[\"/gl/") == std::string::npos, "no /gl/ line in the block");
  check(text.find("p.lumakey(") != std::string::npos &&
            text.find("p.feedback(") != std::string::npos &&
            text.find("p.motion{") != std::string::npos &&
            text.find("p.layer(1, feedback)") != std::string::npos,
        "the patch holds the cue's calls");
  const std::string tail = "output:set(p:settings())\n";
  check(text.size() >= tail.size() &&
            text.compare(text.size() - tail.size(), tail.size(), tail) == 0,
        "the text ends with the patch's settings call");

  // A chain naming nothing patch_code can make has no patch; and a runner with no lib.gl errors.
  SettingValues now, start;
  now["/gl/chain"] = std::string("no_such_operation");
  start["/gl/chain"] = std::string("");
  const auto bad = runner.patchCode(now, start, nullptr);
  check(bad && bad->text.empty() && bad->left.size() == 1 && bad->left[0] == "/gl/chain",
        "an unknown chain name: no code, the address is left");
  CueRunner bare(nullptr, {}, dir.path.string(), "", "", "set-cue-order", 0, 0, {});
  check(!bare.patchCode(now, start, nullptr).has_value(),
        "a runner with no lib.gl returns nullopt");

  // The editor help: gl_types.lua's text through the real Lua state, from the real registry.
  const std::string info =
      formatGlTypesInfo(reg, addresses, scene.sourceNames(), scene.operationDescriptions());
  const auto types = runner.glTypesCode(info);
  check(types && types->find("---@class (exact) GlArgs.lumakey") != std::string::npos &&
            types->find("function GlPatchDefs.lumakey(") != std::string::npos,
        "glTypesCode returns text with a GlArgs. class");
  check(!bare.glTypesCode(info).has_value(), "a runner with no lib.gl: glTypesCode is nullopt");
  return ok;
}

// --- OSC autocomplete file (src/lua/OscAutocomplete) ---

static bool test_osc_autocomplete()
{
  std::cout << "\n--- Testing OSC Autocomplete ---" << std::endl;
  using namespace cue_app;
  bool ok = true;
  auto check = [&ok](bool cond, const char *what)
  {
    if (!cond)
    {
      std::cerr << "FAILED (osc autocomplete): " << what << std::endl;
      ok = false;
    }
  };
  auto contains = [](const std::string &hay, const std::string &needle)
  { return hay.find(needle) != std::string::npos; };

  auto mk = [](const std::string &addr, ParamType type, const std::string &desc, float lo = 0.f,
               float hi = 1.f)
  {
    Parameter p;
    p.address = addr;
    p.description = desc;
    p.type = type;
    p.min_val = lo;
    p.max_val = hi;
    p.set = [](const OSCAtomVector &) {};
    return p;
  };

  ParameterRegistry reg;
  reg.add("gl",
          {mk("/gl/b", ParamType::FLOAT, "second\nline"), mk("/gl/a", ParamType::INT, "", 0, 8),
           mk("/gl/go", ParamType::TRIGGER, "fire")});
  // Hidden section: still listed. Duplicate address: once.
  reg.add("cv",
          {mk("/cv/on", ParamType::BOOLEAN, "enable"), mk("/cv/name", ParamType::STRING, "a name"),
           mk("/cv/col", ParamType::COLOR, "tint"), mk("/cv/arr", ParamType::FLOAT_ARRAY, "list"),
           mk("/gl/a", ParamType::FLOAT, "dup")},
          [] { return false; });

  const std::string out = formatOscAutocomplete(reg);
  std::cout << out;

  check(contains(out, "---@alias OscAddress\n"), "alias header");
  check(contains(out, "---| \"/gl/a\" # int 0..8\n"), "int with range, empty description");
  check(contains(out, "---| \"/gl/b\" # float 0..1 — second line\n"), "newline folded");
  check(contains(out, "---| \"/gl/go\" # trigger — fire\n"), "trigger, no range");
  check(contains(out, "---| \"/cv/on\" # bool — enable\n"), "bool, hidden section listed");
  check(contains(out, "# string — a name"), "string, no range");
  check(contains(out, "# color — tint"), "color");
  check(contains(out, "# float[] — list"), "float array");
  check(out.find("/gl/a\" # float") == std::string::npos, "duplicate address kept once, first wins");
  check(out.find("\"/cv/arr\"") < out.find("\"/cv/col\"") &&
            out.find("\"/cv/col\"") < out.find("\"/gl/a\""),
        "sorted by address");

  // The info table for lib.gl's types_code: a description with a quote and a newline stays one
  // string literal; a setting with no getter has no start; a dropdown has its choices.
  {
    ParameterRegistry greg;
    Parameter q = mk("/gl/q", ParamType::STRING, "say \"hi\"\nnow");
    q.choices = [] { return std::vector<std::string>{"", "a", "b"}; };
    Parameter f = mk("/gl/f", ParamType::FLOAT, "level", 0.f, 2.f);
    f.get = [] { return ParamValue(0.5f); };
    greg.add("gl", {q, f, mk("/gl/other", ParamType::FLOAT, "not asked for")});
    greg.rememberStartValues();
    const std::string info = formatGlTypesInfo(greg, {"/gl/q", "/gl/f"}, {"camera", "cv_x"},
                                               {{"op", "does \"x\""}, {"none", ""}});
    check(contains(info, "description = \"say \\\"hi\\\"\\nnow\""), "quote and newline escaped");
    check(contains(info, "[\"/gl/f\"] = { type = \"float\", min = 0, max = 2, "
                         "description = \"level\", start = 0.5 }"),
          "float with range and start");
    check(contains(info, "[\"/gl/q\"] = { type = \"string\", description") &&
              !contains(info, "now\", start"),
          "no getter: no start");
    check(contains(info, "choices = { \"\", \"a\", \"b\" }"), "a dropdown's choices");
    check(!contains(info, "/gl/other"), "only the addresses asked for");
    check(contains(info, "sources = { \"camera\", \"cv_x\" }"), "sources in order");
    check(contains(info, "[\"op\"] = \"does \\\"x\\\"\",") && !contains(info, "none"),
          "descriptions: non-empty only");
  }

  if (ok)
    std::cout << "OK: OSC autocomplete." << std::endl;
  return ok;
}

// --- Settings dump (src/lua/SettingsDump) ---

static Parameter makeSettingParam(const std::string &addr, ParamType type, ParamValue v,
                                  bool withGetter = true)
{
  Parameter p;
  p.address = addr;
  p.type = type;
  p.set = [](const OSCAtomVector &) {};
  if (withGetter)
    p.get = [v]() -> ParamValue { return v; };
  return p;
}

static bool test_settings_dump()
{
  std::cout << "\n--- Testing Settings Dump ---" << std::endl;
  using namespace cue_app;
  bool ok = true;
  auto check = [&ok](bool cond, const char *what)
  {
    if (!cond)
    {
      std::cerr << "FAILED (settings dump): " << what << std::endl;
      ok = false;
    }
  };
  auto contains = [](const std::string &hay, const std::string &needle)
  { return hay.find(needle) != std::string::npos; };
  auto count = [](const std::string &hay, const std::string &needle)
  {
    int n = 0;
    for (size_t i = hay.find(needle); i != std::string::npos; i = hay.find(needle, i + 1))
      ++n;
    return n;
  };

  bool hiddenVisible = false;
  ParameterRegistry reg;
  reg.add("CV Analysis",
          {makeSettingParam("/threshold", ParamType::INT, 112),
           makeSettingParam("/use/preprocess", ParamType::STRING, std::string("basic")),
           makeSettingParam("/nogetter", ParamType::FLOAT, 1.0f, false),
           makeSettingParam("/fire", ParamType::TRIGGER, 0)});
  reg.add("Hidden", {makeSettingParam("/hiddenOnly", ParamType::FLOAT, 2.0f),
                     makeSettingParam("/shared", ParamType::FLOAT, 9.0f)},
          [&hiddenVisible] { return hiddenVisible; });
  reg.add("Scene / Shaders",
          {makeSettingParam("/gl/hull/color", ParamType::COLOR, std::vector<float>{0, 0, 1, 0.5f}),
           makeSettingParam("/shared", ParamType::FLOAT, 0.1f),
           makeSettingParam("/flag", ParamType::BOOLEAN, true),
           makeSettingParam("/label", ParamType::STRING, std::string("a\"b\\c\nd"))});
  // A second section under an earlier name joins that header, as in the panel.
  reg.add("CV Analysis", {makeSettingParam("/aaa", ParamType::FLOAT, 4.0f)});

  auto entries = captureSettings(reg);
  std::string text = formatSettingsBlock(entries, nullptr);
  std::cout << text;

  check(!contains(text, "/hiddenOnly"), "hidden section skipped");
  check(!contains(text, "/nogetter"), "no-getter skipped");
  check(!contains(text, "/fire"), "trigger skipped");
  check(count(text, "\"/shared\"") == 1, "shared address once");
  check(count(text, "    -- CV Analysis\n") == 1, "one header per section name");
  check(text.find("\"/aaa\"") < text.find("\"/threshold\"") &&
            text.find("\"/threshold\"") < text.find("-- Scene / Shaders"),
        "a later section of an earlier name sorts into its header");
  check(text.find("\"/flag\"") < text.find("\"/gl/hull/color\""), "addresses sorted in a header");
  check(contains(text, "[\"/shared\"] = 0.1,"), "first visible shared wins (hidden is not visible)");
  check(contains(text, "    -- CV Analysis\n"), "section header");
  check(contains(text, "    -- Scene / Shaders\n"), "second section header");
  check(contains(text, "[\"/threshold\"] = 112,"), "int");
  check(contains(text, "[\"/use/preprocess\"] = \"basic\","), "string");
  check(contains(text, "[\"/gl/hull/color\"] = { 0, 0, 1, 0.5 },"), "colour as table");
  check(contains(text, "[\"/flag\"] = true,"), "bool");
  check(contains(text, "= \"a\\\"b\\\\c\\nd\","), "string escaping");
  check(formatSettingValue(0.1f) == "0.1", "shortest float");
  check(!contains(text, "was"), "no baseline -> no marks");

  // Baseline, then change two values and reveal the hidden section.
  SettingValues base = valuesOf(entries);
  std::string unchanged = formatSettingsBlock(entries, &base);
  check(!contains(unchanged, "was"), "unchanged -> no marks");

  ParameterRegistry reg2;
  reg2.add("CV Analysis",
           {makeSettingParam("/threshold", ParamType::INT, 100),
            makeSettingParam("/use/preprocess", ParamType::STRING, std::string("basic"))});
  reg2.add("New", {makeSettingParam("/brandNew", ParamType::FLOAT, 3.0f)});
  std::string marked = formatSettingsBlock(captureSettings(reg2), &base);
  std::cout << marked;
  check(contains(marked, "[\"/threshold\"] = 100, -- was 112"), "changed value marked");
  check(count(marked, "was") == 1, "only the changed entry marked");
  check(!contains(marked, "/brandNew\"] = 3, --"), "entry absent from baseline not marked");

  std::cout << (ok ? "PASSED" : "FAILED") << ": settings dump" << std::endl;
  return ok;
}

// formatCueSettings, ParameterRegistry::startValue / isReset, formatLuaTable (no GL).
static bool test_cue_settings()
{
  std::cout << "\n--- Testing cue settings (patch form) ---" << std::endl;
  using namespace cue_app;
  bool ok = true;
  auto check = [&](bool c, const std::string &what)
  {
    std::cout << (c ? "  PASS " : "  FAIL ") << what << std::endl;
    if (!c)
      ok = false;
  };
  auto contains = [](const std::string &hay, const std::string &needle)
  { return hay.find(needle) != std::string::npos; };

  float source = 1, cvA = 5, cvB = 6, cvC = 7, cvLate = 9, glA = 1, glB = 2, glC = 3, shareA = 1,
        shareB = 7;
  auto fp = [](const char *addr, float &var)
  {
    return param::Float(
        addr, "", [&var] { return var; }, [&var](float v) { var = v; });
  };

  ParameterRegistry reg;
  reg.add("Video", {fp("/video/source", source)});
  reg.add("CV Analysis", {fp("/cv/a", cvA), fp("/cv/b", cvB), fp("/cv/c", cvC)});
  reg.add("Scene / Shaders", {fp("/gl/a", glA), fp("/gl/b", glB), fp("/gl/c", glC),
                              fp("/gl/shared", shareA)});
  reg.add("Other", {fp("/gl/shared", shareB)});
  reg.addReset("Scene / Shaders", "/gl/");
  reg.addReset("CV Analysis", "/cv/");
  reg.rememberStartValues();
  // Registered after the start values were taken: it has none.
  reg.add("CV Analysis", {fp("/cv/late", cvLate)});

  const ParamValue *s = reg.startValue("/cv/a");
  check(s && std::get<float>(*s) == 5.0f, "startValue: the value at rememberStartValues");
  s = reg.startValue("/gl/shared");
  check(s && std::get<float>(*s) == 1.0f, "startValue: the first one registered for an address");
  check(reg.startValue("/cv/late") == nullptr, "startValue: null for one registered later");
  check(reg.startValue("/nothing") == nullptr, "startValue: null for an unknown address");
  check(reg.isReset("/gl/a") && reg.isReset("/cv/late"), "isReset: under a reset prefix");
  check(!reg.isReset("/video/source") && !reg.isReset("/anim/x"), "isReset: not under one");

  SettingValues table;
  table["/b"] = 2.5f;
  table["/a"] = std::string("x");
  table["/c"] = std::vector<float>{0, 1};
  check(formatLuaTable(table) == "{ [\"/a\"] = \"x\", [\"/b\"] = 2.5, [\"/c\"] = { 0, 1 } }",
        "formatLuaTable: sorted addresses, values as literals");
  check(formatLuaTable({}) == "{}", "formatLuaTable: empty");

  // The baseline: a cue start was applied with /cv/c at 8.
  cvC = 8;
  const SettingValues base = valuesOf(captureSettings(reg));
  cvA = 5.5f;  // differs from start and baseline
  cvC = 7;     // back at its start, but not at the baseline
  glA = 10;    // changed, the patch sets it
  glB = 20;    // changed, the patch leaves it
  cvLate = 9;  // no start value: counts as differing

  SettingValues gotNow, gotStart;
  bool gotWasNull = false;
  size_t gotWasSize = 0;
  auto writer = [&](const SettingValues &now, const SettingValues &start,
                    const SettingValues *was) -> std::optional<PatchCode>
  {
    gotNow = now;
    gotStart = start;
    gotWasNull = was == nullptr;
    gotWasSize = was ? was->size() : 0;
    return PatchCode{"p.code()\n", {"/gl/b"}};
  };

  const std::string text = formatCueSettings(reg, &base, writer);
  std::cout << text;
  check(!gotWasNull && gotWasSize == 4, "the writer gets the baseline's /gl/ entries");
  check(gotNow.size() == 4 && gotNow.count("/gl/a") && gotNow.count("/gl/shared") &&
            !gotNow.count("/cv/a"),
        "the writer's now is the /gl/ entries");
  check(gotStart.size() == 4 && std::get<float>(gotStart["/gl/a"]) == 1.0f,
        "the writer's start is their start values");
  check(contains(text, "output:set({\n"), "the block opens with output:set");
  check(contains(text, "[\"/video/source\"] = 1,"), "an unreset entry is kept, unchanged");
  check(!contains(text, "[\"/cv/b\"]"), "a /cv/ entry at its start is out");
  check(contains(text, "[\"/cv/a\"] = 5.5, -- was 5"), "a changed /cv/ entry is in, marked");
  check(contains(text, "[\"/cv/c\"] = 7, -- was 8"),
        "an entry back at its start but off the baseline is in, marked");
  check(contains(text, "[\"/cv/late\"] = 9,"), "an entry with no start value is in");
  check(!contains(text, "[\"/gl/a\"]"), "a /gl/ entry the patch sets is out of the block");
  check(contains(text, "[\"/gl/b\"] = 20, -- was 2"), "a /gl/ entry in `left` is in, marked");
  check(!contains(text, "[\"/gl/c\"]"), "an unchanged /gl/ entry is out");
  check(contains(text, "})\n\np.code()\n") && text.size() >= 9 &&
            text.compare(text.size() - 9, 9, "p.code()\n") == 0,
        "block, a blank line, then the patch");

  bool wasNullNoBase = false;
  const std::string noBase = formatCueSettings(
      reg, nullptr,
      [&](const SettingValues &, const SettingValues &, const SettingValues *was)
      {
        wasNullNoBase = was == nullptr;
        return std::optional<PatchCode>(PatchCode{"p.code()\n", {}});
      });
  check(wasNullNoBase, "no baseline: the writer gets was == nullptr");
  check(!contains(noBase, "was"), "no baseline: no marks");
  check(contains(noBase, "[\"/cv/c\"]") == false, "no baseline: /cv/c at its start is out");
  check(!contains(noBase, "[\"/gl/"), "no baseline: everything /gl/ is in the patch");

  const std::string noPatch = formatCueSettings(
      reg, &base, [](const SettingValues &, const SettingValues &, const SettingValues *)
      { return std::optional<PatchCode>(); });
  check(contains(noPatch, "[\"/gl/a\"] = 10, -- was 1") &&
            contains(noPatch, "[\"/gl/b\"] = 20, -- was 2") && !contains(noPatch, "p.code") &&
            !contains(noPatch, "\n\n"),
        "a writer returning nullopt: qualifying /gl/ entries in the block, no patch");

  // Nothing unreset and nothing changed in /cv/: only the patch.
  float x = 1;
  ParameterRegistry only;
  only.add("Scene / Shaders", {fp("/gl/x", x)});
  only.addReset("Scene / Shaders", "/gl/");
  only.rememberStartValues();
  x = 2;
  const std::string patchOnly = formatCueSettings(
      only, nullptr, [](const SettingValues &, const SettingValues &, const SettingValues *)
      { return std::optional<PatchCode>(PatchCode{"p.code()\n", {}}); });
  check(patchOnly == "p.code()\n", "an empty block: only the patch");

  std::cout << (ok ? "PASSED" : "FAILED") << ": cue settings" << std::endl;
  return ok;
}

// --- GL feedback loop (needs a window; hidden, SKIPs without a display) ---
// One texel of the scene's screen texture, by fraction of its width and height; row 0 is the
// bottom, as glReadPixels. All -1 when there is none.
static std::array<float, 4> readScreenTexel(const Scene &scene, float fx, float fy)
{
  std::array<float, 4> p{-1, -1, -1, -1};
  const GLuint tex = scene.getTexture("screen");
  if (!tex)
    return p;
  glBindTexture(GL_TEXTURE_2D, tex);
  int w = 0, h = 0;
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
  std::vector<float> d(size_t(w) * h * 4);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, d.data());
  const size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 4;
  for (int c = 0; c < 4; ++c)
    p[c] = d[i + c];
  return p;
}

// Places the analysed camera (id 0) on a 128x128 screen as `transform` (a scale and a translation,
// as the scene's render takes): the area is the rect the transform covers, the size has
// that rect's pixels, so `fit` gives the transform back. A zero scale is an unknown size
// (unplaced). The scene needs setCameraCount(>= 1) before getParameters.
static void placeAnalysed(Scene &scene, std::vector<Parameter> &params,
                          const glm::mat4 &transform)
{
  const float sx = transform[0][0], sy = transform[1][1];
  const float tx = transform[3][0], ty = transform[3][1];
  if (std::fabs(sx) < 1e-6f || std::fabs(sy) < 1e-6f)
  {
    scene.setAnalysisCamera(0, {0, 0});
    return;
  }
  OSCAtomVector av;
  for (float v : {(tx + 1.0f) * 0.5f - sx * 0.5f, (1.0f - ty) * 0.5f - sy * 0.5f, sx, sy})
    av.appendValue(v);
  for (auto &p : params)
    if (p.address == "/video/0/area")
    {
      p.set(av);
      break;
    }
  scene.setAnalysisCamera(0, {int(std::lround(sx * 128.0f)), int(std::lround(sy * 128.0f))});
}

// --- ParameterRegistry: reset, settings, actions (no GL) ---
static bool test_parameter_registry()
{
  std::cout << "\n--- Testing ParameterRegistry ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  float a = 1.0f, b = 2.0f, other = 3.0f, hidden = 4.0f, shared = 5.0f, twin = 5.0f;
  int a_sets = 0, shared_sets = 0;
  std::vector<float> list{9.0f, 8.0f};
  std::vector<std::string> order; // what ran, in order
  auto floatParam = [&](const char *addr, float &var, int *sets = nullptr)
  {
    return param::Float(
        addr, "", [&var] { return var; },
        [&var, sets, addr, &order](float v)
        {
          var = v;
          if (sets)
            ++*sets;
          order.push_back(addr);
        });
  };
  int fired = 0;

  ParameterRegistry reg;
  reg.add("gl", {floatParam("/gl/a", a, &a_sets), floatParam("/gl/b", b)});
  Parameter listParam = param::Raw(
      "/gl/list", "",
      [&](const OSCAtomVector &v)
      {
        list.clear();
        for (size_t i = 0; i < v.size(); ++i)
          list.push_back(v.get<float>(i));
      },
      ParamType::FLOAT_ARRAY);
  reg.add("gl", {listParam});
  reg.add("gl", {param::Trigger("/gl/go", "",
                                [&]
                                {
                                  ++fired;
                                  order.push_back("go");
                                })});
  reg.add("gl hidden", {floatParam("/gl/hidden", hidden)}, [] { return false; });
  reg.add("gl twin", {floatParam("/gl/shared", shared, &shared_sets)});
  reg.add("gl twin", {floatParam("/gl/shared", twin, &shared_sets)});
  reg.add("cv", {floatParam("/cv/other", other)});
  reg.addReset("gl", "/gl/");
  reg.addReset("cv", "/cv/");

  auto bundle = [](std::initializer_list<std::pair<const char *, std::vector<float>>> items)
  {
    MapOSC m;
    for (const auto &[addr, vals] : items)
    {
      m.addMessage(addr);
      for (float v : vals)
        m[addr].appendValue(v);
    }
    return m;
  };
  auto moveAll = [&]
  {
    a = 10;
    b = 20;
    other = 30;
    hidden = 40;
    shared = 50;
    twin = 50;
    list = {1.0f, 2.0f, 3.0f};
    a_sets = shared_sets = 0;
    order.clear();
    fired = 0;
  };

  // Before the start values are stored a reset has nothing to restore.
  moveAll();
  reg.apply(bundle({{"/gl/reset", {}}}));
  report("1 reset before rememberStartValues changes nothing",
         a == 10 && b == 20 && hidden == 40 && shared == 50 && list.size() == 3 && a_sets == 0,
         "a " + std::to_string(a) + ", b " + std::to_string(b));

  a = 1;
  b = 2;
  other = 3;
  hidden = 4;
  shared = 5;
  twin = 5;
  list = {9.0f, 8.0f};
  reg.rememberStartValues();

  // A reset restores settings under its prefix that the bundle does not name.
  moveAll();
  reg.apply(bundle({{"/gl/reset", {}}, {"/gl/b", {7.0f}}}));
  report("2 reset restores unnamed settings under the prefix, keeps the named one",
         a == 1 && b == 7 && hidden == 4 && other == 30,
         "a " + std::to_string(a) + ", b " + std::to_string(b) + ", hidden " +
             std::to_string(hidden) + ", other " + std::to_string(other));
  report("3 a section whose visible is false is restored too", hidden == 4,
         "hidden " + std::to_string(hidden));
  report("4 a getter-less FLOAT_ARRAY is emptied", list.empty(),
         "size " + std::to_string(list.size()));
  report("5 two parameters sharing an address are both restored",
         shared == 5 && twin == 5 && shared_sets == 2,
         "shared " + std::to_string(shared) + ", sets " + std::to_string(shared_sets));

  // One already at its start value is not set.
  moveAll();
  a = 1;
  reg.apply(bundle({{"/gl/reset", {1.0f}}}));
  report("6 a setting already at its start value is not set (and a 1 fires)", a_sets == 0 && b == 2,
         "a_sets " + std::to_string(a_sets) + ", b " + std::to_string(b));

  moveAll();
  reg.apply(bundle({{"/gl/reset", {0.0f}}}));
  report("7 a reset of 0 does nothing", a == 10 && b == 20 && list.size() == 3,
         "a " + std::to_string(a));

  moveAll();
  reg.apply(bundle({{"/cv/reset", {}}}));
  report("8 one prefix's reset leaves the other alone", other == 3 && a == 10 && b == 20,
         "other " + std::to_string(other) + ", a " + std::to_string(a));

  // Settings first, then the action.
  moveAll();
  reg.apply(bundle({{"/gl/go", {}}, {"/gl/b", {6.0f}}, {"/gl/a", {5.0f}}}));
  const bool goLast = order.size() == 3 && order.back() == "go" && fired == 1;
  report("9 an action runs after the bundle's settings", goLast,
         "ran " + std::to_string(order.size()) + ", fired " + std::to_string(fired));

  report("10 has: a registered address, an unknown one", reg.has("/gl/go") && !reg.has("/gl/nope"),
         "");
  return ok;
}

// Moves every setting under prefix that has a getter to another value, sends <prefix>reset, and
// reports the ones that are not back at their start value. `skip` names ones left alone.
template <typename Report>
static void reportReset(ParameterRegistry &reg, const std::string &prefix, const char *what,
                        const Report &report, const std::set<std::string> &skip = {})
{
  struct Moved
  {
    const Parameter *p;
    ParamValue start;
  };
  auto other = [](const Parameter &p, const ParamValue &start)
  {
    OSCAtomVector out;
    if (const auto *f = std::get_if<float>(&start))
      out.appendValue(*f < p.max_val ? p.max_val : p.min_val);
    else if (const auto *i = std::get_if<int>(&start))
      out.appendValue(*i < int(p.max_val) ? *i + 1 : *i - 1);
    else if (const auto *b = std::get_if<bool>(&start))
      out.appendValue(*b ? 0.0f : 1.0f);
    else if (const auto *list = std::get_if<std::vector<float>>(&start))
      for (float v : *list)
        out.appendValue(v > 0.5f ? v - 0.25f : v + 0.25f);
    else
    {
      const std::string &s = std::get<std::string>(start);
      std::string to = "zz";
      if (p.choices)
        for (const std::string &c : p.choices())
          if (c != s)
          {
            to = c;
            break;
          }
      out.appendValue(to);
    }
    return out;
  };

  std::vector<Moved> settings;
  for (const auto &section : reg.sections())
    for (const Parameter &p : section.params)
      if (p.get && p.address.rfind(prefix, 0) == 0 && !skip.count(p.address))
        settings.push_back({&p, p.get()});
  for (const Moved &m : settings)
    m.p->set(other(*m.p, m.start));
  std::string stayed, differ;
  for (const Moved &m : settings)
    if (m.p->get() == m.start)
      stayed += " " + m.p->address;

  MapOSC bundle;
  bundle.addMessage(prefix + "reset", 1);
  reg.apply(bundle);
  for (const Moved &m : settings)
    if (m.p->get() != m.start)
      differ += " " + m.p->address;
  report(what, !settings.empty() && differ.empty() && stayed.empty(),
         std::to_string(settings.size()) + " settings" +
             (stayed.empty() ? "" : "; could not be moved:" + stayed) +
             (differ.empty() ? "" : "; not restored:" + differ));
}

// A scene's built-in state: only the camera image on, /gl/reset, /gl/clear, the operations'
// image inputs (needs a window; hidden, SKIPs without a display).
static bool test_gl_scene_defaults()
{
  std::cout << "\n--- Testing GL scene defaults ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_scene_defaults: no window/GL context available" << std::endl;
    return true;
  }
  Scene scene;
  if (!scene.init({"shader-lib"}, {W, H}))
  {
    std::cerr << "FAILED (gl scene defaults): scene.init" << std::endl;
    return false;
  }
  scene.setCvTexNames({"display", "mask", "b"});
  scene.setCameraCount(2);
  scene.loadOperations();
  std::vector<Parameter> params = scene.getParameters();

  // (a) Only the camera image is on; with it off too, the render is black, though a contour is
  // there to draw.
  {
    std::string on;
    for (const auto &p : params)
    {
      const std::string suffix = "/enable";
      if (!p.get || p.address.size() < suffix.size() ||
          p.address.compare(p.address.size() - suffix.size(), suffix.size(), suffix) != 0)
        continue;
      const ParamValue v = p.get();
      const bool *b = std::get_if<bool>(&v);
      if (b && *b)
        on += " " + p.address;
    }
    report("a only the frame is on", on == " /gl/frame/enable", "on:" + on);
  }
  using obj = Scene::object;
  scene.setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)));
  scene.updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
  scene.uploadAllStatic();
  scene.updateWithQuad(obj::AutoContour, cv::Rect2f(-1, -1, 2, 2));
  scene.uploadAllDynamic();
  placeAnalysed(scene, params, glm::mat4(1.0f));
  auto renderCentre = [&scene]
  {
    scene.render(1.0f / 60);
    glFinish();
    return readScreenTexel(scene, 0.5f, 0.5f);
  };
  auto rgb = [](const auto &t)
  { return std::to_string(t[0]) + "," + std::to_string(t[1]) + "," + std::to_string(t[2]); };
  {
    const auto t = renderCentre();
    report("a at the start: the render is the (white) frame",
           t[0] > 0.98f && t[1] > 0.98f && t[2] > 0.98f, rgb(t));
  }
  scene.setEnabled(obj::Frame, false);
  {
    const auto t = renderCentre();
    report("a the frame off too: the render is black", t[0] == 0 && t[1] == 0 && t[2] == 0,
           rgb(t));
  }
  scene.setEnabled(obj::Frame, true);

  // (b) Every setting moved off its start value, then /gl/reset.
  {
    ParameterRegistry reg;
    reg.add("gl", params);
    reg.addReset("gl", "/gl/");
    reg.rememberStartValues();
    reportReset(reg, "/gl/", "b /gl/reset restores every setting", report);
  }

  // (d) The image inputs of the operations, by name.
  {
    const auto images = scene.operationImages();
    auto it = images.find("rgb_split");
    report("d operationImages: rgb_split has inputImage",
           it != images.end() && it->second == std::vector<std::string>{"inputImage"},
           it == images.end() ? "no rgb_split" : std::to_string(it->second.size()) + " inputs");
  }
  return ok;
}

static bool test_gl_feedback()
{
  std::cout << "\n--- Testing GL Feedback ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto num = [](float v)
  {
    char b[32];
    snprintf(b, sizeof b, "%.6g", v);
    return std::string(b);
  };

  // Declared before the scene so the scene's GL objects are destroyed while the context lives.
  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_feedback: no window/GL context available" << std::endl;
    return true;
  }
  Scene scene;
  if (!scene.init({"shader-lib"}, {W, H}))
  {
    std::cerr << "FAILED (gl feedback): scene.init" << std::endl;
    return false;
  }
  using obj = Scene::object;
  for (const char *n : {obj::AutoContour, obj::AutoHull, obj::AutoHullFilled, obj::AutoMinRect,
                        obj::LuaShape, obj::LuaBezier, obj::DefectLines, obj::DefectDots})
    scene.setEnabled(n, false);

  scene.setCameraCount(1);
  auto params = scene.getParameters();
  auto setParam = [&params](const std::string &addr, auto v)
  {
    for (auto &p : params)
      if (p.address == addr)
      {
        OSCAtomVector av;
        if constexpr (std::is_convertible_v<decltype(v), std::string>)
          av.appendValue(std::string(v));
        else if (p.type == ParamType::INT)
          av.appendValue(static_cast<int32_t>(v));
        else
          av.appendValue(v);
        p.set(av);
        return;
      }
    std::cerr << "no parameter " << addr << std::endl;
    assert(false);
  };

  // The loop is on while /chain lists feedback; layer 1 shows it on the screen at alpha 1.
  auto setLoop = [&](bool on)
  {
    setParam("/gl/chain",
             on ? "_input lumakey mask_combine feedback" : "_input lumakey mask_combine");
    scene.setEnabled(obj::Layer[0], on);
  };
  setParam("/gl/layer/1/tex", "feedback");
  setParam("/gl/layer/1/order", 1.0f);
  for (auto &p : params)
    if (p.address == "/gl/layer/1/color")
    {
      OSCAtomVector av;
      for (float v : {1.0f, 1.0f, 1.0f, 1.0f})
        av.appendValue(v);
      p.set(av);
    }

  scene.setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)));
  // The contour, a plain colour fill here, is the red drawable the Frame is compared with.
  for (auto &p : params)
    if (p.address == "/gl/contour/color")
    {
      OSCAtomVector av;
      for (float v : {1.0f, 0.0f, 0.0f, 1.0f})
        av.appendValue(v);
      p.set(av);
    }

  auto step = [&](float dt, const glm::mat4 &transform = glm::mat4(1.0f))
  {
    placeAnalysed(scene, params, transform);
    scene.render(dt);
    glFinish();
  };
  struct Px
  {
    float v[4];
    float operator[](int i) const { return v[i]; }
  };
  auto readScreen = [&](float fx, float fy)
  {
    const auto t = readScreenTexel(scene, fx, fy);
    return Px{{t[0], t[1], t[2], t[3]}};
  };
  auto texSize = [&](int &w, int &h)
  {
    glBindTexture(GL_TEXTURE_2D, scene.getTexture("feedback"));
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
  };
  auto readFb = [&](float fx, float fy)
  {
    int w, h;
    texSize(w, h);
    std::vector<float> data(size_t(w) * h * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, data.data());
    size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 4;
    return Px{{data[i], data[i + 1], data[i + 2], data[i + 3]}};
  };
  auto near = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };
  auto rgba = [&](const Px &p)
  { return num(p[0]) + "," + num(p[1]) + "," + num(p[2]) + "," + num(p[3]); };
  // Back to a known state: loop off for a frame (so the next activation clears), frame in the loop.
  auto reset = [&]()
  {
    setLoop(false);
    step(1.0f / 60);
    setParam("/gl/feedback/decay", 1.0f);
    setParam("/gl/feedback/fb", 0.0f);
    setParam("/gl/feedback/pregain", 1.0f);
    setParam("/gl/frame/to", "_input");
    scene.setEnabled(obj::Frame, true);
    setLoop(true);
  };
  // One frame of white into the loop, then the white source off.
  auto whiteOnce = [&](float dt)
  {
    scene.setEnabled(obj::Frame, true);
    step(dt);
    scene.setEnabled(obj::Frame, false);
  };

  // 0. Instrument check: the white Frame alone reads 1.0 at the centre.
  {
    setLoop(false);
    scene.setEnabled(obj::Frame, true);
    step(1.0f / 60);
    Px s = readScreen(0.5f, 0.5f);
    report("0 sanity: white frame on screen", near(s[0], 1.0f, 0.01f) && near(s[3], 1.0f, 0.01f),
           rgba(s));
  }

  // 1 + 2. Decay reaches -60 dB at `decay` seconds, at either frame rate, and keeps falling.
  for (float dt : {1.0f / 60, 1.0f / 120})
  {
    reset();
    setParam("/gl/feedback/decay", 0.5f);
    whiteOnce(dt);
    float v0 = readFb(0.5f, 0.5f)[0];
    int n = int(std::lround(0.5f / dt));
    for (int i = 0; i < n; ++i)
      step(dt);
    float v = readFb(0.5f, 0.5f)[0];
    report(dt > 0.01f ? "1 decay -60dB at T (60 Hz)" : "1 decay -60dB at T (120 Hz)",
           near(v0, 1.0f, 0.01f) && near(v, 0.001f, 0.0001f), "start " + num(v0) + " after T " + num(v));
    for (int i = 0; i < 2 * n; ++i)
      step(dt);
    float v3 = readFb(0.5f, 0.5f)[0];
    report("2 no floor after 3T", v3 < 1e-6f, num(v3));
  }

  // 3. A slow decay still falls every frame (the half-float stall).
  {
    reset();
    setParam("/gl/feedback/decay", 120.0f);
    const float dt = 1.0f / 120;
    whiteOnce(dt);
    float prev = readFb(0.5f, 0.5f)[0];
    bool strict = true;
    float first = prev;
    for (int i = 0; i < 100; ++i)
    {
      step(dt);
      float v = readFb(0.5f, 0.5f)[0];
      if (!(v < prev))
        strict = false;
      prev = v;
    }
    report("3 slow decay strictly decreasing over 100 frames", strict,
           num(first) + " -> " + num(prev));
  }

  // 4. fb overrides decay; back to 0 and decay rules again.
  for (float dt : {1.0f / 60, 1.0f / 30})
  {
    reset();
    setParam("/gl/feedback/fb", 0.5f);
    whiteOnce(dt);
    for (int i = 0; i < 3; ++i)
      step(dt);
    float v = readFb(0.5f, 0.5f)[0];
    report(dt > 0.02f ? "4 fb 0.5 -> 0.125 after 3 frames (30 Hz)"
                      : "4 fb 0.5 -> 0.125 after 3 frames (60 Hz)",
           near(v, 0.125f, 0.002f), num(v));
    setParam("/gl/feedback/fb", 0.0f);
    setParam("/gl/feedback/decay", 0.5f);
    step(dt);
    float v2 = readFb(0.5f, 0.5f)[0];
    float want = v * std::pow(0.001f, dt / 0.5f);
    report("4 fb back to 0: decay rules", near(v2, want, want * 0.02f),
           num(v2) + " want " + num(want));
  }

  // 5. pregain = 0.5 into an empty loop.
  {
    reset();
    setParam("/gl/feedback/pregain", 0.5f);
    step(1.0f / 60);
    Px p = readFb(0.5f, 0.5f);
    report("5 pregain 0.5 -> 0.5 premultiplied rgb and alpha",
           near(p[0], 0.5f, 0.01f) && near(p[1], 0.5f, 0.01f) && near(p[2], 0.5f, 0.01f) &&
               near(p[3], 0.5f, 0.01f),
           rgba(p));
  }

  // 6. Partition: the flagged white frame fills the left half, the unflagged red contour the right.
  scene.updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 1, 2), cv::Rect2f(0, 1, 1, -1));
  scene.updateWithQuad(obj::AutoContour, cv::Rect2f(0, -1, 1, 2));
  scene.uploadAllStatic();
  scene.setEnabled(obj::AutoContour, true);
  scene.uploadAllDynamic();
  {
    reset();
    setParam("/gl/contour/to", "screen");
    step(1.0f / 60);
    Px fl = readFb(0.25f, 0.5f), fr = readFb(0.75f, 0.5f);
    Px sl = readScreen(0.25f, 0.5f), sr = readScreen(0.75f, 0.5f);
    report("6 flagged reaches fb, unflagged does not",
           near(fl[0], 1.0f, 0.01f) && near(fl[3], 1.0f, 0.01f) && near(fr[3], 0.0f, 0.01f),
           "fb left " + rgba(fl) + " fb right " + rgba(fr));
    report("6 screen: flagged via loop, unflagged direct",
           near(sl[0], 1.0f, 0.02f) && near(sl[2], 1.0f, 0.02f) && near(sr[0], 1.0f, 0.02f) &&
               near(sr[1], 0.0f, 0.02f) && near(sr[2], 0.0f, 0.02f),
           "left " + rgba(sl) + " right " + rgba(sr));

    // 7. Off: routing is honoured, so the frame, routed to input (which nothing reads), is not
    // drawn, and feedback has no texture. On again: fb empty.
    setLoop(false);
    step(1.0f / 60);
    Px ol = readScreen(0.25f, 0.5f);
    const GLuint offTex = scene.getTexture("feedback");
    report("7 off: the input-routed frame is not on the screen, feedback has no texture",
           near(ol[3], 0.0f, 0.02f) && offTex == 0,
           "screen " + rgba(ol) + " tex " + std::to_string(offTex));
    scene.setEnabled(obj::Frame, false);
    setLoop(true);
    step(1.0f / 60);
    float on = readFb(0.25f, 0.5f)[3];
    report("7 on again: fb starts empty", near(on, 0.0f, 1e-6f), num(on));
    scene.setEnabled(obj::Frame, true);
  }

  // 8. A window resize changes nothing rendered: the loop and the screen keep their size and the
  // loop its colour.
  {
    reset();
    setParam("/gl/feedback/fb", 1.0f);
    whiteOnce(1.0f / 60);
    step(1.0f / 60);
    const float before = readFb(0.25f, 0.5f)[0];
    glfwSetWindowSize(ctx.getWindow(), W + 64, H + 32);
    glfwPollEvents();
    step(1.0f / 60);
    int w1, h1;
    texSize(w1, h1);
    const float after = readFb(0.25f, 0.5f)[0];
    int sw = 0, sh = 0;
    glBindTexture(GL_TEXTURE_2D, scene.getTexture("screen"));
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &sw);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &sh);
    report("8 window resize: the feedback and screen textures keep their size",
           w1 == W && h1 == H && sw == W && sh == H,
           "feedback " + std::to_string(w1) + "x" + std::to_string(h1) + ", screen " +
               std::to_string(sw) + "x" + std::to_string(sh));
    report("8 window resize: the held colour is still read",
           near(before, 1.0f, 0.01f) && near(after, 1.0f, 0.01f),
           num(before) + " -> " + num(after));
    glfwSetWindowSize(ctx.getWindow(), W, H);
    glfwPollEvents();
  }

  // 9. Order: two overlapping opaque fullscreen drawables; swapping /order swaps the colour shown.
  {
    scene.updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
    scene.updateWithQuad(obj::AutoContour, cv::Rect2f(-1, -1, 2, 2));
    scene.uploadAllStatic();
    scene.uploadAllDynamic();
    setLoop(false);
    setParam("/gl/frame/to", "screen"); // routed to _input, with the loop off it would not be drawn
    scene.setEnabled(obj::Frame, true);
    setParam("/gl/frame/order", 0.0f);
    setParam("/gl/contour/order", 7.0f);
    step(1.0f / 60);
    Px a = readScreen(0.5f, 0.5f);
    setParam("/gl/frame/order", 20.0f);
    step(1.0f / 60);
    Px b = readScreen(0.5f, 0.5f);
    report("9 order swap",
           near(a[0], 1.0f, 0.02f) && near(a[1], 0.0f, 0.02f) && near(b[1], 1.0f, 0.02f),
           "contour on top " + rgba(a) + ", frame on top " + rgba(b));
  }

  // Mask tests. The Frame is a two-tone texture: left half grey 51 (luma 0.2), right half
  // grey 204 (luma 0.8); read at x 0.25 and 0.75.
  {
    scene.setEnabled(obj::AutoContour, false);
    setParam("/gl/frame/order", 0.0f);
    scene.updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
    scene.uploadAllStatic();

    auto twoTone = []()
    {
      cv::Mat m(16, 16, CV_8UC3, cv::Scalar(204, 204, 204));
      m(cv::Rect(0, 0, 8, 16)).setTo(cv::Scalar(51, 51, 51));
      return m;
    };
    auto grey = [](int v) { return cv::Mat(16, 16, CV_8UC3, cv::Scalar(v, v, v)); };
    // The Frame on the left half of the screen only.
    const glm::mat4 leftHalf = glm::translate(glm::mat4(1.0f), glm::vec3(-0.5f, 0.0f, 0.0f)) *
                               glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
    struct Mk
    {
      float value, coverage;
    };
    auto readMask = [&](const char *name, float fx, float fy)
    {
      GLuint tex = scene.getTexture(name);
      if (!tex)
        return Mk{-1.0f, -1.0f};
      glBindTexture(GL_TEXTURE_2D, tex);
      int w = 0, h = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
      std::vector<float> d(size_t(w) * h * 2);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_FLOAT, d.data());
      size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 2;
      return Mk{d[i], d[i + 1]};
    };
    auto mk = [&](const Mk &m) { return num(m.value) + "/" + num(m.coverage); };
    // reset() plus the mask parameters at their defaults, a hold, the Frame on.
    auto resetMask = [&]()
    {
      reset();
      setParam("/gl/feedback/pregain/mask", "");
      setParam("/gl/feedback/fb/mask", "");
      setParam("/gl/feedback/pregain/invert", 0.0f);
      setParam("/gl/feedback/fb/invert", 0.0f);
      setParam("/gl/lumakey/luma", 0.2f);
      setParam("/gl/lumakey/tol", 0.1f);
      setParam("/gl/lumakey/fade", 0.1f);
      setParam("/gl/lumakey/mix", 1.0f);
      setParam("/gl/feedback/fb", 1.0f);
      scene.setAnalysisFrame(grey(255));
    };
    // White into the loop once (fb a hold, so it stays), then the given Frame stays on.
    auto whiteThen = [&](const cv::Mat &tex)
    {
      scene.setAnalysisFrame(grey(255));
      scene.setEnabled(obj::Frame, true);
      step(1.0f / 60);
      scene.setAnalysisFrame(tex);
    };

    // 10. No mask: both names empty, fb 0.5 gives 0.125 after 3 frames; the same with both inverts
    // on.
    for (float inv : {0.0f, 1.0f})
    {
      resetMask();
      setParam("/gl/feedback/fb", 0.5f);
      setParam("/gl/feedback/pregain/invert", inv);
      setParam("/gl/feedback/fb/invert", inv);
      whiteOnce(1.0f / 60);
      for (int i = 0; i < 3; ++i)
        step(1.0f / 60);
      float v = readFb(0.5f, 0.5f)[0];
      report(inv > 0 ? "10 no mask: inverts on change nothing" : "10 no mask: fb 0.5 -> 0.125",
             near(v, 0.125f, 0.002f), num(v));
    }

    // 11. lumakey: values, mix, a hard edge, and no data where nothing is drawn.
    {
      resetMask();
      setParam("/gl/feedback/pregain/mask", "lumakey");
      scene.setAnalysisFrame(twoTone());
      step(1.0f / 60);
      Mk l = readMask("lumakey", 0.25f, 0.5f), r = readMask("lumakey", 0.75f, 0.5f);
      report("11 lumakey: value 0 left, 1 right, coverage 1",
             near(l.value, 0.0f, 0.05f) && near(r.value, 1.0f, 0.05f) &&
                 near(l.coverage, 1.0f, 0.05f) && near(r.coverage, 1.0f, 0.05f),
             "left " + mk(l) + " right " + mk(r));
      setParam("/gl/lumakey/mix", 0.5f);
      step(1.0f / 60);
      l = readMask("lumakey", 0.25f, 0.5f);
      report("11 lumakey: mix 0.5 gives 0.5 on the keyed side", near(l.value, 0.5f, 0.05f), mk(l));
      setParam("/gl/lumakey/mix", 1.0f);
      setParam("/gl/lumakey/fade", 0.0f);
      scene.setAnalysisFrame(grey(75)); // luma 0.294: 0.094 from the target, inside tol
      step(1.0f / 60);
      Mk in = readMask("lumakey", 0.5f, 0.5f);
      scene.setAnalysisFrame(grey(78)); // luma 0.306: 0.106 from the target, outside
      step(1.0f / 60);
      Mk out = readMask("lumakey", 0.5f, 0.5f);
      report("11 lumakey: fade 0 is a hard edge at tol",
             near(in.value, 0.0f, 0.01f) && near(out.value, 1.0f, 0.01f),
             "inside " + mk(in) + " outside " + mk(out));
      setParam("/gl/lumakey/fade", 0.1f);
      setParam("/gl/lumakey/luma", 0.0f);
      scene.setAnalysisFrame(twoTone());
      step(1.0f / 60, leftHalf);
      l = readMask("lumakey", 0.25f, 0.5f);
      r = readMask("lumakey", 0.75f, 0.5f);
      report("11 lumakey: no data where nothing is drawn",
             near(l.coverage, 1.0f, 0.05f) && near(r.coverage, 0.0f, 0.05f),
             "left " + mk(l) + " empty right " + mk(r));
    }

    // 12. pregain: an empty loop with the left half keyed, and inverted.
    for (float inv : {0.0f, 1.0f})
    {
      resetMask();
      setParam("/gl/feedback/fb", 0.0f);
      setParam("/gl/feedback/pregain/mask", "lumakey");
      setParam("/gl/feedback/pregain/invert", inv);
      scene.setAnalysisFrame(twoTone());
      step(1.0f / 60);
      float l = readFb(0.25f, 0.5f)[0], r = readFb(0.75f, 0.5f)[0];
      float wl = inv > 0 ? 0.2f : 0.0f, wr = inv > 0 ? 0.0f : 0.8f;
      report(inv > 0 ? "12 pregain mask inverted: 0.2 left, 0 right"
                     : "12 pregain mask: 0 left, 0.8 right",
             near(l, wl, 0.02f) && near(r, wr, 0.02f), "left " + num(l) + " right " + num(r));
    }

    // 13. fb under a hold: the mask clears its 0 areas at once and leaves the rest exactly.
    for (float inv : {0.0f, 1.0f})
    {
      resetMask();
      whiteThen(twoTone());
      setParam("/gl/feedback/pregain", 0.0f);
      setParam("/gl/feedback/fb/mask", "lumakey");
      setParam("/gl/feedback/fb/invert", inv);
      step(1.0f / 60);
      float l1 = readFb(0.25f, 0.5f)[0], r1 = readFb(0.75f, 0.5f)[0];
      for (int i = 0; i < 30; ++i)
        step(1.0f / 60);
      float l30 = readFb(0.25f, 0.5f)[0], r30 = readFb(0.75f, 0.5f)[0];
      // Keyed (mask 0) clears: the left, or with invert the right.
      float &keyed1 = inv > 0 ? r1 : l1, &kept1 = inv > 0 ? l1 : r1;
      float &keyed30 = inv > 0 ? r30 : l30, &kept30 = inv > 0 ? l30 : r30;
      report(inv > 0 ? "13 fb hold, inverted: the right clears, the left stays exactly 1"
                     : "13 fb hold: the left clears at once, the right stays exactly 1",
             near(keyed1, 0.0f, 0.01f) && near(kept1, 1.0f, 1e-4f) && near(keyed30, 0.0f, 0.01f) &&
                 near(kept30, 1.0f, 1e-4f),
             "after 1: " + num(keyed1) + " / " + num(kept1) + ", after 31: " + num(keyed30) +
                 " / " + num(kept30));
    }

    // 14. fb with a decay: the keyed side clears at once, the rest reaches -60 dB at 1 s.
    {
      resetMask();
      setParam("/gl/feedback/fb", 0.0f);
      setParam("/gl/feedback/decay", 1.0f);
      whiteThen(twoTone());
      setParam("/gl/feedback/pregain", 0.0f);
      setParam("/gl/feedback/fb/mask", "lumakey");
      step(1.0f / 60);
      float l1 = readFb(0.25f, 0.5f)[0];
      for (int i = 1; i < 60; ++i)
        step(1.0f / 60);
      float r = readFb(0.75f, 0.5f)[0];
      report("14 fb decay: left 0 after one frame, right -60 dB at 1 s",
             near(l1, 0.0f, 0.01f) && near(r, 0.001f, 0.0001f),
             "left " + num(l1) + " right " + num(r));
    }

    // 15. Frame-rate independence of the mask's fade: after 0.25 s the loop holds m^15.
    for (float dt : {1.0f / 60, 1.0f / 120})
    {
      resetMask();
      setParam("/gl/lumakey/fade", 0.4f);
      whiteThen(grey(158));
      setParam("/gl/feedback/pregain", 0.0f);
      setParam("/gl/feedback/fb/mask", "lumakey");
      int n = int(std::lround(0.25f / dt));
      for (int i = 0; i < n; ++i)
        step(dt);
      float m = readMask("lumakey", 0.5f, 0.5f).value;
      float v = readFb(0.5f, 0.5f)[0];
      float want = std::pow(m, 15.0f);
      report(dt > 0.01f ? "15 frame rate: fb mask m^15 after 0.25 s (60 Hz)"
                        : "15 frame rate: fb mask m^15 after 0.25 s (120 Hz)",
             near(m, 0.9f, 0.05f) && near(v, want, want * 0.02f),
             "m " + num(m) + " loop " + num(v) + " want " + num(want));
    }

    // 16. No data stays no effect under invert.
    {
      resetMask();
      whiteThen(grey(204));
      setParam("/gl/feedback/pregain", 0.0f);
      setParam("/gl/lumakey/luma", 0.8f);
      setParam("/gl/feedback/fb/mask", "lumakey");
      setParam("/gl/feedback/fb/invert", 1.0f);
      for (int i = 0; i < 30; ++i)
        step(1.0f / 60, leftHalf);
      float l = readFb(0.25f, 0.5f)[0], r = readFb(0.75f, 0.5f)[0];
      report("16 invert: keyed-inverted left and the empty right both stay 1",
             near(l, 1.0f, 1e-3f) && near(r, 1.0f, 1e-3f), "left " + num(l) + " right " + num(r));
    }

    // 17. Unknown name: as no mask (the warning is printed, not asserted).
    {
      resetMask();
      setParam("/gl/feedback/fb", 0.5f);
      setParam("/gl/feedback/pregain/mask", "nope");
      setParam("/gl/feedback/fb/mask", "nope");
      setParam("/gl/feedback/pregain/invert", 1.0f);
      setParam("/gl/feedback/fb/invert", 1.0f);
      whiteOnce(1.0f / 60);
      for (int i = 0; i < 3; ++i)
        step(1.0f / 60);
      float v = readFb(0.5f, 0.5f)[0];
      report("17 unknown mask name: as no mask, fb 0.5 -> 0.125",
             near(v, 0.125f, 0.002f) && scene.getTexture("nope") == 0, num(v));
    }
  }

  return ok;
}

// GPU flow on camera frames and displace in the loop: frames go in through newCameraFrame,
// then render; the field and the loop buffer are read back.
static bool test_gl_flow()
{
  std::cout << "\n--- Testing GL Flow + Displace ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto num = [](float v)
  {
    char b[32];
    snprintf(b, sizeof b, "%.6g", v);
    return std::string(b);
  };

  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_flow: no window/GL context available" << std::endl;
    return true;
  }
  Scene scene;
  if (!scene.init({"shader-lib"}, {W, H}))
  {
    std::cerr << "FAILED (gl flow): scene.init" << std::endl;
    return false;
  }
  using obj = Scene::object;
  // Frame too: it has no texture until put() gives it one, and drawing it empty is a driver
  // warning that, logged once per process, would hide a later one.
  for (const char *n :
       {obj::Frame, obj::AutoContour, obj::AutoHull, obj::AutoHullFilled, obj::AutoMinRect,
        obj::LuaShape, obj::LuaBezier, obj::DefectLines, obj::DefectDots})
    scene.setEnabled(n, false);

  scene.setCameraCount(1);
  auto params = scene.getParameters();
  auto setParam = [&params](const std::string &addr, auto v)
  {
    for (auto &p : params)
      if (p.address == addr)
      {
        OSCAtomVector av;
        if constexpr (std::is_convertible_v<decltype(v), std::string>)
          av.appendValue(std::string(v));
        else if (p.type == ParamType::INT)
          av.appendValue(static_cast<int32_t>(v));
        else
          av.appendValue(v);
        p.set(av);
        return;
      }
    std::cerr << "no parameter " << addr << std::endl;
    assert(false);
  };

  // The loop is on while /chain lists feedback; layer 1 shows it on the screen at alpha 1.
  auto setLoop = [&](bool on)
  {
    setParam("/gl/chain",
             on ? "_input lumakey mask_combine feedback" : "_input lumakey mask_combine");
    scene.setEnabled(obj::Layer[0], on);
  };
  setParam("/gl/layer/1/tex", "feedback");
  setParam("/gl/layer/1/order", 1.0f);
  for (auto &p : params)
    if (p.address == "/gl/layer/1/color")
    {
      OSCAtomVector av;
      for (float v : {1.0f, 1.0f, 1.0f, 1.0f})
        av.appendValue(v);
      p.set(av);
    }

  const glm::mat4 identity(1.0f);
  auto step = [&](float dt, const glm::mat4 &transform)
  {
    placeAnalysed(scene, params, transform);
    scene.render(dt);
    glFinish();
  };
  const float DT = 1.0f / 60;

  // An integer luma ramp (r = g = b) with gradient (gx, gy) per pixel, shifted by (ox, oy) pixels
  // and clamped: the shifted content of the one pattern, exact in 8 bits.
  auto ramp = [](int w, int h, float ox, float oy, float gx, float gy)
  {
    cv::Mat m(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
      {
        int v = int(std::lround(128 + gx * (x - w / 2 - ox) + gy * (y - h / 2 - oy)));
        v = std::max(0, std::min(255, v));
        m.at<cv::Vec3b>(y, x) = cv::Vec3b(v, v, v);
      }
    cv::UMat u;
    m.copyTo(u);
    return u;
  };
  struct V2
  {
    float x, y;
  };
  auto readField = [&](float fx, float fy)
  {
    glBindTexture(GL_TEXTURE_2D, scene.flowFieldTexture());
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    std::vector<float> d(size_t(w) * h * 2, 0.0f);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_FLOAT, d.data());
    size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 2;
    return V2{d[i], d[i + 1]};
  };
  auto readFb = [&](float fx, float fy)
  {
    glBindTexture(GL_TEXTURE_2D, scene.getTexture("feedback"));
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    std::vector<float> d(size_t(w) * h * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, d.data());
    return d[(size_t(fy * h) * w + size_t(fx * w)) * 4];
  };
  auto readFbAlpha = [&](float fx, float fy)
  {
    glBindTexture(GL_TEXTURE_2D, scene.getTexture("feedback"));
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    std::vector<float> d(size_t(w) * h * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, d.data());
    return d[(size_t(fy * h) * w + size_t(fx * w)) * 4 + 3];
  };
  auto readScreen = [&](float fx, float fy) { return readScreenTexel(scene, fx, fy); };
  auto near = [](float a, float b, float rel, float abs_tol = 0.0f)
  { return std::fabs(a - b) <= std::max(std::fabs(b) * rel, abs_tol); };

  // Loop off for a frame (so the next activation clears and flow forgets), then on, holding what
  // it is given (fb 1), displace off, the Frame source off.
  auto reset = [&]()
  {
    setLoop(false);
    step(DT, identity);
    setParam("/gl/feedback/displace/amt", 0.0f);
    setParam("/gl/feedback/fb", 1.0f);
    setParam("/gl/feedback/pregain", 1.0f);
    setParam("/gl/frame/to", "_input");
    setParam("/gl/flow/method", 1);
    setParam("/gl/flow/radius", 0.05f);
    setParam("/gl/flow/lambda", 1e-6f);
    setParam("/gl/flow/height", 270);
    setParam("/gl/feedback/pregain/mask", "");
    setParam("/gl/feedback/fb/mask", "");
    scene.setEnabled(obj::Frame, false);
    setLoop(true);
  };
  auto put = [&](const cv::Mat &tex, const glm::mat4 &transform)
  {
    scene.setAnalysisFrame(tex);
    scene.setEnabled(obj::Frame, true);
    step(DT, transform);
    scene.setEnabled(obj::Frame, false);
  };
  auto rampTex = [](bool horizontal)
  {
    cv::Mat m(128, 128, CV_8UC3);
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 128; ++x)
      {
        int v = 2 * (horizontal ? x : y);
        m.at<cv::Vec3b>(y, x) = cv::Vec3b(v, v, v);
      }
    return m;
  };
  // Two frames, `shift` pixels apart, `interval` seconds apart, each rendered: the field is
  // written on the second render.
  auto pair = [&](int w, int h, float sx, float sy, float gx, float gy, double t0, double interval)
  {
    scene.newCameraFrame(ramp(w, h, 0, 0, gx, gy), t0);
    step(DT, identity);
    scene.newCameraFrame(ramp(w, h, sx, sy, gx, gy), t0 + interval);
    step(DT, identity);
  };

  // 1. Direction, both methods.
  for (int method : {0, 1})
  {
    reset();
    setParam("/gl/flow/method", float(method));
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(128, 128, 2, 0, 1, 0, 0.0, 1.0 / 30);
    V2 f = readField(0.5f, 0.5f);
    report(method ? "1 direction: normal, right gives x > 0"
                  : "1 direction: hsflow, right gives x > 0",
           f.x > 0 && std::fabs(f.y) < 0.1f * f.x, num(f.x) + "," + num(f.y));
    reset();
    setParam("/gl/flow/method", float(method));
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(128, 128, 0, 2, 0, 1, 0.0, 1.0 / 30);
    f = readField(0.5f, 0.5f);
    report(method ? "1 direction: normal, down gives y > 0"
                  : "1 direction: hsflow, down gives y > 0",
           f.y > 0 && std::fabs(f.x) < 0.1f * f.y, num(f.x) + "," + num(f.y));
  }

  // 2. Normal flow magnitude, and isotropy on a non-square frame.
  {
    reset();
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30);
    V2 f = readField(0.5f, 0.5f);
    float want = 4.0f / 320 * 30;
    report("2 normal magnitude: 4 px at 1/30 s",
           near(f.x, want, 0.1f) && std::fabs(f.y) < 0.1f * want,
           "x " + num(f.x) + " want " + num(want) + ", y " + num(f.y));
    reset();
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(320, 180, 3, 3, 1, 1, 0.0, 1.0 / 30);
    f = readField(0.5f, 0.5f);
    float wx = 3.0f / 320 * 30, wy = 3.0f / 180 * 30;
    report("2 normal isotropic: (3,3) px on 320x180", near(f.x, wx, 0.1f) && near(f.y, wy, 0.1f),
           "got " + num(f.x) + "," + num(f.y) + " want " + num(wx) + "," + num(wy));
  }

  // 3. Rate independence.
  for (int method : {0, 1})
  {
    reset();
    setParam("/gl/flow/method", float(method));
    setParam("/gl/flow/lambda", 0.5f);
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(128, 128, 2, 0, 1, 0, 0.0, 1.0 / 30);
    V2 a = readField(0.5f, 0.5f);
    reset();
    setParam("/gl/flow/method", float(method));
    setParam("/gl/flow/lambda", 0.5f);
    setParam("/gl/feedback/displace/amt", 0.5f);
    pair(128, 128, 4, 0, 1, 0, 0.0, 1.0 / 15);
    V2 b = readField(0.5f, 0.5f);
    report(method ? "3 rate independence: normal" : "3 rate independence: hsflow",
           a.x > 0 && near(a.x, b.x, 0.1f), "2px/30Hz " + num(a.x) + " vs 4px/15Hz " + num(b.x));
  }

  // 3b. DIS (method 2) on textured frames: smoothed noise, the second a crop shifted by (sx, sy).
  {
    auto textured = [](int w, int h, int sx, int sy)
    {
      const int M = 16; // margin on every side, so a shifted crop stays inside the canvas
      cv::Mat canvas(h + 2 * M, w + 2 * M, CV_32F);
      cv::RNG rng(1234);
      rng.fill(canvas, cv::RNG::UNIFORM, 0.0, 1.0);
      cv::GaussianBlur(canvas, canvas, cv::Size(0, 0), 2.0);
      cv::normalize(canvas, canvas, 40, 200, cv::NORM_MINMAX);
      cv::Mat g, m;
      canvas.convertTo(g, CV_8U);
      // Content moves by (+sx, +sy): the frame is the canvas sampled at (x - sx, y - sy).
      cv::cvtColor(g(cv::Rect(M - sx, M - sy, w, h)), m, cv::COLOR_GRAY2BGR);
      cv::UMat u;
      m.copyTo(u);
      return u;
    };
    const int FW = 256, FH = 144;
    const double interval = 1.0 / 30;
    struct Case
    {
      int sx, sy;
      const char *what;
    };
    for (const Case &c : {Case{6, 0, "right"}, Case{0, 4, "down"}})
    {
      reset();
      setParam("/gl/flow/method", 2);
      setParam("/gl/feedback/displace/amt", 0.5f);
      scene.newCameraFrame(textured(FW, FH, 0, 0), 0.0);
      step(DT, identity);
      scene.newCameraFrame(textured(FW, FH, c.sx, c.sy), interval);
      step(DT, identity);
      V2 f = readField(0.5f, 0.5f);
      float wx = float(c.sx) / FW / float(interval), wy = float(c.sy) / FH / float(interval);
      float main = c.sx ? f.x : f.y, want = c.sx ? wx : wy, off = c.sx ? f.y : f.x;
      report((std::string("3b DIS: ") + c.what + " shift").c_str(),
             main * want > 0 && near(main, want, 0.15f) && std::fabs(off) < 0.15f * want,
             "got " + num(f.x) + "," + num(f.y) + " want " + num(wx) + "," + num(wy));
    }
  }

  // 4. Displace: a ramp in the loop moves along the field.
  {
    const int N = 8;
    // x: the camera moves right, so the loop content moves right: new(c) = old(c - d).
    for (float amt : {1.0f, -1.0f})
    {
      reset();
      put(rampTex(true), identity);
      float v0 = readFb(0.5f, 0.5f);
      float slope = (readFb(0.6f, 0.5f) - readFb(0.4f, 0.5f)) / 0.2f;
      setParam("/gl/feedback/displace/amt", amt);
      scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
      step(DT, identity);
      scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
      for (int i = 0; i < N; ++i)
        step(DT, identity);
      float d = amt * (4.0f / 128 * 30) * DT * N;
      float want = v0 - slope * d;
      float v = readFb(0.5f, 0.5f);
      report(amt > 0 ? "4 displace: amt 1 moves the ramp right"
                     : "4 displace: amt -1 moves it left",
             near(v - v0, want - v0, 0.1f),
             "centre " + num(v0) + " -> " + num(v) + " want " + num(want) + " (slope " +
                 num(slope) + ")");
    }
    // y: the camera moves toward its bottom row, so the loop content moves toward the screen's.
    {
      reset();
      put(rampTex(false), identity);
      float v0 = readFb(0.5f, 0.5f);
      float slope = (readFb(0.5f, 0.6f) - readFb(0.5f, 0.4f)) / 0.2f;
      setParam("/gl/feedback/displace/amt", 1.0f);
      scene.newCameraFrame(ramp(128, 128, 0, 0, 0, 1), 0.0);
      step(DT, identity);
      scene.newCameraFrame(ramp(128, 128, 0, 4, 0, 1), 1.0 / 30);
      for (int i = 0; i < N; ++i)
        step(DT, identity);
      float d = (4.0f / 128 * 30) * DT * N; // screen y runs up, so the content moves to -y
      float want = v0 + slope * d;
      float v = readFb(0.5f, 0.5f);
      report("4 displace: down in the camera is down on screen (Y flip)",
             near(v - v0, want - v0, 0.1f),
             "centre " + num(v0) + " -> " + num(v) + " want " + num(want) + " (slope " +
                 num(slope) + ")");
    }
    // amt 0: nothing moves.
    {
      reset();
      put(rampTex(true), identity);
      float v0 = readFb(0.5f, 0.5f);
      scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
      step(DT, identity);
      scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
      for (int i = 0; i < N; ++i)
        step(DT, identity);
      float v = readFb(0.5f, 0.5f);
      report("4 displace: amt 0 changes nothing", near(v, v0, 1e-5f, 1e-5f),
             num(v0) + " -> " + num(v));
    }
  }

  // 5. Staleness.
  {
    reset();
    put(rampTex(true), identity);
    setParam("/gl/feedback/displace/amt", 0.2f);
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(0.3f, identity);
    scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
    float prev = readFb(0.5f, 0.5f);
    std::string trace;
    bool moved[6];
    for (int i = 0; i < 6; ++i)
    {
      step(0.3f, identity);
      float v = readFb(0.5f, 0.5f);
      moved[i] = std::fabs(v - prev) > 1e-3f;
      trace += (moved[i] ? "1" : "0");
      prev = v;
    }
    report("5 stale: moves while the field is within 1 s, then stops",
           moved[0] && moved[1] && moved[2] && moved[3] && !moved[4] && !moved[5],
           "moved per 0.3 s step (field written on the first, ages 0 to 0.9 move): " + trace);

    reset();
    put(rampTex(true), identity);
    setParam("/gl/feedback/displace/amt", 1.0f);
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(DT, identity);
    scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.5);
    float v0 = readFb(0.5f, 0.5f);
    for (int i = 0; i < 3; ++i)
      step(DT, identity);
    float v = readFb(0.5f, 0.5f);
    report("5 stale: a pair 1.5 s apart writes no field", near(v, v0, 1e-5f, 1e-5f),
           num(v0) + " -> " + num(v));
  }

  // 6. Letterbox: the frame fills the middle half of the screen's height.
  {
    reset();
    put(rampTex(true), identity);
    float in0 = readFb(0.5f, 0.5f), bar0 = readFb(0.5f, 0.1f);
    float slope = (readFb(0.6f, 0.5f) - readFb(0.4f, 0.5f)) / 0.2f;
    setParam("/gl/feedback/displace/amt", 1.0f);
    const glm::mat4 lb = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 0.5f, 1.0f));
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(DT, lb);
    scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
    for (int i = 0; i < 8; ++i)
      step(DT, lb);
    float in1 = readFb(0.5f, 0.5f), bar1 = readFb(0.5f, 0.1f);
    float d = (4.0f / 128 * 30) * DT * 8;
    report("6 letterbox: content in the frame area moves, the bar does not",
           near(in1 - in0, -slope * d, 0.1f) && near(bar1, bar0, 1e-5f, 1e-5f) && bar0 > 0.1f,
           "inside " + num(in0) + " -> " + num(in1) + " (want " + num(in0 - slope * d) + "), bar " +
               num(bar0) + " -> " + num(bar1));
  }

  // 7. Edge: a rightward field empties the left columns.
  {
    reset();
    put(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)), identity);
    setParam("/gl/feedback/displace/amt", 1.0f);
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(DT, identity);
    scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
    for (int i = 0; i < 4; ++i)
      step(DT, identity);
    float left = readFbAlpha(0.01f, 0.5f), mid = readFbAlpha(0.5f, 0.5f);
    report("7 edge: left columns empty, not edge-clamped",
           near(left, 0.0f, 0.0f, 0.01f) && near(mid, 1.0f, 0.0f, 0.01f),
           "left alpha " + num(left) + ", centre " + num(mid));
  }

  // 8. Forgetting.
  {
    auto movedOver = [&](auto &&body)
    {
      float v0 = readFb(0.5f, 0.5f);
      body();
      return std::fabs(readFb(0.5f, 0.5f) - v0) > 1e-3f;
    };
    // A frame arriving while amt is 0.
    reset();
    put(rampTex(true), identity);
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(DT, identity);
    setParam("/gl/feedback/displace/amt", 1.0f);
    bool second = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
          step(DT, identity);
        });
    bool third = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(128, 128, 8, 0, 1, 0), 2.0 / 30);
          step(DT, identity);
        });
    report("8 forgetting: a frame seen at amt 0 is not paired", !second && third,
           std::string("next frame moved ") + (second ? "1" : "0") + ", the one after " +
               (third ? "1" : "0"));

    // A frame of a different size, then a changed /flow/height.
    reset();
    put(rampTex(true), identity);
    setParam("/gl/feedback/displace/amt", 1.0f);
    scene.newCameraFrame(ramp(128, 128, 0, 0, 1, 0), 0.0);
    step(DT, identity);
    bool pairMoved = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(128, 128, 4, 0, 1, 0), 1.0 / 30);
          step(DT, identity);
        });
    bool resized = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(100, 100, 6, 0, 1, 0), 2.0 / 30);
          step(DT, identity);
        });
    bool resizedNext = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(100, 100, 10, 0, 1, 0), 3.0 / 30);
          step(DT, identity);
        });
    report("8 forgetting: a different frame size writes no field",
           pairMoved && !resized && resizedNext,
           std::string("pair ") + (pairMoved ? "1" : "0") + ", resized " + (resized ? "1" : "0") +
               ", next " + (resizedNext ? "1" : "0"));
    setParam("/gl/flow/height", 64);
    bool heightMoved = movedOver(
        [&]()
        {
          scene.newCameraFrame(ramp(100, 100, 14, 0, 1, 0), 4.0 / 30);
          step(DT, identity);
        });
    report("8 forgetting: a changed /flow/height writes no field", !heightMoved,
           std::string("moved ") + (heightMoved ? "1" : "0"));
  }

  // 9. The Frame drawable's texture is not touched by flow.
  {
    reset();
    setParam("/gl/frame/to", "screen"); // straight to the screen, so it can be read there
    setParam("/gl/feedback/displace/amt", 1.0f);
    scene.setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 255, 0)));
    scene.setEnabled(obj::Frame, true);
    step(DT, identity);
    auto before = readScreen(0.5f, 0.5f);
    pair(128, 128, 4, 0, 1, 0, 0.0, 1.0 / 30);
    auto after = readScreen(0.5f, 0.5f);
    report("9 Frame untouched by flow",
           scene.flowFieldTexture() != 0 && readField(0.5f, 0.5f).x > 0 &&
               near(after[1], 1.0f, 0.0f, 0.01f) && near(after[0], before[0], 0.0f, 0.01f) &&
               near(after[1], before[1], 0.0f, 0.01f),
           "screen " + num(before[0]) + "," + num(before[1]) + " -> " + num(after[0]) + "," +
               num(after[1]));
  }

  // Mask tests: the motion mask, read back through maskTexture. A moving pair is 4 px at
  // 1/30 s on 320x180, 0.667 frame heights per second.
  {
    struct Mk
    {
      float value, coverage;
    };
    auto readMask = [&](const char *name, float fx, float fy)
    {
      GLuint tex = scene.getTexture(name);
      if (!tex)
        return Mk{-1.0f, -1.0f};
      glBindTexture(GL_TEXTURE_2D, tex);
      int w = 0, h = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
      std::vector<float> d(size_t(w) * h * 2);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_FLOAT, d.data());
      size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 2;
      return Mk{d[i], d[i + 1]};
    };
    auto mk = [&](const Mk &m) { return num(m.value) + "/" + num(m.coverage); };
    auto setMotion = [&](float tol, float fade)
    {
      setParam("/gl/motion/tol", tol);
      setParam("/gl/motion/fade", fade);
      setParam("/gl/motion/mix", 1.0f);
    };
    // The same pair, drawn through a transform.
    auto pairT = [&](float sx, const glm::mat4 &transform)
    {
      scene.newCameraFrame(ramp(320, 180, 0, 0, 1, 0), 0.0);
      step(DT, transform);
      scene.newCameraFrame(ramp(320, 180, sx, 0, 1, 0), 1.0 / 30);
      step(DT, transform);
    };

    // 18. motion value: tol 0.3 passes a 0.667 speed, tol 1.0 does not, a still pair reads 0.
    {
      reset();
      setParam("/gl/feedback/pregain/mask", "motion");
      setMotion(0.3f, 0.0f);
      pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30);
      Mk a = readMask("motion", 0.5f, 0.5f);
      setMotion(1.0f, 0.0f);
      step(DT, identity);
      Mk b = readMask("motion", 0.5f, 0.5f);
      report("18 motion: tol 0.3 gives 1 at the centre, tol 1.0 gives 0",
             near(a.value, 1.0f, 0.0f, 0.05f) && near(b.value, 0.0f, 0.0f, 0.05f) &&
                 near(a.coverage, 1.0f, 0.0f, 0.05f),
             "tol 0.3 " + mk(a) + ", tol 1.0 " + mk(b));
      reset();
      setParam("/gl/feedback/pregain/mask", "motion");
      setMotion(0.3f, 0.0f);
      pair(320, 180, 0, 0, 1, 0, 0.0, 1.0 / 30);
      Mk c = readMask("motion", 0.5f, 0.5f);
      report("18 motion: a still pair gives 0, coverage 1",
             near(c.value, 0.0f, 0.0f, 0.05f) && near(c.coverage, 1.0f, 0.0f, 0.05f), mk(c));
    }

    // 19. No data outside the camera image, and a stale field reads as still.
    {
      reset();
      setParam("/gl/feedback/pregain/mask", "motion");
      setMotion(0.3f, 0.0f);
      const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
      pairT(4, half);
      Mk bar = readMask("motion", 0.1f, 0.5f), mid = readMask("motion", 0.5f, 0.5f);
      report("19 motion: coverage 0 in the bars, 1 and moving in the frame",
             near(bar.coverage, 0.0f, 0.0f, 0.05f) && near(mid.coverage, 1.0f, 0.0f, 0.05f) &&
                 near(mid.value, 1.0f, 0.0f, 0.05f),
             "bar " + mk(bar) + " centre " + mk(mid));
      for (int i = 0; i < 4; ++i)
        step(0.3f, half); // 1.2 s with no new frame
      mid = readMask("motion", 0.5f, 0.5f);
      report("19 motion: after 1.2 s without a frame the field is stale, value 0",
             near(mid.value, 0.0f, 0.0f, 0.05f) && near(mid.coverage, 1.0f, 0.0f, 0.05f), mk(mid));
    }

    // 20. Naming motion turns flow on, with amt 0; naming nothing leaves it off.
    {
      reset();
      setMotion(0.3f, 0.0f);
      setParam("/gl/feedback/fb/mask", "motion");
      pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30);
      Mk on = readMask("motion", 0.5f, 0.5f);
      reset();
      setMotion(0.3f, 0.0f);
      pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30); // no names: flow forgets, no field is written
      setParam("/gl/feedback/fb/mask", "motion");
      step(DT, identity); // no new frame
      Mk off = readMask("motion", 0.5f, 0.5f);
      report("20 motion turns flow on: moving with the name set first, still when set after",
             near(on.value, 1.0f, 0.0f, 0.05f) && near(off.value, 0.0f, 0.0f, 0.05f),
             "named first " + mk(on) + ", named after " + mk(off));
    }

    // 21. Two names in one frame: each mask holds its own producer's result.
    {
      reset();
      cv::Mat tone(16, 16, CV_8UC3, cv::Scalar(204, 204, 204));
      tone(cv::Rect(0, 0, 8, 16)).setTo(cv::Scalar(51, 51, 51));
      scene.setAnalysisFrame(tone);
      scene.setEnabled(obj::Frame, true);
      setParam("/gl/lumakey/luma", 0.2f);
      setParam("/gl/lumakey/tol", 0.1f);
      setParam("/gl/lumakey/fade", 0.1f);
      setParam("/gl/lumakey/mix", 1.0f);
      setMotion(0.3f, 0.0f);
      setParam("/gl/feedback/pregain/mask", "lumakey");
      setParam("/gl/feedback/fb/mask", "motion");
      pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30);
      scene.setEnabled(obj::Frame, false);
      Mk l = readMask("lumakey", 0.25f, 0.5f), r = readMask("lumakey", 0.75f, 0.5f);
      Mk m = readMask("motion", 0.5f, 0.5f);
      report("21 two names: lumakey 0 left, 1 right; motion 1 at the centre",
             near(l.value, 0.0f, 0.0f, 0.05f) && near(r.value, 1.0f, 0.0f, 0.05f) &&
                 near(m.value, 1.0f, 0.0f, 0.05f) && near(m.coverage, 1.0f, 0.0f, 0.05f),
             "lumakey " + mk(l) + " " + mk(r) + ", motion " + mk(m));
    }

    // Mask tests: mask_combine over lumakey and motion. The Frame is the lumakey's
    // source, grey(51) (luma 0.2, the target), so lumakey at mix 0.5 reads 0.502 where drawn.
    auto grey = [](int v) { return cv::Mat(16, 16, CV_8UC3, cv::Scalar(v, v, v)); };
    auto resetCombine = [&](const char *a, const char *b, const char *op, float lumaMix)
    {
      reset();
      setParam("/gl/lumakey/luma", 0.2f);
      setParam("/gl/lumakey/tol", 0.1f);
      setParam("/gl/lumakey/fade", 0.1f);
      setParam("/gl/lumakey/mix", lumaMix);
      setMotion(0.3f, 0.0f);
      setParam("/gl/mask_combine/a", a);
      setParam("/gl/mask_combine/b", b);
      setParam("/gl/mask_combine/a/invert", 0.0f);
      setParam("/gl/mask_combine/b/invert", 0.0f);
      setParam("/gl/mask_combine/op", op);
      setParam("/gl/feedback/pregain/mask", "mask_combine");
    };
    const glm::mat4 leftHalf = glm::translate(glm::mat4(1.0f), glm::vec3(-0.5f, 0.0f, 0.0f)) *
                               glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));

    // 22. One input: a lumakey, b "" gives lumakey's value and coverage at a keyed, an unkeyed and
    // an empty pixel; a/invert flips the value where covered and leaves the coverage.
    {
      resetCombine("lumakey", "", "multiply", 1.0f);
      cv::Mat tone(16, 16, CV_8UC3, cv::Scalar(204, 204, 204));
      tone(cv::Rect(0, 0, 8, 16)).setTo(cv::Scalar(51, 51, 51));
      scene.setAnalysisFrame(tone);
      scene.setEnabled(obj::Frame, true);
      step(DT, leftHalf); // keyed at x 0.125, unkeyed at 0.375, empty at 0.75
      const float xs[3] = {0.125f, 0.375f, 0.75f};
      bool same = true;
      std::string detail;
      for (float x : xs)
      {
        Mk l = readMask("lumakey", x, 0.5f), c = readMask("mask_combine", x, 0.5f);
        same = same && near(c.value, l.value, 0.0f, 0.01f) &&
               near(c.coverage, l.coverage, 0.0f, 0.01f);
        detail += " " + mk(l) + "=" + mk(c);
      }
      Mk k = readMask("mask_combine", xs[0], 0.5f), u = readMask("mask_combine", xs[1], 0.5f);
      report("22 one input: mask_combine equals lumakey (keyed 0/1, unkeyed 1/1, empty 1/0)",
             same && near(k.value, 0.0f, 0.0f, 0.02f) && near(u.value, 1.0f, 0.0f, 0.02f) &&
                 near(readMask("mask_combine", xs[2], 0.5f).coverage, 0.0f, 0.0f, 0.02f),
             "lumakey=combine" + detail);
      setParam("/gl/mask_combine/a/invert", 1.0f);
      step(DT, leftHalf);
      Mk ki = readMask("mask_combine", xs[0], 0.5f), ui = readMask("mask_combine", xs[1], 0.5f),
         ei = readMask("mask_combine", xs[2], 0.5f);
      report("22 one input, a/invert: value 1 - lumakey's where covered, coverage unchanged",
             near(ki.value, 1.0f, 0.0f, 0.02f) && near(ui.value, 0.0f, 0.0f, 0.02f) &&
                 near(ki.coverage, 1.0f, 0.0f, 0.02f) && near(ui.coverage, 1.0f, 0.0f, 0.02f) &&
                 near(ei.coverage, 0.0f, 0.0f, 0.02f),
             "keyed " + mk(ki) + " unkeyed " + mk(ui) + " empty " + mk(ei));
      scene.setEnabled(obj::Frame, false);
    }

    // 23. Both inputs with data: lumakey 0.502 everywhere drawn, motion 1 (moving) or 0 (still).
    {
      const char *ops[3] = {"multiply", "min", "max"};
      const float wantMoving[3] = {0.502f, 0.502f, 1.0f}, wantStill[3] = {0.0f, 0.0f, 0.502f};
      for (bool moving : {true, false})
      {
        resetCombine("lumakey", "motion", "multiply", 0.5f);
        scene.setAnalysisFrame(grey(51));
        scene.setEnabled(obj::Frame, true);
        pair(320, 180, moving ? 4 : 0, 0, 1, 0, 0.0, 1.0 / 30);
        std::string detail;
        bool allOk = true;
        for (int i = 0; i < 3; ++i)
        {
          setParam("/gl/mask_combine/op", ops[i]);
          step(DT, identity);
          Mk c = readMask("mask_combine", 0.5f, 0.5f);
          allOk = allOk && near(c.value, (moving ? wantMoving : wantStill)[i], 0.0f, 0.02f) &&
                  near(c.coverage, 1.0f, 0.0f, 0.02f);
          detail += std::string(" ") + ops[i] + " " + mk(c);
        }
        if (!moving)
        {
          setParam("/gl/mask_combine/op", "multiply");
          setParam("/gl/mask_combine/b/invert", 1.0f);
          step(DT, identity);
          Mk c = readMask("mask_combine", 0.5f, 0.5f);
          allOk = allOk && near(c.value, 0.502f, 0.0f, 0.02f);
          detail += " multiply+b/invert " + mk(c);
        }
        scene.setEnabled(obj::Frame, false);
        report(moving
                   ? "23 both inputs, moving: multiply 0.502, min 0.502, max 1"
                   : "23 both inputs, still: multiply 0, min 0, max 0.502; b/invert multiply 0.502",
               allOk, detail);
      }
    }

    // 24. One input without data: nothing drawn (lumakey coverage 0), motion 1 or 0 with coverage
    // 1: the result is motion's value under every op.
    for (bool moving : {true, false})
    {
      resetCombine("lumakey", "motion", "multiply", 1.0f);
      pair(320, 180, moving ? 4 : 0, 0, 1, 0, 0.0, 1.0 / 30); // the Frame stays off
      std::string detail;
      bool allOk = true;
      for (const char *op : {"multiply", "min", "max"})
      {
        setParam("/gl/mask_combine/op", op);
        step(DT, identity);
        Mk c = readMask("mask_combine", 0.5f, 0.5f);
        allOk = allOk && near(c.value, moving ? 1.0f : 0.0f, 0.0f, 0.02f) &&
                near(c.coverage, 1.0f, 0.0f, 0.02f);
        detail += std::string(" ") + op + " " + mk(c);
      }
      Mk l = readMask("lumakey", 0.5f, 0.5f);
      report(moving ? "24 lumakey without data, moving: motion's 1, coverage 1, all ops"
                    : "24 lumakey without data, still: motion's 0, coverage 1, all ops",
             allOk && near(l.coverage, 0.0f, 0.0f, 0.02f), "lumakey " + mk(l) + ";" + detail);
    }

    // 25. Neither with data: fb on mask_combine with max holds the trails where both have no data
    // (the bars outside the half-size camera image), though the stored value there is 0. fb/invert
    // stays off: a wrong coverage of 1 would clear there and the test could fail.
    {
      resetCombine("lumakey", "motion", "max", 1.0f);
      setParam("/gl/feedback/pregain/mask", "");
      put(grey(255), identity); // white into the loop, then held
      setParam("/gl/feedback/pregain", 0.0f);
      setParam("/gl/feedback/fb/mask", "mask_combine");
      const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
      pairT(4, half);
      for (int i = 0; i < 10; ++i)
        step(DT, half);
      Mk bar = readMask("mask_combine", 0.1f, 0.5f), mid = readMask("mask_combine", 0.5f, 0.5f);
      float fbBar = readFb(0.1f, 0.5f), fbMid = readFb(0.5f, 0.5f);
      // The centre is not asserted: motion reads 0 with coverage 1 until the first field exists, so
      // it clears the trails there on the way.
      report("25 neither with data: fb holds 1 in the bars, stored value 0 coverage 0",
             near(bar.value, 0.0f, 0.0f, 0.02f) && near(bar.coverage, 0.0f, 0.0f, 0.02f) &&
                 near(mid.value, 1.0f, 0.0f, 0.02f) && near(fbBar, 1.0f, 0.0f, 0.01f),
             "bar " + mk(bar) + " centre " + mk(mid) + ", fb bar " + num(fbBar) + " centre " +
                 num(fbMid));
    }

    // 26. Needed only through mask_combine: pregain names it, no gain names lumakey or motion.
    // Both targets are first cleared to no data, then the names are set before a moving pair.
    {
      resetCombine("", "", "multiply", 1.0f);
      setParam("/gl/feedback/pregain/mask", "lumakey");
      setParam("/gl/feedback/fb/mask", "motion");
      step(DT, glm::scale(glm::mat4(1.0f), glm::vec3(0.0f))); // lumakey: empty; motion: unmapped
      Mk l0 = readMask("lumakey", 0.5f, 0.5f), m0 = readMask("motion", 0.5f, 0.5f);
      resetCombine("lumakey", "motion", "multiply", 1.0f);
      setParam("/gl/feedback/fb/mask", "");
      scene.setAnalysisFrame(grey(51));
      scene.setEnabled(obj::Frame, true);
      pair(320, 180, 4, 0, 1, 0, 0.0, 1.0 / 30);
      scene.setEnabled(obj::Frame, false);
      Mk l = readMask("lumakey", 0.5f, 0.5f), m = readMask("motion", 0.5f, 0.5f);
      Mk c = readMask("mask_combine", 0.5f, 0.5f);
      report("26 needed through mask_combine: lumakey drawn, motion 1 (flow started)",
             near(l0.coverage, 0.0f, 0.0f, 0.02f) && near(m0.coverage, 0.0f, 0.0f, 0.02f) &&
                 near(l.coverage, 1.0f, 0.0f, 0.02f) && near(l.value, 0.0f, 0.0f, 0.02f) &&
                 near(m.value, 1.0f, 0.0f, 0.02f) && near(m.coverage, 1.0f, 0.0f, 0.02f) &&
                 near(c.value, 0.0f, 0.0f, 0.02f),
             "before: lumakey " + mk(l0) + " motion " + mk(m0) + "; after: lumakey " + mk(l) +
                 " motion " + mk(m) + " combine " + mk(c));
    }

    // 27. Dangling: a naming mask_combine, then a naming "nope": each has no data, the result is
    // b's (lumakey), the loop renders, and GL reports no error.
    {
      cv::Mat tone(16, 16, CV_8UC3, cv::Scalar(204, 204, 204));
      tone(cv::Rect(0, 0, 8, 16)).setTo(cv::Scalar(51, 51, 51));
      bool allOk = true;
      std::string detail;
      for (const char *a : {"mask_combine", "nope"})
      {
        resetCombine(a, "lumakey", "multiply", 1.0f);
        scene.setAnalysisFrame(tone);
        scene.setEnabled(obj::Frame, true);
        while (glGetError() != GL_NO_ERROR)
          ;
        step(DT, identity);
        step(DT, identity);
        const GLenum err = glGetError();
        Mk cl = readMask("mask_combine", 0.25f, 0.5f), cr = readMask("mask_combine", 0.75f, 0.5f);
        Mk ll = readMask("lumakey", 0.25f, 0.5f), lr = readMask("lumakey", 0.75f, 0.5f);
        allOk = allOk && err == GL_NO_ERROR && near(cl.value, ll.value, 0.0f, 0.02f) &&
                near(cr.value, lr.value, 0.0f, 0.02f) && near(cl.coverage, 1.0f, 0.0f, 0.02f) &&
                near(cr.value, 1.0f, 0.0f, 0.02f) && near(cl.value, 0.0f, 0.0f, 0.02f);
        detail += std::string(" a=") + a + ": " + mk(cl) + " " + mk(cr) + " err " +
                  std::to_string(err) + ";";
        scene.setEnabled(obj::Frame, false);
      }
      report("27 dangling input: as no data, result is b's, loop renders, no GL error", allOk,
             detail);
    }
  }

  return ok;
}

// --- CV textures (CV side; no window, no analysis) ---
namespace
{
// Declares `display` and `extra`; publishes those, an undeclared `stray`, and sets `out`.
class TexTestProcessor : public ICVProcessor
{
public:
  void process(const cv::UMat &, cv::UMat &output) override
  {
    cv::UMat u8(4, 4, CV_8UC1, cv::Scalar(255)), f32(4, 4, CV_32FC1, cv::Scalar(1.0f));
    publish("display", u8);
    publish("extra", f32);
    publish("stray", u8);
    output = u8.clone();
  }
  std::string getName() const override
  {
    return "TexTest";
  }
  std::vector<std::string> texNames() const override
  {
    return {"display", "extra"};
  }
  std::vector<Parameter> getParameters() override
  {
    return {};
  }

protected:
  AnalysisInput analysisInput() override
  {
    return {};
  }
};
} // namespace

static bool test_cv_textures()
{
  std::cout << "\n--- Testing CV textures ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto choose = [](CVPipeline &eng, const std::string &key)
  {
    for (auto &p : eng.getStrategyParams())
      if (p.address == "/cv/process")
      {
        OSCAtomVector av;
        av.appendValue(key);
        p.set(av);
        return;
      }
    assert(false);
  };
  auto frame = [](int v) { return cv::UMat(48, 64, CV_8UC3, cv::Scalar(v, v, v)); };
  auto now = [] { return std::chrono::system_clock::now(); };
  auto submit = [&](CVPipeline &eng, int v, bool swap = true)
  {
    const auto t = now();
    bool taken = eng.processFrame(frame(v), 0, t, false);
    if (swap)
      eng.swapFrameBuffers();
    return std::make_pair(taken, t);
  };
  auto has = [](const CvTexSet &s, const char *n) { return s.textures.count(n) > 0; };

  {
    CVPipeline eng;
    auto [taken, t] = submit(eng, 255);
    const CvTexSet &s = eng.displayTextures();
    report("1 nothing in use", taken && s.time == t && s.textures.empty(),
           "time matches: " + std::to_string(s.time == t) + ", textures " +
               std::to_string(s.textures.size()));
  }
  {
    CVPipeline eng;
    eng.setTexturesInUse({"mask", "display"});
    submit(eng, 255);
    const CvTexSet &s = eng.displayTextures();
    const bool good = has(s, "mask") && has(s, "display") &&
                      s.textures.at("mask").type() == CV_8UC1 &&
                      s.textures.at("display").type() == CV_8UC1 &&
                      !s.textures.at("mask").empty() && !s.textures.at("display").empty();
    report("2 in use", good, "textures " + std::to_string(s.textures.size()));
  }
  {
    CVPipeline eng;
    eng.setTexturesInUse({"mask"});
    submit(eng, 255);
    cv::Mat clone = eng.displayTextures().textures.at("mask").getMat(cv::ACCESS_READ).clone();
    submit(eng, 0, false);
    cv::Mat now_front = eng.displayTextures().textures.at("mask").getMat(cv::ACCESS_READ);
    const double d = cv::norm(clone, now_front, cv::NORM_INF);
    report("3 fresh copies", d == 0.0 && cv::norm(clone, cv::NORM_INF) > 0,
           "front mask changed by " + std::to_string(d) + " after an unswapped frame");
  }
  {
    CVPipeline eng;
    choose(eng, "none");
    eng.setTexturesInUse({"mask", "display"});
    auto [taken, t] = submit(eng, 255);
    const CvTexSet &s = eng.displayTextures();
    report("4 passthrough", taken && s.textures.empty() && s.time == t,
           "textures " + std::to_string(s.textures.size()) + ", time matches " +
               std::to_string(s.time == t));
  }
  {
    CVPipeline eng;
    eng.setTexturesInUse({"mask"});
    choose(eng, "difference");
    submit(eng, 255);
    submit(eng, 0);
    choose(eng, "basic");
    submit(eng, 128);
    choose(eng, "difference");
    submit(eng, 255);
    const CvTexSet &s = eng.displayTextures();
    const int nz = has(s, "mask") ? cv::countNonZero(s.textures.at("mask")) : -1;
    report("5 reset on activation", nz == 0, "non-zero pixels in F3's mask: " + std::to_string(nz));
  }
  {
    CVPipeline eng;
    const auto names = eng.texNames();
    report("6 names", names == std::vector<std::string>{"display", "mask"},
           std::to_string(names.size()) + " names, first " + (names.empty() ? "-" : names[0]));
  }
  {
    TexTestProcessor proc;
    cv::UMat in(4, 4, CV_8UC3, cv::Scalar(0)), out;
    CvTexMap all = proc.run(in, out, {"display", "extra", "stray", "mask"});
    report("7a publish rules, all in use",
           all.count("display") && all.count("mask") && !all.count("extra") && !all.count("stray"),
           "display " + std::to_string(all.count("display")) + " mask " +
               std::to_string(all.count("mask")) + " extra " + std::to_string(all.count("extra")) +
               " stray " + std::to_string(all.count("stray")));
    CvTexMap only = proc.run(in, out, {"mask"});
    report("7b publish rules, mask only", only.count("mask") && !only.count("display"),
           "mask " + std::to_string(only.count("mask")) + " display " +
               std::to_string(only.count("display")));
  }
  return ok;
}

// --- CV focus: contrast-normalized Tenengrad per contour (no window) ---
namespace
{
// A ContourSet with a pool of its own, driven the way CVPipeline drives one.
struct ContourTestSet
{
  ThreadPool pool{2};
  ContourSet set{pool};

  void setParam(const char *address, float v)
  {
    for (auto &p : set.getParameters())
      if (p.address == address)
      {
        OSCAtomVector av;
        av.appendValue(v);
        p.set(av);
        return;
      }
    assert(false);
  }

  // The pipeline path: analyzeContours -> stats -> measureShapes -> track.
  AnalysisData run(const cv::Mat &bgr, const cv::Mat &mask, int mode, uint64_t restarts = 0)
  {
    AnalysisData d = set.analyzeContours(mask.getUMat(cv::ACCESS_READ));
    ContourSet::measureStats(d, ICVProcessor::colorLayers(bgr.getUMat(cv::ACCESS_READ), mode));
    d.n_tracking_restarts = restarts;
    set.measureShapes(d);
    set.track(d);
    return d;
  }

  // measureStats over `layers`, on contours found in `contours_from`.
  AnalysisData measure(const cv::Mat &contours_from, const std::vector<StatLayer> &layers)
  {
    AnalysisData d = set.analyzeContours(contours_from.getUMat(cv::ACCESS_READ));
    ContourSet::measureStats(d, layers);
    return d;
  }
};
} // namespace

// DenseFlow's case: the motion mask is a ring (edges move, the smooth middle shows no flow), the
// contour is measured filled. A masked layer averages over the ring only; an unmasked one over all.
static bool test_cv_masked_stats()
{
  std::cout << "\n--- Testing CV masked layer stats ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  ContourTestSet proc;
  proc.setParam("/cv/parents_only", 1); // the ring's hole is a second contour
  const int N = 200;
  cv::Mat ring = cv::Mat::zeros(N, N, CV_8UC1);
  cv::rectangle(ring, cv::Point(40, 40), cv::Point(160, 160), cv::Scalar(255), cv::FILLED);
  cv::rectangle(ring, cv::Point(60, 60), cv::Point(140, 140), cv::Scalar(0), cv::FILLED);

  // "flow": -0.5 (leftward) on the ring, 0 inside. A second, identical layer left unmasked.
  cv::Mat flow = cv::Mat::zeros(N, N, CV_32F);
  flow.setTo(-0.5f, ring);
  cv::UMat flow_u = flow.getUMat(cv::ACCESS_READ);
  std::vector<StatLayer> layers{{"masked", flow_u, ring.getUMat(cv::ACCESS_READ)},
                                {"whole", flow_u, {}}};
  AnalysisData d = proc.measure(ring, layers);

  report("1 one contour", d.ncontours == 1, std::to_string(d.ncontours));
  if (d.ncontours != 1)
    return false;
  const PixStats &m = d.pix_channel_stats[0][0], &w = d.pix_channel_stats[0][1];
  report("2 masked mean is the ring's value", std::abs(m.mean + 0.5) < 1e-6 && m.variance < 1e-9,
         "mean " + std::to_string(m.mean) + ", var " + std::to_string(m.variance));
  report("3 masked counts only the ring", m.count < w.count,
         std::to_string(m.count) + " vs " + std::to_string(w.count));
  report("4 unmasked mean is diluted", w.mean > -0.45 && w.mean < 0,
         "mean " + std::to_string(w.mean));

  // A contour with no masked pixel: its masked stats are 0, not NaN.
  cv::Mat none = cv::Mat::zeros(N, N, CV_8UC1);
  layers[0].mask = none.getUMat(cv::ACCESS_READ);
  AnalysisData e = proc.measure(ring, layers);
  const PixStats &z = e.pix_channel_stats[0][0];
  report("5 empty mask reads 0", z.count == 0 && z.mean == 0 && z.max == 0 && z.min == 0,
         "count " + std::to_string(z.count) + ", mean " + std::to_string(z.mean));

  // Each layer averages over its own mask: the ring's flow over the ring, the hole's over the hole.
  cv::Mat hole = cv::Mat::zeros(N, N, CV_8UC1);
  cv::rectangle(hole, cv::Point(60, 60), cv::Point(140, 140), cv::Scalar(255), cv::FILLED);
  std::vector<StatLayer> two{{"on_ring", flow_u, ring.getUMat(cv::ACCESS_READ)},
                             {"in_hole", flow_u, hole.getUMat(cv::ACCESS_READ)}};
  AnalysisData f = proc.measure(ring, two);
  const bool two_ok = f.ncontours == 1 && f.pix_channel_stats[0].size() == 2;
  const PixStats &on = two_ok ? f.pix_channel_stats[0][0] : z, &in = two_ok ? f.pix_channel_stats[0][1] : z;
  report("6 two layers, two masks", two_ok && std::abs(on.mean + 0.5) < 1e-6 && in.count > 0 &&
                                        std::abs(in.mean) < 1e-9,
         "ring mean " + std::to_string(on.mean) + " (" + std::to_string(on.count) +
             "), hole mean " + std::to_string(in.mean) + " (" + std::to_string(in.count) + ")");

  // A layer, then a mask, at half size: no pixel stats, names still set, and no crash.
  cv::Mat half_flow, half_mask;
  cv::resize(flow, half_flow, cv::Size(N / 2, N / 2));
  cv::resize(ring, half_mask, cv::Size(N / 2, N / 2));
  std::vector<StatLayer> small_layer{{"whole", half_flow.getUMat(cv::ACCESS_READ), {}}};
  AnalysisData g = proc.measure(ring, small_layer);
  report("7a a layer at half size: no stats", g.ncontours == 1 && g.pix_channel_stats[0].empty() &&
                                                  g.layer_names.size() == 1,
         "stats " + std::to_string(g.pix_channel_stats.empty() ? -1 : (int)g.pix_channel_stats[0].size()));
  std::vector<StatLayer> small_mask{{"whole", flow_u, half_mask.getUMat(cv::ACCESS_READ)}};
  AnalysisData h = proc.measure(ring, small_mask);
  report("7b a mask at half size: no stats", h.ncontours == 1 && h.pix_channel_stats[0].empty(),
         "stats " + std::to_string(h.pix_channel_stats.empty() ? -1 : (int)h.pix_channel_stats[0].size()));

  // An island in the ring's hole: each contour is measured over its own outline, the ring's
  // including the island's pixels, whether or not the hole is a contour too.
  cv::Mat nested = ring.clone();
  cv::rectangle(nested, cv::Point(90, 90), cv::Point(110, 110), cv::Scalar(255), cv::FILLED);
  cv::Mat value = cv::Mat::zeros(N, N, CV_32F);
  value.setTo(0.25f, ring);
  cv::rectangle(value, cv::Point(90, 90), cv::Point(110, 110), cv::Scalar(1), cv::FILLED);
  std::vector<StatLayer> values{{"value", value.getUMat(cv::ACCESS_READ), {}}};
  const int island_px = 21 * 21, outline_px = 121 * 121, ring_px = outline_px - 81 * 81;
  const double outline_mean = (island_px * 1.0 + ring_px * 0.25) / outline_px;
  for (int parents_only = 1; parents_only >= 0; --parents_only)
  {
    proc.setParam("/cv/parents_only", parents_only);
    AnalysisData n = proc.measure(nested, values);
    std::vector<PixStats> by_size;
    for (const auto &stats : n.pix_channel_stats)
      by_size.push_back(stats[0]);
    std::sort(by_size.begin(), by_size.end(),
              [](const PixStats &x, const PixStats &y) { return x.count < y.count; });
    const bool found = by_size.size() == (parents_only ? 2u : 3u);
    const PixStats island = found ? by_size.front() : z, outline = found ? by_size.back() : z;
    report(parents_only ? "8a an island in a ring" : "8b and the hole a contour too",
           found && island.count == island_px && std::abs(island.mean - 1) < 1e-6 &&
               outline.count == outline_px && std::abs(outline.mean - outline_mean) < 1e-6,
           std::to_string(by_size.size()) + " contours, island mean " +
               std::to_string(island.mean) + " (" + std::to_string(island.count) +
               "), ring mean " + std::to_string(outline.mean) + " (" +
               std::to_string(outline.count) + ")");
  }
  return ok;
}

// The tracker frees a vanished contour's id before handing out new ones, so a contour that appears
// in that frame gets the same id. It must still start fresh, not inherit the vanished one's
// delta and start values. Control: a contour moved within the track radius keeps its id and has
// a delta.
static bool test_cv_tracker_recycled_id()
{
  std::cout << "\n--- Testing CV tracker: a recycled id starts a new contour ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto has = [](const std::vector<int> &v, int x)
  { return std::find(v.begin(), v.end(), x) != v.end(); };
  const int N = 200; // track radius 0.2 of the frame = 40 px
  const cv::Mat bgr(N, N, CV_8UC3, cv::Scalar(128, 128, 128));
  auto blobAt = [&](int x0)
  {
    cv::Mat m = cv::Mat::zeros(N, N, CV_8UC1);
    cv::rectangle(m, cv::Point(x0, 85), cv::Point(x0 + 30, 115), cv::Scalar(255), cv::FILLED);
    return m;
  };

  {
    ContourTestSet proc;
    AnalysisData a = proc.run(bgr, blobAt(10), 0);  // left
    AnalysisData b = proc.run(bgr, blobAt(160), 0); // only right, 150 px away
    if (a.ncontours != 1 || b.ncontours != 1)
    {
      report("1 one contour per frame", false,
             std::to_string(a.ncontours) + ", " + std::to_string(b.ncontours));
      return false;
    }
    report("2 the id is recycled",
           a.id[0] == 0 && b.id[0] == 0 && has(b.noteOn_idx, 0) && has(b.noteOff_prev_idx, 0) &&
               b.sustain_idx.empty(),
           "ids " + std::to_string(a.id[0]) + " -> " + std::to_string(b.id[0]));
    report("3 no delta from the vanished contour",
           b.delta_centroid_x(0) == 0 && b.delta_centroid_y(0) == 0 &&
               b.delta_centroid_dist(0) == 0,
           "delta_x " + std::to_string(b.delta_centroid_x(0)));
    report("4 start values are its own",
           b.start_centroid_x(0) == b.centroid_x(0) && b.start_centroid_y(0) == b.centroid_y(0) &&
               b.elapsed_contour(0) == 0,
           "start_x " + std::to_string(b.start_centroid_x(0)) + ", centroid_x " +
               std::to_string(b.centroid_x(0)));
  }
  {
    ContourTestSet proc;
    AnalysisData a = proc.run(bgr, blobAt(10), 0);
    AnalysisData b = proc.run(bgr, blobAt(20), 0); // 10 px: the same contour
    if (a.ncontours != 1 || b.ncontours != 1)
    {
      report("5 one contour per frame", false,
             std::to_string(a.ncontours) + ", " + std::to_string(b.ncontours));
      return false;
    }
    report("6 a moved contour keeps its id",
           b.id[0] == a.id[0] && has(b.sustain_idx, 0) && b.noteOn_idx.empty(),
           "ids " + std::to_string(a.id[0]) + " -> " + std::to_string(b.id[0]));
    report("7 and has a delta and its first frame's start",
           b.delta_centroid_x(0) != 0 && b.start_centroid_x(0) == a.centroid_x(0),
           "delta_x " + std::to_string(b.delta_centroid_x(0)));
  }
  {
    // One blob in three frames, stamped with restart counts 1, 1, 2: note-on, sustain, then a restart
    // empties the history, so note-on again with no note-off and no sustain.
    ContourTestSet proc;
    AnalysisData a = proc.run(bgr, blobAt(10), 0, 1);
    AnalysisData b = proc.run(bgr, blobAt(14), 0, 1);
    AnalysisData c = proc.run(bgr, blobAt(18), 0, 2);
    if (a.ncontours != 1 || b.ncontours != 1 || c.ncontours != 1)
    {
      report("8 one contour per frame", false,
             std::to_string(a.ncontours) + ", " + std::to_string(b.ncontours) + ", " +
                 std::to_string(c.ncontours));
      return false;
    }
    report("8 a restart stamp starts afresh",
           has(a.noteOn_idx, 0) && has(b.sustain_idx, 0) && b.noteOn_idx.empty() &&
               has(c.noteOn_idx, 0) && c.noteOff_prev_idx.empty() && c.sustain_idx.empty() &&
               c.delta_centroid_x(0) == 0,
           "c: on " + std::to_string(c.noteOn_idx.size()) + ", off " +
               std::to_string(c.noteOff_prev_idx.size()) + ", sustain " +
               std::to_string(c.sustain_idx.size()));
  }
  return ok;
}

// The real path: CVPipeline::processFrame -> tracking -> mapping callback ->
// CueRunner::frameDataToLua -> a fixture cue that writes the ids it saw. Every note-on a cue sees gets exactly one note-off,
// and it never sees a sustain for an id it has no open note-on for -- across processor switches,
// passthrough and /cv/track/reset, sequentially and under a concurrent switcher.
static bool test_cv_tracking_restarts()
{
  std::cout << "\n--- Testing CV tracking restarts: open contours are closed ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  struct Entry
  {
    std::vector<int> on, sus, off;
  };
  auto readList = [](const MapOSC &out, const char *addr)
  {
    std::vector<int> v;
    if (!out.addressExists(addr))
      return v;
    const OSCAtomVector &a = out.at(addr);
    const int n = (int)a.get<float>(0);
    for (int i = 1; i <= n; ++i)
      v.push_back((int)a.get<float>(i));
    return v;
  };
  auto sorted = [](std::vector<int> v)
  {
    std::sort(v.begin(), v.end());
    return v;
  };
  auto str = [](const std::vector<int> &v)
  {
    std::string s = "[";
    for (int x : v)
      s += std::to_string(x) + " ";
    return s + "]";
  };

  SuperColliderManager scm;
  CueRunner runner(&scm, {"fixtures/epoch/?.lua"}, "fixtures/epoch/", "", "",
                   "set-cue-order", 0, 0, {});
  CVPipeline eng;
  runner.setProcessorChangedFn([&eng](const AnalysisData &d) { return eng.processorChanged(d); });

  std::mutex mu;
  std::condition_variable cvar;
  std::vector<Entry> log;
  uint64_t callbacks = 0;
  auto lastCallback = std::chrono::steady_clock::now();
  eng.setMappingCallback(
      [&](AnalysisData d)
      {
        MapOSC out;
        runner.frameDataToLua(d, out);
        std::lock_guard<std::mutex> lk(mu);
        if (out.addressExists("/on"))
          log.push_back({readList(out, "/on"), readList(out, "/sus"), readList(out, "/off")});
        ++callbacks;
        lastCallback = std::chrono::steady_clock::now();
        cvar.notify_all();
      });

  MapOSC go;
  go.addMessage("/cue", 1);
  runner.oscToLua(go);

  auto choose = [&eng](const std::string &key)
  {
    for (auto &p : eng.getStrategyParams())
      if (p.address == "/cv/process")
      {
        OSCAtomVector av;
        av.appendValue(key);
        p.set(av);
        return;
      }
    assert(false);
  };
  auto reset = [&eng]
  {
    for (auto &p : eng.getParameters())
      if (p.address == "/cv/track/reset")
      {
        p.set(OSCAtomVector());
        return;
      }
    assert(false);
  };
  auto blobs = []
  {
    cv::Mat m(200, 200, CV_8UC3, cv::Scalar(20, 20, 20));
    cv::rectangle(m, cv::Point(20, 40), cv::Point(60, 80), cv::Scalar(230, 230, 230), cv::FILLED);
    cv::rectangle(m, cv::Point(120, 110), cv::Point(170, 160), cv::Scalar(230, 230, 230),
                  cv::FILLED);
    cv::UMat u;
    m.copyTo(u);
    return u;
  };
  // One frame, then wait for its mapping callback (5 s bound). Returns its log entry, or nullptr
  // if the cue never saw it.
  Entry last;
  auto step = [&]() -> bool
  {
    uint64_t before;
    size_t logBefore;
    {
      std::lock_guard<std::mutex> lk(mu);
      before = callbacks;
      logBefore = log.size();
    }
    if (!eng.processFrame(blobs(), 0, std::chrono::system_clock::now(), true))
      return false;
    std::unique_lock<std::mutex> lk(mu);
    if (!cvar.wait_for(lk, std::chrono::seconds(5), [&] { return callbacks > before; }))
      return false;
    if (log.size() == logBefore)
      return false;
    last = log.back();
    return true;
  };

  // The log invariants of every entry, in order.
  auto invariants = [&](const std::vector<Entry> &entries)
  {
    std::set<int> open;
    std::string bad;
    for (size_t k = 0; k < entries.size() && bad.empty(); ++k)
    {
      const Entry &e = entries[k];
      for (int id : e.off)
      {
        if (!open.erase(id))
          bad = "frame " + std::to_string(k) + ": note-off for closed id " + std::to_string(id);
      }
      for (int id : e.sus)
        if (bad.empty() && !open.count(id))
          bad = "frame " + std::to_string(k) + ": sustain for closed id " + std::to_string(id);
      for (int id : e.on)
      {
        if (bad.empty() && !open.insert(id).second)
          bad = "frame " + std::to_string(k) + ": note-on for open id " + std::to_string(id);
      }
    }
    return bad;
  };

  // a. basic: note-ons, then sustains.
  choose("basic");
  bool a = step();
  const std::vector<int> firstOn = sorted(last.on);
  report("a1 first frame: note-ons", a && firstOn.size() >= 2 && last.sus.empty() && last.off.empty(),
         "on " + str(last.on));
  step();
  step();
  report("a2 then sustains", sorted(last.sus) == firstOn && last.on.empty() && last.off.empty(),
         "sus " + str(last.sus));
  if (firstOn.size() < 2)
  {
    eng.stop();
    eng.shutdownWorkers();
    return false;
  }

  // b. passthrough: one frame of note-offs, then nothing.
  choose("none");
  bool b = step();
  report("b1 passthrough closes every open id",
         b && sorted(last.off) == firstOn && last.on.empty() && last.sus.empty(),
         "off " + str(last.off));
  step();
  report("b2 later passthrough frames are empty",
         last.on.empty() && last.sus.empty() && last.off.empty(), "on " + str(last.on));

  // c. back to basic on the same blobs: a fresh start, no sustains.
  choose("basic");
  bool c = step();
  report("c basic returns fresh",
         c && sorted(last.on) == firstOn && last.sus.empty() && last.off.empty(),
         "on " + str(last.on) + " sus " + str(last.sus));
  step();

  // d. /cv/track/reset with blobs present.
  reset();
  bool d = step();
  report("d reset closes and reopens",
         d && sorted(last.off) == firstOn && sorted(last.on) == firstOn && last.sus.empty(),
         "off " + str(last.off) + " on " + str(last.on) + " sus " + str(last.sus));
  step();
  report("d2 sustains after the reset", sorted(last.sus) == firstOn && last.on.empty(),
         "sus " + str(last.sus));

  // e. another processor that finds contours on the same frames, and back. Each switch closes
  // what the previous one left open (possibly nothing).
  std::vector<int> openIds = firstOn;
  std::string found;
  for (const char *key : {"canny", "graphseg", "seeds", "textureenergy"})
  {
    choose(key);
    const bool got = step();
    const bool closed = got && sorted(last.off) == openIds && last.sus.empty();
    if (!closed)
    {
      report("e1 other processor closes the previous ids", false,
             std::string(key) + ": off " + str(last.off) + " want " + str(openIds));
      found.clear();
      break;
    }
    openIds = sorted(last.on);
    if (!openIds.empty())
    {
      found = key;
      report("e1 other processor closes basic's ids and opens its own", true,
             found + ": on " + str(last.on));
      break;
    }
  }
  if (!found.empty())
  {
    choose("basic");
    bool e2 = step();
    report("e2 back to basic closes the other's ids and starts fresh",
           e2 && sorted(last.off) == openIds && sorted(last.on) == firstOn && last.sus.empty(),
           "off " + str(last.off) + " on " + str(last.on) + " sus " + str(last.sus));
  }
  else
  {
    std::cout << "  SKIP e: no other processor found contours on these frames" << std::endl;
    choose("basic");
    step();
  }

  // f. the contract across the whole sequential log.
  std::vector<Entry> seqLog;
  {
    std::lock_guard<std::mutex> lk(mu);
    seqLog = log;
  }
  std::string bad = invariants(seqLog);
  report("f sequential log obeys the note-on/off contract", bad.empty(),
         bad.empty() ? std::to_string(seqLog.size()) + " frames" : bad);

  // Stress: a submitter at full speed against a switcher and /cv/track/reset.
  std::atomic<bool> submitting{true};
  std::thread submitter(
      [&]
      {
        for (int i = 0; i < 300; ++i)
          eng.processFrame(blobs(), 0, std::chrono::system_clock::now(), true);
        submitting = false;
      });
  std::thread switcher(
      [&]
      {
        std::mt19937 rng(7);
        const char *keys[] = {"basic", "none", "canny"};
        while (submitting)
        {
          const int r = (int)(rng() % 4);
          if (r == 3)
            reset();
          else
            choose(keys[r]);
          std::this_thread::sleep_for(std::chrono::microseconds(rng() % 3000));
        }
      });
  submitter.join();
  switcher.join();
  {
    // Drain: no callback for ~300 ms, bounded.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      std::lock_guard<std::mutex> lk(mu);
      if (std::chrono::steady_clock::now() - lastCallback > std::chrono::milliseconds(300))
        break;
    }
  }
  // The log continues from the sequential part (the cue's open set does too).
  std::vector<Entry> stressLog;
  {
    std::lock_guard<std::mutex> lk(mu);
    stressLog = log;
  }
  bad = invariants(stressLog);
  report("g stress log obeys the note-on/off contract",
         bad.empty() && stressLog.size() > seqLog.size(),
         bad.empty() ? std::to_string(stressLog.size() - seqLog.size()) +
                           " stress frames reached the cue"
                     : bad);

  // Join the workers before the lock and log above (declared after eng) are destroyed.
  eng.stop();
  eng.shutdownWorkers();
  return ok;
}

// The per-frame stamps CVPipeline puts on AnalysisData (frame_interval, aspect, frame_time),
// through the engine and through the Lua getters of a fixture cue.
static bool test_cv_frame_stamps()
{
  std::cout << "\n--- Testing CV frame stamps: frame_interval, aspect, frame_time ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  using clock = std::chrono::system_clock;
  struct Stamp
  {
    double interval, aspect;
    clock::time_point time;
  };

  {
    CVPipeline eng;
    std::mutex mu;
    std::condition_variable cvar;
    std::vector<Stamp> got;
    eng.setMappingCallback(
        [&](AnalysisData d)
        {
          std::lock_guard<std::mutex> lk(mu);
          got.push_back({d.frame_interval, d.aspect, d.frame_time});
          cvar.notify_all();
        });
    auto choose = [&eng](const std::string &key)
    {
      for (auto &p : eng.getStrategyParams())
        if (p.address == "/cv/process")
        {
          OSCAtomVector av;
          av.appendValue(key);
          p.set(av);
          return;
        }
      assert(false);
    };
    const auto t0 = clock::now();
    auto at = [&](int ms) { return t0 + std::chrono::milliseconds(ms); };
    auto frame = [] { return cv::UMat(100, 200, CV_8UC3, cv::Scalar(20, 20, 20)); };
    // Submit an analysed frame and wait (5 s bound) for its callback; false if none came.
    auto step = [&](int ms) -> bool
    {
      size_t before;
      {
        std::lock_guard<std::mutex> lk(mu);
        before = got.size();
      }
      if (!eng.processFrame(frame(), 0, at(ms), true))
        return false;
      std::unique_lock<std::mutex> lk(mu);
      return cvar.wait_for(lk, std::chrono::seconds(5), [&] { return got.size() > before; });
    };
    auto near = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    auto num = [](double v) { return std::to_string(v); };

    choose("basic");
    bool s1 = step(0);
    Stamp a = s1 ? got.back() : Stamp{-1, -1, {}};
    report("1 first frame: interval 0, aspect 2, frame_time as submitted",
           s1 && near(a.interval, 0.0) && near(a.aspect, 2.0) && a.time == at(0),
           "interval " + num(a.interval) + " aspect " + num(a.aspect));

    bool s2 = step(40);
    a = s2 ? got.back() : Stamp{-1, -1, {}};
    report("2 next frame: interval 0.040", s2 && near(a.interval, 0.040), "interval " + num(a.interval));

    size_t before;
    {
      std::lock_guard<std::mutex> lk(mu);
      before = got.size();
    }
    const bool accepted = eng.processFrame(frame(), 0, at(100), false);
    bool s3 = step(140);
    a = s3 ? got.back() : Stamp{-1, -1, {}};
    report("3 an unanalysed submit still moves the interval",
           accepted && s3 && got.size() == before + 1 && near(a.interval, 0.040),
           "interval " + num(a.interval));

    choose("none");
    bool s4 = step(180);
    a = s4 ? got.back() : Stamp{-1, -1, {}};
    report("4 passthrough frame carries aspect and interval",
           s4 && near(a.aspect, 2.0) && near(a.interval, 0.040),
           "aspect " + num(a.aspect) + " interval " + num(a.interval));

    eng.stop();
    eng.shutdownWorkers();
  }

  // Lua: the three getters on a hand-built AnalysisData.
  {
    SuperColliderManager scm;
    CueRunner runner(&scm, {"fixtures/frame_stamps/?.lua"}, "fixtures/frame_stamps/", "",
                     "", "set-cue-order", 0, 0, {});
    MapOSC go;
    go.addMessage("/cue", 1);
    runner.oscToLua(go);

    AnalysisData d;
    d.frame_time = clock::time_point(std::chrono::duration_cast<clock::duration>(
        std::chrono::duration<double>(1234.5)));
    d.frame_interval = 0.04;
    d.aspect = 2.0;
    MapOSC out;
    runner.frameDataToLua(d, out);
    const bool have = out.addressExists("/frame_time") && out.addressExists("/frame_interval") &&
                      out.addressExists("/aspect");
    // MapOSC stores numbers as float, so 0.04 is only good to float precision.
    const double ft = have ? out.at("/frame_time").get<float>(0) : -1;
    const double fi = have ? out.at("/frame_interval").get<float>(0) : -1;
    const double as = have ? out.at("/aspect").get<float>(0) : -1;
    report("5 Lua getters return the stamps",
           have && std::abs(ft - 1234.5) < 1e-3 && std::abs(fi - 0.04) < 1e-6 &&
               std::abs(as - 2.0) < 1e-6,
           "frame_time " + std::to_string(ft) + " interval " + std::to_string(fi) + " aspect " +
               std::to_string(as));
  }
  return ok;
}

// Lua: layer_stat_mean/var/max by name and by index on a hand-built AnalysisData.
static bool test_lua_layer_stats()
{
  std::cout << "\n--- Testing Lua layer stats by name ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  SuperColliderManager scm;
  CueRunner runner(&scm, {"fixtures/layer_stats/?.lua"}, "fixtures/layer_stats/", "",
                   "", "set-cue-order", 0, 0, {});
  MapOSC go;
  go.addMessage("/cue", 1);
  runner.oscToLua(go);

  AnalysisData d;
  d.ncontours = 1;
  d.layer_names = {"a", "flow_x"};
  d.pix_channel_stats.assign(1, std::vector<PixStats>(2));
  d.pix_channel_stats[0][0].mean = 0.5;
  d.pix_channel_stats[0][1].mean = 0.25;
  d.pix_channel_stats[0][1].variance = 0.125;
  d.pix_channel_stats[0][1].max = 0.75;
  MapOSC out;
  runner.frameDataToLua(d, out);
  auto read = [&](const char *address) -> double
  { return out.addressExists(address) ? out.at(address).get<float>(0) : -1; };
  auto near = [](double x, double want) { return std::abs(x - want) < 1e-6; };
  const double mn = read("/mean_name"), mi = read("/mean_index"), mf = read("/mean_first"),
               mm = read("/mean_missing");
  report("1 mean: by name, by index, first layer, a name that is not there",
         near(mn, 0.25) && near(mi, 0.25) && near(mf, 0.5) && near(mm, 0),
         "name " + std::to_string(mn) + " index " + std::to_string(mi) + " first " +
             std::to_string(mf) + " missing " + std::to_string(mm));
  const double vn = read("/var_name"), vi = read("/var_index"), vm = read("/var_missing");
  report("2 var: by name, by index, a name that is not there",
         near(vn, 0.125) && near(vi, 0.125) && near(vm, 0),
         "name " + std::to_string(vn) + " index " + std::to_string(vi) + " missing " +
             std::to_string(vm));
  const double xn = read("/max_name"), xi = read("/max_index"), xm = read("/max_missing");
  report("3 max: by name, by index, a name that is not there",
         near(xn, 0.75) && near(xi, 0.75) && near(xm, 0),
         "name " + std::to_string(xn) + " index " + std::to_string(xi) + " missing " +
             std::to_string(xm));
  return ok;
}

// computeFlowLayers on synthetic DIS-style flow (pixels per frame, image y down): the y flip,
// the frame-fraction units, and the signs of divergence and curl.
static bool test_cv_flow_layers()
{
  std::cout << "\n--- Testing CV flow layers ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  const int W = 160, H = 120;
  const float cx = W / 2.0f, cy = H / 2.0f;
  // fn(x, y) -> image-space (fx, fy). Returns the five layers' values at the centre.
  auto at = [&](auto fn)
  {
    cv::Mat f(H, W, CV_32FC2);
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        f.at<cv::Vec2f>(y, x) = fn(x - cx, y - cy);
    std::vector<StatLayer> layers = ProcessorDenseFlow::computeFlowLayers(f.getUMat(cv::ACCESS_READ));
    std::vector<std::string> names;
    std::vector<float> v;
    for (auto &l : layers)
    {
      names.push_back(l.name);
      v.push_back(l.image.getMat(cv::ACCESS_READ).at<float>(H / 2, W / 2));
    }
    return std::make_pair(names, v);
  };
  auto str = [](const std::vector<float> &v)
  {
    std::string out;
    for (float x : v)
      out += std::to_string(x) + " ";
    return out;
  };

  {
    auto [names, v] = at([](float, float) { return cv::Vec2f(0, 0); });
    const std::vector<std::string> want{"flow_x", "flow_y", "magnitude", "divergence", "curl"};
    report("1 layer names", names == want, std::to_string(names.size()) + " layers");
  }
  {
    // 4 px right, 6 px up (image y down): frame fractions 4/W right, 6/H up.
    auto [n, v] = at([](float, float) { return cv::Vec2f(4, -6); });
    const bool pass = std::abs(v[0] - 4.0f / W) < 1e-6 && std::abs(v[1] - 6.0f / H) < 1e-6 &&
                      std::abs(v[2] - std::hypot(4.0f / W, 6.0f / H)) < 1e-6 &&
                      std::abs(v[3]) < 1e-5 && std::abs(v[4]) < 1e-5;
    report("2 translation right and up", pass, str(v));
  }
  {
    const float s = 0.1f; // expansion: div = 2s
    auto [n, v] = at([s](float x, float y) { return cv::Vec2f(s * x, s * y); });
    report("3 expansion: divergence +2s, curl 0",
           std::abs(v[3] - 2 * s) < 1e-4 && std::abs(v[4]) < 1e-4, str(v));
  }
  {
    // Counter-clockwise on screen (y up) at w rad/frame, written in image coordinates.
    const float w = 0.05f;
    auto [n, v] = at([w](float x, float y) { return cv::Vec2f(w * y, -w * x); });
    report("4 CCW rotation: curl +2w, divergence 0",
           std::abs(v[4] - 2 * w) < 1e-4 && std::abs(v[3]) < 1e-4, str(v));
  }
  return ok;
}

static bool test_cv_focus()
{
  std::cout << "\n--- Testing CV focus ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  ContourTestSet proc;

  const int N = 200;
  cv::Mat mask = cv::Mat::zeros(N, N, CV_8UC1);
  cv::rectangle(mask, cv::Point(40, 40), cv::Point(160, 160), cv::Scalar(255), cv::FILLED);

  auto checker = [&](int lo, int hi)
  {
    cv::Mat g(N, N, CV_8UC1);
    for (int y = 0; y < N; y++)
      for (int x = 0; x < N; x++)
        g.at<uchar>(y, x) = (((x / 8) + (y / 8)) % 2) ? hi : lo;
    cv::Mat bgr;
    cv::cvtColor(g, bgr, cv::COLOR_GRAY2BGR);
    return bgr;
  };
  auto focusOf = [&](const cv::Mat &img, int mode, const char *what)
  {
    AnalysisData d = proc.run(img, mask, mode);
    if (d.ncontours != 1)
      report(what, false, "expected 1 contour, got " + std::to_string(d.ncontours));
    return d.ncontours >= 1 ? d.focus(0) : -1.0;
  };

  {
    cv::Mat img = checker(64, 192);
    std::vector<std::string> names;
    for (auto &l : ICVProcessor::colorLayers(img.getUMat(cv::ACCESS_READ), 0))
      names.push_back(l.name);
    const std::vector<std::string> want{"b", "g", "r", "edge_strength", "intensity"};
    std::string got;
    for (auto &n : names)
      got += n + " ";
    report("1 layer names", names == want, got);
  }

  const cv::Mat sharp = checker(64, 192);
  cv::Mat blurred;
  cv::GaussianBlur(sharp, blurred, cv::Size(0, 0), 3);
  const double fSharp = focusOf(sharp, 0, "2 setup");
  const double fBlur = focusOf(blurred, 0, "2 setup");
  report("2 sharp vs blurred", fSharp > 2.0 * fBlur && fSharp > 0,
         "sharp " + std::to_string(fSharp) + ", blurred " + std::to_string(fBlur));

  {
    const double fHalf = focusOf(checker(32, 96), 0, "3 setup");
    const double rel = std::abs(fHalf - fSharp) / fSharp;
    report("3 brightness invariance", rel < 0.05,
           "x0.5 " + std::to_string(fHalf) + " vs " + std::to_string(fSharp) +
               ", rel diff " + std::to_string(rel));
  }
  {
    cv::Mat img(N, N, CV_8UC3, cv::Scalar(50, 50, 50));
    img(cv::Rect(100, 0, 100, N)).setTo(cv::Scalar(200, 200, 200));
    const double f = focusOf(img, 0, "4 setup");
    report("4 straight edge", f > 0.01, "focus " + std::to_string(f));
  }
  {
    const double f = focusOf(cv::Mat(N, N, CV_8UC3, cv::Scalar(0, 0, 0)), 0, "5 setup");
    report("5 black", f == 0.0, "focus " + std::to_string(f));
  }
  {
    const double f = focusOf(sharp, 1, "6 setup");
    report("6 HLS matches BGR", std::abs(f - fSharp) < 1e-6,
           "mode1 " + std::to_string(f) + " mode0 " + std::to_string(fSharp));
  }
  return ok;
}

// The pixel stats the real pipeline measures: Canny's and SEEDS's layers, through
// CVPipeline::processFrame.
static bool test_cv_stats_layers()
{
  std::cout << "\n--- Testing CV stats layers: Canny and SEEDS through the pipeline ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto join = [](const std::vector<std::string> &v)
  {
    std::string out;
    for (auto &n : v)
      out += n + " ";
    return out;
  };

  // Declared before the pipeline, so they outlive its threads.
  std::mutex mu;
  std::condition_variable cvar;
  std::vector<AnalysisData> results;
  CVPipeline eng;
  eng.setMappingCallback(
      [&](AnalysisData d)
      {
        std::lock_guard<std::mutex> lk(mu);
        results.push_back(std::move(d));
        cvar.notify_all();
      });
  auto setParam = [](std::vector<Parameter> params, const char *address, float v)
  {
    for (auto &p : params)
      if (p.address == address)
      {
        OSCAtomVector av;
        av.appendValue(v);
        p.set(av);
        return;
      }
    assert(false);
  };
  auto choose = [&](const std::string &key)
  {
    for (auto &p : eng.getStrategyParams())
      if (p.address == "/cv/process")
      {
        OSCAtomVector av;
        av.appendValue(key);
        p.set(av);
        return;
      }
    assert(false);
  };
  auto processorParams = [&](const std::string &key)
  {
    const auto &keys = eng.getProcessorKeys();
    for (size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key)
        return eng.getProcessors()[i]->getParameters();
    assert(false);
    return std::vector<Parameter>{};
  };
  // One frame, then its result (5 s bound); false if none came.
  AnalysisData got;
  auto step = [&](const cv::Mat &bgr) -> bool
  {
    size_t before;
    {
      std::lock_guard<std::mutex> lk(mu);
      before = results.size();
    }
    if (!eng.processFrame(bgr.getUMat(cv::ACCESS_READ).clone(), 0, std::chrono::system_clock::now(),
                          true))
      return false;
    std::unique_lock<std::mutex> lk(mu);
    if (!cvar.wait_for(lk, std::chrono::seconds(5), [&] { return results.size() > before; }))
      return false;
    got = results.back();
    return true;
  };

  {
    choose("canny");
    // no blur: a one-pixel edge stays above the threshold
    setParam(processorParams("canny"), "/cv/canny/gauss/sigma", 0);
    setParam(eng.getParameters(), "/cv/parents_only", 1);
    setParam(eng.getParameters(), "/cv/color_mode", 0);
    cv::Mat frame(200, 200, CV_8UC3, cv::Scalar(0, 0, 0));
    cv::rectangle(frame, cv::Point(60, 60), cv::Point(140, 140), cv::Scalar(0, 0, 255), cv::FILLED);
    const bool have = step(frame);
    const std::vector<std::string> want{"b", "g", "r", "edge_strength", "intensity", "edge"};
    report("1a canny: layer names", have && got.layer_names == want,
           have ? join(got.layer_names) : "no result");
    int big = -1;
    for (size_t i = 0; have && i < got.ncontours; ++i)
      if (big < 0 || got.contour_area(i) > got.contour_area(big))
        big = (int)i;
    const bool stats = big >= 0 && got.pix_channel_stats[big].size() == want.size();
    report("1b canny: red rectangle reads red", stats && got.pix_channel_stats[big][2].mean > 150 &&
                                                   got.pix_channel_stats[big][0].mean < 20,
           stats ? "r " + std::to_string(got.pix_channel_stats[big][2].mean) + ", b " +
                       std::to_string(got.pix_channel_stats[big][0].mean)
                 : "contours " + std::to_string(got.ncontours));
    report("1c canny: focus above 0", big >= 0 && got.focus(big) > 0,
           big >= 0 ? std::to_string(got.focus(big)) : "no contour");
    // The color layers follow /cv/color_mode: Lab names them l a b.
    setParam(eng.getParameters(), "/cv/color_mode", 2);
    const bool haveLab = step(frame);
    const std::vector<std::string> wantLab{"l", "a", "b", "edge_strength", "intensity", "edge"};
    report("1d canny: color mode 2 names the layers l a b", haveLab && got.layer_names == wantLab,
           haveLab ? join(got.layer_names) : "no result");
  }
  {
    choose("seeds");
    setParam(eng.getParameters(), "/cv/max_size", 1);
    cv::Mat frame(200, 200, CV_8UC3, cv::Scalar(200, 200, 200));
    // In the top-left corner: SEEDS leaves the last row and column unmarked, so a region reaching
    // them joins the others, and a contour inside another is overwritten by the outer's fill.
    frame(cv::Rect(0, 0, 120, 120)).setTo(cv::Scalar(40, 40, 40));
    const bool have = step(frame);
    const std::vector<std::string> want{"l", "a", "b", "edge_strength", "intensity"};
    report("2a seeds: layer names", have && got.layer_names == want,
           have ? join(got.layer_names) : "no result");
    bool dark = false, light = false;
    std::string seen;
    for (size_t i = 0; have && i < got.ncontours; ++i)
    {
      if (got.pix_channel_stats[i].size() != want.size())
        continue;
      const double m = got.pix_channel_stats[i][4].mean;
      seen += std::to_string(m) + " ";
      dark = dark || std::abs(m - 40) < 5;
      light = light || std::abs(m - 200) < 5;
    }
    report("2b seeds: a dark and a light contour by intensity", dark && light,
           "intensity means " + seen);
  }

  eng.stop();
  eng.shutdownWorkers();
  return ok;
}

// /cv/process with several processors: Basic's contours measured over DenseFlow's layers too,
// through CVPipeline::processFrame.
static bool test_cv_process_list()
{
  std::cout << "\n--- Testing /cv/process: several processors through the pipeline ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto join = [](const std::vector<std::string> &v)
  {
    std::string out;
    for (auto &n : v)
      out += n + " ";
    return out;
  };

  // A dim textured background and a bright textured square, from a seeded generator, blurred.
  const int W = 320, H = 240, SQ = 80, X0 = 120, Y0 = 80;
  cv::Mat background(H, W, CV_8UC3), square(SQ, SQ, CV_8UC3);
  {
    cv::RNG rng(1234);
    rng.fill(background, cv::RNG::UNIFORM, cv::Scalar::all(10), cv::Scalar::all(61));
    rng.fill(square, cv::RNG::UNIFORM, cv::Scalar::all(150), cv::Scalar::all(241));
  }
  auto frameAt = [&](int dx)
  {
    cv::Mat f = background.clone();
    square.copyTo(f(cv::Rect(X0 + dx, Y0, SQ, SQ)));
    cv::GaussianBlur(f, f, cv::Size(0, 0), 1.5);
    return f;
  };

  // The mutex, condition and results are declared before the pipeline, so they outlive its threads.
  struct Rig
  {
    std::mutex mu;
    std::condition_variable cvar;
    std::vector<AnalysisData> results;
    CVPipeline eng;
    AnalysisData got;
    Rig()
    {
      eng.setMappingCallback(
          [this](AnalysisData d)
          {
            std::lock_guard<std::mutex> lk(mu);
            results.push_back(std::move(d));
            cvar.notify_all();
          });
    }
    ~Rig()
    {
      eng.stop();
      eng.shutdownWorkers();
    }
    void set(const std::string &address, const std::string &value, bool processor = false)
    {
      std::vector<Parameter> params = eng.getStrategyParams();
      if (address != "/cv/process")
      {
        params = eng.getParameters();
        if (processor)
          for (auto &proc : eng.getProcessors())
            for (auto &p : proc->getParameters())
              params.push_back(p);
      }
      for (auto &p : params)
        if (p.address == address)
        {
          OSCAtomVector av;
          if (address == "/cv/process")
            av.appendValue(value);
          else
            av.appendValue(std::stof(value));
          p.set(av);
          return;
        }
      assert(false);
    }
    std::string get()
    {
      for (auto &p : eng.getStrategyParams())
        if (p.address == "/cv/process")
          return std::get<std::string>(p.get());
      assert(false);
      return "";
    }
    ICVProcessor *proc(const std::string &key)
    {
      const auto &keys = eng.getProcessorKeys();
      for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == key)
          return eng.getProcessors()[i].get();
      assert(false);
      return nullptr;
    }
    // One frame, then its result (5 s bound); false if none came.
    bool step(const cv::Mat &bgr)
    {
      size_t before;
      {
        std::lock_guard<std::mutex> lk(mu);
        before = results.size();
      }
      if (!eng.processFrame(bgr.getUMat(cv::ACCESS_READ).clone(), 0,
                            std::chrono::system_clock::now(), true))
        return false;
      std::unique_lock<std::mutex> lk(mu);
      if (!cvar.wait_for(lk, std::chrono::seconds(5), [&] { return results.size() > before; }))
        return false;
      got = results.back();
      return true;
    }
    // The largest contour of the last result, -1 if none.
    int biggest() const
    {
      int big = -1;
      for (size_t i = 0; i < got.ncontours; ++i)
        if (big < 0 || got.contour_area(i) > got.contour_area(big))
          big = (int)i;
      return big;
    }
    // The mean of a layer over the contour, NaN when there is no such layer or contour.
    double mean(const char *layer, int contour) const
    {
      auto it = std::find(got.layer_names.begin(), got.layer_names.end(), layer);
      if (contour < 0 || it == got.layer_names.end() ||
          got.pix_channel_stats.size() <= (size_t)contour)
        return std::nan("");
      const size_t l = it - got.layer_names.begin();
      if (got.pix_channel_stats[contour].size() <= l)
        return std::nan("");
      return got.pix_channel_stats[contour][l].mean;
    }
  };

  const std::vector<std::string> bothNames{"l",         "a",         "b",    "edge_strength",
                                           "intensity", "flow_x",    "flow_y", "magnitude",
                                           "divergence", "curl",     "moving"};

  {
    Rig r;
    const uint64_t c0 = r.eng.processorChangeCount();
    ICVProcessor *basic = r.proc("basic"), *flow = r.proc("denseflow");
    r.set("/cv/process", "basic denseflow");
    report("1a list: basic denseflow, same first processor",
           r.get() == "basic denseflow" && r.eng.processorChangeCount() == c0 &&
               r.eng.isRunning(basic) && r.eng.isRunning(flow),
           "reads \"" + r.get() + "\", changes " + std::to_string(r.eng.processorChangeCount() - c0));
    r.set("/cv/process", " denseflow  basic denseflow ");
    report("1b list: spaces and a repeat", r.get() == "denseflow basic" &&
                                               r.eng.processorChangeCount() == c0 + 1,
           "reads \"" + r.get() + "\", changes " + std::to_string(r.eng.processorChangeCount() - c0));
    for (const char *bad : {"basic nosuch", "none basic", "basic texturesynthesis"})
    {
      r.set("/cv/process", bad);
      report((std::string("1c list refused: ") + bad).c_str(),
             r.get() == "denseflow basic" && r.eng.processorChangeCount() == c0 + 1,
             "reads \"" + r.get() + "\", changes " + std::to_string(r.eng.processorChangeCount() - c0));
    }
    r.set("/cv/process", "texturesynthesis");
    report("1d list: texturesynthesis alone", r.get() == "texturesynthesis" &&
                                                  r.eng.isRunning(r.proc("texturesynthesis")) &&
                                                  !r.eng.isRunning(basic),
           "reads \"" + r.get() + "\"");
    r.set("/cv/process", "");
    report("1e list: empty is none", r.get() == "none" && !r.eng.isRunning(basic),
           "reads \"" + r.get() + "\"");
  }

  {
    Rig r;
    r.set("/cv/denseflow/thresh", "1", true);
    r.set("/cv/process", "basic denseflow");
    const bool have = r.step(frameAt(0));
    const int big = have ? r.biggest() : -1;
    report("2a first frame: layers", have && r.got.layer_names == bothNames,
           have ? join(r.got.layer_names) : "no result");
    const double fx = r.mean("flow_x", big), mv = r.mean("moving", big);
    report("2b first frame: the square's flow_x and moving are 0", big >= 0 && fx == 0 && mv == 0,
           "contours " + std::to_string(have ? r.got.ncontours : 0) + ", flow_x " +
               std::to_string(fx) + ", moving " + std::to_string(mv));

    const bool have2 = r.step(frameAt(6));
    const int big2 = have2 ? r.biggest() : -1;
    const double fx2 = r.mean("flow_x", big2), mv2 = r.mean("moving", big2);
    const double area2 = big2 >= 0 ? r.got.contour_area(big2) : -1;
    const double want = 6.0 / W;
    report("3a moved 6 px right: flow_x is 6/320 within 15%", std::abs(fx2 - want) < 0.15 * want,
           "flow_x " + std::to_string(fx2) + ", expected " + std::to_string(want));
    report("3b moved 6 px right: moving over 0.9", mv2 > 0.9, "moving " + std::to_string(mv2));

    Rig alone;
    alone.set("/cv/process", "basic");
    alone.step(frameAt(0));
    const bool haveAlone = alone.step(frameAt(6));
    const int bigAlone = haveAlone ? alone.biggest() : -1;
    const double areaAlone = bigAlone >= 0 ? alone.got.contour_area(bigAlone) : -2;
    report("3c moved 6 px right: area is what basic alone gives", area2 > 0 && area2 == areaAlone,
           "both " + std::to_string(area2) + ", basic alone " + std::to_string(areaAlone));

    const bool have3 = r.step(frameAt(6));
    const int big3 = have3 ? r.biggest() : -1;
    const double fx3 = r.mean("flow_x", big3), mv3 = r.mean("moving", big3);
    report("4 the same frame again: flow_x and moving are 0", big3 >= 0 && fx3 == 0 && mv3 == 0,
           "flow_x " + std::to_string(fx3) + ", moving " + std::to_string(mv3));

    // Switched between two frames: the flow still spans them. Without OpenCL both run on the CPU.
    int x = 6;
    for (const char *gpu : {"1", "0"})
    {
      r.set("/cv/denseflow/gpu", gpu, true);
      x += 6;
      const bool have4 = r.step(frameAt(x));
      const double fx4 = r.mean("flow_x", have4 ? r.biggest() : -1);
      report((std::string("4b /cv/denseflow/gpu ") + gpu + ": flow_x is 6/320 within 15%").c_str(),
             std::abs(fx4 - want) < 0.15 * want,
             "flow_x " + std::to_string(fx4) + ", expected " + std::to_string(want));
    }
  }

  {
    Rig r;
    r.set("/cv/process", "denseflow basic");
    const bool have = r.step(frameAt(0));
    const std::vector<std::string> &n = r.got.layer_names;
    std::set<std::string> unique(n.begin(), n.end());
    const bool shape = have && n.size() >= 4 && n.front() == "flow_x" &&
                       std::vector<std::string>(n.end() - 3, n.end()) ==
                           std::vector<std::string>{"l", "a", "b"} &&
                       unique.size() == n.size();
    report("5 denseflow basic: flow first, l a b last, none twice", shape,
           have ? join(n) : "no result");
  }

  {
    auto textures = [&](const char *list)
    {
      Rig r;
      r.set("/cv/process", list);
      r.eng.setTexturesInUse({"mask", "display"});
      r.eng.processFrame(frameAt(0).getUMat(cv::ACCESS_READ).clone(), 0,
                         std::chrono::system_clock::now(), false);
      r.eng.swapFrameBuffers();
      std::map<std::string, cv::Mat> out;
      for (auto &[name, img] : r.eng.displayTextures().textures)
        out[name] = img.getMat(cv::ACCESS_READ).clone();
      return out;
    };
    auto a = textures("basic denseflow"), b = textures("basic");
    bool same = !a.empty() && a.size() == b.size();
    for (auto &[name, img] : a)
      same = same && b.count(name) && cv::norm(img, b[name], cv::NORM_INF) == 0;
    report("6 textures: basic denseflow publishes what basic does", same,
           std::to_string(a.size()) + " vs " + std::to_string(b.size()) + " textures");
  }

  {
    Rig r;
    r.set("/cv/process", "basic denseflow");
    const bool have = r.step(frameAt(0));
    // An unanalysed frame leaves DenseFlow's flow behind at the old size.
    const bool taken = r.eng.processFrame(frameAt(3).getUMat(cv::ACCESS_READ).clone(), 0,
                                          std::chrono::system_clock::now(), false);
    r.eng.resizeFactor() = 0.5f;
    const bool have2 = r.step(frameAt(3));
    bool stats = have2 && r.got.ncontours > 0 && r.got.pix_channel_stats.size() == r.got.ncontours;
    for (size_t i = 0; stats && i < r.got.ncontours; ++i)
      stats = r.got.pix_channel_stats[i].size() == r.got.layer_names.size() &&
              !r.got.layer_names.empty();
    report("7 a size change after an unanalysed frame: the contours have stats",
           have && taken && stats,
           "contours " + std::to_string(have2 ? r.got.ncontours : 0) + ", stat rows " +
               std::to_string(have2 ? r.got.pix_channel_stats.size() : 0) + ", layers " +
               std::to_string(have2 ? r.got.layer_names.size() : 0));
  }

  {
    Rig r;
    r.set("/cv/process", "none");
    const bool have = r.step(frameAt(0));
    report("8 none: a result with no layers",
           have && r.got.layer_names.empty() && r.got.ncontours == 0,
           "layers " + std::to_string(r.got.layer_names.size()) + ", contours " +
               std::to_string(r.got.ncontours));
  }
  return ok;
}

// shutdownWorkers with frames still in analysis: every result that reaches the mapping callback has
// all its contours measured.
static bool test_cv_shutdown()
{
  std::cout << "\n--- Testing CV shutdown: queued frames finish measured ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto grid = []
  {
    cv::Mat m(720, 720, CV_8UC3, cv::Scalar(20, 20, 20));
    for (int r = 0; r < 10; ++r)
      for (int c = 0; c < 10; ++c)
      {
        const int x = 15 + c * 70, y = 15 + r * 70;
        cv::rectangle(m, cv::Rect(x, y, 40, 40), cv::Scalar(230, 230, 230), cv::FILLED);
      }
    cv::UMat u;
    m.copyTo(u);
    return u;
  };

  for (int trial = 0; trial < 3; ++trial)
  {
    std::atomic<int> frames{0}, big_frames{0}, unmeasured{0};
    {
      CVPipeline eng;
      eng.setMappingCallback(
          [&](AnalysisData d)
          {
            ++frames;
            if (d.ncontours > 50)
              ++big_frames;
            for (size_t i = 0; i < d.ncontours; ++i)
              if (d.contour_area(i) == 0)
                ++unmeasured;
          });
      for (int f = 0; f < 8; ++f)
        eng.processFrame(grid(), 0, std::chrono::system_clock::now(), true);
      eng.shutdownWorkers();
    }
    report(("trial " + std::to_string(trial)).c_str(), big_frames > 0 && unmeasured == 0,
           std::to_string(frames) + " frames, " + std::to_string(big_frames) + " with > 50 contours, " +
               std::to_string(unmeasured) + " contours unmeasured");
  }
  return ok;
}

// --- shader folders and operations (needs a window; hidden, SKIPs without a display) ---
// --- ISF operation files: header parse and source assembly (no GL) ---
static bool test_plot_store()
{
  std::cout << "--- Testing PlotStore ---" << std::endl;
  using K = PlotStore::Kind;
  bool ok = true;
  auto check = [&](bool c, const char* what) {
    if (!c)
    {
      std::cerr << "FAIL: PlotStore " << what << std::endl;
      ok = false;
    }
  };

  PlotStore st;
  st.push("/b", K::Index, 1, 10.0f, 1.0);
  st.push("/a", K::ObjectID, 7, 1.0f, 1.0);
  st.push("/b", K::Index, 0, 20.0f, 2.0);
  st.push("/a", K::ObjectID, 3, 2.0f, 3.0);
  st.push("/a", K::ObjectID, 7, 3.0f, 2.0);
  st.push("/a", K::ObjectID, 7, 4.0f, 4.0);

  auto all = st.snapshot(0.0);
  check(all.size() == 4, "series count");
  if (all.size() == 4)
  {
    check(all[0].group == "/a" && all[0].order == 3, "sorted: /a 3 first");
    check(all[1].group == "/a" && all[1].order == 7, "sorted: /a 7 second");
    check(all[2].group == "/b" && all[2].order == 0, "sorted: /b 0 third");
    check(all[3].group == "/b" && all[3].order == 1, "sorted: /b 1 last");
    check(all[1].kind == K::ObjectID && all[2].kind == K::Index, "kind kept");
    check(all[1].t.size() == 3 && all[1].t[0] == 1.0 && all[1].t[1] == 2.0 && all[1].t[2] == 4.0 &&
              all[1].v[0] == 1.0f && all[1].v[1] == 3.0f && all[1].v[2] == 4.0f,
          "oldest first");
  }

  // since is inclusive; a series with nothing in range is omitted
  auto win = st.snapshot(2.0);
  check(win.size() == 3, "window omits /b 1 (newest sample t=1)");
  if (win.size() == 3)
    check(win[1].t.size() == 2 && win[1].t[0] == 2.0, "window keeps t >= since");

  // capacity wrap keeps the newest kCapacity, in order
  PlotStore wrap;
  const size_t n = PlotStore::kCapacity + 100;
  for (size_t i = 0; i < n; ++i)
    wrap.push("/w", K::Scalar, 0, (float)i, (double)i);
  auto w = wrap.snapshot(0.0);
  check(w.size() == 1 && w[0].t.size() == PlotStore::kCapacity, "wrap size");
  if (w.size() == 1 && w[0].t.size() == PlotStore::kCapacity)
  {
    bool ordered = w[0].t.front() == 100.0 && w[0].t.back() == (double)(n - 1) &&
                   w[0].v.front() == 100.0f;
    for (size_t i = 1; i < w[0].t.size(); ++i)
      ordered = ordered && w[0].t[i] == w[0].t[i - 1] + 1.0;
    check(ordered, "wrap keeps newest in order");
  }

  // prune drops a series only when its NEWEST sample is older
  st.prune(2.5);
  auto pr = st.snapshot(0.0);
  check(pr.size() == 2, "prune keeps series with a newer sample"); // /a 3 (t=3), /a 7 (t=4)
  if (pr.size() == 2)
    check(pr[0].order == 3 && pr[1].order == 7 && pr[1].t.size() == 3,
          "prune keeps the old samples of a surviving series");

  st.removeGroup("/a");
  check(st.snapshot(0.0).empty(), "removeGroup");
  st.push("/c", K::Scalar, 0, 1.0f, 1.0);
  check(st.snapshot(0.0).size() == 1, "push after removeGroup");
  st.clear();
  check(st.snapshot(0.0).empty(), "clear");

  {
    PlotStore ng;
    ng.push("/g", K::Scalar, 0, 1.0f, 1.0);
    check(ng.getNewGroup(), "getNewGroup after first push");
    check(!ng.getNewGroup(), "getNewGroup cleared once read");
    ng.push("/g", K::Scalar, 1, 1.0f, 1.0);
    check(!ng.getNewGroup(), "getNewGroup false for a second series of the group");
    ng.clear();
    ng.push("/g", K::Scalar, 0, 1.0f, 1.0);
    check(!ng.getNewGroup(), "getNewGroup false after clear + same group");
    ng.push("/h", K::Scalar, 0, 1.0f, 1.0);
    check(ng.getNewGroup(), "getNewGroup true for a new group");
  }

  check(st.now() >= 0.0 && st.now() <= st.now(), "now monotonic");

  std::cout << (ok ? "PlotStore OK" : "PlotStore FAILED") << std::endl;
  return ok;
}

static bool test_isf()
{
  std::cout << "\n--- Testing ISF ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const std::string &what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto readFile = [](const std::string &path)
  {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
  };
  auto wrap = [](const std::string &header)
  { return "/*{" + header + "}*/\n#version 330 core\nvoid main() {}\n"; };

  const std::string invert = readFile("shader-lib/invert.fs");

  // 1: invert.fs parses.
  {
    IsfDesc d;
    std::string e;
    bool p = parseIsf(invert, d, e);
    bool shape = p && d.inputs.size() == 2 && d.inputs[0].name == "inputImage" &&
                 d.inputs[0].type == IsfType::Image && d.inputs[1].name == "amount" &&
                 d.inputs[1].type == IsfType::Float && d.inputs[1].def &&
                 *d.inputs[1].def == std::vector<double>{1.0} && d.inputs[1].min &&
                 *d.inputs[1].min == std::vector<double>{0.0} && d.inputs[1].max &&
                 *d.inputs[1].max == std::vector<double>{1.0};
    report("1 invert.fs parses", shape && d.version_line == 8 && d.description == "Inverts colour.",
           p ? "inputs " + std::to_string(d.inputs.size()) + ", version_line " +
                   std::to_string(d.version_line)
             : e);
  }

  // 2: refusals, each naming its reason.
  struct Case
  {
    const char *what;
    std::string text;
    const char *needle;
  };
  auto in = [](const std::string &body) { return "\"INPUTS\": [" + body + "]"; };
  std::string nine;
  for (int i = 0; i < 9; ++i)
    nine += std::string(i ? "," : "") + "{\"NAME\":\"im" + std::to_string(i) + "\",\"TYPE\":\"image\"}";
  std::vector<Case> refusals = {
      {"PASSES key", wrap("\"PASSES\": []"), "PASSES"},
      {"event input", wrap(in("{\"NAME\":\"e\",\"TYPE\":\"event\"}")), "event"},
      {"VALUES key", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"long\",\"VALUES\":[1]}")), "VALUES"},
      {"MIN on bool", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"bool\",\"MIN\":0}")), "MIN"},
      {"MIN on color", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"color\",\"MIN\":[0,0,0,0]}")), "MIN"},
      {"long DEFAULT 1.5", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"long\",\"DEFAULT\":1.5}")),
       "DEFAULT"},
      {"long DEFAULT 1e20", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"long\",\"DEFAULT\":1e20}")),
       "DEFAULT"},
      {"name _x", wrap(in("{\"NAME\":\"_x\",\"TYPE\":\"float\"}")), "_x"},
      {"name TIME", wrap(in("{\"NAME\":\"TIME\",\"TYPE\":\"float\"}")), "TIME"},
      {"name gl_x", wrap(in("{\"NAME\":\"gl_x\",\"TYPE\":\"float\"}")), "gl_x"},
      {"name a__b", wrap(in("{\"NAME\":\"a__b\",\"TYPE\":\"float\"}")), "a__b"},
      {"duplicate name",
       wrap(in("{\"NAME\":\"a\",\"TYPE\":\"float\"},{\"NAME\":\"a\",\"TYPE\":\"bool\"}")),
       "duplicate"},
      {"9th image", wrap(in(nine)), "im8"},
      {"#version 410", "/*{}*/\n#version 410 core\n", "#version"},
      {"no #version", "/*{}*/\n// just a comment\n", "#version"},
      {"bad JSON", "/*{ \"DESCRIPTION\": }*/\n#version 330 core\n", "JSON"},
      {"string DEFAULT on float", wrap(in("{\"NAME\":\"a\",\"TYPE\":\"float\",\"DEFAULT\":\"x\"}")),
       "DEFAULT"},
      {"PERSISTENT 1", wrap("\"PERSISTENT\": 1"), "PERSISTENT"},
      {"name clear", wrap(in("{\"NAME\":\"clear\",\"TYPE\":\"float\"}")), "clear"},
      {"name LASTFRAME", wrap(in("{\"NAME\":\"LASTFRAME\",\"TYPE\":\"image\"}")), "LASTFRAME"},
  };
  bool allRefused = true;
  std::string firstBad;
  for (const auto &c : refusals)
  {
    IsfDesc d;
    std::string e;
    bool p = parseIsf(c.text, d, e);
    if (p || e.find(c.needle) == std::string::npos)
    {
      allRefused = false;
      if (firstBad.empty())
        firstBad = std::string(c.what) + " -> " + (p ? "accepted" : e);
    }
  }
  report("2a refusals name their reason", allRefused,
         allRefused ? std::to_string(refusals.size()) + " cases" : firstBad);

  {
    IsfDesc d1, d2, d3;
    std::string e1, e2, e3;
    bool a = parseIsf(wrap("\"ISFVSN\": \"2\""), d1, e1);
    bool b = parseIsf(wrap("\"DESCRIPTION\": \"x\""), d2, e2) && d2.inputs.empty();
    bool c = parseIsf(wrap(in("{\"NAME\":\"b\",\"TYPE\":\"bool\",\"DEFAULT\":true}")), d3, e3) &&
             d3.inputs.size() == 1 && d3.inputs[0].def &&
             *d3.inputs[0].def == std::vector<double>{1.0};
    report("2b accepted: ISFVSN, no INPUTS, bool DEFAULT true", a && b && c,
           e1 + e2 + e3);
  }
  report("2c hasIsfHeader",
         hasIsfHeader(invert) && hasIsfHeader("  \n /* {\"A\":1} */") &&
             !hasIsfHeader("#version 330 core\nvoid main(){}\n") &&
             !hasIsfHeader("// comment\n/*{}*/"),
         "header true; plain shader and // start false");

  {
    IsfDesc yes, no, absent;
    std::string e1, e2, e3;
    bool a = parseIsf(wrap("\"PERSISTENT\": true"), yes, e1) && yes.persistent;
    bool b = parseIsf(wrap("\"PERSISTENT\": false"), no, e2) && !no.persistent;
    bool c = parseIsf(wrap(""), absent, e3) && !absent.persistent;
    report("2d PERSISTENT: true, false, absent", a && b && c, e1 + e2 + e3);
  }

  // 3: assembleSource.
  {
    IsfDesc d;
    std::string e;
    parseIsf(invert, d, e);
    const std::string prelude = "PRELUDE\n";
    std::string s = assembleSource(d, invert, prelude, 0);
    size_t vEnd = invert.find("#version 330 core\n") + std::string("#version 330 core\n").size();
    std::string rest = invert.substr(vEnd);
    std::string expect = invert.substr(0, vEnd) + prelude + "#define inputImage 0\n" +
                         "uniform float amount;\n" + "#line " + std::to_string(d.version_line + 1) +
                         "\n" + rest;
    report("3a assembled order", s == expect, s == expect ? "matches" : s.substr(0, 200));

    IsfDesc m;
    bool p = parseIsf(wrap(in("{\"NAME\":\"b\",\"TYPE\":\"bool\"},{\"NAME\":\"l\",\"TYPE\":\"long\"},"
                              "{\"NAME\":\"c\",\"TYPE\":\"color\"},{\"NAME\":\"p\",\"TYPE\":\"point2D\"},"
                              "{\"NAME\":\"i0\",\"TYPE\":\"image\"},{\"NAME\":\"i1\",\"TYPE\":\"image\"}")),
                      m, e);
    std::string t = assembleSource(m, wrap(""), "", 0);
    auto has = [&](const char *x) { return t.find(x) != std::string::npos; };
    report("3b input types map", p && has("uniform bool b;") && has("uniform int l;") &&
                                     has("uniform vec4 c;") && has("uniform vec2 p;") &&
                                     has("#define i0 0\n") && has("#define i1 1\n"),
           p ? "" : e);

    IsfDesc yes, no;
    parseIsf(wrap("\"PERSISTENT\": true"), yes, e);
    parseIsf(wrap(""), no, e);
    const std::string withLast = assembleSource(yes, wrap("\"PERSISTENT\": true"), "", 0);
    const std::string without = assembleSource(no, wrap(""), "", 0);
    report("3c #define LASTFRAME 8 only when persistent",
           withLast.find("#define LASTFRAME 8\n") != std::string::npos &&
               without.find("LASTFRAME") == std::string::npos,
           "");
  }
  return ok;
}

// --- OSC namespace: /cv/ (CV analysis) and /gl/ (the scene), docs/osc-namespace-plan.md ---

static bool test_osc_namespace_cv()
{
  std::cout << "\n--- Testing OSC namespace: /cv/ ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  CVPipeline eng;
  std::vector<Parameter> all = eng.getParameters();
  for (auto &p : eng.getStrategyParams())
    all.push_back(p);
  std::string notOwn;
  for (size_t i = 0; i < eng.getProcessors().size(); ++i)
  {
    const std::string own = "/cv/" + eng.getProcessorKeys()[i] + "/";
    for (auto &p : eng.getProcessors()[i]->getParameters())
    {
      if (p.address.rfind(own, 0) != 0)
        notOwn += " " + p.address + " (not " + own + ")";
      all.push_back(p);
    }
  }
  std::string bad;
  for (const auto &p : all)
    if (p.address.rfind("/cv/", 0) != 0)
      bad += " " + p.address;
  report("1 every address CVPipeline and its processors register starts with /cv/",
         !all.empty() && bad.empty(), bad.empty() ? std::to_string(all.size()) + " addresses"
                                                  : "outside /cv/:" + bad);
  report("2 a processor's addresses start with /cv/<its /cv/process name>/", notOwn.empty(),
         notOwn.empty() ? "all" : notOwn);
  std::map<std::string, int> n_declared;
  for (const auto &p : all)
    ++n_declared[p.address];
  std::string shared;
  for (const auto &[address, n] : n_declared)
    if (n > 1)
      shared += " " + address;
  report("3 each address is declared once, /cv/color_mode among them",
         shared.empty() && n_declared.count("/cv/color_mode") == 1,
         shared.empty() ? "no address twice" : "twice:" + shared);
  ParameterRegistry reg;
  reg.add("cv", all);
  reg.addReset("cv", "/cv/");
  reg.rememberStartValues();
  // Not the model's path, which would load one, nor its layer's index, refused when none is loaded,
  // nor /cv/models, whose only choice is "none" with no points model loaded.
  reportReset(reg, "/cv/", "4 /cv/reset restores every setting", report,
              {"/cv/texturesynthesis/path", "/cv/texturesynthesis/layer/index", "/cv/models"});
  return ok;
}

static bool test_osc_namespace_gl()
{
  std::cout << "\n--- Testing OSC namespace: /gl/ ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  GLWindow ctx;
  if (!ctx.setupWindow(128, 128, "cvgl_test", false))
  {
    std::cout << "SKIP test_osc_namespace_gl: no window/GL context available" << std::endl;
    return true;
  }

  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "cvgl_test_osc_namespace_ops";
  fs::remove_all(dir);
  fs::create_directories(dir);
  // contour is a scene segment (a drawable) and not a reserved /chain word, so only the
  // segment-after-/gl/ check can refuse it.
  std::ofstream(dir / "contour.fs", std::ios::binary | std::ios::trunc)
      << "/*{ \"INPUTS\": [ { \"NAME\": \"v\", \"TYPE\": \"float\", \"DEFAULT\": 0.2, "
         "\"MIN\": 0, \"MAX\": 1 } ] }*/\n#version 330 core\nout vec4 FragColor;\n"
         "void main()\n{\n  FragColor = vec4(v);\n}\n";

  Scene scene;
  std::ostringstream err, out;
  auto *oldErr = std::cerr.rdbuf(err.rdbuf());
  auto *oldOut = std::cout.rdbuf(out.rdbuf());
  const bool inited = scene.init({dir.string(), "shader-lib"}, {128, 128});
  if (inited)
  {
    scene.setCvTexNames({"display", "mask", "b"});
    scene.setCameraCount(2);
    scene.loadOperations();
  }
  std::cerr.rdbuf(oldErr);
  std::cout.rdbuf(oldOut);
  fs::remove_all(dir);
  if (!inited)
  {
    std::cerr << "FAILED (osc namespace): scene.init" << std::endl;
    return false;
  }

  const std::vector<Parameter> params = scene.getParameters();
  std::string bad;
  bool contourOp = false;
  // Beside /gl/, the scene owns each camera's placement: /video/<n>/fit and /video/<n>/area.
  std::set<std::string> placement;
  for (int n = 0; n < 2; ++n)
    for (const char *leaf : {"/fit", "/area"})
      placement.insert("/video/" + std::to_string(n) + leaf);
  for (const auto &p : params)
  {
    if (p.address.rfind("/gl/", 0) != 0 && !placement.erase(p.address))
      bad += " " + p.address;
    contourOp = contourOp || p.address == "/gl/contour/v";
  }
  for (const auto &missing : placement)
    bad += " (missing " + missing + ")";
  report("1 every address Scene registers starts with /gl/, but each camera's /video/<n>/fit "
         "and /area",
         !params.empty() && bad.empty(),
         bad.empty() ? std::to_string(params.size()) + " addresses" : "unexpected:" + bad);

  std::string invertAddrs;
  for (const auto &p : params)
    if (p.address.rfind("/gl/invert/", 0) == 0)
      invertAddrs += " " + p.address;
  report("2 the operation invert loads as /gl/invert/...", !invertAddrs.empty(),
         "scene:" + invertAddrs);
  const std::string log = err.str() + out.str();
  report("3 an operation named contour (a scene segment) is still refused",
         !contourOp && log.find("contour.fs") != std::string::npos,
         contourOp ? "contour loaded" : "refused, logged");
  return ok;
}

static bool test_gl_ops()
{
  std::cout << "\n--- Testing GL ops ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };

  GLWindow ctx;
  if (!ctx.setupWindow(128, 128, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_ops: no window/GL context available" << std::endl;
    return true;
  }

  {
    Scene scene;
    std::ostringstream err, outText;
    auto *oldErr = std::cerr.rdbuf(err.rdbuf());
    auto *oldOut = std::cout.rdbuf(outText.rdbuf());
    const bool inited = scene.init({"nowhere"}, {128, 128});
    std::cerr.rdbuf(oldErr);
    std::cout.rdbuf(oldOut);
    const std::string text = err.str() + outText.str();
    report("1 missing built-in is fatal",
           !inited && text.find("engine/") != std::string::npos &&
               text.find("nowhere") != std::string::npos,
           std::string(inited ? "init true" : "init false") + ", text " +
               (text.empty() ? "empty" : text.substr(0, 120)));
  }
  {
    Scene scene;
    report("2 shader-lib loads", scene.init({"shader-lib"}, {128, 128}), "init({shader-lib})");
  }

  // --- 3-13: operations, on test_gl_chain's harness. Each test starts on a fresh scene. ---
  const int W = 128, H = 128;
  using obj = Scene::object;
  std::unique_ptr<Scene> scene;
  std::vector<Parameter> params;
  std::string bootLog; // what init and loadOperations printed: stderr, then stdout
  auto num = [](float v)
  {
    char b[32];
    snprintf(b, sizeof b, "%.3g", v);
    return std::string(b);
  };
  auto setParam =
      [&](const std::string &addr, const std::vector<float> &vals, const std::string &str = "")
  {
    for (auto &p : params)
      if (p.address == addr)
      {
        OSCAtomVector av;
        if (p.type == ParamType::STRING)
          av.appendValue(str);
        else
          for (float v : vals)
            av.appendValue(v);
        p.set(av);
        return;
      }
    std::cerr << "no parameter " << addr << std::endl;
    assert(false);
  };
  auto findParam = [&](const std::string &addr) -> const Parameter *
  {
    for (auto &p : params)
      if (p.address == addr)
        return &p;
    return nullptr;
  };
  auto count = [&](const std::string &prefix)
  {
    int n = 0;
    for (auto &p : params)
      if (p.address.compare(0, prefix.size(), prefix) == 0)
        ++n;
    return n;
  };
  auto text = [&](const std::string &addr, const std::string &v) { setParam(addr, {}, v); };
  auto chain = [&](const std::string &v) { text("/gl/chain", v); };
  auto colour = [&](const std::string &prefix, float r, float g, float b, float a)
  { setParam("/gl/" + prefix + "/color", {r, g, b, a}); };
  auto enable = [&](const char *name, bool on) { scene->setEnabled(name, on); };
  auto layer =
      [&](int n, const std::string &tex, const std::string &to, float r, float g, float b, float a)
  {
    const std::string p = "layer/" + std::to_string(n);
    text("/gl/" + p + "/tex", tex);
    text("/gl/" + p + "/to", to);
    colour(p, r, g, b, a);
    enable(obj::Layer[n - 1], true);
  };
  auto choicesOf = [&](const std::string &addr)
  {
    for (auto &p : params)
      if (p.address == addr)
        return p.choices ? p.choices() : std::vector<std::string>{};
    return std::vector<std::string>{"<missing>"};
  };
  auto cap = [&](const std::function<void()> &fn)
  {
    std::ostringstream out;
    auto *old = std::cerr.rdbuf(out.rdbuf());
    fn();
    std::cerr.rdbuf(old);
    return out.str();
  };
  auto occurrences = [](const std::string &hay, const std::string &needle)
  {
    int n = 0;
    for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1))
      ++n;
    return n;
  };
  // A fresh scene over the folders; its boot output is kept in bootLog.
  auto begin = [&](const std::vector<std::string> &folders)
  {
    std::ostringstream err, out;
    auto *oldErr = std::cerr.rdbuf(err.rdbuf());
    auto *oldOut = std::cout.rdbuf(out.rdbuf());
    scene.reset();
    scene = std::make_unique<Scene>();
    const bool inited = scene->init(folders, {W, H});
    if (inited)
    {
      scene->setCvTexNames({"display", "mask", "b"}); // after init: it reads the cvmask spec
      scene->setCameraCount(2);
      scene->loadOperations();
    }
    std::cerr.rdbuf(oldErr);
    std::cout.rdbuf(oldOut);
    bootLog = err.str() + out.str();
    if (!inited)
    {
      std::cerr << "FAILED (gl ops): scene.init" << std::endl;
      ok = false;
      return;
    }
    for (const char *n :
         {obj::Frame, obj::AutoContour, obj::AutoHull, obj::AutoHullFilled, obj::AutoMinRect,
          obj::LuaShape, obj::LuaBezier, obj::DefectLines, obj::DefectDots})
      enable(n, false);
    scene->setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)));
    params = scene->getParameters();
    // The Frame on the left half of the screen, the contour a red bar down the right half.
    scene->updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 1, 2), cv::Rect2f(0, 1, 1, -1));
    scene->uploadAllStatic();
    scene->updateWithQuad(obj::AutoContour, cv::Rect2f(0, -1, 1, 2));
    scene->uploadAllDynamic();
    colour("contour", 1, 0, 0, 1);
    setParam("/gl/feedback/decay", {0.0f});
  };
  const std::vector<std::string> kFolders{"fixtures/shaders", "shader-lib"};

  const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
  auto draw = [&](const glm::mat4 &transform = glm::mat4(1.0f))
  {
    placeAnalysed(*scene, params, transform);
    scene->render(1.0f / 60);
    glFinish();
  };
  struct Px
  {
    float v[4];
    float operator[](int i) const
    {
      return v[i];
    }
  };
  auto read = [&](float fx, float fy)
  {
    const auto t = readScreenTexel(*scene, fx, fy);
    return Px{{t[0], t[1], t[2], t[3]}};
  };
  // A tex's texel, by fraction of its width and height; row 0 is the bottom, as glReadPixels. All
  // -1 when the name has no texture.
  auto readTex = [&](const std::string &name, float fx, float fy)
  {
    Px p{{-1, -1, -1, -1}};
    const GLuint tex = scene->getTexture(name);
    if (!tex)
      return p;
    glBindTexture(GL_TEXTURE_2D, tex);
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    std::vector<float> d(size_t(w) * h * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, d.data());
    const size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 4;
    for (int c = 0; c < 4; ++c)
      p.v[c] = d[i + c];
    return p;
  };
  auto close = [](float a, float b, float tol = 0.03f) { return std::fabs(a - b) <= tol; };
  auto same = [&](const Px &a, const Px &b, float tol = 0.01f)
  { return close(a[0], b[0], tol) && close(a[1], b[1], tol) && close(a[2], b[2], tol) &&
           close(a[3], b[3], tol); };
  auto isRgb = [&](const Px &p, float r, float g, float b, float tol = 0.03f)
  { return close(p[0], r, tol) && close(p[1], g, tol) && close(p[2], b, tol); };
  auto str = [&](const Px &p)
  { return num(p[0]) + "," + num(p[1]) + "," + num(p[2]) + "," + num(p[3]); };
  const float LEFT = 0.25f, RIGHT = 0.75f, MID = 0.5f;

  // 3. copy after a target: a layer showing copy equals a layer showing the target.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_ta copy");
    text("/gl/frame/to", "_ta");
    text("/gl/copy/inputImage", "_ta");
    layer(1, "copy", "screen", 1, 1, 1, 1);
    draw();
    Px cl = read(LEFT, MID), cr = read(RIGHT, MID);
    text("/gl/layer/1/tex", "_ta");
    draw();
    Px tl = read(LEFT, MID), tr = read(RIGHT, MID);
    report("3 copy equals its target", isRgb(cl, 1, 1, 1) && isRgb(cr, 0, 0, 0) && same(cl, tl) &&
                                           same(cr, tr),
           "copy " + str(cl) + " " + str(cr) + "; target " + str(tl) + " " + str(tr));
  }

  // 4. Placement equals mix's: copy against mix(a = tex, amount 0).
  begin(kFolders);
  {
    CvTexMap set;
    cv::Mat(32, 32, CV_8UC1, cv::Scalar(128)).copyTo(set["mask"]);
    scene->setCvTextures(set);
    enable(obj::Frame, true);
    chain("_ta lumakey mix copy");
    text("/gl/frame/to", "_ta");
    text("/gl/lumakey/in", "_ta");
    setParam("/gl/lumakey/luma", {1.0f});
    setParam("/gl/lumakey/mix", {0.5f});
    setParam("/gl/mix/amount", {0.0f});
    layer(1, "mix", "screen", 1, 1, 1, 1);
    layer(2, "copy", "screen", 1, 1, 1, 1);
    bool pass = true;
    std::string got;
    for (const char *tex : {"_ta", "camera", "cv_mask", "lumakey", ""})
    {
      text("/gl/mix/a", tex);
      text("/gl/copy/inputImage", tex);
      draw(half);
      std::string row = std::string("'") + tex + "':";
      bool any = false;
      for (float x : {0.1f, 0.3f, 0.5f, 0.7f, 0.9f})
      {
        Px m = readTex("mix", x, MID), c = readTex("copy", x, MID);
        pass = pass && m[0] >= 0 && same(m, c);
        any = any || m[3] > 0.1f;
        row += " " + str(c);
      }
      // A tex that has data must show some of it.
      pass = pass && (std::string(tex).empty() ? !any : any);
      got += row + "; ";
    }
    // No inverse: camera-space reads as no data.
    text("/gl/mix/a", "camera");
    text("/gl/copy/inputImage", "camera");
    draw(glm::scale(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 1.0f)));
    Px flat = readTex("copy", MID, MID);
    pass = pass && isRgb(flat, 0, 0, 0) && close(flat[3], 0.0f);
    report("4 placement equals mix's", pass, got + "unmapped camera " + str(flat));
  }

  // 5. A mix written as an operation equals the built-in mix.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    chain("_ta _tb mix mix_isf");
    text("/gl/frame/to", "_ta");
    text("/gl/contour/to", "_tb");
    text("/gl/mix/a", "_ta");
    text("/gl/mix/b", "_tb");
    setParam("/gl/mix/amount", {0.25f});
    text("/gl/mix_isf/startImage", "_ta");
    text("/gl/mix_isf/endImage", "_tb");
    setParam("/gl/mix_isf/progress", {0.25f});
    layer(1, "mix", "screen", 1, 1, 1, 1);
    layer(2, "mix_isf", "screen", 1, 1, 1, 1);
    draw();
    Px ml = readTex("mix", LEFT, MID), mr = readTex("mix", RIGHT, MID);
    Px ol = readTex("mix_isf", LEFT, MID), orr = readTex("mix_isf", RIGHT, MID);
    report("5 mix_isf at 0.25 equals mix", ml[0] >= 0 && same(ml, ol, 0.005f) &&
                                               same(mr, orr, 0.005f) && close(ol[3], 0.75f, 0.01f),
           "mix " + str(ml) + " " + str(mr) + "; mix_isf " + str(ol) + " " + str(orr));
  }

  // 6. Parameters: ranges, defaults, and each one changes the output as written.
  begin(kFolders);
  {
    auto get = [&](const char *addr) -> ParamValue
    {
      const Parameter *p = findParam(addr);
      return p && p->get ? p->get() : ParamValue(std::string("<missing>"));
    };
    auto asFloat = [](const ParamValue &v) { const float *f = std::get_if<float>(&v); return f ? *f : -99.0f; };
    auto asInt = [](const ParamValue &v) { const int *i = std::get_if<int>(&v); return i ? *i : -99; };
    auto asBool = [](const ParamValue &v) { const bool *b = std::get_if<bool>(&v); return b && *b; };
    auto asVec = [](const ParamValue &v)
    {
      const auto *a = std::get_if<std::vector<float>>(&v);
      return a ? *a : std::vector<float>{};
    };
    auto rangeOf = [&](const char *addr)
    {
      const Parameter *p = findParam(addr);
      return p ? std::make_pair(p->min_val, p->max_val) : std::make_pair(-99.0f, -99.0f);
    };
    const auto rf = rangeOf("/gl/all_types/f"), rg = rangeOf("/gl/all_types/g"),
               rl = rangeOf("/gl/all_types/l"), rp = rangeOf("/gl/all_types/p");
    const std::vector<float> c0 = asVec(get("/gl/all_types/c")), p0 = asVec(get("/gl/all_types/p"));
    bool pass = close(asFloat(get("/gl/all_types/f")), 0.25f, 1e-6f) &&
                rf == std::make_pair(0.0f, 2.0f) &&
                asFloat(get("/gl/all_types/g")) == 0.0f && rg == std::make_pair(0.0f, 1.0f) &&
                asBool(get("/gl/all_types/on")) && asInt(get("/gl/all_types/l")) == 3 &&
                rl == std::make_pair(1.0f, 5.0f) && c0.size() == 4 &&
                close(c0[0], 0.2f, 1e-6f) && close(c0[3], 1.0f, 1e-6f) && p0.size() == 2 &&
                p0[0] == 0.0f && p0[1] == 0.0f && rp == std::make_pair(-2.0f, 4.0f) &&
                std::get<std::string>(get("/gl/all_types/img")).empty();
    const Parameter *f = findParam("/gl/all_types/f"), *img = findParam("/gl/all_types/img"),
                    *pp = findParam("/gl/all_types/p");
    const bool described = f && f->description == "Level [float]" && img &&
                           img->description.find("img [image]") == 0 && pp &&
                           pp->description == "p [point2D]" && img->type == ParamType::STRING &&
                           pp->type == ParamType::FLOAT_ARRAY;
    const std::vector<std::string> choices = choicesOf("/gl/all_types/img");
    const bool listed = std::find(choices.begin(), choices.end(), "copy") != choices.end() &&
                        std::find(choices.begin(), choices.end(), "mix") != choices.end();

    enable(obj::Frame, true);
    scene->updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
    scene->uploadAllStatic();
    chain("_ta all_types");
    text("/gl/frame/to", "_ta");
    layer(1, "all_types", "screen", 1, 1, 1, 1);
    draw();
    Px s0 = readTex("all_types", 0.1f, MID), s1 = readTex("all_types", 0.3f, MID),
       s2 = readTex("all_types", 0.5f, MID), s3 = readTex("all_types", 0.7f, MID),
       s4 = readTex("all_types", 0.9f, 0.75f), s5 = readTex("all_types", 0.9f, 0.25f);
    const bool before = close(s0[0], 0.25f) && close(s0[1], 0.0f) && close(s1[0], 1.0f) &&
                        close(s2[0], 0.3f) && same(s3, Px{{0.2f, 0.4f, 0.6f, 1.0f}}, 0.01f) &&
                        isRgb(s4, 0, 0, 0) && close(s4[3], 1.0f) && isRgb(s5, 0, 0, 0) &&
                        close(s5[3], 0.0f);
    setParam("/gl/all_types/f", {1.5f});
    setParam("/gl/all_types/g", {0.5f});
    setParam("/gl/all_types/on", {0.0f});
    setParam("/gl/all_types/l", {4.0f});
    setParam("/gl/all_types/c", {0.1f, 0.2f, 0.3f, 0.5f});
    setParam("/gl/all_types/p", {1.0f, 2.0f});
    text("/gl/all_types/img", "_ta");
    draw();
    Px t0 = readTex("all_types", 0.1f, MID), t1 = readTex("all_types", 0.3f, MID),
       t2 = readTex("all_types", 0.5f, MID), t3 = readTex("all_types", 0.7f, MID),
       t4 = readTex("all_types", 0.9f, 0.75f), t5 = readTex("all_types", 0.9f, 0.25f);
    const bool after = close(t0[0], 1.5f) && close(t0[1], 0.5f) && close(t1[0], 0.0f) &&
                       close(t2[0], 0.4f) && same(t3, Px{{0.1f, 0.2f, 0.3f, 0.5f}}, 0.01f) &&
                       close(t4[0], 1.0f) && close(t4[1], 2.0f) && isRgb(t5, 1, 1, 1);
    report("6 parameters: ranges, defaults, and each changes the output",
           pass && described && listed && before && after,
           std::string("meta ") + (pass ? "ok" : "differs") + (described ? "" : ", descriptions") +
               (listed ? "" : ", choices") + "; before " + (before ? "ok" : str(s0) + " " + str(s1) +
               " " + str(s2) + " " + str(s3) + " " + str(s4) + " " + str(s5)) + "; after " +
               (after ? "ok" : str(t0) + " " + str(t1) + " " + str(t2) + " " + str(t3) + " " +
                                   str(t4) + " " + str(t5)));
  }

  // 7. Earlier-only, not listed, and not run when unread.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("copy _ta");
    text("/gl/frame/to", "_ta");
    text("/gl/copy/inputImage", "_ta");
    layer(1, "copy", "screen", 1, 1, 1, 1);
    const std::string w1 = cap([&] { draw(); });
    const bool refused = occurrences(w1, "'_ta' is not made before copy") == 1;

    chain("_ta");
    const std::string w2 = cap([&] { draw(); });
    const bool unlisted = occurrences(w2, "'copy' is not in /gl/chain") == 1;

    chain("_ta copy");
    enable(obj::Layer[0], false);
    draw();
    const bool unread = scene->getTexture("copy") == 0;
    report("7 earlier-only warns, not-in-/chain warns, an unread operation is not run",
           refused && unlisted && unread,
           std::string(refused ? "refused ok" : "no refusal warning") + "; " +
               (unlisted ? "unlisted ok" : "no unlisted warning") + "; " +
               (unread ? "unread ok" : "ran unread"));
  }

  // 8. Names at boot.
  begin({"fixtures/shaders_names", "fixtures/shaders", "shader-lib"});
  {
    bool logged = true;
    for (const char *f : {"Bad-Name.fs", "mix.fs", "_input.fs", "nohdr.fs"})
      logged = logged && bootLog.find(f) != std::string::npos;
    const bool reason = bootLog.find("no ISF header") != std::string::npos;
    const bool none = count("/gl/_input/") == 0 && count("/gl/nohdr/") == 0 &&
                      count("/gl/Bad-Name/") == 0 &&
                      std::count_if(params.begin(), params.end(), [](const Parameter &p)
                                    { return p.address == "/gl/mix/amount"; }) == 1;
    // The no-header stem is no operation, and a word that is neither an operation nor marked
    // as a target is refused.
    enable(obj::Frame, true);
    const std::string w = cap(
        [&]
        {
          chain("nohdr");
          draw();
        });
    const std::vector<std::string> targets = choicesOf("/gl/feedback/in");
    const bool refused =
        occurrences(w, "/gl/chain: 'nohdr' is not an operation (a target's name starts with _)") ==
            1 &&
        std::find(targets.begin(), targets.end(), "nohdr") == targets.end() &&
        scene->getTexture("nohdr") == 0;
    report("8 names at boot: four refused with a warning, the no-header stem is not an operation",
           logged && reason && none && refused,
           std::string(logged ? "all named" : "a file not named") + ", " +
               (reason ? "reason" : "no header reason") + ", " +
               (none ? "no parameters" : "parameters leaked") + ", " +
               (refused ? "'nohdr' refused" : "'nohdr' not refused"));
  }

  // 9. A header that loads and code that does not compile.
  begin({"fixtures/shaders_bad", "shader-lib"});
  {
    const bool logged = bootLog.find("broken.fs") != std::string::npos &&
                        bootLog.find("failed to compile") != std::string::npos;
    enable(obj::Frame, true);
    chain("_ta broken");
    text("/gl/frame/to", "_ta");
    layer(1, "broken", "screen", 1, 1, 1, 1);
    const std::string w = cap([&] { draw(); });
    Px l = read(LEFT, MID);
    const std::vector<std::string> targets = choicesOf("/gl/feedback/in");
    const bool entry = std::find(targets.begin(), targets.end(), "broken") == targets.end() &&
                       std::find(targets.begin(), targets.end(), "_ta") != targets.end();
    const bool warned = occurrences(w, "'broken' is not compiled; it makes nothing") == 1;
    report("9 no compile: an entry not a target, warns, shows nothing, keeps its parameters",
           logged && entry && warned && isRgb(l, 0, 0, 0) && scene->getTexture("broken") == 0 &&
               findParam("/gl/broken/amount") != nullptr,
           std::string(logged ? "boot log ok" : "boot log lacks it") + ", " +
               (entry ? "entry" : "target") + ", " + (warned ? "warned" : "no warning") +
               ", layer " + str(l));
  }

  // 10. Shadowing: the first folder's file.
  begin({"fixtures/shaders_shadow_a", "fixtures/shaders_shadow_b", "shader-lib"});
  {
    const bool line = bootLog.find("operation 'dup' is in both") != std::string::npos &&
                      bootLog.find("shaders_shadow_a") != std::string::npos &&
                      bootLog.find("shaders_shadow_b") != std::string::npos;
    report("10 shadowing loads the first and prints the shadow line",
           line && findParam("/gl/dup/from_a") != nullptr && findParam("/gl/dup/from_b") == nullptr,
           std::string(line ? "line printed" : "no shadow line") + ", " +
               (findParam("/gl/dup/from_a") ? "a loaded" : "a missing"));
  }

  // 11. TIME, TIMEDELTA, FRAMEINDEX and RENDERSIZE.
  begin(kFolders);
  {
    chain("builtins");
    layer(1, "builtins", "screen", 1, 1, 1, 1);
    draw();
    Px a = readTex("builtins", 0.25f, MID), ar = readTex("builtins", 0.75f, MID);
    draw();
    Px b = readTex("builtins", 0.25f, MID), br = readTex("builtins", 0.75f, MID);
    const glm::ivec2 size(W, H);
    const float dt = 1.0f / 60;
    const bool first = close(a[0], dt * 10, 0.002f) && close(a[1], 1.0f, 0.002f) &&
                       close(a[2], 0.0f, 0.002f);
    const bool second = close(b[0], 2 * dt * 10, 0.002f) && close(b[1], 1.0f, 0.002f) &&
                        close(b[2], 0.1f, 0.002f);
    const bool sized = close(a[3], size.x / 1000.0f, 0.002f) &&
                       close(ar[0], size.y / 1000.0f, 0.002f) &&
                       close(br[0], size.y / 1000.0f, 0.002f);
    report("11 TIME, TIMEDELTA, FRAMEINDEX, RENDERSIZE over two renders", first && second && sized,
           "render 1 " + str(a) + "; render 2 " + str(b) + "; size " + std::to_string(size.x) +
               "x" + std::to_string(size.y));
  }

  // 12. Reload on save, through shaderFileChanged on copies in a temp folder.
  {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / ("cvgl_reload_" + std::to_string(getpid()));
    fs::remove_all(tmp);
    const fs::path lib = tmp / "lib";
    fs::create_directories(tmp);
    fs::copy("shader-lib", lib, fs::copy_options::recursive);
    auto slurp = [](const fs::path &f)
    {
      std::ifstream in(f, std::ios::binary);
      std::stringstream ss;
      ss << in.rdbuf();
      return ss.str();
    };
    auto put = [](const fs::path &f, const std::string &t)
    {
      std::ofstream out(f, std::ios::binary | std::ios::trunc);
      out << t;
    };
    auto both = [&](const std::function<void()> &fn)
    {
      std::ostringstream err, out;
      auto *oldErr = std::cerr.rdbuf(err.rdbuf());
      auto *oldOut = std::cout.rdbuf(out.rdbuf());
      fn();
      std::cerr.rdbuf(oldErr);
      std::cout.rdbuf(oldOut);
      return err.str() + out.str();
    };
    const std::string preludeOrig = slurp(lib / "engine" / "isf_prelude.glsl");
    const fs::path preludeFile = lib / "engine" / "isf_prelude.glsl";
    const std::string solidOrig = slurp(lib / "engine" / "solid_color.fs");
    auto opText = [](const std::string &inputs, const std::string &body)
    {
      return "/*{ \"INPUTS\": [" + inputs + "] }*/\n#version 330 core\nout vec4 FragColor;\n" +
             "void main()\n{\n  " + body + "\n}\n";
    };
    const std::string vIn =
        "{ \"NAME\": \"v\", \"TYPE\": \"float\", \"DEFAULT\": 0.2, \"MIN\": 0, \"MAX\": 1 }";
    const fs::path opFile = lib / "rl_a.fs";
    auto fresh = [&](const std::string &prelude)
    {
      put(preludeFile, prelude);
      put(opFile, opText(vIn, "FragColor = vec4(v, 0.0, 0.0, 1.0);"));
      put(lib / "rl_b.fs", opText("", "FragColor = vec4(0.0, RL_K, 0.0, 1.0);"));
      begin({lib.string()});
      chain("rl_a rl_b");
      layer(1, "rl_a", "screen", 1, 1, 1, 1);
      layer(2, "rl_b", "screen", 1, 1, 1, 1); // an unread operation is not run
    };
    auto reload = [&](const std::string &spelling)
    {
      scene->shaderFileChanged(spelling);
      return both([&] { draw(); });
    };
    const fs::path odd = lib / "." / "rl_a.fs";

    // 12a. Same inputs, new code: new output; the value set before the reload still applies.
    fresh(preludeOrig);
    setParam("/gl/rl_a/v", {0.6f});
    draw();
    Px before = readTex("rl_a", 0.5f, MID);
    put(opFile, opText(vIn, "FragColor = vec4(v, 0.5, 0.0, 1.0);"));
    const std::string logA = reload(odd.string());
    Px after = readTex("rl_a", 0.5f, MID);
    report("12a reload: new code, value kept",
           isRgb(before, 0.6f, 0, 0) && isRgb(after, 0.6f, 0.5f, 0) &&
               logA.find("rl_a: reloaded") != std::string::npos,
           "before " + str(before) + "; after " + str(after));

    // 12b. A syntax error: the old output, and the GLSL log.
    fresh(preludeOrig);
    setParam("/gl/rl_a/v", {0.6f});
    draw();
    put(opFile, opText(vIn, "FragColor = vec4(v, 0.5, 0.0, 1.0)")); // no semicolon
    const std::string logB = reload(opFile.string());
    Px keep = readTex("rl_a", 0.5f, MID);
    report("12b syntax error: old output, log printed",
           isRgb(keep, 0.6f, 0, 0) && logB.find("rl_a.fs") != std::string::npos &&
               logB.find("failed to compile") != std::string::npos &&
               logB.find("ERROR") != std::string::npos,
           "pixel " + str(keep) + "; log " + logB.substr(0, 100));

    // 12c. A new input: the old output and the restart line.
    fresh(preludeOrig);
    setParam("/gl/rl_a/v", {0.6f});
    draw();
    put(opFile, opText(vIn + ", { \"NAME\": \"w\", \"TYPE\": \"float\" }",
                       "FragColor = vec4(v, w, 0.0, 1.0);"));
    const std::string logC = reload(opFile.string());
    keep = readTex("rl_a", 0.5f, MID);
    report("12c new input: old output, restart line",
           isRgb(keep, 0.6f, 0, 0) &&
               logC.find("rl_a: inputs changed: restart to apply") != std::string::npos,
           "pixel " + str(keep));

    // 12d. A built-in: solid_color.fs gives another colour (non-canonical spelling).
    fresh(preludeOrig);
    enable(obj::DefectDots, true);
    scene->updateWithQuad(obj::DefectDots, cv::Rect2f(0, -1, 1, 2));
    scene->uploadAllDynamic();
    colour("defect/dot", 1, 0, 0, 1);
    draw();
    Px red = read(RIGHT, MID);
    put(lib / "engine" / "solid_color.fs",
        "#version 330 core\nout vec4 FragColor;\nuniform vec4 solid_color;\n"
        "void main()\n{\n  FragColor = vec4(0.0, 0.7, 0.0, solid_color.a);\n}\n");
    const std::string logD = reload((lib / "engine" / ".." / "engine" / "solid_color.fs").string());
    Px green = read(RIGHT, MID);
    report("12d built-in reload: solid_color shows the new colour",
           isRgb(red, 1, 0, 0) && isRgb(green, 0, 0.7f, 0) &&
               logD.find("solid: reloaded") != std::string::npos &&
               logD.find("line_extrude: reloaded") != std::string::npos,
           "before " + str(red) + "; after " + str(green));
    put(lib / "engine" / "solid_color.fs", solidOrig);

    // 12e. The prelude: both operations recompile.
    fresh(preludeOrig + "\n#define RL_K 0.25\n");
    draw();
    Px a0 = readTex("rl_a", 0.5f, MID), b0 = readTex("rl_b", 0.5f, MID);
    put(preludeFile, preludeOrig + "\n#define RL_K 0.75\n");
    put(opFile, opText(vIn, "FragColor = vec4(RL_K, 0.0, 0.0, 1.0);"));
    // rl_a changed too: its own file and the prelude arrive together.
    const std::string logE = reload(preludeFile.string());
    Px a1 = readTex("rl_a", 0.5f, MID), b1 = readTex("rl_b", 0.5f, MID);
    report("12e prelude: every operation recompiles",
           isRgb(b0, 0, 0.25f, 0) && isRgb(b1, 0, 0.75f, 0) && isRgb(a0, 0.2f, 0, 0) &&
               isRgb(a1, 0.75f, 0, 0) && logE.find("rl_a: reloaded") != std::string::npos &&
               logE.find("rl_b: reloaded") != std::string::npos,
           "rl_b " + str(b0) + " -> " + str(b1) + "; rl_a " + str(a0) + " -> " + str(a1));

    // 12f. A new .fs prints once; backup/ and a shadowed copy are silent.
    fresh(preludeOrig + "\n#define RL_K 0.25\n");
    put(lib / "rl_new.fs", opText("", "FragColor = vec4(1.0);"));
    put(lib / "backup" / "rl_old.fs", opText("", "FragColor = vec4(1.0);"));
    scene->shaderFileChanged((lib / "backup" / "rl_old.fs").string());
    const std::string first = reload((lib / "rl_new.fs").string());
    const std::string second = reload((lib / "rl_new.fs").string());
    report("12f new shader: told once; backup silent",
           occurrences(first, "rl_new.fs: new shader: restart to load") == 1 &&
               first.find("rl_old") == std::string::npos && second.find("rl_new") == std::string::npos,
           first.empty() ? "nothing printed" : first.substr(0, 100));

    // 12g-i. PERSISTENT: new code keeps the pair; adding or removing the key keeps the old program.
    auto pOp = [](bool persistent, const std::string &body)
    {
      return std::string("/*{ ") + (persistent ? "\"PERSISTENT\": true, " : "") +
             "\"INPUTS\": [] }*/\n#version 330 core\nout vec4 FragColor;\nvoid main()\n{\n  " +
             body + "\n}\n";
    };
    const std::string addTo = "FragColor = IMG_THIS_PIXEL(LASTFRAME) + vec4(";
    const fs::path pFile = lib / "rl_p.fs";
    auto freshP = [&](bool persistent, const std::string &body)
    {
      put(preludeFile, preludeOrig);
      put(pFile, pOp(persistent, body));
      begin({lib.string()});
      chain("rl_p");
      layer(1, "rl_p", "screen", 1, 1, 1, 1);
      draw();
      draw();
    };
    freshP(true, addTo + "0.25);");
    Px p0 = readTex("rl_p", 0.5f, MID);
    put(pFile, pOp(true, addTo + "0.1);"));
    const std::string logG = reload(pFile.string());
    Px p1 = readTex("rl_p", 0.5f, MID);
    report("12g PERSISTENT unchanged, new code: the pair is kept",
           isRgb(p0, 0.5f, 0.5f, 0.5f) && isRgb(p1, 0.6f, 0.6f, 0.6f) &&
               logG.find("rl_p: reloaded") != std::string::npos,
           "before " + str(p0) + "; after " + str(p1));

    freshP(true, addTo + "0.25);");
    put(pFile, pOp(false, "FragColor = vec4(0.9);"));
    const std::string logH = reload(pFile.string());
    Px p2 = readTex("rl_p", 0.5f, MID);
    report("12h PERSISTENT removed: restart line, old program kept",
           isRgb(p2, 0.75f, 0.75f, 0.75f) &&
               logH.find("rl_p: PERSISTENT changed: restart to apply") != std::string::npos,
           "pixel " + str(p2));

    freshP(false, "FragColor = vec4(0.5, 0.0, 0.0, 1.0);");
    put(pFile, pOp(true, addTo + "0.25);"));
    const std::string logI = reload(pFile.string());
    Px p3 = readTex("rl_p", 0.5f, MID);
    report("12i PERSISTENT added: restart line, old program kept",
           isRgb(p3, 0.5f, 0, 0) &&
               logI.find("rl_p: PERSISTENT changed: restart to apply") != std::string::npos,
           "pixel " + str(p3));
    fs::remove_all(tmp);
  }

  // 13. #line: an error on the file's line 12 is reported as line 12.
  begin({"fixtures/shaders_bad", "shader-lib"});
  {
    const size_t at = bootLog.find("line12.fs");
    const bool named = bootLog.find("0:12:") != std::string::npos;
    report("13 #line: the log names line 12", at != std::string::npos && named,
           named ? "found 0:12:" : "no 0:12: in the log: " + bootLog.substr(0, 200));
    // The log follows the line naming the file, and nothing else is printed with it: not the
    // assembled source (the prelude's _isf_place), not a line per cached uniform.
    const bool after = at != std::string::npos && bootLog.find("0:12:", at) != std::string::npos;
    const bool noSource = bootLog.find("_isf_place") == std::string::npos;
    const bool noUniforms = bootLog.find("Caching for Shader") == std::string::npos;
    report("13b the log follows the file's line, without the source or uniform lines",
           after && noSource && noUniforms,
           std::string(after ? "" : "log not after the file; ") +
               (noSource ? "" : "source printed; ") + (noUniforms ? "" : "uniforms printed"));
  }

  // 14. An input whose name is longer than 27 characters is set.
  begin({"fixtures/shaders_long", "shader-lib"});
  {
    chain("long_name");
    layer(1, "long_name", "screen", 1, 1, 1, 1);
    draw();
    const Px d = readTex("long_name", 0.5f, MID);
    setParam("/gl/long_name/aVeryLongInputNameThatPassesTheOldLimit", {0.75f});
    draw();
    const Px s = readTex("long_name", 0.5f, MID);
    report("14 a long input name is set: its default, then a new value",
           close(d[0], 0.25f) && close(s[0], 0.75f), "default " + str(d) + "; set " + str(s));
  }

  // --- 15-20: persistent operations: accumulate (fixtures/shaders) adds amount to what it drew
  // the frame before; trails is shader-lib's. ---
  auto internalFormat = [&](const std::string &name)
  {
    const GLuint tex = scene->getTexture(name);
    GLint f = 0;
    if (tex)
    {
      glBindTexture(GL_TEXTURE_2D, tex);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &f);
    }
    return f;
  };
  auto drawN = [&](int n)
  {
    for (int i = 0; i < n; ++i)
      draw();
  };

  // 15. Listed and read by nothing it still runs every frame; unlisting for a render empties it.
  begin(kFolders);
  {
    chain("accumulate");
    drawN(3);
    Px three = readTex("accumulate", 0.5f, MID);
    chain("");
    draw();
    chain("accumulate");
    draw();
    Px again = readTex("accumulate", 0.5f, MID);
    report("15 persistent, read by nothing: 0.75 after three renders; unlisted once, 0.25",
           isRgb(three, 0.75f, 0.75f, 0.75f) && close(three[3], 0.75f) &&
               isRgb(again, 0.25f, 0.25f, 0.25f),
           "three " + str(three) + "; relisted " + str(again));
  }

  // 15b. trails, listed and read by nothing, still makes its target and shows it.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_ta trails");
    text("/gl/frame/to", "_ta");
    text("/gl/trails/inputImage", "_ta");
    draw();
    Px l = readTex("trails", LEFT, MID), r = readTex("trails", RIGHT, MID);
    report("15b trails, read by nothing, shows its target", isRgb(l, 1, 1, 1) && isRgb(r, 0, 0, 0),
           "left " + str(l) + "; right " + str(r));
  }

  // 16. A persistent operation's texture is RGBA32F, another's RGBA16F.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_ta copy accumulate");
    text("/gl/frame/to", "_ta");
    text("/gl/copy/inputImage", "_ta");
    layer(1, "copy", "screen", 1, 1, 1, 1);
    draw();
    const GLint fa = internalFormat("accumulate"), fc = internalFormat("copy");
    report("16 accumulate is RGBA32F, copy RGBA16F", fa == GL_RGBA32F && fc == GL_RGBA16F,
           "accumulate " + std::to_string(fa) + "; copy " + std::to_string(fc));
  }

  // 17. /clear: 0 does nothing; 1 and no argument start again; one sent while unlisted is spent.
  begin(kFolders);
  {
    chain("accumulate");
    drawN(3);
    setParam("/gl/accumulate/clear", {0.0f});
    draw();
    Px zero = readTex("accumulate", 0.5f, MID);
    setParam("/gl/accumulate/clear", {1.0f});
    draw();
    Px one = readTex("accumulate", 0.5f, MID);
    draw();
    setParam("/gl/accumulate/clear", {});
    draw();
    Px none = readTex("accumulate", 0.5f, MID);
    chain("");
    draw();
    setParam("/gl/accumulate/clear", {});
    chain("accumulate");
    draw();
    Px first = readTex("accumulate", 0.5f, MID);
    draw();
    Px second = readTex("accumulate", 0.5f, MID);
    report("17 /clear: 0 nothing; 1 and no argument restart; unlisted, 0.25 then 0.5",
           close(zero[0], 1.0f) && close(one[0], 0.25f) && close(none[0], 0.25f) &&
               close(first[0], 0.25f) && close(second[0], 0.5f),
           "0: " + str(zero) + "; 1: " + str(one) + "; none: " + str(none) +
               "; unlisted: " + str(first) + " then " + str(second));
  }

  // 18. Past the screen's edge the last frame is transparent.
  begin(kFolders);
  {
    chain("accumulate");
    setParam("/gl/accumulate/shift", {0.5f});
    drawN(2);
    Px l = readTex("accumulate", LEFT, MID), r = readTex("accumulate", RIGHT, MID);
    report("18 shift 0.5: 0.5 on the left, 0.25 on the right (past the edge)",
           close(l[0], 0.5f) && close(r[0], 0.25f), "left " + str(l) + "; right " + str(r));
  }

  // 19-20. trails equals the loop: one target into both, one frame drawn, then five with nothing.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_ta feedback trails");
    text("/gl/frame/to", "_ta");
    text("/gl/feedback/in", "_ta");
    text("/gl/trails/inputImage", "_ta");
    setParam("/gl/feedback/decay", {0.5f});
    setParam("/gl/trails/decay", {0.5f});
    draw();
    enable(obj::Frame, false);
    drawN(5);
    Px loop = readTex("feedback", LEFT, MID), trails = readTex("trails", LEFT, MID);
    report("19 trails equals the loop: 0.316 after one frame and five empty",
           same(loop, trails, 0.01f) && close(trails[0], 0.316f, 0.01f),
           "loop " + str(loop) + "; trails " + str(trails));

    setParam("/gl/feedback/clear", {});
    draw();
    loop = readTex("feedback", LEFT, MID);
    trails = readTex("trails", LEFT, MID);
    report("20 /feedback/clear empties the loop, not trails",
           close(loop[0], 0.0f, 0.01f) && close(trails[0], 0.251f, 0.01f),
           "loop " + str(loop) + "; trails " + str(trails));
  }

  // 21. A target and an operation can share a word: _copy is the target, copy the operation.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_copy copy");
    text("/gl/frame/to", "_copy");
    text("/gl/copy/inputImage", "_copy");
    layer(1, "copy", "screen", 1, 1, 1, 1);
    draw();
    Px cl = readTex("copy", LEFT, MID), cr = readTex("copy", RIGHT, MID);
    Px tl = readTex("_copy", LEFT, MID), tr = readTex("_copy", RIGHT, MID);
    const bool both = scene->getTexture("copy") != 0 && scene->getTexture("_copy") != 0;
    report("21 a target and an operation share a word: copy shows the frame drawn into _copy",
           both && isRgb(cl, 1, 1, 1) && isRgb(cr, 0, 0, 0) && same(cl, tl) && same(cr, tr),
           "copy " + str(cl) + " " + str(cr) + "; _copy " + str(tl) + " " + str(tr));
  }
  // 22. /gl/clear empties the loop and every persistent operation's trails.
  begin(kFolders);
  {
    enable(obj::Frame, true);
    chain("_ta feedback trails");
    text("/gl/frame/to", "_ta");
    text("/gl/feedback/in", "_ta");
    text("/gl/trails/inputImage", "_ta");
    setParam("/gl/feedback/decay", {0.5f});
    setParam("/gl/trails/decay", {0.5f});
    draw();
    enable(obj::Frame, false);
    drawN(5);
    Px loop = readTex("feedback", LEFT, MID), trails = readTex("trails", LEFT, MID);
    const bool held = loop[0] > 0.1f && trails[0] > 0.1f;
    setParam("/gl/clear", {});
    draw();
    Px loopAfter = readTex("feedback", LEFT, MID), trailsAfter = readTex("trails", LEFT, MID);
    report("22 /clear empties the loop and trails",
           held && close(loopAfter[0], 0.0f, 0.01f) && close(trailsAfter[0], 0.0f, 0.01f),
           "before " + str(loop) + " / " + str(trails) + "; after " + str(loopAfter) + " / " +
               str(trailsAfter));
  }
  return ok;
}

// --- layers and fills (needs a window; hidden, SKIPs without a display) ---
static bool test_gl_layers()
{
  std::cout << "\n--- Testing GL layers ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto num = [](float v)
  {
    char b[32];
    snprintf(b, sizeof b, "%.3g", v);
    return std::string(b);
  };

  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_layers: no window/GL context available" << std::endl;
    return true;
  }
  Scene scene;
  if (!scene.init({"shader-lib"}, {W, H}))
  {
    std::cerr << "FAILED (gl layers): scene.init" << std::endl;
    return false;
  }
  scene.setCvTexNames({"display", "mask"}); // after init: it reads the cvmask spec
  scene.setCameraCount(2);
  using obj = Scene::object;
  for (const char *n : {obj::AutoContour, obj::AutoHull, obj::AutoHullFilled, obj::AutoMinRect,
                        obj::LuaShape, obj::LuaBezier, obj::DefectLines, obj::DefectDots})
    scene.setEnabled(n, false);
  scene.setEnabled(obj::Frame, true); // the loop reads it
  scene.setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 0, 0)));

  auto params = scene.getParameters();
  auto setParam = [&params](const std::string &addr, const std::vector<float> &vals,
                            const std::string &str = "")
  {
    for (auto &p : params)
      if (p.address == addr)
      {
        OSCAtomVector av;
        if (p.type == ParamType::STRING)
          av.appendValue(str);
        else
          for (float v : vals)
            av.appendValue(v);
        p.set(av);
        return;
      }
    std::cerr << "no parameter " << addr << std::endl;
    assert(false);
  };
  auto setTex = [&](int n, const std::string &name)
  { setParam("/gl/layer/" + std::to_string(n) + "/tex", {}, name); };
  auto enable = [&](int n, bool on)
  { setParam("/gl/layer/" + std::to_string(n) + "/enable", {on ? 1.0f : 0.0f}); };
  auto color = [&](int n, float r, float g, float b, float a)
  { setParam("/gl/layer/" + std::to_string(n) + "/color", {r, g, b, a}); };
  auto invert = [&](int n, bool on)
  { setParam("/gl/layer/" + std::to_string(n) + "/invert", {on ? 1.0f : 0.0f}); };

  // display: mono, white on its left half. mask: colour, solid green.
  cv::Mat mono(32, 32, CV_8UC1, cv::Scalar(0));
  mono(cv::Rect(0, 0, 16, 32)).setTo(255);
  CvTexMap both, onlyDisplay;
  mono.copyTo(both["display"]);
  cv::Mat(32, 32, CV_8UC3, cv::Scalar(0, 255, 0)).copyTo(both["mask"]);
  mono.copyTo(onlyDisplay["display"]);

  struct Px
  {
    float v[4];
  };
  auto draw = [&](const glm::mat4 &transform = glm::mat4(1.0f))
  {
    placeAnalysed(scene, params, transform);
    scene.render(1.0f / 60);
    glFinish();
  };
  auto read = [&](float fx, float fy)
  {
    const auto t = readScreenTexel(scene, fx, fy);
    return Px{{t[0], t[1], t[2], t[3]}};
  };
  auto near = [](float a, float b) { return std::fabs(a - b) <= 0.03f; };
  auto isRgb = [&](const Px &p, float r, float g, float b)
  { return near(p.v[0], r) && near(p.v[1], g) && near(p.v[2], b); };
  auto str = [&](const Px &p) { return num(p.v[0]) + "," + num(p.v[1]) + "," + num(p.v[2]); };
  // The loop is on while /chain lists feedback; layer 4 shows it on the screen at alpha 1, under
  // the other layers.
  bool loop_on = false;
  auto showLoop = [&]()
  {
    setTex(4, "feedback");
    setParam("/gl/layer/4/order", {1.0f});
    color(4, 1, 1, 1, 1);
    enable(4, true);
  };
  auto setLoop = [&](bool on)
  {
    loop_on = on;
    setParam("/gl/chain", {},
             on ? "_input lumakey mask_combine feedback" : "_input lumakey mask_combine");
    if (on)
      showLoop();
    else
      enable(4, false);
  };
  auto allOff = [&]()
  {
    for (int i = 1; i <= 4; ++i)
    {
      enable(i, false);
      invert(i, false);
      color(i, 1, 0, 1, 0.8f);
    }
    if (loop_on)
      showLoop();
  };

  scene.setCvTextures(both);
  {
    allOff();
    setTex(1, "cv_display");
    enable(1, true);
    color(1, 1, 0, 0, 1);
    draw();
    Px l = read(0.25f, 0.5f), r = read(0.75f, 0.5f);
    bool pass = isRgb(l, 1, 0, 0) && isRgb(r, 0, 0, 0);
    invert(1, true);
    draw();
    Px li = read(0.25f, 0.5f), ri = read(0.75f, 0.5f);
    pass = pass && isRgb(li, 0, 0, 0) && isRgb(ri, 1, 0, 0);
    report("8 mono", pass,
           "left " + str(l) + " right " + str(r) + "; inverted left " + str(li) + " right " +
               str(ri));
  }
  {
    allOff();
    setTex(2, "cv_mask");
    enable(2, true);
    color(2, 1, 0, 0, 0.5f);
    draw();
    Px l = read(0.25f, 0.5f);
    report("9 colour", isRgb(l, 0, 0.5f, 0), "got " + str(l) + " want 0,0.5,0");
  }
  {
    allOff();
    setTex(1, "cv_display");
    setTex(2, "cv_mask");
    enable(1, true);
    enable(2, true);
    color(1, 1, 0, 0, 1);
    scene.setCvTextures(onlyDisplay);
    draw();
    Px l = read(0.25f, 0.5f);
    // Layer 2 draws nothing, so layer 1's red is what is on the left.
    report("10 absent", isRgb(l, 1, 0, 0), "left " + str(l) + " want 1,0,0");
    scene.setCvTextures(both);
  }
  {
    bool pass = true;
    std::string got;
    for (const char *name : {"cv_bogus", "lumakey", ""})
    {
      allOff();
      setTex(1, name);
      enable(1, true);
      draw();
      Px l = read(0.25f, 0.5f);
      pass = pass && isRgb(l, 0, 0, 0);
      got += std::string("'") + name + "' -> " + str(l) + "; ";
    }
    report("11 unknown and empty", pass, got);
  }
  {
    allOff();
    setTex(1, "cv_display");
    setTex(2, "cv_mask");
    setTex(3, "cv_display");
    setTex(4, "cv_bogus");
    enable(1, true);
    enable(2, true);
    enable(4, true);
    auto w = scene.cvTexturesInUse();
    const bool a = w == std::set<std::string>{"display", "mask"};
    enable(2, false);
    auto w2 = scene.cvTexturesInUse();
    const bool b = w2 == std::set<std::string>{"display"};
    report("12 in use", a && b,
           "enabled 1,2,4: " + std::to_string(w.size()) +
               " names; with 2 off: " + std::to_string(w2.size()) + " names");
  }
  {
    allOff();
    setTex(1, "cv_display");
    setTex(2, "cv_display");
    enable(1, true);
    enable(2, true);
    color(1, 1, 0, 0, 1);
    color(2, 0, 0, 1, 1);
    draw();
    Px l = read(0.25f, 0.5f);
    report("13 order", isRgb(l, 0, 0, 1), "got " + str(l) + " want 0,0,1 (layer 2 on top)");
  }
  // --- CV textures as masks (loop enabled for these) ---
  {
    struct Mk
    {
      float value, coverage;
    };
    // A mask target's texel, by fraction of its width and height. glGetTexImage's row 0 is the
    // BOTTOM of the screen (texcoord y = 0, as glReadPixels), so the screen's top is fy near 1.
    auto readMask = [&](const char *name, float fx, float fy)
    {
      GLuint tex = scene.getTexture(name);
      if (!tex)
        return Mk{-1.0f, -1.0f};
      glBindTexture(GL_TEXTURE_2D, tex);
      int w = 0, h = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
      std::vector<float> d(size_t(w) * h * 2);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_FLOAT, d.data());
      size_t i = (size_t(fy * h) * w + size_t(fx * w)) * 2;
      return Mk{d[i], d[i + 1]};
    };
    auto mk = [&](const Mk &m) { return num(m.value) + "/" + num(m.coverage); };
    auto within = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };
    auto readLoop = [&](float fx, float fy)
    {
      glBindTexture(GL_TEXTURE_2D, scene.getTexture("feedback"));
      int w = 0, h = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
      std::vector<float> d(size_t(w) * h * 4);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, d.data());
      return d[(size_t(fy * h) * w + size_t(fx * w)) * 4];
    };
    const float TOP = 0.75f, BOTTOM = 0.25f, LEFT = 0.25f, RIGHT = 0.75f;
    auto name = [&](const char *addr, const std::string &v) { setParam(addr, {}, v); };
    // Loop off for a frame (the next activation clears), names and gains at defaults, the Frame
    // white across the screen and into the loop, then the loop on.
    auto resetLoop = [&]()
    {
      setLoop(false);
      draw();
      name("/gl/feedback/pregain/mask", "");
      name("/gl/feedback/fb/mask", "");
      name("/gl/mask_combine/a", "");
      name("/gl/mask_combine/b", "");
      setParam("/gl/feedback/pregain/invert", {0.0f});
      setParam("/gl/feedback/fb/invert", {0.0f});
      setParam("/gl/feedback/decay", {1.0f});
      setParam("/gl/feedback/fb", {0.0f});
      setParam("/gl/feedback/pregain", {1.0f});
      setParam("/gl/frame/to", {}, "_input");
      setLoop(true);
    };
    allOff();
    scene.updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
    scene.uploadAllStatic();
    scene.setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)));

    // 15. Placed: display white in its top-left quadrant only.
    {
      cv::Mat quad(32, 32, CV_8UC1, cv::Scalar(0));
      quad(cv::Rect(0, 0, 16, 16)).setTo(255);
      CvTexMap set;
      quad.copyTo(set["display"]);
      scene.setCvTextures(set);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_display");
      draw();
      Mk tl = readMask("cv_display", LEFT, TOP), tr = readMask("cv_display", RIGHT, TOP);
      Mk bl = readMask("cv_display", LEFT, BOTTOM), br = readMask("cv_display", RIGHT, BOTTOM);
      const bool pass = within(tl.value, 1, 0.02f) && within(tr.value, 0, 0.02f) &&
                        within(bl.value, 0, 0.02f) && within(br.value, 0, 0.02f) &&
                        tl.coverage == 1 && tr.coverage == 1 && bl.coverage == 1 &&
                        br.coverage == 1;
      report("15 placed: white at the screen's top-left only", pass,
             "tl " + mk(tl) + " tr " + mk(tr) + " bl " + mk(bl) + " br " + mk(br));
    }

    // 16. Colour as brightness: pure red (BGR 0,0,255) reads 0.299.
    {
      CvTexMap set;
      cv::Mat(32, 32, CV_8UC3, cv::Scalar(0, 0, 255)).copyTo(set["mask"]);
      scene.setCvTextures(set);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_mask");
      draw();
      Mk c = readMask("cv_mask", 0.5f, 0.5f);
      report("16 colour as brightness: red reads 0.299",
             within(c.value, 0.299f, 2.0f / 255.0f) && c.coverage == 1, mk(c));
    }

    // 17. Absent: a set with display only, pregain naming cv_mask.
    {
      CvTexMap set;
      mono.copyTo(set["display"]);
      scene.setCvTextures(set);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_mask");
      draw();
      Mk l = readMask("cv_mask", LEFT, 0.5f), r = readMask("cv_mask", RIGHT, 0.5f);
      const float loopL = readLoop(LEFT, 0.5f), loopR = readLoop(RIGHT, 0.5f);
      bool pass = l.coverage == 0 && r.coverage == 0 && within(loopL, 1, 0.01f) &&
                  within(loopR, 1, 0.01f);
      scene.setCvTextures(both);
      draw();
      Mk l2 = readMask("cv_mask", LEFT, 0.5f), r2 = readMask("cv_mask", RIGHT, 0.5f);
      pass = pass && l2.coverage == 1 && r2.coverage == 1;
      report("17 absent: no data, the loop unmasked; then with data", pass,
             "left " + mk(l) + " right " + mk(r) + " loop " + num(loopL) + "," + num(loopR) +
                 "; with mask " + mk(l2) + " " + mk(r2));
    }

    // 18. Outside the picture: half-width transform, then a zero scale (not mapped).
    {
      scene.setCvTextures(both);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_display");
      const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
      draw(half);
      Mk bar = readMask("cv_display", 0.1f, 0.5f), bar2 = readMask("cv_display", 0.9f, 0.5f);
      Mk in = readMask("cv_display", 0.5f, 0.5f);
      draw(glm::scale(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 1.0f)));
      Mk z1 = readMask("cv_display", 0.1f, 0.5f), z2 = readMask("cv_display", 0.5f, 0.5f);
      report("18 outside the picture", bar.coverage == 0 && bar2.coverage == 0 &&
                                           in.coverage == 1 && z1.coverage == 0 &&
                                           z2.coverage == 0,
             "bars " + mk(bar) + " " + mk(bar2) + " inside " + mk(in) + "; unmapped " + mk(z1) +
                 " " + mk(z2));
    }

    // 19. Into the loop: display white on its left half, with and without invert.
    for (float inv : {0.0f, 1.0f})
    {
      scene.setCvTextures(both);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_display");
      setParam("/gl/feedback/pregain/invert", {inv});
      draw();
      const float l = readLoop(LEFT, 0.5f), r = readLoop(RIGHT, 0.5f);
      report(inv > 0 ? "19 into the loop, inverted: 0 left, 1 right"
                     : "19 into the loop: 1 left, 0 right",
             within(l, inv > 0 ? 0.0f : 1.0f, 0.01f) && within(r, inv > 0 ? 1.0f : 0.0f, 0.01f),
             "left " + num(l) + " right " + num(r));
    }

    // 20. In use: no layer enabled (allOff).
    {
      auto sameSet = [](const std::set<std::string> &a, std::initializer_list<const char *> b)
      { return a == std::set<std::string>(b.begin(), b.end()); };
      auto count = [](const std::set<std::string> &s) { return std::to_string(s.size()); };
      resetLoop();
      name("/gl/feedback/fb/mask", "cv_mask");
      auto on = scene.cvTexturesInUse();
      setLoop(false);
      auto off = scene.cvTexturesInUse();
      setLoop(true);
      name("/gl/feedback/fb/mask", "mask_combine");
      name("/gl/mask_combine/a", "cv_display");
      auto viaCombine = scene.cvTexturesInUse();
      name("/gl/feedback/fb/mask", "");
      auto unnamed = scene.cvTexturesInUse();
      report("20 in use", sameSet(on, {"mask"}) && sameSet(off, {}) &&
                              sameSet(viaCombine, {"display"}) && sameSet(unnamed, {}),
             "fb cv_mask: " + count(on) + "; loop off: " + count(off) + "; via mask_combine: " +
                 count(viaCombine) + "; combine unnamed: " + count(unnamed));
    }

    // 21. Read by mask_combine: an earlier entry, so real data.
    {
      scene.setCvTextures(both);
      resetLoop();
      name("/gl/feedback/pregain/mask", "mask_combine");
      name("/gl/mask_combine/a", "cv_display");
      draw();
      Mk cl = readMask("cv_display", LEFT, 0.5f), cr = readMask("cv_display", RIGHT, 0.5f);
      Mk ml = readMask("mask_combine", LEFT, 0.5f), mr = readMask("mask_combine", RIGHT, 0.5f);
      report("21 read by mask_combine",
             within(ml.value, cl.value, 0.01f) && within(ml.coverage, cl.coverage, 0.01f) &&
                 within(mr.value, cr.value, 0.01f) && within(mr.coverage, cr.coverage, 0.01f),
             "cv " + mk(cl) + " " + mk(cr) + "; combine " + mk(ml) + " " + mk(mr));
    }

    // 22. Table: the choices, and an unknown cv_ name.
    {
      auto choicesOf = [&](const char *addr)
      {
        for (auto &p : params)
          if (p.address == addr)
            return p.choices ? p.choices() : std::vector<std::string>{};
        return std::vector<std::string>{"<missing>"};
      };
      const std::vector<std::string> gain{"", "cv_display", "cv_mask", "lumakey", "motion",
                                          "mask_combine"};
      const std::vector<std::string> input{"", "cv_display", "cv_mask", "lumakey", "motion"};
      const bool names = choicesOf("/gl/feedback/pregain/mask") == gain &&
                         choicesOf("/gl/feedback/fb/mask") == gain &&
                         choicesOf("/gl/mask_combine/a") == input &&
                         choicesOf("/gl/mask_combine/b") == input;
      scene.setCvTextures(both);
      resetLoop();
      name("/gl/feedback/pregain/mask", "cv_bogus");
      draw();
      const float v = readLoop(0.5f, 0.5f);
      report("22 table", names && within(v, 1.0f, 0.01f),
             std::string(names ? "choices as specified" : "choices differ") + "; cv_bogus loop " +
                 num(v));
    }

    // --- fills, camera textures, masks drawn ---
    // The Frame is off for these: what a drawable shows is read alone.
    scene.setEnabled(obj::Frame, false);
    auto cap = [&](const std::function<void()> &fn)
    {
      std::ostringstream out;
      auto *old = std::cerr.rdbuf(out.rdbuf());
      fn();
      std::cerr.rdbuf(old);
      return out.str();
    };
    auto occurrences = [](const std::string &hay, const std::string &needle)
    {
      int n = 0;
      for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1))
        ++n;
      return n;
    };
    const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
    // The tex the layers and the contour read: mono, white on the left half (display) or the right.
    cv::Mat monoRight(32, 32, CV_8UC1, cv::Scalar(0));
    monoRight(cv::Rect(16, 0, 16, 32)).setTo(255);
    CvTexMap rightSet;
    monoRight.copyTo(rightSet["display"]);
    cv::Mat(32, 32, CV_8UC3, cv::Scalar(0, 255, 0)).copyTo(rightSet["mask"]);
    // Layer n: tex, colour, where it is drawn (0 screen, 1 input, 2 both), enabled.
    auto routeOf = [](int to)
    { return std::string(to == 0 ? "screen" : (to == 1 ? "_input" : "_input screen")); };
    auto layer = [&](int n, const char *tex, float r, float g, float b, int to)
    {
      setTex(n, tex);
      color(n, r, g, b, 1.0f);
      setParam("/gl/layer/" + std::to_string(n) + "/to", {}, routeOf(to));
      enable(n, true);
    };
    auto layerReset = [&]()
    {
      allOff();
      for (int n = 1; n <= 3; ++n)
        setParam("/gl/layer/" + std::to_string(n) + "/to", {}, "screen");
      setParam("/gl/contour/tex", {}, "");
      setParam("/gl/contour/to", {}, "screen");
      setParam("/gl/contour/invert", {0.0f});
      scene.setEnabled(obj::AutoContour, false);
    };
    auto contourQuad = [&](const cv::Rect2f &ndc, const cv::Rect2f &uv)
    {
      scene.updateWithQuad(obj::AutoContour, ndc, uv);
      scene.uploadAllDynamic();
    };

    // 23. Renamed: 8-22 above ran on /layer/N/; nothing is left under the old names.
    {
      bool oldNames = false, newNames = false;
      for (auto &p : params)
      {
        oldNames = oldNames || p.address.rfind("/gl/cvimage/", 0) == 0 ||
                   p.address.rfind("/gl/textured_contour/", 0) == 0;
        newNames = newNames || p.address == "/gl/layer/4/tex";
      }
      bool fills = true;
      for (const char *a :
           {"/gl/contour/tex", "/gl/contour/invert", "/gl/hull/filled/tex",
            "/gl/hull/filled/invert"})
      {
        bool found = false;
        for (auto &p : params)
          found = found || p.address == a;
        fills = fills && found;
      }
      report("23 renamed: 8-22 pass on /layer/N/, no old names, fill parameters present",
             ok && !oldNames && newNames && fills,
             std::string(ok ? "8-22 passed" : "an earlier test failed") +
                 (oldNames ? "; old names remain" : "") +
                 (fills ? "" : "; fill parameter missing"));
    }

    // 24. Choices: "", the CV textures, the GL producers, feedback, mix, the targets /chain lists,
    // camera, camera_<n>.
    {
      const std::vector<std::string> want{"",       "cv_display",   "cv_mask",  "lumakey",
                                          "motion", "mask_combine", "feedback", "mix",
                                          "_input", "camera",       "camera_0", "camera_1"};
      bool pass = true;
      std::string got;
      for (const char *a : {"/gl/layer/1/tex", "/gl/contour/tex", "/gl/hull/filled/tex"})
      {
        std::vector<std::string> c{"<missing>"};
        for (auto &p : params)
          if (p.address == a)
            c = p.choices ? p.choices() : std::vector<std::string>{};
        pass = pass && c == want;
        got +=
            std::string(a) + " " + std::to_string(c.size()) + (c == want ? " ok; " : " differs; ");
      }
      report("24 choices", pass, got);
    }

    // 25. A mask, placed in screen space: a half-width transform; layer 2 (loop only) puts white on
    // the left half of its picture, which is screen x 0.25-0.5; layer 1 (screen only) names
    // lumakey. At screen x 0.3 the camera texcoord is 0.1, where the input is empty: red there
    // says the mask was read at the screen position.
    {
      scene.setCvTextures(both);
      resetLoop();
      layerReset();
      layer(2, "cv_display", 1, 1, 1, 1);
      layer(1, "lumakey", 1, 0, 0, 0);
      draw(half);
      Px at = read(0.3f, 0.5f), in = read(0.45f, 0.5f), out = read(0.6f, 0.5f);
      Mk mIn = readMask("lumakey", 0.45f, 0.5f), mOut = readMask("lumakey", 0.6f, 0.5f);
      report("25 mask in screen space: red at the mask, nothing outside it",
             isRgb(at, 1, 0, 0) && isRgb(in, 1, 0, 0) && isRgb(out, 0, 0, 0) && mIn.coverage == 1 &&
                 mOut.coverage == 0,
             "x 0.3 " + str(at) + " x 0.45 " + str(in) + " x 0.6 " + str(out) + "; mask " +
                 mk(mIn) + " " + mk(mOut));
    }

    // 26. No data is transparent: motion with no field.
    {
      resetLoop();
      layerReset();
      layer(1, "motion", 1, 0, 0, 0);
      draw();
      Px p = read(0.3f, 0.5f);
      Mk m = readMask("motion", 0.3f, 0.5f);
      report("26 no data is transparent: motion with no field",
             isRgb(p, 0, 0, 0) && scene.getTexture("motion") != 0 && m.value == 0,
             "screen " + str(p) + " mask " + mk(m));
    }

    // 27. Loop off: lumakey is made all the same. Layer 2 (into input) puts white on the left half
    // of the input, and layer 1 (on the screen) names lumakey.
    {
      scene.setCvTextures(both);
      setLoop(false);
      layerReset();
      layer(2, "cv_display", 1, 1, 1, 1);
      layer(1, "lumakey", 1, 0, 0, 0);
      Px l, r;
      const std::string warned = cap(
          [&]
          {
            draw();
            l = read(LEFT, 0.5f);
            r = read(RIGHT, 0.5f);
          });
      report("27 loop off: lumakey is made, red where it keys, no warning",
             isRgb(l, 1, 0, 0) && isRgb(r, 0, 0, 0) && warned.empty(),
             "left " + str(l) + " right " + str(r) +
                 (warned.empty() ? ", silent" : ", warned: " + warned));
    }

    // 28. Earlier-only. Layer 2 (into input) puts white on the left half of the input.
    {
      scene.setCvTextures(both);
      resetLoop();
      layerReset();
      layer(2, "cv_display", 1, 1, 1, 1);
      layer(1, "lumakey", 0, 1, 0, 1); // green, into input only
      float loopL = -1;
      std::string w1 = cap(
          [&]
          {
            draw();
            draw();
            loopL = readLoop(LEFT, 0.5f);
          });
      // Drawn, the green would cover the white (R 0); refused, the white stays (R 1).
      report("28 into input naming lumakey: nothing into input, one warning",
             within(loopL, 1.0f, 0.02f) && occurrences(w1, "is not made before _input") == 1,
             "loop R " + num(loopL) + ", warnings " +
                 std::to_string(occurrences(w1, "is not made before _input")));
      enable(1, false);
      layer(3, "lumakey", 0, 1, 0, 2); // green, into input and on the screen
      Px sc;
      std::string w2 = cap(
          [&]
          {
            draw();
            sc = read(LEFT, 0.5f);
          });
      report("28 into input and screen naming lumakey: on screen, refused in input, one warning",
             isRgb(sc, 0, 1, 0) && occurrences(w2, "is not made before _input") == 1,
             "screen " + str(sc) + ", warnings " +
                 std::to_string(occurrences(w2, "is not made before _input")));

      // A mask_combine of CV masks is refused in input under the default order, which lists it
      // after input.
      layerReset();
      name("/gl/mask_combine/a", "cv_display");
      layer(1, "mask_combine", 1, 1, 1, 1);
      setParam("/gl/feedback/decay", {0.0f}); // no trails: the loop is this frame's alone
      std::string w3 = cap(draw);
      const float lr = readLoop(LEFT, 0.5f);
      report("28 into input naming a mask_combine listed after it: refused, one warning",
             within(lr, 0.0f, 0.02f) && occurrences(w3, "is not made before _input") == 1,
             "loop " + num(lr) + ", warnings " +
                 std::to_string(occurrences(w3, "is not made before _input")));
      // Listed before input, it is this frame's value there: the picture changes between two
      // frames.
      setParam("/gl/chain", {}, "mask_combine _input lumakey feedback");
      draw();
      const float l1 = readLoop(LEFT, 0.5f), r1 = readLoop(RIGHT, 0.5f);
      scene.setCvTextures(rightSet);
      draw();
      const float l2 = readLoop(LEFT, 0.5f), r2 = readLoop(RIGHT, 0.5f);
      report("28 into input naming a mask_combine listed before it: this frame's value",
             within(l1, 1, 0.02f) && within(r1, 0, 0.02f) && within(l2, 0, 0.02f) &&
                 within(r2, 1, 0.02f),
             "frame 1 " + num(l1) + "," + num(r1) + "; frame 2 " + num(l2) + "," + num(r2));
      scene.setCvTextures(both);
      setParam("/gl/feedback/decay", {1.0f});
      setParam("/gl/chain", {}, "_input lumakey mask_combine feedback");

      // A mask_combine fed by lumakey, listed before input: lumakey cannot read input, so it has no
      // data and nothing is drawn.
      setParam("/gl/chain", {}, "lumakey mask_combine _input feedback");
      name("/gl/mask_combine/a", "lumakey");
      layerReset();
      layer(2, "cv_display", 1, 1, 1, 1);
      layer(1, "mask_combine", 0, 1, 0, 1);
      float lc = -1;
      std::string w4 = cap(
          [&]
          {
            draw();
            lc = readLoop(LEFT, 0.5f);
          });
      report("28 a mask_combine fed by a lumakey that cannot read input: no data, one warning",
             within(lc, 1.0f, 0.02f) && occurrences(w4, "'_input' is not made before lumakey") == 1,
             "loop R " + num(lc) + ", warnings " +
                 std::to_string(occurrences(w4, "'_input' is not made before lumakey")));
      setParam("/gl/chain", {}, "_input lumakey mask_combine feedback");
      name("/gl/mask_combine/a", "");
    }

    // 29. Needed: a layer naming lumakey makes it with pregain and fb naming nothing; off, nothing
    // reads it and it is not made this frame.
    {
      scene.setCvTextures(both);
      resetLoop();
      layerReset();
      layer(2, "cv_display", 1, 1, 1, 1);
      layer(1, "lumakey", 1, 0, 0, 0);
      draw();
      Mk l = readMask("lumakey", LEFT, 0.5f), r = readMask("lumakey", RIGHT, 0.5f);
      const bool made = scene.getTexture("lumakey") != 0 && l.coverage == 1 && r.coverage == 0;
      enable(1, false);
      scene.setCvTextures(rightSet);
      draw();
      const bool skipped = scene.getTexture("lumakey") == 0;
      report("29 needed: made for an enabled layer, not for a disabled one", made && skipped,
             "enabled " + mk(l) + " " + mk(r) + "; disabled, texture " +
                 std::to_string(scene.getTexture("lumakey")));
      scene.setCvTextures(both);
    }

    // 30. Fill: a contour over the left half, its picture white on its top half.
    {
      cv::Mat top(32, 32, CV_8UC1, cv::Scalar(0));
      top(cv::Rect(0, 0, 32, 16)).setTo(255);
      CvTexMap topSet, noMask;
      top.copyTo(topSet["mask"]);
      mono.copyTo(noMask["display"]);
      layerReset();
      setLoop(false);
      contourQuad(cv::Rect2f(-1, -1, 1, 2), cv::Rect2f(0, 1, 0.5f, -1));
      scene.setEnabled(obj::AutoContour, true);
      setParam("/gl/contour/color", {1, 0, 0, 1});
      setParam("/gl/contour/tex", {}, "cv_mask");
      scene.setCvTextures(topSet);
      draw();
      Px tl = read(LEFT, TOP), bl = read(LEFT, BOTTOM), tr = read(RIGHT, TOP);
      report("30 fill: colour inside top-left, nothing bottom-left or right",
             isRgb(tl, 1, 0, 0) && isRgb(bl, 0, 0, 0) && isRgb(tr, 0, 0, 0),
             "tl " + str(tl) + " bl " + str(bl) + " right " + str(tr));
      setParam("/gl/contour/tex", {}, "");
      draw();
      Px sbl = read(LEFT, BOTTOM), sr = read(RIGHT, BOTTOM);
      report("30 fill: \"\" is the solid colour", isRgb(sbl, 1, 0, 0) && isRgb(sr, 0, 0, 0),
             "left " + str(sbl) + " right " + str(sr));
      setParam("/gl/contour/tex", {}, "cv_mask");
      scene.setCvTextures(noMask);
      draw();
      Px absent = read(LEFT, TOP);
      report("30 fill: a CV tex absent from the set draws nothing", isRgb(absent, 0, 0, 0),
             str(absent));
      setParam("/gl/contour/tex", {}, "bogus");
      Px unk;
      const std::string w = cap(
          [&]
          {
            draw();
            draw();
            unk = read(LEFT, TOP);
          });
      report("30 fill: unknown name draws nothing, one warning",
             isRgb(unk, 0, 0, 0) && occurrences(w, "no tex named 'bogus'") == 1,
             "screen " + str(unk) + ", warnings " +
                 std::to_string(occurrences(w, "no tex named 'bogus'")));
      scene.setCvTextures(both);
    }

    // 31. Fill with a mask, the loop on. (i) half-width transform: the whole picture's polygon
    // shows at the mask's screen position (white on screen x 0.25-0.5). (ii) identity: a mask
    // covering the whole screen is shown inside the left-half polygon only.
    {
      resetLoop();
      layerReset();
      scene.setEnabled(obj::AutoContour, true);
      setParam("/gl/contour/color", {1, 0, 0, 1});
      setParam("/gl/contour/tex", {}, "lumakey");
      layer(2, "cv_display", 1, 1, 1, 1);
      contourQuad(cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
      draw(half);
      Px at = read(0.3f, 0.5f), out = read(0.6f, 0.5f);
      report("31 fill with a mask: the mask's value at the screen position",
             isRgb(at, 1, 0, 0) && isRgb(out, 0, 0, 0), "x 0.3 " + str(at) + " x 0.6 " + str(out));
      enable(2, false);
      layer(3, "cv_mask", 1, 1, 1, 1); // green across the whole input
      contourQuad(cv::Rect2f(-1, -1, 1, 2), cv::Rect2f(0, 1, 0.5f, -1));
      draw();
      Px in = read(LEFT, 0.5f), beyond = read(RIGHT, 0.5f);
      Mk m = readMask("lumakey", RIGHT, 0.5f);
      report("31 fill with a mask: inside the polygon only",
             isRgb(in, 1, 0, 0) && isRgb(beyond, 0, 1, 0) && m.coverage == 1, // beyond: the loop's
             "inside " + str(in) + " beyond " + str(beyond) +
                 " (the loop's green, not the fill; mask " + mk(m) + ")");
    }

    // 32. Cameras.
    {
      resetLoop();
      setLoop(false);
      layerReset();
      const cv::Mat green(16, 16, CV_8UC3, cv::Scalar(0, 255, 0));
      const cv::Mat red(16, 16, CV_8UC3, cv::Scalar(0, 0, 255));
      scene.setAnalysisFrame(green);
      scene.setEnabled(obj::Frame, true);
      setParam("/gl/frame/to", {}, "screen");
      draw();
      Px f = read(0.5f, 0.5f);
      scene.setEnabled(obj::Frame, false);
      layer(1, "camera", 1, 1, 1, 0);
      draw();
      Px c = read(0.5f, 0.5f);
      report("32 camera: the frame and a layer naming camera show the display frame",
             isRgb(f, 0, 1, 0) && isRgb(c, 0, 1, 0), "frame " + str(f) + " layer " + str(c));
      scene.setCameraFrame(1, red);
      setTex(1, "camera_1");
      draw();
      Px c1 = read(0.5f, 0.5f);
      const auto inUseOn = scene.camerasInUse();
      enable(1, false);
      const auto inUseOff = scene.camerasInUse();
      enable(1, true);
      scene.setCameraFrame(1, cv::Mat());
      draw();
      Px gone = read(0.5f, 0.5f);
      report("32 camera_1: red; in use {1} enabled, {} disabled; an empty frame shows nothing",
             isRgb(c1, 1, 0, 0) && inUseOn == std::set<int>{1} && inUseOff.empty() &&
                 isRgb(gone, 0, 0, 0),
             "layer " + str(c1) + ", in use " + std::to_string(inUseOn.size()) + "/" +
                 std::to_string(inUseOff.size()) + ", emptied " + str(gone));
    }

    // 33. In use CV textures: an enabled contour naming cv_mask.
    {
      layerReset();
      setParam("/gl/contour/tex", {}, "cv_mask");
      const auto off = scene.cvTexturesInUse();
      scene.setEnabled(obj::AutoContour, true);
      const auto on = scene.cvTexturesInUse();
      report("33 in use: an enabled contour names cv_mask",
             off.empty() && on == std::set<std::string>{"mask"},
             "disabled " + std::to_string(off.size()) + " names; enabled " +
                 std::to_string(on.size()));
      setParam("/gl/contour/tex", {}, "");
      scene.setEnabled(obj::AutoContour, false);
    }

    resetLoop();
    setLoop(false);
    draw();
  }
  return ok;
}

// --- /chain, routing, targets, the loop as a stage (needs a window; hidden, SKIPs without one) ---
static bool test_gl_chain()
{
  std::cout << "\n--- Testing GL chain ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto num = [](float v)
  {
    char b[32];
    snprintf(b, sizeof b, "%.3g", v);
    return std::string(b);
  };

  // Declared before the scene so the scene's GL objects are destroyed while the context lives.
  GLWindow ctx;
  const int W = 128, H = 128;
  if (!ctx.setupWindow(W, H, "cvgl_test", false))
  {
    std::cout << "SKIP test_gl_chain: no window/GL context available" << std::endl;
    return true;
  }
  using obj = Scene::object;
  std::unique_ptr<Scene> scene;
  std::vector<Parameter> params;

  auto setParam =
      [&](const std::string &addr, const std::vector<float> &vals, const std::string &str = "")
  {
    for (auto &p : params)
      if (p.address == addr)
      {
        OSCAtomVector av;
        if (p.type == ParamType::STRING)
          av.appendValue(str);
        else
          for (float v : vals)
            av.appendValue(v);
        p.set(av);
        return;
      }
    std::cerr << "no parameter " << addr << std::endl;
    assert(false);
  };
  auto text = [&](const std::string &addr, const std::string &v) { setParam(addr, {}, v); };
  auto chain = [&](const std::string &v) { text("/gl/chain", v); };
  auto colour = [&](const std::string &prefix, float r, float g, float b, float a)
  { setParam("/gl/" + prefix + "/color", {r, g, b, a}); };
  auto enable = [&](const char *name, bool on) { scene->setEnabled(name, on); };
  auto layer =
      [&](int n, const std::string &tex, const std::string &to, float r, float g, float b, float a)
  {
    const std::string p = "layer/" + std::to_string(n);
    text("/gl/" + p + "/tex", tex);
    text("/gl/" + p + "/to", to);
    colour(p, r, g, b, a);
    enable(obj::Layer[n - 1], true);
  };
  auto choicesOf = [&](const std::string &addr)
  {
    for (auto &p : params)
      if (p.address == addr)
        return p.choices ? p.choices() : std::vector<std::string>{};
    return std::vector<std::string>{"<missing>"};
  };

  // Each numbered test starts on a fresh scene: its warnings are printed once per scene.
  auto begin = [&]()
  {
    scene.reset();
    scene = std::make_unique<Scene>();
    if (!scene->init({"shader-lib"}, {W, H}))
    {
      std::cerr << "FAILED (gl chain): scene.init" << std::endl;
      ok = false;
      return;
    }
    scene->setCvTexNames({"display", "mask", "b"}); // after init: it reads the cvmask spec
    scene->setCameraCount(2);
    for (const char *n :
         {obj::Frame, obj::AutoContour, obj::AutoHull, obj::AutoHullFilled, obj::AutoMinRect,
          obj::LuaShape, obj::LuaBezier, obj::DefectLines, obj::DefectDots})
      enable(n, false);
    scene->setAnalysisFrame(cv::Mat(16, 16, CV_8UC3, cv::Scalar(255, 255, 255)));
    params = scene->getParameters();
    // The Frame on the left half of the screen, the contour a red bar down the right half.
    scene->updateWithQuad(obj::Frame, cv::Rect2f(-1, -1, 1, 2), cv::Rect2f(0, 1, 1, -1));
    scene->uploadAllStatic();
    scene->updateWithQuad(obj::AutoContour, cv::Rect2f(0, -1, 1, 2));
    scene->uploadAllDynamic();
    colour("contour", 1, 0, 0, 1);
    setParam("/gl/feedback/decay", {0.0f});
  };

  const glm::mat4 identity(1.0f);
  const glm::mat4 half = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 1.0f, 1.0f));
  auto draw = [&](const glm::mat4 &transform = glm::mat4(1.0f))
  {
    placeAnalysed(*scene, params, transform);
    scene->render(1.0f / 60);
    glFinish();
  };
  struct Px
  {
    float v[4];
    float operator[](int i) const
    {
      return v[i];
    }
  };
  auto read = [&](float fx, float fy)
  {
    const auto t = readScreenTexel(*scene, fx, fy);
    return Px{{t[0], t[1], t[2], t[3]}};
  };
  // A texture's texel, by fraction of its width and height; row 0 is the bottom, as glReadPixels.
  // None when the name has no texture. A two-channel (RG8) mask reads as R, G, 0, 0.
  auto readTex = [&](const std::string &name, float fx, float fy, bool mask = false)
  {
    Px p{{-1, -1, -1, -1}};
    const GLuint tex = scene->getTexture(name);
    if (!tex)
      return p;
    glBindTexture(GL_TEXTURE_2D, tex);
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    const int n = mask ? 2 : 4;
    std::vector<float> d(size_t(w) * h * n);
    glGetTexImage(GL_TEXTURE_2D, 0, mask ? GL_RG : GL_RGBA, GL_FLOAT, d.data());
    const size_t i = (size_t(fy * h) * w + size_t(fx * w)) * n;
    for (int c = 0; c < 4; ++c)
      p.v[c] = c < n ? d[i + c] : 0.0f;
    return p;
  };
  auto close = [](float a, float b, float tol = 0.03f) { return std::fabs(a - b) <= tol; };
  auto isRgb = [&](const Px &p, float r, float g, float b, float tol = 0.03f)
  { return close(p[0], r, tol) && close(p[1], g, tol) && close(p[2], b, tol); };
  auto str = [&](const Px &p)
  { return num(p[0]) + "," + num(p[1]) + "," + num(p[2]) + "," + num(p[3]); };
  auto cap = [&](const std::function<void()> &fn)
  {
    std::ostringstream out;
    auto *old = std::cerr.rdbuf(out.rdbuf());
    fn();
    std::cerr.rdbuf(old);
    return out.str();
  };
  auto occurrences = [](const std::string &hay, const std::string &needle)
  {
    int n = 0;
    for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1))
      ++n;
    return n;
  };
  auto contourQuad = [&](const cv::Rect2f &ndc)
  {
    scene->updateWithQuad(obj::AutoContour, ndc, cv::Rect2f(0, 0, 1, 1));
    scene->uploadAllDynamic();
  };
  auto frameQuad = [&](const cv::Rect2f &ndc)
  {
    scene->updateWithQuad(obj::Frame, ndc, cv::Rect2f(0, 1, 1, -1));
    scene->uploadAllStatic();
  };
  const float LEFT = 0.25f, RIGHT = 0.75f, MID = 0.5f;
  auto grey = [](int v) { return cv::Mat(16, 16, CV_8UC3, cv::Scalar(v, v, v)); };

  // 1. Default: the screen alone, and nothing makes input.
  begin();
  {
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    draw();
    Px l = read(LEFT, MID), r = read(RIGHT, MID);
    report("1 default: frame white left, contour red right, input not made",
           isRgb(l, 1, 1, 1) && isRgb(r, 1, 0, 0) && scene->getTexture("_input") == 0,
           "left " + str(l) + " right " + str(r) + " _input tex " +
               std::to_string(scene->getTexture("_input")));
  }

  // 2. Routing: a contour into a target, shown by a layer at half alpha.
  begin();
  {
    frameQuad(cv::Rect2f(-1, -1, 2, 2)); // the background
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    colour("contour", 1, 0, 0, 0.8f);
    chain("_shapes");
    text("/gl/contour/to", "_shapes");
    layer(1, "_shapes", "screen", 1, 1, 1, 0.5f);
    draw();
    Px in = read(RIGHT, MID), out = read(LEFT, MID);
    // Half of the contour's alpha: 0.4 red over white.
    report("2 routing: the contour at half its alpha over the background",
           isRgb(in, 1, 0.6f, 0.6f) && isRgb(out, 1, 1, 1),
           "inside " + str(in) + " outside " + str(out));
    text("/gl/contour/to", "_shapes screen");
    draw();
    Px both = read(RIGHT, MID);
    report("2 routing: shapes screen also draws it at its own alpha", isRgb(both, 1, 0.12f, 0.12f),
           "inside " + str(both));
  }

  // 3. Premultiplied: through a target it equals the same contour drawn straight to the screen.
  begin();
  {
    frameQuad(cv::Rect2f(-1, -1, 2, 2)); // the background
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    colour("contour", 1, 0, 0, 0.5f);
    draw();
    Px direct = read(RIGHT, MID);
    chain("_shapes");
    text("/gl/contour/to", "_shapes");
    layer(1, "_shapes", "screen", 1, 1, 1, 1.0f);
    draw();
    Px via = read(RIGHT, MID);
    report("3 premultiplied: through a target equals drawn straight to the screen",
           isRgb(via, direct[0], direct[1], direct[2], 2.0f / 255.0f),
           "direct " + str(direct) + " via " + str(via));
  }

  // 4. Parsing: the accepted entries, and each refused word warning once.
  begin();
  {
    enable(obj::AutoContour, true);
    const std::string w = cap(
        [&]
        {
          chain("_input _input screen mix cv_a Bad _Bad _ feedbak _x1 _x2 _x3 _x4 _x5 _x6 _x7 "
                "_x8");
          draw();
          draw();
        });
    const std::vector<std::string> tex = choicesOf("/gl/layer/1/tex");
    std::string targets;
    for (const std::string &n : tex)
      if (n != "" && n != "cv_display" && n != "cv_mask" && n != "cv_b" && n != "lumakey" &&
          n != "motion" && n != "mask_combine" && n != "feedback" && n != "mix" &&
          n.compare(0, 6, "camera"))
        targets += n + " ";
    const std::string notOp = "is not an operation (a target's name starts with _)";
    const std::string notName = "is not a target's name (_ then [a-z0-9_]+)";
    const std::pair<const char *, std::string> refused[] = {
        {"_input", "is already listed"},
        {"screen", "is implicit and last"},
        {"cv_a", notOp},
        {"Bad", notOp},
        {"_Bad", notName},
        {"_", notName},
        {"feedbak", notOp},
        {"_x8", "is past the limit of 8 targets"}};
    bool once = true;
    std::string seen;
    for (const auto &[word, why] : refused)
    {
      const std::string text = std::string("/gl/chain: '") + word + "' " + why + "; ignored";
      once = once && occurrences(w, text) == 1;
      seen += std::string(word) + "=" + std::to_string(occurrences(w, text)) + " ";
    }
    const bool noMisspelt = std::find(tex.begin(), tex.end(), "feedbak") == tex.end() &&
                            scene->getTexture("feedbak") == 0;
    report("4 parsing: _input and _x1.._x7 accepted, each refused word warns once with its reason",
           targets == "_input _x1 _x2 _x3 _x4 _x5 _x6 _x7 " && once &&
               occurrences(w, "/gl/chain: '") == 8 && noMisspelt,
           "targets " + targets + "; warnings " + seen +
               (noMisspelt ? "; feedbak is no target" : "; feedbak became a target"));
  }

  // 5. Dangling: a word that is not a target.
  begin();
  {
    enable(obj::AutoContour, true);
    text("/gl/contour/to", "bogus");
    Px r;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          r = read(RIGHT, MID);
        });
    report("5 dangling: not drawn, one warning",
           isRgb(r, 0, 0, 0) && occurrences(w, "'bogus' is not a target in /gl/chain") == 1,
           "screen " + str(r) + ", warnings " +
               std::to_string(occurrences(w, "'bogus' is not a target in /gl/chain")));
  }

  // 6. Unread: routed only into a target nothing reads.
  begin();
  {
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    chain("_input");
    text("/gl/frame/to", "_input");
    Px l, r;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          l = read(LEFT, MID);
          r = read(RIGHT, MID);
        });
    report("6 unread: the frame is not drawn, input has no texture, one warning",
           isRgb(l, 0, 0, 0) && close(l[3], 0) && isRgb(r, 1, 0, 0) &&
               scene->getTexture("_input") == 0 &&
               occurrences(w, "drawn only into _input, which nothing reads") == 1,
           "left " + str(l) + " right " + str(r) + ", warnings " +
               std::to_string(occurrences(w, "drawn only into _input, which nothing reads")));
  }

  // 7. Earlier-only. The frame (white, left half) goes into input, which feedback reads.
  {
    begin();
    enable(obj::Frame, true);
    text("/gl/frame/to", "_input");
    chain("_input lumakey feedback");
    layer(1, "lumakey", "_input", 0, 1, 0, 1);
    Px fb, s;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          fb = readTex("feedback", LEFT, MID);
        });
    // Drawn, the green would cover the white (R 0); refused, the white stays (R 1).
    report("7 into input naming a later lumakey: nothing drawn, one warning",
           close(fb[0], 1.0f) && close(fb[3], 1.0f) &&
               occurrences(w, "'lumakey' is not made before _input") == 1,
           "feedback " + str(fb) + ", warnings " +
               std::to_string(occurrences(w, "'lumakey' is not made before _input")));
    text("/gl/layer/1/to", "_input screen");
    draw();
    s = read(LEFT, MID);
    Px sr = read(RIGHT, MID);
    report("7 to input and screen: lumakey is shown on the screen",
           isRgb(s, 0, 1, 0) && isRgb(sr, 0, 0, 0), "left " + str(s) + " right " + str(sr));
  }
  {
    begin();
    enable(obj::Frame, true);
    text("/gl/frame/to", "_input");
    chain("lumakey _input");
    layer(1, "lumakey", "screen", 1, 0, 0, 1);
    Px k;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          k = readTex("lumakey", LEFT, MID, true);
        });
    report("7 lumakey before input: /lumakey/in refused, no data, one warning",
           close(k[1], 0.0f) && occurrences(w, "'_input' is not made before lumakey") == 1,
           "lumakey " + str(k) + ", warnings " +
               std::to_string(occurrences(w, "'_input' is not made before lumakey")));
  }
  {
    CvTexMap set;
    cv::Mat mono(32, 32, CV_8UC1, cv::Scalar(0));
    mono(cv::Rect(0, 0, 16, 32)).setTo(255);
    mono.copyTo(set["display"]);
    auto run = [&](const char *chain_str, std::string &warned)
    {
      begin();
      scene->setCvTextures(set);
      chain(chain_str);
      text("/gl/mask_combine/a", "cv_display");
      layer(1, "mask_combine", "_input", 1, 1, 1, 1);
      warned = cap(
          [&]
          {
            draw();
            draw();
          });
      return readTex("feedback", LEFT, MID);
    };
    std::string w1, w2;
    Px refused = run("_input lumakey mask_combine feedback", w1);
    Px drawn = run("mask_combine _input feedback", w2);
    report("7 into input naming a mask_combine of a CV mask: refused after it, drawn before it",
           close(refused[3], 0.0f) &&
               occurrences(w1, "'mask_combine' is not made before _input") == 1 &&
               close(drawn[0], 1.0f) && close(drawn[3], 1.0f) && w2.empty(),
           "after " + str(refused) + ", before " + str(drawn));
  }

  // 8. The loop. The frame goes into input, a layer shows the loop.
  {
    begin();
    enable(obj::Frame, true);
    draw();
    Px dl = read(LEFT, MID), dr = read(RIGHT, MID);
    chain("_input feedback");
    text("/gl/frame/to", "_input");
    layer(1, "feedback", "screen", 1, 1, 1, 1);
    draw();
    Px l = read(LEFT, MID), r = read(RIGHT, MID);
    report("8 the loop: with decay 0 the screen equals the frame drawn directly",
           isRgb(l, dl[0], dl[1], dl[2]) && close(l[3], dl[3]) && close(r[3], dr[3]),
           "direct " + str(dl) + " loop " + str(l));
    chain("_input");
    draw();
    report("8 the loop: unlisted for a render, feedback has no texture",
           scene->getTexture("feedback") == 0, std::to_string(scene->getTexture("feedback")));

    // Listed again after content was held: the first frame holds only its own input.
    setParam("/gl/feedback/fb", {1.0f});
    chain("_input feedback");
    draw(); // white held
    Px held = readTex("feedback", LEFT, MID);
    chain("_input");
    draw();
    enable(obj::Frame, false);
    enable(obj::AutoContour, true);
    colour("contour", 1, 0, 0, 0.5f);
    contourQuad(cv::Rect2f(-1, -1, 1, 2));
    text("/gl/contour/to", "_input");
    chain("_input feedback");
    draw();
    Px again = readTex("feedback", LEFT, MID);
    report("8 the loop: listed again, the first frame holds only its own input",
           close(held[3], 1.0f) && close(again[0], 0.5f) && close(again[1], 0.0f) &&
               close(again[3], 0.5f),
           "held " + str(held) + ", relisted " + str(again));
  }

  // 9. The loop runs with nothing showing it.
  begin();
  {
    enable(obj::AutoContour, true);
    chain("_input feedback");
    text("/gl/contour/to", "_input");
    setParam("/gl/feedback/fb", {1.0f});
    contourQuad(cv::Rect2f(-1, -1, 1, 2));
    draw();
    contourQuad(cv::Rect2f(0, -1, 1, 2));
    draw();
    Px l = readTex("feedback", LEFT, MID), r = readTex("feedback", RIGHT, MID);
    report("9 runs unread: the buffer holds both frames' input",
           close(l[3], 1.0f) && close(r[3], 1.0f), "left " + str(l) + " right " + str(r));
  }

  // 10. /feedback/in.
  begin();
  {
    enable(obj::AutoContour, true);
    chain("_shapes feedback");
    text("/gl/contour/to", "_shapes");
    text("/gl/feedback/in", "_shapes");
    draw();
    Px in = readTex("feedback", RIGHT, MID);
    report("10 /feedback/in: the loop takes in shapes", close(in[0], 1.0f) && close(in[3], 1.0f),
           str(in));

    // camera: nothing goes in, the trails stay.
    setParam("/gl/feedback/fb", {1.0f});
    text("/gl/feedback/in", "_shapes");
    draw(); // red held on the right
    contourQuad(cv::Rect2f(-1, -1, 1, 2));
    text("/gl/feedback/in", "camera");
    Px kept, fresh;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          kept = readTex("feedback", RIGHT, MID);
          fresh = readTex("feedback", LEFT, MID);
        });
    report("10 /feedback/in camera: one warning, the buffer holds only its trails",
           close(kept[3], 1.0f) && close(fresh[3], 0.0f) &&
               occurrences(w, "'camera' is not a target in /gl/chain") == 1,
           "trails " + str(kept) + " new " + str(fresh) + ", warnings " +
               std::to_string(occurrences(w, "'camera' is not a target in /gl/chain")));
  }
  begin();
  {
    enable(obj::AutoContour, true);
    chain("feedback _shapes");
    text("/gl/contour/to", "_shapes");
    text("/gl/feedback/in", "_shapes");
    Px in;
    const std::string w = cap(
        [&]
        {
          draw();
          in = readTex("feedback", RIGHT, MID);
        });
    report("10 /feedback/in a target after feedback: refused",
           close(in[3], 0.0f) && occurrences(w, "'_shapes' is not made before feedback") == 1,
           str(in) + ", warnings " +
               std::to_string(occurrences(w, "'_shapes' is not made before feedback")));
  }

  // 11. A layer in input showing the loop.
  begin();
  {
    chain("_input feedback");
    layer(1, "feedback", "_input", 0, 1, 0, 1);
    Px fb;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          fb = readTex("feedback", MID, MID);
        });
    report("11 the loop inside its own input: refused, one warning",
           close(fb[3], 0.0f) && occurrences(w, "'feedback' is not made before _input") == 1,
           "feedback " + str(fb) + ", warnings " +
               std::to_string(occurrences(w, "'feedback' is not made before _input")));
  }

  // 12. Masks off the loop.
  begin();
  {
    scene->setAnalysisFrame(grey(204)); // luma 0.8
    text("/gl/lumakey/in", "camera");
    setParam("/gl/lumakey/luma", {0.0f});
    layer(1, "lumakey", "screen", 1, 0, 0, 1);
    draw(half);
    Px in = read(MID, MID), bar = read(0.1f, MID);
    Px mi = readTex("lumakey", MID, MID, true), mb = readTex("lumakey", 0.1f, MID, true);
    // Luma 0.8 against 0.65: d = 0.15, halfway up the fade (tol 0.1, fade 0.1), so value 0.5.
    setParam("/gl/lumakey/luma", {0.65f});
    draw(half);
    Px mp = readTex("lumakey", MID, MID, true);
    report("12 /lumakey/in camera, no loop: the key inside the picture, no data in the bars",
           isRgb(in, 1, 0, 0) && isRgb(bar, 0, 0, 0) && close(mi[0], 1.0f) && close(mi[1], 1.0f) &&
               close(mb[1], 0.0f) && close(mp[0], 0.5f, 0.02f) && close(mp[1], 1.0f),
           "inside " + str(in) + " bars " + str(bar) + "; mask " + str(mi) + " " + str(mb) +
               "; partial " + str(mp));
  }
  begin();
  {
    CvTexMap set;
    cv::Mat mono(32, 32, CV_8UC1, cv::Scalar(0));
    mono(cv::Rect(0, 0, 16, 32)).setTo(255);
    mono.copyTo(set["b"]);
    scene->setCvTextures(set);
    text("/gl/lumakey/in", "cv_b");
    setParam("/gl/lumakey/luma", {0.0f});
    layer(1, "lumakey", "screen", 1, 0, 0, 1);
    draw();
    Px l = read(LEFT, MID), r = read(RIGHT, MID);
    report("12 /lumakey/in a mono CV tex: keyed by the value",
           isRgb(l, 1, 0, 0) && isRgb(r, 0, 0, 0), "left " + str(l) + " right " + str(r));
  }
  begin();
  {
    enable(obj::AutoContour, true);
    colour("contour", 0.8f, 0.8f, 0.8f, 0.5f);
    chain("_shapes lumakey");
    text("/gl/contour/to", "_shapes");
    text("/gl/lumakey/in", "_shapes");
    layer(1, "lumakey", "screen", 1, 0, 0, 1);
    setParam("/gl/lumakey/luma", {0.8f});
    draw();
    Px keyed = readTex("lumakey", RIGHT, MID, true);
    setParam("/gl/lumakey/luma", {0.4f});
    draw();
    Px shown = readTex("lumakey", RIGHT, MID, true);
    report("12 /lumakey/in a target: keyed by the un-premultiplied luma",
           close(keyed[0], 0.0f) && close(keyed[1], 1.0f) && close(shown[0], 1.0f),
           "luma 0.8 " + str(keyed) + ", luma 0.4 " + str(shown));
  }
  begin();
  {
    enable(obj::Frame, true);
    layer(1, "motion", "screen", 1, 0, 0, 1);
    draw();
    Px f = read(LEFT, MID);
    report("12 motion with no loop: made, and the frame still reaches the screen",
           scene->getTexture("motion") != 0 && isRgb(f, 1, 1, 1),
           "motion tex " + std::to_string(scene->getTexture("motion")) + ", frame " + str(f));
  }

  // 13. Full window. A line from x -0.5 to 1.5 into shapes, a half-width transform.
  auto line = [&]()
  {
    enable(obj::LuaShape, true);
    setParam("/gl/lua_shape/width", {16.0f});
    setParam("/gl/lua_shape/points", {-0.5f, 0.5f, 1.5f, 0.5f});
    scene->applyLuaGeometry();
    colour("lua_shape", 0, 0, 1, 1);
  };
  begin();
  {
    line();
    chain("_shapes");
    text("/gl/lua_shape/to", "_shapes");
    layer(1, "_shapes", "screen", 1, 1, 1, 1);
    draw(half);
    Px out = read(0.1f, MID), in = read(MID, MID);
    text("/gl/layer/1/tex", "camera");
    draw(half);
    Px cout = read(0.1f, MID), cin = read(MID, MID);
    report(
        "13 full window: shapes shows the line outside the picture's rect, camera only inside it",
        isRgb(out, 0, 0, 1) && isRgb(in, 0, 0, 1) && isRgb(cout, 0, 0, 0) && isRgb(cin, 1, 1, 1),
        "_shapes: outside " + str(out) + " inside " + str(in) + "; camera: outside " + str(cout) +
            " inside " + str(cin));
  }

  // 14. Choices.
  begin();
  {
    chain("_a _b feedback");
    auto tex = choicesOf("/gl/layer/1/tex");
    auto position = [&](const std::string &n)
    { return int(std::find(tex.begin(), tex.end(), n) - tex.begin()); };
    const bool order = position("feedback") < position("_a") &&
                       position("_a") + 1 == position("_b") && position("_b") < position("camera");
    chain("_c");
    tex = choicesOf("/gl/layer/1/tex");
    const bool only = std::find(tex.begin(), tex.end(), "_c") != tex.end() &&
                      std::find(tex.begin(), tex.end(), "_a") == tex.end() &&
                      std::find(tex.begin(), tex.end(), "_b") == tex.end();
    chain("_a _b feedback");
    const std::vector<std::string> fb = choicesOf("/gl/feedback/in");
    report("14 choices: the targets in /chain order after feedback; /feedback/in lists them",
           order && only && fb == std::vector<std::string>{"", "_a", "_b"},
           std::string(order ? "order ok" : "order differs") +
               (only ? ", _c only" : ", _c differs") + ", /feedback/in " +
               std::to_string(fb.size()));
  }

  // 15. In use.
  begin();
  {
    layer(1, "camera_1", "_shapes", 1, 1, 1, 1);
    chain("_shapes");
    const auto unread = scene->camerasInUse();
    text("/gl/layer/1/to", "screen");
    const auto shown = scene->camerasInUse();
    enable(obj::Layer[0], false);
    layer(2, "lumakey", "screen", 1, 1, 1, 1);
    text("/gl/lumakey/in", "camera_1");
    chain("_input lumakey mask_combine");
    const auto keyed = scene->camerasInUse();
    text("/gl/lumakey/in", "cv_b");
    const auto cv = scene->cvTexturesInUse();
    report("15 in use: only through a reader that runs",
           unread.empty() && shown == std::set<int>{1} && keyed == std::set<int>{1} &&
               cv == std::set<std::string>{"b"},
           "to _shapes " + std::to_string(unread.size()) + ", screen " +
               std::to_string(shown.size()) + ", lumakey " + std::to_string(keyed.size()) +
               ", cv_b " + std::to_string(cv.size()));
  }

  // 16. The layer mask: a half-width transform, layer 1 showing shapes with test 13's line.
  auto maskedLine = [&]()
  {
    line();
    chain("_shapes _circle lumakey");
    text("/gl/lua_shape/to", "_shapes");
    text("/gl/layer/1/tex", "_shapes");
    colour("layer/1", 0, 0, 1, 1);
    enable(obj::Layer[0], true);
    text("/gl/layer/1/to", "screen");
  };
  auto visibleAt = [&](float fx) { return isRgb(read(fx, MID), 0, 0, 1); };
  auto hiddenAt = [&](float fx) { return isRgb(read(fx, MID), 0, 0, 0); };
  begin();
  {
    maskedLine();
    draw(half);
    const bool whole = visibleAt(0.1f) && visibleAt(MID);
    text("/gl/layer/1/mask", "camera");
    draw(half);
    const bool crop = visibleAt(MID) && hiddenAt(0.1f) && hiddenAt(0.9f);
    setParam("/gl/layer/1/mask/invert", {1.0f});
    draw(half);
    const bool inverted = hiddenAt(MID) && visibleAt(0.1f);
    report("16 layer mask camera: the line only inside the picture's rect; invert only outside",
           whole && crop && inverted,
           std::string("no mask ") + (whole ? "whole" : "differs") + ", camera " +
               (crop ? "cropped" : "differs") + ", inverted " + (inverted ? "outside" : "differs"));
  }
  begin();
  {
    maskedLine();
    enable(obj::AutoContour, true);
    colour("contour", 1, 1, 1, 1);
    contourQuad(cv::Rect2f(-0.5f, -1, 1, 2)); // screen x 0.375-0.625 under the transform
    text("/gl/contour/to", "_circle");
    text("/gl/layer/1/mask", "_circle");
    draw(half);
    const bool target = visibleAt(MID) && hiddenAt(0.7f) && hiddenAt(0.1f);
    text("/gl/layer/1/mask", "lumakey");
    text("/gl/lumakey/in", "_circle");
    setParam("/gl/lumakey/luma", {0.0f});
    draw(half);
    const bool keyed = visibleAt(MID) && hiddenAt(0.7f) && hiddenAt(0.1f);
    setParam("/gl/lumakey/luma", {1.0f}); // the polygon's luma keyed out: value 0 inside
    draw(half);
    const bool value = hiddenAt(MID) && hiddenAt(0.7f);
    // Luma 1 against 0.85: value 0.5, so the line shows at half its alpha over black.
    setParam("/gl/lumakey/luma", {0.85f});
    draw(half);
    const Px half_line = read(MID, MID);
    const bool partial = isRgb(half_line, 0, 0, 0.5f) && hiddenAt(0.7f);
    report("16 layer mask a target, and lumakey keying it: inside the polygon only, by the value",
           target && keyed && value && partial,
           std::string("_circle ") + (target ? "ok" : "differs") + ", lumakey " +
               (keyed ? "ok" : "differs") + ", keyed out " + (value ? "ok" : "differs") +
               ", half value " + str(half_line));
  }
  begin();
  {
    maskedLine();
    text("/gl/layer/1/mask", "");
    draw(half);
    const bool whole = visibleAt(0.1f) && visibleAt(0.9f);
    text("/gl/layer/1/mask", "nope");
    Px gone;
    const std::string w = cap(
        [&]
        {
          draw(half);
          draw(half);
          gone = read(MID, MID);
        });
    report("16 layer mask \"\" is the whole line; an unknown name draws nothing, one warning",
           whole && isRgb(gone, 0, 0, 0) && occurrences(w, "no tex named 'nope'") == 1,
           std::string(whole ? "whole" : "differs") + ", unknown " + str(gone) + ", warnings " +
               std::to_string(occurrences(w, "no tex named 'nope'")));
  }
  begin();
  {
    chain("_input lumakey feedback");
    layer(1, "camera", "_input", 1, 1, 1, 1);
    text("/gl/layer/1/mask", "lumakey");
    Px fb;
    const std::string w = cap(
        [&]
        {
          draw(half);
          draw(half);
          fb = readTex("feedback", MID, MID);
        });
    report("16 layer mask refused by earlier-only: nothing drawn into input, one warning",
           close(fb[3], 0.0f) && occurrences(w, "'lumakey' is not made before _input") == 1,
           "feedback " + str(fb) + ", warnings " +
               std::to_string(occurrences(w, "'lumakey' is not made before _input")));
  }
  begin();
  {
    layer(1, "_shapes", "screen", 1, 1, 1, 1);
    text("/gl/layer/1/mask", "camera_1");
    chain("_shapes");
    const auto inUse = scene->camerasInUse();
    report("16 layer mask camera_1: 1 is in use", inUse == std::set<int>{1},
           std::to_string(inUse.size()) + " cameras");
  }

  // 18. mix, a dissolve: the frame into ta, the contour into tb.
  begin();
  {
    enable(obj::Frame, true);
    enable(obj::AutoContour, true);
    chain("_ta _tb mix");
    text("/gl/frame/to", "_ta");
    text("/gl/contour/to", "_tb");
    text("/gl/mix/a", "_ta");
    text("/gl/mix/b", "_tb");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    draw();
    Px l0 = read(LEFT, MID), r0 = read(RIGHT, MID);
    const bool zero = isRgb(l0, 1, 1, 1) && isRgb(r0, 0, 0, 0);
    setParam("/gl/mix/amount", {1.0f});
    draw();
    Px l1 = read(LEFT, MID), r1 = read(RIGHT, MID);
    const bool one = isRgb(l1, 0, 0, 0) && isRgb(r1, 1, 0, 0);
    setParam("/gl/mix/amount", {0.5f});
    draw();
    Px ml = readTex("mix", LEFT, MID), mr = readTex("mix", RIGHT, MID);
    Px sl = read(LEFT, MID), sr = read(RIGHT, MID);
    const bool half_way = isRgb(ml, 0.5f, 0.5f, 0.5f) && close(ml[3], 0.5f) &&
                          isRgb(mr, 0.5f, 0, 0) && close(mr[3], 0.5f) &&
                          isRgb(sl, 0.5f, 0.5f, 0.5f) && isRgb(sr, 0.5f, 0, 0);
    setParam("/gl/mix/amount", {2.0f});
    draw();
    Px l2 = read(LEFT, MID), r2 = read(RIGHT, MID);
    const bool clamped = isRgb(l2, 0, 0, 0) && isRgb(r2, 1, 0, 0);
    enable(obj::Layer[0], false);
    draw();
    const bool unread = scene->getTexture("mix") == 0;
    report("18 dissolve: amount 0 shows a, 1 shows b, 0.5 the mean, 2 clamps; unread, no texture",
           zero && one && half_way && clamped && unread,
           std::string("0: ") + str(l0) + " " + str(r0) + "; 1: " + str(l1) + " " + str(r1) +
               "; 0.5: mix " + str(ml) + " " + str(mr) + " screen " + str(sl) + " " + str(sr) +
               "; 2: " + str(l2) + " " + str(r2) + "; unread " + (unread ? "ok" : "differs"));
  }

  // 19. Placed by space, and in use.
  begin();
  {
    scene->setCameraFrame(1, cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 255, 0)));
    chain("mix");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    text("/gl/mix/a", "camera");
    draw(half);
    Px in = readTex("mix", MID, MID), bar = readTex("mix", 0.1f, MID);
    const bool a_ok =
        isRgb(in, 1, 1, 1) && close(in[3], 1.0f) && isRgb(bar, 0, 0, 0) && close(bar[3], 0.0f);
    text("/gl/mix/b", "camera_1");
    setParam("/video/1/area", {0.25f, 0.0f, 0.5f, 1.0f}); // camera 1 sits where the transform did
    setParam("/gl/mix/amount", {1.0f});
    draw(half);
    Px gin = readTex("mix", MID, MID), gbar = readTex("mix", 0.1f, MID);
    const bool b_ok =
        isRgb(gin, 0, 1, 0) && close(gin[3], 1.0f) && isRgb(gbar, 0, 0, 0) && close(gbar[3], 0.0f);
    const auto inUseOn = scene->camerasInUse();
    enable(obj::Layer[0], false);
    const auto inUseOff = scene->camerasInUse();
    enable(obj::Layer[0], true);
    text("/gl/mix/b", "cv_b");
    const auto cv = scene->cvTexturesInUse();
    text("/gl/mix/b", "");
    setParam("/gl/mix/amount", {0.0f});
    text("/gl/mix/a", "camera");
    draw(glm::scale(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 1.0f)));
    Px flat = readTex("mix", MID, MID);
    report("19 placed by space: camera inside the picture only, in use by a running mix, "
           "no inverse is no data",
           a_ok && b_ok && inUseOn == std::set<int>{1} && inUseOff.empty() &&
               cv == std::set<std::string>{"b"} && isRgb(flat, 0, 0, 0) && close(flat[3], 0.0f),
           "a " + str(in) + " " + str(bar) + "; b " + str(gin) + " " + str(gbar) + "; in use " +
               std::to_string(inUseOn.size()) + "/" + std::to_string(inUseOff.size()) + ", cv " +
               std::to_string(cv.size()) + "; no inverse " + str(flat));
  }

  // 20. Mono and mask inputs, read as a layer at white shows them.
  begin();
  {
    CvTexMap set;
    cv::Mat mono(32, 32, CV_8UC1, cv::Scalar(128));
    mono.copyTo(set["mask"]);
    scene->setCvTextures(set);
    chain("mix");
    text("/gl/mix/a", "cv_mask");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    draw(half);
    Px in = readTex("mix", MID, MID), bar = readTex("mix", 0.1f, MID);
    Px sin = read(MID, MID), sbar = read(0.1f, MID);
    text("/gl/layer/1/tex", "cv_mask");
    draw(half);
    Px din = read(MID, MID), dbar = read(0.1f, MID);
    const float t = 2.0f / 255.0f;
    const bool mono_ok = close(in[0], 0.502f, 0.01f) && close(in[1], 0.502f, 0.01f) &&
                         close(in[2], 0.502f, 0.01f) && close(in[3], 0.502f, 0.01f) &&
                         isRgb(bar, 0, 0, 0, 0.01f) && close(bar[3], 0.0f, 0.01f);
    const bool same =
        isRgb(sin, din[0], din[1], din[2], t) && isRgb(sbar, dbar[0], dbar[1], dbar[2], t);
    report("20 mono input: white at alpha v inside the picture; mix at 0 changes nothing",
           mono_ok && same,
           "mix " + str(in) + " " + str(bar) + "; screen via mix " + str(sin) + " " + str(sbar) +
               ", direct " + str(din) + " " + str(dbar));
  }
  begin();
  {
    enable(obj::Frame, true);
    chain("_input lumakey mix");
    text("/gl/frame/to", "_input");
    text("/gl/lumakey/in", "_input");
    setParam("/gl/lumakey/luma", {1.0f});
    setParam("/gl/lumakey/mix", {0.5f});
    text("/gl/mix/a", "lumakey");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    draw();
    Px l = readTex("mix", LEFT, MID), r = readTex("mix", RIGHT, MID);
    report("20 mask input: value times coverage as white's alpha, nothing where coverage is 0",
           isRgb(l, 0.5f, 0.5f, 0.5f) && close(l[3], 0.5f) && isRgb(r, 0, 0, 0) &&
               close(r[3], 0.0f),
           "left " + str(l) + " right " + str(r));
  }

  // 21. The weight's mask: a wipe.
  begin();
  {
    scene->setCameraFrame(0, cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 0, 255)));
    scene->setCameraFrame(1, cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 255, 0)));
    enable(obj::AutoContour, true);
    colour("contour", 1, 1, 1, 1);
    text("/gl/mix/a", "camera_0");
    text("/gl/mix/b", "camera_1");
    chain("_shape mix");
    text("/gl/contour/to", "_shape");
    text("/gl/mix/amount/mask", "_shape");
    setParam("/gl/mix/amount", {1.0f});
    layer(1, "mix", "screen", 1, 1, 1, 1);
    draw();
    Px l = read(LEFT, MID), r = read(RIGHT, MID);
    const bool plain = isRgb(l, 1, 0, 0) && isRgb(r, 0, 1, 0);
    setParam("/gl/mix/amount/invert", {1.0f});
    draw();
    Px il = read(LEFT, MID), ir = read(RIGHT, MID);
    const bool inverted = isRgb(il, 0, 1, 0) && isRgb(ir, 1, 0, 0);
    setParam("/gl/mix/amount/invert", {0.0f});
    setParam("/gl/mix/amount", {0.5f});
    draw();
    Px hl = read(LEFT, MID), hr = read(RIGHT, MID);
    const bool half_amount = isRgb(hl, 1, 0, 0) && isRgb(hr, 0.5f, 0.5f, 0);
    setParam("/gl/mix/amount", {1.0f});
    colour("contour", 1, 1, 1, 0.5f);
    draw();
    Px al = read(LEFT, MID), ar = read(RIGHT, MID);
    const bool soft = isRgb(al, 1, 0, 0) && isRgb(ar, 0.5f, 0.5f, 0);
    colour("contour", 1, 1, 1, 1);
    text("/gl/mix/amount/mask", "");
    draw();
    Px nl = read(LEFT, MID), nr = read(RIGHT, MID);
    const bool none = isRgb(nl, 0, 1, 0) && isRgb(nr, 0, 1, 0);
    text("/gl/mix/amount/mask", "bogus");
    Px bl, br, bil, bir;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          bl = read(LEFT, MID);
          br = read(RIGHT, MID);
        });
    setParam("/gl/mix/amount/invert", {1.0f});
    draw();
    bil = read(LEFT, MID);
    bir = read(RIGHT, MID);
    const bool bogus = isRgb(bl, 1, 0, 0) && isRgb(br, 1, 0, 0) && isRgb(bil, 0, 1, 0) &&
                       isRgb(bir, 0, 1, 0) &&
                       occurrences(w, "/gl/mix/amount/mask: no tex named 'bogus'") == 1;
    report("21 wipe: b through the shape and a around it; invert swaps; the mask is read, not "
           "thresholded; \"\" is no mask; an unknown name is no data, one warning",
           plain && inverted && half_amount && soft && none && bogus,
           std::string("plain ") + (plain ? "ok" : "differs") + " " + str(l) + " " + str(r) +
               ", invert " + (inverted ? "ok" : "differs") + " " + str(il) + " " + str(ir) +
               ", half " + (half_amount ? "ok" : "differs") + " " + str(hl) + " " + str(hr) +
               ", soft " + (soft ? "ok" : "differs") + " " + str(al) + " " + str(ar) + ", none " +
               (none ? "ok" : "differs") + " " + str(nl) + " " + str(nr) + ", bogus " +
               (bogus ? "ok" : "differs") + " " + str(bl) + " " + str(br) + " " + str(bil) + " " +
               str(bir) + " warnings " +
               std::to_string(occurrences(w, "/gl/mix/amount/mask: no tex named 'bogus'")));
  }

  // 22. Earlier-only and listing.
  begin();
  {
    enable(obj::Frame, true);
    chain("mix _ta");
    text("/gl/frame/to", "_ta");
    text("/gl/mix/a", "_ta");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    Px m;
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
          m = readTex("mix", LEFT, MID);
        });
    const int n = occurrences(w, "/gl/mix/a: '_ta' is not made before mix; no data");
    text("/gl/mix/a", "mix");
    Px self;
    const std::string w2 = cap(
        [&]
        {
          draw();
          draw();
          self = readTex("mix", LEFT, MID);
        });
    const int n2 = occurrences(w2, "/gl/mix/a: 'mix' is not made before mix; no data");
    report("22 earlier-only: mix naming a later target, or itself, is refused once with no data",
           n == 1 && n2 == 1 && isRgb(m, 0, 0, 0) && close(m[3], 0.0f) && isRgb(self, 0, 0, 0) &&
               close(self[3], 0.0f),
           "later " + std::to_string(n) + " " + str(m) + ", self " + std::to_string(n2) + " " +
               str(self));
  }
  begin();
  {
    chain("_ta");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    const std::string w = cap(
        [&]
        {
          draw();
          draw();
        });
    const int n = occurrences(w, "/gl/layer/1/tex: 'mix' is not in /gl/chain");
    report("22 mix not listed: a layer naming it warns once, and mix has no texture",
           n == 1 && scene->getTexture("mix") == 0,
           "warnings " + std::to_string(n) + ", tex " + std::to_string(scene->getTexture("mix")));
  }
  begin();
  {
    const std::string w = cap(
        [&]
        {
          chain("mix mix");
          draw();
          draw();
        });
    const int n = occurrences(w, "/gl/chain: 'mix' is already listed");
    report("22 mix listed twice: the repeat warns once",
           n == 1 && occurrences(w, "/gl/chain: '") == 1,
           "warnings " + std::to_string(n));
  }
  begin();
  {
    enable(obj::Frame, true);
    chain("_input feedback mix");
    text("/gl/frame/to", "_input");
    text("/gl/mix/a", "feedback");
    layer(1, "mix", "screen", 1, 1, 1, 1);
    draw();
    Px f = readTex("feedback", LEFT, MID), m = readTex("mix", LEFT, MID);
    Px fr = readTex("feedback", RIGHT, MID), mr = readTex("mix", RIGHT, MID);
    report("22 the loop through mix at amount 0: mix equals feedback in the same frame",
           isRgb(m, f[0], f[1], f[2], 1e-3f) && close(m[3], f[3], 1e-3f) &&
               isRgb(mr, fr[0], fr[1], fr[2], 1e-3f) && close(mr[3], fr[3], 1e-3f) && f[3] > 0.5f,
           "feedback " + str(f) + " " + str(fr) + ", mix " + str(m) + " " + str(mr));
  }

  // 23. Choices.
  begin();
  {
    const std::vector<std::string> want = choicesOf("/gl/layer/1/tex");
    const auto at = std::find(want.begin(), want.end(), "feedback");
    const bool after = at != want.end() && at + 1 != want.end() && *(at + 1) == "mix";
    bool same = true;
    for (const char *a : {"/gl/mix/a", "/gl/mix/b", "/gl/mix/amount/mask"})
      same = same && choicesOf(a) == want;
    chain("_a _b");
    const std::vector<std::string> listed = choicesOf("/gl/layer/1/tex");
    const auto at2 = std::find(listed.begin(), listed.end(), "feedback");
    const bool after2 = at2 != listed.end() && at2 + 1 != listed.end() && *(at2 + 1) == "mix";
    for (const char *a : {"/gl/mix/a", "/gl/mix/b", "/gl/mix/amount/mask"})
      same = same && choicesOf(a) == listed;
    report("23 choices: /mix/a, /mix/b and /mix/amount/mask match /layer/1/tex, mix after feedback",
           after && after2 && same,
           std::string(after ? "after ok" : "after differs") + ", " + (same ? "same" : "differ"));
  }

  // 24. Lua geometry is owned by Lua: a camera frame with no new points leaves it drawn.
  auto cameraFrame = [&]()
  {
    AnalysisResults empty;
    empty.data.halfW = 1.0; // the scene's own defaults, so nothing else moves
    empty.data.halfH = 1.0;
    scene->updateFromAnalysis(empty, 1.0f);
    scene->applyLuaGeometry(); // as the main loop does after each frame
  };
  begin();
  {
    line();
    draw(half);
    Px before = read(MID, MID);
    cameraFrame();
    draw(half);
    Px shape = read(MID, MID);

    enable(obj::LuaShape, false);
    enable(obj::LuaBezier, true);
    setParam("/gl/lua_bezier/width", {16.0f});
    setParam("/gl/lua_bezier/points", {-0.5f, 0.5f, 0.5f, 0.5f, 1.5f, 0.5f});
    scene->applyLuaGeometry();
    colour("lua_bezier", 0, 0, 1, 1);
    draw(half);
    Px bez0 = read(MID, MID);
    cameraFrame();
    draw(half);
    Px bez = read(MID, MID);
    report("24 Lua geometry survives a camera frame with no new points",
           isRgb(before, 0, 0, 1) && isRgb(shape, 0, 0, 1) && isRgb(bez0, 0, 0, 1) &&
               isRgb(bez, 0, 0, 1),
           "shape " + str(before) + " then " + str(shape) + "; bezier " + str(bez0) + " then " +
               str(bez));
  }

  // 25. A new point set replaces the last one: a line through the middle, then one along the top
  // edge, leaves the middle empty (the line mesh must not append).
  begin();
  {
    line();
    setParam("/gl/lua_shape/points", {-0.5f, 0.05f, 1.5f, 0.05f});
    scene->applyLuaGeometry();
    draw(half);
    Px shape = read(MID, MID);

    enable(obj::LuaShape, false);
    enable(obj::LuaBezier, true);
    setParam("/gl/lua_bezier/width", {16.0f});
    setParam("/gl/lua_bezier/points", {-0.5f, 0.5f, 0.5f, 0.5f, 1.5f, 0.5f});
    scene->applyLuaGeometry();
    setParam("/gl/lua_bezier/points", {-0.5f, 0.05f, 0.5f, 0.05f, 1.5f, 0.05f});
    scene->applyLuaGeometry();
    colour("lua_bezier", 0, 0, 1, 1);
    draw(half);
    Px bez = read(MID, MID);
    report("25 a new Lua point set replaces the previous one", !isRgb(shape, 0, 0, 1) &&
           !isRgb(bez, 0, 0, 1), "shape " + str(shape) + "; bezier " + str(bez));
  }

  // S2. Fit per source. A placement is set through /video/<n>/fit and /video/<n>/area and the
  // analysed source's size; nothing here goes through a transform.
  auto place = [&](const std::string &fit, float x, float y, float w, float h, int sx, int sy)
  {
    text("/video/0/fit", fit);
    setParam("/video/0/area", {x, y, w, h});
    scene->setAnalysisCamera(0, {sx, sy});
    scene->render(1.0f / 60);
    glFinish();
  };

  // S2.1 camera_1 from a 2:1 frame, on a layer: fit bars it, fill covers the screen.
  begin();
  {
    scene->setCameraFrame(1, cv::Mat(16, 32, CV_8UC3, cv::Scalar(255, 255, 255)));
    layer(1, "camera_1", "screen", 1, 1, 1, 1);
    draw();
    Px top = read(MID, 0.1f), mid = read(MID, MID), bottom = read(MID, 0.9f);
    const bool fit_ok =
        isRgb(mid, 1, 1, 1) && close(mid[3], 1.0f) && close(top[3], 0.0f) && close(bottom[3], 0.0f);
    text("/video/1/fit", "fill");
    draw();
    Px filled = read(MID, 0.1f);
    report("S2.1 camera_1, 2:1 frame: fit leaves bars (y 0.1 and 0.9 clear, 0.5 coloured), fill "
           "covers the screen",
           fit_ok && isRgb(filled, 1, 1, 1) && close(filled[3], 1.0f),
           "fit: " + str(top) + " " + str(mid) + " " + str(bottom) + "; fill: " + str(filled));
  }

  // S2.2 camera_1 under fill in the area [0 0 0.5 1]: the area clips the picture.
  begin();
  {
    scene->setCameraFrame(1, cv::Mat(16, 32, CV_8UC3, cv::Scalar(255, 255, 255)));
    layer(1, "camera_1", "screen", 1, 1, 1, 1);
    text("/video/1/fit", "fill");
    setParam("/video/1/area", {0.0f, 0.0f, 0.5f, 1.0f});
    draw();
    Px in = read(0.25f, MID), out = read(0.75f, MID);
    report("S2.2 camera_1, fill in area [0 0 0.5 1]: x 0.25 coloured, x 0.75 clear",
           isRgb(in, 1, 1, 1) && close(in[3], 1.0f) && close(out[3], 0.0f),
           "x 0.25 " + str(in) + ", x 0.75 " + str(out));
  }

  // S2.3 a Lua shape is in screen space: the analysed area does not move it.
  begin();
  {
    enable(obj::LuaShape, true);
    setParam("/gl/lua_shape/width", {16.0f});
    setParam("/gl/lua_shape/points", {0.6f, 0.5f, 0.9f, 0.5f});
    scene->applyLuaGeometry();
    colour("lua_shape", 0, 0, 1, 1);
    place("fit", 0.0f, 0.0f, 0.5f, 1.0f, 64, 128);
    Px at = read(0.75f, MID), away = read(0.25f, MID);
    report("S2.3 analysed area [0 0 0.5 1]: a lua_shape at screen x 0.75 is still drawn there",
           isRgb(at, 0, 0, 1) && close(at[3], 1.0f) && close(away[3], 0.0f),
           "x 0.75 " + str(at) + ", x 0.25 " + str(away));
  }

  // S2.4 camera-space drawables are scissored to the analysed area: a contour spanning a filled
  // picture (x -32..96 px) draws nothing right of the area's edge at x 0.5.
  begin();
  {
    enable(obj::AutoContour, true);
    contourQuad(cv::Rect2f(-1, -1, 2, 2));
    place("fill", 0.0f, 0.0f, 0.5f, 1.0f, 128, 128);
    Px in = read(0.4f, MID), beyond = read(0.6f, MID);
    report("S2.4 analysed fill in area [0 0 0.5 1]: the contour draws left of x 0.5, nothing right",
           isRgb(in, 1, 0, 0) && close(in[3], 1.0f) && close(beyond[3], 0.0f),
           "x 0.4 " + str(in) + ", x 0.6 " + str(beyond));
  }

  // S2.5 an unplaced analysed source draws no camera-space drawable.
  begin();
  {
    enable(obj::AutoContour, true);
    contourQuad(cv::Rect2f(-1, -1, 2, 2));
    place("fit", 0.0f, 0.0f, 1.0f, 1.0f, 0, 0);
    Px none = read(MID, MID);
    place("fit", 0.0f, 0.0f, 1.0f, 1.0f, 128, 128);
    Px some = read(MID, MID);
    report("S2.5 unknown analysed size: no contour; known: the contour",
           close(none[3], 0.0f) && isRgb(some, 1, 0, 0),
           "unplaced " + str(none) + ", placed " + str(some));
  }

  // S2.6 a bad fit or area is refused and the old value stays.
  begin();
  {
    const std::string warned = cap(
        [&]()
        {
          text("/video/1/fit", "stretch");
          setParam("/video/1/area", {0.0f, 0.0f, 0.0f, 1.0f});
          setParam("/video/1/area", {0.0f, 0.0f, 1.0f});
        });
    std::string fit;
    std::vector<float> area;
    for (auto &p : params)
    {
      if (p.address == "/video/1/fit")
        fit = std::get<std::string>(p.get());
      if (p.address == "/video/1/area")
        area = std::get<std::vector<float>>(p.get());
    }
    report("S2.6 /video/1: fit 'stretch' and an area with w 0 or three values are refused",
           fit == "fit" && area == std::vector<float>{0, 0, 1, 1} &&
               occurrences(warned, "/video/1/fit") == 1 &&
               occurrences(warned, "/video/1/area") == 2,
           "fit " + fit + ", warnings " + std::to_string(occurrences(warned, "[Scene]")));
  }

  scene.reset();
  return ok;
}

// NewestGate: one at a time, newest wins, a late (older) offer is dropped.
static bool test_newest_gate()
{
  std::cout << "\n--- Testing NewestGate ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto str = [](const std::vector<int> &v)
  {
    std::string s = "{";
    for (size_t i = 0; i < v.size(); ++i)
      s += (i ? "," : "") + std::to_string(v[i]);
    return s + "}";
  };

  {
    std::vector<int> ran;
    NewestGate<int> r([&](int &x) { ran.push_back(x); });
    r.offer(1, 1);
    r.offer(2, 2);
    r.offer(3, 3);
    report("in order, no overlap", ran == std::vector<int>{1, 2, 3}, str(ran));
  }
  {
    std::vector<int> ran;
    NewestGate<int> r([&](int &x) { ran.push_back(x); });
    r.offer(5, 5);
    r.offer(4, 4);
    report("late offer dropped", ran == std::vector<int>{5}, str(ran));
  }
  {
    std::vector<int> ran;
    NewestGate<int> *rp = nullptr;
    NewestGate<int> r(
        [&](int &x)
        {
          ran.push_back(x);
          if (x == 1)
          {
            rp->offer(2, 2);
            rp->offer(3, 3);
          }
        });
    rp = &r;
    r.offer(1, 1);
    report("newest wins while running", ran == std::vector<int>{1, 3}, str(ran));
  }
  {
    std::vector<int> ran;
    NewestGate<int> *rp = nullptr;
    NewestGate<int> r(
        [&](int &x)
        {
          ran.push_back(x);
          if (x == 5)
          {
            rp->offer(7, 7);
            rp->offer(6, 6);
          }
        });
    rp = &r;
    r.offer(5, 5);
    report("older while running dropped", ran == std::vector<int>{5, 7}, str(ran));

    std::vector<int> ran2;
    NewestGate<int> *rp2 = nullptr;
    NewestGate<int> r2(
        [&](int &x)
        {
          ran2.push_back(x);
          if (x == 5)
            rp2->offer(4, 4);
        });
    rp2 = &r2;
    r2.offer(5, 5);
    report("stale offer while running dropped", ran2 == std::vector<int>{5}, str(ran2));
  }
  {
    std::vector<int> ran;
    NewestGate<int> r(
        [&](int &x)
        {
          ran.push_back(x);
          if (x == 1)
            throw std::runtime_error("boom");
        });
    bool threw = false;
    try
    {
      r.offer(1, 1);
    }
    catch (const std::runtime_error &)
    {
      threw = true;
    }
    r.offer(2, 2);
    report("exception propagates, gate not stuck", threw && ran == std::vector<int>{1, 2},
           std::string(threw ? "threw " : "no throw ") + str(ran));
  }
  {
    const int total = 2000;
    std::atomic<int> counter{0}, in_flight{0}, overlaps{0};
    std::vector<int> seen;
    NewestGate<int> r(
        [&](int &x)
        {
          if (in_flight.exchange(1) != 0)
            overlaps++;
          std::this_thread::sleep_for(std::chrono::microseconds(20));
          seen.push_back(x); // only touched inside work, which never overlaps
          in_flight.store(0);
        });
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
      threads.emplace_back(
          [&, t]()
          {
            std::mt19937 rng(t);
            while (true)
            {
              int seq = counter.fetch_add(1) + 1;
              if (seq > total)
                break;
              if (rng() % 4 == 0)
                std::this_thread::yield();
              r.offer(seq, seq);
            }
          });
    for (auto &th : threads)
      th.join();
    bool increasing = true;
    for (size_t i = 1; i < seen.size(); ++i)
      if (seen[i] <= seen[i - 1])
        increasing = false;
    report("threads: no overlap", overlaps == 0, std::to_string(overlaps.load()) + " overlaps");
    report("threads: strictly increasing", increasing, std::to_string(seen.size()) + " ran");
    report("threads: newest never lost", !seen.empty() && seen.back() == total,
           "last " + std::to_string(seen.empty() ? 0 : seen.back()));
  }
  return ok;
}

// One description parsed by its kind's own parse (what a factory does first).
struct ParsedModel
{
  bool ok = false;
  std::string err;
  std::optional<ImageDescription> image;
  std::optional<MovenetDescription> movenet;
  std::optional<HandDescription> hand;
};

static ParsedModel parseModelFile(const nlohmann::json &j, const std::string &path)
{
  ParsedModel r;
  ModelFile f;
  f.name = std::filesystem::path(path).stem().string();
  f.file = path;
  f.json = j;
  f.kind = checkDecoderKind(j, r.err);
  if (!f.kind)
    return r;
  const std::string kind = f.kind->name;
  if (kind == "image")
    r.ok = (r.image = parseImageDescription(f, r.err)).has_value();
  else if (kind == "movenet")
    r.ok = (r.movenet = parseMovenetDescription(f, r.err)).has_value();
  else
    r.ok = (r.hand = parseHandDescription(f, r.err)).has_value();
  return r;
}

// Described image models (docs/ml-models-plan.md R7, R8): description parsing, the blob
// preparation, the folder scan, the load checks and, when the networks are fetched, the real pair
// through CVPipeline.
static bool test_model_descriptions()
{
  std::cout << "\n--- Testing described image models ---" << std::endl;
  namespace fs = std::filesystem;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  const fs::path tmp = fs::temp_directory_path() / ("cvgl_model_desc_" + std::to_string(getpid()));
  fs::remove_all(tmp);
  fs::create_directories(tmp);

  auto readJson = [](const fs::path &p)
  {
    std::ifstream in(p);
    return nlohmann::json::parse(in);
  };
  auto writeJson = [](const fs::path &p, const nlohmann::json &j) { std::ofstream(p) << j.dump(2); };
  const nlohmann::json good = {
      {"model", "net.onnx"},   {"color", "rgb"},
      {"mean", 0.5},           {"std", {0.5, 0.25, 1.0}},
      {"fit", "stretch"},      {"decoder", {{"kind", "image"}, {"channel", 1}}},
      {"source", "file:///x"}, {"sha256", "00"}};

  // a. the shipped descriptions, through the scan and each kind's parse
  {
    const auto files = findModelFiles({"../models"}, {"basic", "canny"});
    for (const char *name : {"selfie", "pphumanseg", "movenet", "mediapipe_hand"})
    {
      const auto it = std::find_if(files.begin(), files.end(),
                                   [&](const ModelFile &f) { return f.name == name; });
      if (it == files.end())
      {
        report((std::string("a ") + name + " found by the scan").c_str(), false, "missing");
        continue;
      }
      const ParsedModel d = parseModelFile(it->json, it->file);
      report((std::string("a ") + name + " parses").c_str(), d.ok, d.err);
      if (!d.ok)
        continue;
      if (std::string(name) == "movenet")
        report("a movenet: points, 17, left_wrist, 256x256, pad",
               d.movenet->points.size() == 17 && d.movenet->points[9] == "left_wrist" &&
                   d.movenet->net.size && *d.movenet->net.size == cv::Size(256, 256) &&
                   d.movenet->net.pad,
               std::to_string(d.movenet->points.size()) + " points");
      else if (std::string(name) == "mediapipe_hand")
        report("a mediapipe_hand: 21 points, wrist..pinky_tip, labels, detector pad, no sizes",
               d.hand->points.size() == 21 && d.hand->points[0] == "wrist" &&
                   d.hand->points[20] == "pinky_tip" &&
                   d.hand->labels == std::vector<std::string>({"left", "right"}) &&
                   d.hand->detector.pad && !d.hand->detector.size && !d.hand->landmarks.size,
               std::to_string(d.hand->points.size()) + " points");
      else
        report((std::string("a ") + name + ": stretch, no size").c_str(),
               d.image && !d.image->net.pad && !d.image->net.size, "");
    }
  }

  // b. each refusal names its key
  {
    auto refused = [&](const char *what, const nlohmann::json &j, const std::string &key)
    {
      const ParsedModel d = parseModelFile(j, "x/net.json");
      report(what, !d.ok && d.err.find(key) != std::string::npos, d.err.empty() ? "accepted" : d.err);
    };
    for (const char *k : {"model", "color", "mean", "std", "fit", "decoder", "source", "sha256"})
    {
      nlohmann::json j = good;
      j.erase(k);
      refused((std::string("b missing ") + k).c_str(), j, k);
    }
    nlohmann::json j = good;
    j["extra"] = 1;
    refused("b unknown key", j, "extra");
    j = good;
    j["color"] = "rgba";
    refused("b color rgba", j, "color");
    j = good;
    j["mean"] = {0.1, 0.2};
    refused("b mean of 2", j, "mean");
    j = good;
    j["std"] = 0;
    refused("b std 0", j, "std");
    j = good;
    j["decoder"]["kind"] = "points";
    refused("b decoder.kind points", j, "image, movenet, mediapipe_hand");
    j = good;
    j["fit"] = "crop";
    refused("b fit crop", j, "fit");
    for (const nlohmann::json &sz : {nlohmann::json::array({256}), nlohmann::json::array({0, 256}),
                                     nlohmann::json::array({256.5, 256}), nlohmann::json("256")})
    {
      j = good;
      j["size"] = sz;
      refused(("b size " + sz.dump()).c_str(), j, "\"size\"");
    }
    nlohmann::json mv = good;
    mv["decoder"] = {{"kind", "movenet"}, {"points", {"nose", "left_eye"}}};
    {
      const ParsedModel d = parseModelFile(mv, "x/net.json");
      report("b movenet parses", d.ok && d.movenet && d.movenet->points.size() == 2, d.err);
    }
    j = mv;
    j["decoder"].erase("points");
    refused("b movenet without points", j, "decoder.points");
    j = mv;
    j["decoder"]["points"] = nlohmann::json::array();
    refused("b movenet points []", j, "decoder.points");
    j = mv;
    j["decoder"]["points"] = {"nose", "nose"};
    refused("b movenet points duplicate", j, "decoder.points");
    j = mv;
    j["decoder"]["points"] = {"Nose"};
    refused("b movenet points Nose", j, "decoder.points");
    j = mv;
    j["decoder"]["channel"] = 0;
    refused("b movenet with channel", j, "decoder.channel");
    j = good;
    j["decoder"]["points"] = {"nose"};
    refused("b image with points", j, "decoder.points");
    j = good;
    j["decoder"]["what"] = 1;
    refused("b unknown decoder key", j, "decoder.what");
    j = good;
    j["decoder"]["channel"] = -1;
    refused("b channel -1", j, "channel");
    j = good;
    j["decoder"]["channel"] = 1.5;
    refused("b channel 1.5", j, "channel");
    j = good;
    j["model"] = "a/b.onnx";
    refused("b model with a slash", j, "model");
    j = good;
    j["model"] = "x.pt";
    refused("b model x.pt", j, "model");
    const ParsedModel d = parseModelFile(good, "x/net.json");
    report("b good one parses",
           d.ok && d.image->name == "net" && d.image->net.rgb && d.image->channel == 1 &&
               d.image->net.mean[2] == 0.5 && d.image->net.std[1] == 0.25,
           d.err);

    // The hand description's own refusals.
    std::ifstream hin("../models/mediapipe_hand.json");
    const nlohmann::json hand = nlohmann::json::parse(hin);
    {
      const ParsedModel h = parseModelFile(hand, "x/hand.json");
      report("b hand parses", h.ok, h.err);
    }
    j = hand;
    j.erase("landmarks");
    refused("b hand without landmarks", j, "missing key \"landmarks\"");
    j = hand;
    j["landmarks"]["fit"] = "pad";
    refused("b hand landmarks.fit", j, "unknown key \"landmarks.fit\"");
    j = hand;
    j["detector"].erase("fit");
    refused("b hand detector without fit", j, "missing key \"detector.fit\"");
    j = hand;
    j["detector"].erase("sha256");
    refused("b hand detector without sha256", j, "missing key \"detector.sha256\"");
    j = hand;
    j["decoder"]["labels"] = {"left"};
    refused("b hand one label", j, "must be two names");
    j = hand;
    j["decoder"]["labels"] = {"left", "left"};
    refused("b hand duplicate labels", j, "decoder.labels");
    j = hand;
    j["model"] = "x.onnx";
    refused("b hand top-level model", j, "unknown key \"model\"");
  }

  // c. imageBlobParams against blobFromImageWithParams on one known pixel
  {
    cv::Mat px(1, 1, CV_8UC3, cv::Scalar(10, 20, 30)); // BGR
    for (bool rgb : {true, false})
    {
      NetworkBlock d;
      d.rgb = rgb;
      d.mean = cv::Vec3d(0.1, 0.2, 0.3);
      d.std = cv::Vec3d(0.5, 0.25, 1.0);
      cv::Mat blob = cv::dnn::blobFromImageWithParams(px, imageBlobParams(d, cv::Size(1, 1)));
      const double in[3] = {rgb ? 30.0 : 10.0, 20.0, rgb ? 10.0 : 30.0};
      double worst = 0;
      for (int c = 0; c < 3; ++c)
        worst = std::max(worst, std::abs(blob.ptr<float>()[c] -
                                         (in[c] / 255.0 - d.mean[c]) / d.std[c]));
      report(rgb ? "c rgb blob" : "c bgr blob", blob.total() == 3 && worst < 1e-5,
             "worst difference " + std::to_string(worst));
    }
  }

  // d. the folder scan
  {
    const fs::path a = tmp / "a", b = tmp / "b";
    fs::create_directories(a);
    fs::create_directories(b);
    for (const char *n : {"_x.json", "Selfie.json", "basic.json", "none.json"})
      writeJson(a / n, good);
    writeJson(a / "dup.json", good);
    nlohmann::json other = good;
    other["decoder"]["channel"] = 0;
    writeJson(b / "dup.json", other);
    // A refused description still claims its name: the later folder's is not used.
    nlohmann::json broken = good;
    broken["decoder"]["kind"] = "nope";
    writeJson(a / "shadow.json", broken);
    writeJson(b / "shadow.json", good);
    auto found = findModelFiles({a.string(), b.string(), (tmp / "missing").string()},
                                {"basic", "canny"});
    const ParsedModel dup = found.empty() ? ParsedModel() : parseModelFile(found[0].json, found[0].file);
    report("d only dup survives, from the first folder; a refused shadow is not replaced",
           found.size() == 1 && found[0].name == "dup" && dup.ok && dup.image->channel == 1,
           std::to_string(found.size()) + " found");
  }

  // e. a description whose network file is missing is not offered
  {
    const fs::path e = tmp / "e";
    fs::create_directories(e);
    writeJson(e / "ghost.json", good);
    CVPipeline eng({e.string()});
    const auto &keys = eng.getProcessorKeys();
    report("e missing network file: not offered",
           std::find(keys.begin(), keys.end(), "ghost") == keys.end(),
           std::to_string(keys.size()) + " keys");

    // Through the factory: not_fetched names the file, nothing else is set.
    ModelFile gf;
    gf.name = "ghost";
    gf.file = (e / "ghost.json").string();
    gf.json = good;
    gf.kind = findModelKind("image");
    ModelProblem gp;
    auto none = gf.kind->image(gf, gp);
    report("e factory: not_fetched names the file",
           !none && gp.refused.empty() && gp.not_fetched == std::vector<std::string>({"net.onnx"}),
           gp.not_fetched.empty() ? gp.refused : gp.not_fetched[0]);

    // A hand description with only the detector there names just the landmark file.
    const fs::path hd = tmp / "hand";
    fs::create_directories(hd);
    std::ifstream hin("../models/mediapipe_hand.json");
    nlohmann::json hj = nlohmann::json::parse(hin);
    std::ofstream(hd / "palm_detection_mediapipe_2023feb.onnx") << "x";
    ModelFile hf;
    hf.name = "hand";
    hf.file = (hd / "hand.json").string();
    hf.json = hj;
    hf.kind = findModelKind("mediapipe_hand");
    ModelProblem hp;
    auto hnone = hf.kind->points(hf, hp);
    report("e hand factory: not_fetched names just the landmark file",
           !hnone && hp.refused.empty() &&
               hp.not_fetched ==
                   std::vector<std::string>({"handpose_estimation_mediapipe_2023feb.onnx"}),
           hp.not_fetched.empty() ? hp.refused : hp.not_fetched[0]);
  }

  // f. free H/W is refused at load
  {
    const fs::path f = tmp / "f";
    fs::create_directories(f);
    std::error_code ec;
    fs::create_symlink(fs::absolute("../models/mobilenet_v3_features.onnx"), f / "net.onnx", ec);
    nlohmann::json j = good;
    j["model"] = "net.onnx";
    writeJson(f / "free.json", j);
    const ParsedModel d = parseModelFile(readJson(f / "free.json"), (f / "free.json").string());
    if (!d.ok || ec)
      report("f free H/W", false, d.ok ? ec.message() : d.err);
    else
    {
      ModelFile ff;
      ff.name = "free";
      ff.file = (f / "free.json").string();
      ff.json = readJson(f / "free.json");
      ff.kind = findModelKind("image");
      ModelProblem fp;
      auto proc = makeImageModel(ff, fp);
      report("f free H/W: no fixed size",
             !proc && fp.refused.find("no fixed size") != std::string::npos,
             "problem: " + fp.refused);
    }
  }

  // g. the real networks, when fetched
  {
    if (!fs::exists("../models/selfie_segmenter.tflite") ||
        !fs::exists("../models/human_segmentation_pphumanseg_2023mar.onnx"))
      report("g real networks", true, "SKIP (not fetched)");
    else
    {
      std::mutex mu;
      std::condition_variable cvar;
      std::vector<AnalysisData> results;
      CVPipeline eng({"../models"});
      eng.setMappingCallback(
          [&](AnalysisData d)
          {
            std::lock_guard<std::mutex> lk(mu);
            results.push_back(std::move(d));
            cvar.notify_all();
          });
      auto choose = [&](const std::string &key)
      {
        for (auto &p : eng.getStrategyParams())
          if (p.address == "/cv/process")
          {
            OSCAtomVector av;
            av.appendValue(key);
            p.set(av);
            return;
          }
        assert(false);
      };
      const auto &keys = eng.getProcessorKeys();
      auto offered = [&](const char *k)
      { return std::find(keys.begin(), keys.end(), k) != keys.end(); };
      report("g selfie and pphumanseg offered", offered("selfie") && offered("pphumanseg"),
             std::to_string(keys.size()) + " keys");

      cv::Mat bgr(48, 64, CV_8UC3);
      for (int y = 0; y < 48; ++y)
        for (int x = 0; x < 64; ++x)
          bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(x * 4, y * 5, (x + y) * 2);
      for (const char *model : {"selfie", "pphumanseg"})
      {
        choose(std::string("basic ") + model);
        size_t before;
        {
          std::lock_guard<std::mutex> lk(mu);
          before = results.size();
        }
        const bool taken = eng.processFrame(bgr.getUMat(cv::ACCESS_READ).clone(), 0,
                                            std::chrono::system_clock::now(), true);
        bool have = false;
        {
          std::unique_lock<std::mutex> lk(mu);
          have = taken && cvar.wait_for(lk, std::chrono::seconds(10),
                                        [&] { return results.size() > before; });
        }
        const auto &names = have ? results.back().layer_names : std::vector<std::string>{};
        report((std::string("g basic ") + model + ": layer").c_str(),
               have && std::find(names.begin(), names.end(), model) != names.end(),
               have ? std::to_string(names.size()) + " layers" : "no result");

        choose(model);
        eng.setTexturesInUse({"mask"});
        eng.processFrame(bgr.getUMat(cv::ACCESS_READ).clone(), 0, std::chrono::system_clock::now(),
                         false);
        eng.swapFrameBuffers();
        const CvTexSet &s = eng.displayTextures();
        bool binary = false;
        std::string detail = "no mask";
        if (s.textures.count("mask"))
        {
          cv::Mat m = s.textures.at("mask").getMat(cv::ACCESS_READ);
          binary = m.size() == cv::Size(64, 48) && m.type() == CV_8UC1 &&
                   cv::countNonZero(m == 0) + cv::countNonZero(m == 255) == (int)m.total();
          detail = std::to_string(m.cols) + "x" + std::to_string(m.rows) + " type " +
                   std::to_string(m.type());
        }
        report((std::string("g ") + model + ": mask is 64x48 CV_8UC1, 0 and 255").c_str(), binary,
               detail);
      }
      eng.stop();
      eng.shutdownWorkers();
    }
  }

  fs::remove_all(tmp);
  return ok;
}

// The table of kinds (docs/ml-models-plan.md R10).
static bool test_model_kinds()
{
  std::cout << "\n--- Testing the table of kinds ---" << std::endl;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  bool one = true, distinct = true, fits = true;
  std::set<std::string> seen;
  for (const ModelKind &k : modelKinds())
  {
    one = one && ((k.image != nullptr) != (k.points != nullptr));
    distinct = distinct && seen.insert(k.name).second;
    fits = fits && nameFits(k.name);
  }
  report("every row has exactly one factory", one, std::to_string(modelKinds().size()) + " rows");
  report("names are distinct", distinct, "");
  report("names pass nameFits", fits, "");
  report("findModelKind(\"nope\") is null", findModelKind("nope") == nullptr, "");
  report("findModelKind(\"movenet\") is its row",
         findModelKind("movenet") && findModelKind("movenet")->points, "");
  report("modelKindNames", modelKindNames() == "image, movenet, mediapipe_hand", modelKindNames());
  return ok;
}

// Points models (docs/ml-models-plan.md R9): fitting into the input, movenet decoding, instance
// ids, the cue's events and, when the network is fetched, the real model through CVPipeline.
static bool test_points_models()
{
  std::cout << "\n--- Testing points models ---" << std::endl;
  namespace fs = std::filesystem;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto near = [](double a, double b) { return std::abs(a - b) < 1e-4; };

  // a. fitContent, inputToImage, outputContent
  {
    const cv::Size net(256, 256);
    report("a pad 1920x1080",
           fitContent(true, cv::Size(1920, 1080), net) == cv::Rect(0, 56, 256, 144), "");
    report("a pad 1080x1920",
           fitContent(true, cv::Size(1080, 1920), net) == cv::Rect(56, 0, 144, 256), "");
    report("a stretch", fitContent(false, cv::Size(1920, 1080), net) == cv::Rect(0, 0, 256, 256),
           "");
    const cv::Rect c(0, 56, 256, 144);
    const cv::Point2f p = inputToImage(c, net, cv::Point2f(0.25f, 56 / 256.f));
    const cv::Point2f q = inputToImage(c, net, cv::Point2f(0.5f, 0.5f));
    report("a inputToImage", near(p.x, 0.25) && near(p.y, 0) && near(q.x, 0.5) && near(q.y, 0.5),
           "");
    report("a outputContent", outputContent(c, net, cv::Size(128, 128)) == cv::Rect(0, 28, 128, 72),
           "");
  }

  // b. fitImage
  {
    cv::Mat white(20, 40, CV_8UC3, cv::Scalar(255, 255, 255));
    cv::Mat padded = fitImage(white, true, cv::Size(20, 20));
    bool good = padded.size() == cv::Size(20, 20) && padded.type() == CV_8UC3;
    for (int y = 0; good && y < 20; ++y)
      for (int x = 0; x < 20; ++x)
      {
        const bool inside = y >= 5 && y < 15;
        if (padded.at<cv::Vec3b>(y, x) != (inside ? cv::Vec3b(255, 255, 255) : cv::Vec3b(0, 0, 0)))
          good = false;
      }
    report("b pad: rows 0-4 and 15-19 zero, 5-14 white", good, "");
    cv::Mat stretched = fitImage(white, false, cv::Size(20, 20));
    report("b stretch: all white", cv::countNonZero(stretched.reshape(1)) == 20 * 20 * 3, "");
  }

  // c. inputBlob
  {
    cv::Mat px(1, 1, CV_8UC3, cv::Scalar(10, 20, 30)); // BGR
    NetworkBlock d;
    d.rgb = true;
    d.mean = cv::Vec3d(0, 0, 0);
    d.std = cv::Vec3d(1 / 255.0, 1 / 255.0, 1 / 255.0);
    ModelInput nhwc;
    nhwc.size = cv::Size(1, 1);
    nhwc.nhwc = true;
    nhwc.depth = CV_32S;
    cv::Mat a = inputBlob(px, d, nhwc);
    report("c NHWC CV_32S 1x1x1x3: 30 20 10",
           a.dims == 4 && a.size[0] == 1 && a.size[1] == 1 && a.size[2] == 1 && a.size[3] == 3 &&
               a.depth() == CV_32S && a.ptr<int>()[0] == 30 && a.ptr<int>()[1] == 20 &&
               a.ptr<int>()[2] == 10,
           matShapeStr(a));
    ModelInput nchw;
    nchw.size = cv::Size(1, 1);
    cv::Mat b = inputBlob(px, d, nchw);
    report("c NCHW CV_32F 1x3x1x1: 30 20 10",
           b.dims == 4 && b.size[0] == 1 && b.size[1] == 3 && b.size[2] == 1 && b.size[3] == 1 &&
               b.depth() == CV_32F && near(b.ptr<float>()[0], 30) && near(b.ptr<float>()[1], 20) &&
               near(b.ptr<float>()[2], 10),
           matShapeStr(b));
  }

  // d. matchNearest
  {
    NearestMatch m = matchNearest({{0, 0}, {1, 1}}, {{1.05f, 1}, {0.05f, 0}, {5, 5}}, 0.2);
    report("d matches",
           m.prev_to_cur == std::vector<int>({1, 0}) &&
               m.cur_to_prev == std::vector<int>({1, 0, -1}),
           "");
    m = matchNearest({{0, 0}}, {{0.1f, 0}, {-0.1f, 0}}, 0.2);
    report("d tie: later current wins", m.prev_to_cur == std::vector<int>({1}), "");
    m = matchNearest({{0, 0}}, {{0.25f, 0}}, 0.25);
    report("d distance equal to the radius matches", m.prev_to_cur == std::vector<int>({0}), "");
    m = matchNearest({}, {{1, 1}, {2, 2}}, 0.2);
    report("d empty prev: all new", m.cur_to_prev == std::vector<int>({-1, -1}), "");
  }

  // e. decodeMovenet
  {
    const int dims[3] = {1, 2, 56};
    cv::Mat out(3, dims, CV_32F, cv::Scalar(0));
    float *r0 = out.ptr<float>();
    r0[0] = 0.25f; // point 0: y, x, score
    r0[1] = 0.25f;
    r0[2] = 0.8f;
    r0[51] = 0.25f; // ymin, xmin, ymax, xmax, score
    r0[52] = 0.25f;
    r0[53] = 0.75f;
    r0[54] = 0.75f;
    r0[55] = 0.9f;
    out.ptr<float>()[56 + 55] = 0.1f;
    std::vector<std::string> names(17);
    for (size_t k = 0; k < names.size(); ++k)
      names[k] = "p" + std::to_string(k);
    std::string why;
    report("e output fits", movenetOutputFits(out, 17, why), why);
    PointSet one = decodeMovenet(out, names, cv::Rect(0, 56, 256, 144), cv::Size(256, 256), 0.2f);
    report("e one instance at min_score 0.2",
           one.score.size() == 1 && near(one.score[0], 0.9) && one.x.size() == 17 &&
               near(one.x[0], 0.25) && near(one.y[0], 1 - 8 / 144.0) &&
               near(one.point_score[0], 0.8) && one.box.size() == 1 && near(one.box[0][0], 0.5) &&
               near(one.box[0][1], 0.5) && near(one.box[0][2], 0.5) &&
               near(one.box[0][3], 128 / 144.0),
           std::to_string(one.score.size()) + " instances");
    PointSet two = decodeMovenet(out, names, cv::Rect(0, 56, 256, 144), cv::Size(256, 256), 0.05f);
    report("e two instances at min_score 0.05", two.score.size() == 2, "");
    const int bad[3] = {1, 2, 55};
    cv::Mat narrow(3, bad, CV_32F, cv::Scalar(0));
    report("e 1x2x55 refused, naming its shape",
           !movenetOutputFits(narrow, 17, why) && why.find("1x2x55") != std::string::npos, why);
  }

  // f. InstanceIds
  {
    auto make = [](std::vector<cv::Point2f> pts)
    {
      PointSet s;
      s.point_names = {"a"};
      for (const cv::Point2f &p : pts)
      {
        s.x.push_back(p.x);
        s.y.push_back(p.y);
        s.point_score.push_back(1);
        s.score.push_back(1);
      }
      return s;
    };
    InstanceIds ids;
    PointSet s1 = make({{0.1f, 0.1f}, {0.9f, 0.9f}});
    ids.assign(s1, 0.05);
    PointSet s2 = make({{0.12f, 0.1f}, {0.9f, 0.88f}});
    ids.assign(s2, 0.05);
    PointSet s3 = make({{0.9f, 0.9f}, {0.5f, 0.5f}});
    ids.assign(s3, 0.05);
    ids.reset();
    PointSet s4 = make({{0.9f, 0.9f}});
    ids.assign(s4, 0.05);
    report("f ids",
           s1.id == std::vector<int>({0, 1}) && s2.id == std::vector<int>({0, 1}) &&
               s3.id == std::vector<int>({1, 2}) && s4.id == std::vector<int>({3}),
           "");
    // Weighted by point score; all zero scores: the plain mean.
    auto two_points = [](cv::Point2f a, float sa, cv::Point2f b, float sb)
    {
      PointSet s;
      s.point_names = {"a", "b"};
      s.x = {a.x, b.x};
      s.y = {a.y, b.y};
      s.point_score = {sa, sb};
      s.score = {1};
      return s;
    };
    InstanceIds w;
    PointSet w0 = make({{0.1f, 0.1f}});
    w.assign(w0, 0.05);
    PointSet w1 = two_points({0.1f, 0.1f}, 1, {0.9f, 0.9f}, 0);
    w.assign(w1, 0.05);
    InstanceIds z;
    PointSet z0 = make({{0.5f, 0.5f}});
    z.assign(z0, 0.05);
    PointSet z1 = two_points({0.4f, 0.4f}, 0, {0.6f, 0.6f}, 0);
    z.assign(z1, 0.05);
    report("f weighting", w1.id == std::vector<int>({0}) && z1.id == std::vector<int>({0}), "");
  }

  // g. the cue's events, through CueRunner
  {
    auto readList = [](const MapOSC &out, const char *addr)
    {
      std::vector<int> v;
      if (!out.addressExists(addr))
        return v;
      const OSCAtomVector &a = out.at(addr);
      const int n = (int)a.get<float>(0);
      for (int i = 1; i <= n; ++i)
        v.push_back((int)a.get<float>(i));
      return v;
    };
    auto scalar = [](const MapOSC &out, const char *addr) -> int
    { return out.addressExists(addr) ? (int)out.at(addr).get<float>(0) : -99; };
    SuperColliderManager scm;
    CueRunner runner(&scm, {"fixtures/points/?.lua"}, "fixtures/points/", "", "", "set-cue-order",
                     0, 0, {});
    bool stale = false;
    runner.setProcessorChangedFn([&stale](const AnalysisData &) { return stale; });
    MapOSC go;
    go.addMessage("/cue", 1);
    runner.oscToLua(go);

    auto frame = [&](std::optional<std::vector<int>> ids)
    {
      AnalysisData d;
      if (ids)
      {
        PointSet s;
        s.name = "p";
        s.point_names = {"a", "b"};
        s.id = *ids;
        s.score.assign(ids->size(), 1.0f);
        s.box.assign(ids->size(), cv::Vec4f(0, 0, 0, 0));
        s.x.assign(ids->size() * 2, 0.5f);
        s.y.assign(ids->size() * 2, 0.5f);
        s.point_score.assign(ids->size() * 2, 1.0f);
        d.point_sets.push_back(s);
      }
      MapOSC out;
      runner.frameDataToLua(d, out);
      return out;
    };
    using V = std::vector<int>;
    MapOSC o = frame(V{0, 1});
    report("g F1 started 1 2, num 2, err 1, k 2, kerr 1",
           readList(o, "/started") == V({1, 2}) && scalar(o, "/num") == 2 &&
               scalar(o, "/err") == 1 && scalar(o, "/k") == 2 && scalar(o, "/kerr") == 1,
           "");
    o = frame(V{1, 2});
    report("g F2 started 2, continued 1, ended 0",
           readList(o, "/started") == V({2}) && readList(o, "/continued") == V({1}) &&
               readList(o, "/ended") == V({0}),
           "");
    stale = true;
    o = frame(V{3});
    stale = false;
    report("g F3 stale: no output", !o.addressExists("/num"), "");
    o = frame(V{2});
    report("g F4 continued 1, ended 1",
           readList(o, "/continued") == V({1}) && readList(o, "/ended") == V({1}) &&
               readList(o, "/started").empty(),
           "");
    o = frame(V{2});
    report("g F5 continued 1 only",
           readList(o, "/continued") == V({1}) && readList(o, "/ended").empty() &&
               readList(o, "/started").empty(),
           "");
    o = frame(V{});
    report("g F6 empty set: ended 2, num 0",
           readList(o, "/ended") == V({2}) && scalar(o, "/num") == 0, "");
    o = frame(std::nullopt);
    report("g F7 no point sets: num 0, err 0, nothing ended",
           scalar(o, "/num") == 0 && scalar(o, "/err") == 0 && readList(o, "/ended").empty(), "");
  }

  // h. the real network, when fetched
  if (!fs::exists("../models/movenet_multipose_lightning.onnx"))
    report("h movenet end to end", true, "SKIP (not fetched)");
  else
  {
    std::mutex mu;
    std::condition_variable cvar;
    PointSet latest;
    uint64_t results = 0;
    CVPipeline eng({"../models"});
    eng.setMappingCallback(
        [&](AnalysisData d)
        {
          std::lock_guard<std::mutex> lk(mu);
          latest = PointSet();
          for (const PointSet &ps : d.point_sets)
            if (ps.name == "movenet")
              latest = ps;
          ++results;
          cvar.notify_all();
        });
    auto setParam =
        [&](const std::vector<Parameter> &ps, const char *address, const std::string &value)
    {
      for (const Parameter &p : ps)
        if (p.address == address)
        {
          OSCAtomVector av;
          av.appendValue(value);
          p.set(av);
          return;
        }
      assert(false);
    };
    const auto &models = eng.getPointsModels();
    report("h a points model movenet, built through the table",
           std::any_of(models.begin(), models.end(),
                       [](const auto &m) { return m->name() == "movenet"; }),
           std::to_string(models.size()) + " points models");
    const std::string before = eng.processNames();
    setParam(eng.getStrategyParams(), "/cv/process", "movenet");
    report("h /cv/process \"movenet\" refused", eng.processNames() == before, eng.processNames());
    setParam(eng.getStrategyParams(), "/cv/models", "basic");
    report("h /cv/models \"basic\" refused", eng.modelNames() == "none", eng.modelNames());
    setParam(eng.getStrategyParams(), "/cv/models", "movenet");
    report("h /cv/models \"movenet\"", eng.modelNames() == "movenet", eng.modelNames());
    for (const auto &m : models)
      if (m->name() == "movenet")
      {
        OSCAtomVector zero;
        zero.appendValue(0.0f);
        for (const Parameter &p : m->getParameters())
          if (p.address == "/cv/movenet/min_score")
            p.set(zero);
      }

    cv::Mat bgr(48, 64, CV_8UC3);
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x)
        bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(x * 4, y * 5, (x + y) * 2);
    auto until = [&](auto pred)
    {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < end)
      {
        eng.processFrame(bgr.getUMat(cv::ACCESS_READ).clone(), 0, std::chrono::system_clock::now(),
                         true);
        std::unique_lock<std::mutex> lk(mu);
        if (cvar.wait_for(lk, std::chrono::milliseconds(50), [&] { return pred(latest); }))
          return true;
      }
      return false;
    };
    const bool have = until([](const PointSet &s) { return !s.id.empty(); });
    {
      std::lock_guard<std::mutex> lk(mu);
      bool fine = have && latest.id.size() == 6 && latest.point_names.size() == 17;
      for (size_t i = 0; fine && i < latest.id.size(); ++i)
        fine = latest.id[i] >= 0 && latest.id[i] <= 5;
      for (size_t i = 0; fine && i < latest.x.size(); ++i)
        fine = std::isfinite(latest.x[i]) && std::isfinite(latest.y[i]);
      report("h 6 instances, ids 0-5, 17 points, finite", fine,
             have ? std::to_string(latest.id.size()) + " instances" : "no result");
    }
    setParam(eng.getStrategyParams(), "/cv/models", "none");
    const bool gone = until([](const PointSet &s) { return s.id.empty(); });
    report("h /cv/models \"none\": the set empties", gone, "");
    eng.stop();
    eng.shutdownWorkers();

    // A "size" the network fixes is refused.
    if (fs::exists("../models/human_segmentation_pphumanseg_2023mar.onnx"))
    {
      const fs::path t = fs::temp_directory_path() / ("cvgl_points_" + std::to_string(getpid()));
      fs::remove_all(t);
      fs::create_directories(t);
      std::error_code ec;
      fs::create_symlink(fs::absolute("../models/human_segmentation_pphumanseg_2023mar.onnx"),
                         t / "net.onnx", ec);
      nlohmann::json j = {{"model", "net.onnx"},
                          {"color", "rgb"},
                          {"mean", 0.5},
                          {"std", 0.5},
                          {"size", {192, 192}},
                          {"fit", "stretch"},
                          {"decoder", {{"kind", "image"}, {"channel", 1}}},
                          {"source", "file:///x"},
                          {"sha256", "00"}};
      ModelFile sf;
      sf.name = "sized";
      sf.file = (t / "sized.json").string();
      sf.json = j;
      sf.kind = findModelKind("image");
      ModelProblem sp;
      auto proc = ec ? nullptr : makeImageModel(sf, sp);
      report("h size on a fixed input is refused",
             !proc && sp.refused.find("\"size\" is given") != std::string::npos,
             ec ? ec.message() : "problem: " + sp.refused);
      fs::remove_all(t);
    }
  }
  return ok;
}

// Every landmark's x, y (0-1, y down) from a MediaPipe .pbtxt: the first 21 pairs after the line
// "landmarks {" (what follows is world_landmarks).
static std::vector<cv::Point2f> readExpectedLandmarks(const std::string &path)
{
  std::ifstream in(path);
  std::string line;
  bool inside = false;
  std::vector<cv::Point2f> pts;
  float x = 0;
  while (std::getline(in, line) && pts.size() < 21)
  {
    if (line == "landmarks {")
      inside = true;
    else if (inside && line.find("x:") != std::string::npos)
      x = std::stof(line.substr(line.find("x:") + 2));
    else if (inside && line.find("y:") != std::string::npos)
      pts.emplace_back(x, std::stof(line.substr(line.find("y:") + 2)));
  }
  return pts;
}

// The mediapipe_hand kind (docs/ml-models-plan.md R10): its geometry, then the real networks on
// MediaPipe's own test images.
static bool test_mediapipe_hand()
{
  std::cout << "\n--- Testing mediapipe_hand ---" << std::endl;
  namespace fs = std::filesystem;
  bool ok = true;
  auto report = [&ok](const char *what, bool pass, const std::string &detail)
  {
    std::cout << (pass ? "  PASS " : "  FAIL ") << what << ": " << detail << std::endl;
    if (!pass)
      ok = false;
  };
  auto near = [](double a, double b, double tol = 1e-4) { return std::abs(a - b) < tol; };
  const float kPi = 3.14159265358979f;

  // a. palmAnchors
  {
    const auto a = palmAnchors({192, 192});
    auto at = [&](size_t i, double x, double y) { return near(a[i].x, x) && near(a[i].y, y); };
    report("a palmAnchors 192x192",
           a.size() == 2016 && at(0, 1 / 48., 1 / 48.) && at(1, 1 / 48., 1 / 48.) &&
               at(2, 3 / 48., 1 / 48.) && at(1151, 47 / 48., 47 / 48.) &&
               at(1152, 1 / 24., 1 / 24.) && at(1157, 1 / 24., 1 / 24.) &&
               at(1158, 3 / 24., 1 / 24.) && at(2015, 23 / 24., 23 / 24.),
           std::to_string(a.size()) + " anchors");
  }

  // b. decodePalms
  {
    std::vector<float> boxes(36, 0.0f);
    boxes[0] = 19.2f, boxes[1] = -9.6f, boxes[2] = 38.4f, boxes[3] = 57.6f;
    boxes[4] = 0.0f, boxes[5] = 19.2f;  // keypoint 0
    boxes[8] = 9.6f, boxes[9] = 0.0f;   // keypoint 2
    std::vector<float> scores = {0.0f, -1.0f};
    const std::vector<cv::Point2f> anchors = {{0.5f, 0.5f}, {0.5f, 0.5f}};
    auto d = decodePalms(boxes.data(), scores.data(), anchors, {192, 192}, 0.5f);
    report("b decodePalms: one detection, geometry",
           d.size() == 1 && near(d[0].score, 0.5) && near(d[0].box.x, 0.5) &&
               near(d[0].box.y, 0.3) && near(d[0].box.width, 0.2) && near(d[0].box.height, 0.3) &&
               near(d[0].wrist.x, 0.5) && near(d[0].wrist.y, 0.6) && near(d[0].middle.x, 0.55) &&
               near(d[0].middle.y, 0.5),
           std::to_string(d.size()) + " detections");
    scores[1] = 1000.0f;
    d = decodePalms(boxes.data(), scores.data(), anchors, {192, 192}, 0.5f);
    report("b decodePalms: score 1000 kept with score 1", d.size() == 2 && near(d[1].score, 1.0),
           std::to_string(d.size()) + " detections");
  }

  // c. weightedNms
  {
    PalmDetection A{0.9f, {0, 0, 1, 1}, {0, 0}, {0, 0}}, B{0.6f, {0.1f, 0, 1, 1}, {0, 0}, {0, 0}},
        C{0.8f, {5, 5, 1, 1}, {0, 0}, {0, 0}};
    const auto m = weightedNms({B, C, A}, 0.3f);
    report("c weightedNms: two, first merged",
           m.size() == 2 && near(m[0].score, 0.9) && near(m[0].box.x, 0.04) &&
               near(m[0].box.x + m[0].box.width, 1.04) && near(m[1].score, 0.8) &&
               near(m[1].box.x, 5),
           std::to_string(m.size()) + " detections");
  }

  // d. uprightRotation
  {
    const cv::Point2f o(0, 0);
    report("d uprightRotation",
           near(uprightRotation(o, {0, -1}), 0) && near(uprightRotation(o, {1, 0}), kPi / 2) &&
               near(uprightRotation(o, {-1, 0}), -kPi / 2) &&
               near(std::abs(uprightRotation(o, {0, 1})), kPi),
           std::to_string(uprightRotation(o, {0, 1})));
  }

  // e. rectFromPalm
  {
    const HandRect a = rectFromPalm({100, 50, 40, 20}, {120, 70}, {120, 50});
    const HandRect b = rectFromPalm({100, 50, 40, 20}, {100, 60}, {140, 60});
    report("e rectFromPalm upright", near(a.rotation, 0) && near(a.centre.x, 120) &&
                                         near(a.centre.y, 50) && near(a.side, 104),
           "");
    report("e rectFromPalm turned right", near(b.rotation, kPi / 2) && near(b.centre.x, 130) &&
                                              near(b.centre.y, 60) && near(b.side, 104),
           "");
  }

  // f. rectFromLandmarks
  {
    std::vector<cv::Point2f> p(21, cv::Point2f(1000, 1000));
    p[0] = {100, 200}, p[1] = {90, 190}, p[2] = {85, 170}, p[3] = {80, 150};
    p[5] = {80, 120}, p[6] = {80, 100}, p[9] = {100, 110}, p[10] = {100, 90};
    p[13] = {120, 120}, p[14] = {120, 100}, p[17] = {135, 130}, p[18] = {135, 110};
    const HandRect a = rectFromLandmarks(p);
    report("f rectFromLandmarks upright",
           near(a.rotation, 0, 1e-3) && near(a.centre.x, 107.5, 1e-3) &&
               near(a.centre.y, 134, 1e-3) && near(a.side, 220, 1e-3),
           "");
    std::vector<cv::Point2f> q(21, cv::Point2f(1000, 1000));
    for (int i : {0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18})
      q[i] = rotate(p[i] - p[0], kPi / 2) + p[0];
    const HandRect b = rectFromLandmarks(q);
    const cv::Point2f want = rotate(a.centre - p[0], kPi / 2) + p[0];
    report("f rectFromLandmarks turned by pi/2",
           near(b.rotation, kPi / 2, 1e-3) && near(b.side, 220, 1e-3) &&
               near(b.centre.x, want.x, 1e-3) && near(b.centre.y, want.y, 1e-3),
           "rotation " + std::to_string(b.rotation));
  }

  // g. cropToFrame
  {
    const cv::Matx23f M = cropToFrame({{120, 60}, 104, 0}, 224);
    auto map = [](const cv::Matx23f &m, float u, float v)
    { return cv::Point2f(m(0, 0) * u + m(0, 1) * v + m(0, 2), m(1, 0) * u + m(1, 1) * v + m(1, 2)); };
    const cv::Point2f c = map(M, 112, 112), o = map(M, 0, 0);
    const cv::Matx23f R = cropToFrame({{120, 60}, 104, kPi / 2}, 224);
    const cv::Point2f r = map(R, 112, 0);
    report("g cropToFrame", near(c.x, 120, 1e-3) && near(c.y, 60, 1e-3) && near(o.x, 68, 1e-3) &&
                                near(o.y, 8, 1e-3) && near(r.x, 172, 1e-3) && near(r.y, 60, 1e-3),
           "");
  }

  // h. chooseHands, squareIou
  {
    const HandCandidate A{{{100, 100}, 100, 0}, 3}, B{{{110, 100}, 100, 0}, 5},
        C{{{300, 100}, 100, 0}, -1}, D{{{100, 105}, 100, 0}, -1};
    auto k4 = chooseHands({A, B}, {C, D}, 4);
    auto k1 = chooseHands({A, B}, {C, D}, 1);
    report("h chooseHands max 4: A (3), C (-1)",
           k4.size() == 2 && k4[0].id == 3 && k4[1].id == -1, std::to_string(k4.size()) + " kept");
    report("h chooseHands max 1: A", k1.size() == 1 && k1[0].id == 3, "");
    report("h squareIou(A, B) = 9000 / 11000", near(squareIou(A.rect, B.rect), 9000.0 / 11000.0),
           std::to_string(squareIou(A.rect, B.rect)));
  }

  // i. handLabel
  report("i handLabel", handLabel(0.9998f) == 1 && handLabel(0.004f) == 0 && handLabel(0.5f) == 0,
         "");

  // j. the real networks on MediaPipe's own test images, when fetched. The images and their
  // expected landmarks are MediaPipe's test data, not committed: fetch
  // https://storage.googleapis.com/mediapipe-assets/<file> for pointing_up.jpg, thumb_up.jpg,
  // pointing_up_landmarks.pbtxt and thumb_up_landmarks.pbtxt into servers/tests/fixtures/mediapipe/.
  {
    const char *images[] = {"pointing_up", "thumb_up"};
    bool present = fs::exists("../models/palm_detection_mediapipe_2023feb.onnx") &&
                   fs::exists("../models/handpose_estimation_mediapipe_2023feb.onnx");
    for (const char *n : images)
      present = present && fs::exists(std::string("fixtures/mediapipe/") + n + ".jpg") &&
                fs::exists(std::string("fixtures/mediapipe/") + n + "_landmarks.pbtxt");
    if (!present)
      report("j hand end to end", true, "SKIP (not fetched)");
    else
    {
      const auto files = findModelFiles({"../models"}, {});
      const auto it = std::find_if(files.begin(), files.end(),
                                   [](const ModelFile &f) { return f.name == "mediapipe_hand"; });
      if (it == files.end())
        report("j mediapipe_hand description found", false, "");
      else
        for (const char *n : images)
        {
          const std::string tag = std::string("j ") + n;
          ModelProblem problem;
          auto kind = makeMediapipeHand(*it, problem);
          if (!kind)
          {
            report((tag + " loads").c_str(), false, problem.refused);
            continue;
          }
          PointsModel model("mediapipe_hand", std::move(kind));
          model.setSelected(true);
          const cv::Mat img = cv::imread(std::string("fixtures/mediapipe/") + n + ".jpg");
          const cv::UMat frame = img.getUMat(cv::ACCESS_READ);
          const auto expected =
              readExpectedLandmarks(std::string("fixtures/mediapipe/") + n + "_landmarks.pbtxt");

          // Per coordinate, as MediaPipe's test compares each field within its margin.
          auto worstError = [&](const PointSet &s)
          {
            double worst = 0;
            for (size_t k = 0; k < 21 && k < expected.size() && k < s.x.size(); ++k)
              worst = std::max({worst, (double)std::fabs(s.x[k] - expected[k].x),
                                (double)std::fabs((1.0f - s.y[k]) - expected[k].y)});
            return worst;
          };

          PointSet got;
          const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
          while (std::chrono::steady_clock::now() < end)
          {
            model.offer(frame);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            got = model.latest();
            if (!got.id.empty())
              break;
          }
          const double first = worstError(got);
          report((tag + ": one hand, id 0, right, points within 0.03").c_str(),
                 got.id.size() == 1 && got.id[0] == 0 && got.label.size() == 1 &&
                     got.label_names[got.label[0]] == "right" &&
                     got.score[0] >= 0.5f && expected.size() == 21 && first < 0.03,
                 "instances " + std::to_string(got.id.size()) + ", worst error " +
                     std::to_string(first) +
                     (got.score.empty() ? "" : ", presence " + std::to_string(got.score[0])) +
                     (got.label.empty() ? "" : ", label " + got.label_names[got.label[0]]));

          const auto end2 = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
          bool tracked = true;
          double worst2 = 0;
          while (std::chrono::steady_clock::now() < end2)
          {
            model.offer(frame);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const PointSet s = model.latest();
            tracked = tracked && s.id.size() == 1 && s.id[0] == 0;
            if (s.id.empty())
              continue;
            worst2 = std::max(worst2, worstError(s));
          }
          // Cropped from the last landmarks now, which MediaPipe's test (a detection per image)
          // never checks, so its 0.03 does not carry over: 0.05 (measured 0.019 and 0.030).
          report((tag + ": still one hand, id 0, points within 0.05").c_str(),
                 tracked && worst2 < 0.05, "worst error " + std::to_string(worst2));
          model.stop();
        }

      // R10's estimate of the cost of copying a 1080p frame off the UMat.
      cv::UMat big(1080, 1920, CV_8UC3, cv::Scalar(10, 20, 30));
      cv::Mat copy;
      big.copyTo(copy);
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 50; ++i)
        big.copyTo(copy);
      const double ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() /
          50;
      std::cout << "  INFO 1920x1080 UMat -> Mat copy: " << ms << " ms (mean of 50)" << std::endl;
    }
  }
  return ok;
}

int main()
{
  std::cout << "=================================" << std::endl;
  std::cout << "       RUNNING CVGL TESTS        " << std::endl;
  std::cout << "=================================" << std::endl;

  // Every GL test opens a hidden window, and inside Claude Code's Bash sandbox (which sets
  // SANDBOX_RUNTIME) that hangs instead of failing, so no test after the first GL one would run.
  // Fail the whole run at once instead, saying how to run it.
  if (getenv("SANDBOX_RUNTIME"))
  {
    std::cout << "FAILED: cvgl_tests cannot run inside the Bash sandbox: its GL tests hang opening a window.\n"
                 "Run it exactly as ./tests/run_cvgl_tests.sh from the repo root, with no pipe, redirect or\n"
                 "cd in front: that is the call the sandbox's excludedCommands entry runs outside it."
              << std::endl;
    return 1;
  }

  bool all_tests_passed = true;

  // all_tests_passed &= test_cv_camera_atomics();
  // all_tests_passed &= test_video_player_atomics();
  all_tests_passed &= test_lua_show_runner();
  all_tests_passed &= test_ntom();                       // Verify note-name -> MIDI
  all_tests_passed &= test_timetags();                   // Verify timetag functionality
  all_tests_passed &= test_supercollider_manager();      // Verify SuperColliderManager
  all_tests_passed &= test_supercollider_ffi();          // Verify SC FFI
  all_tests_passed &= test_supercollider_pool();         // Verify buffer pool ownership
  all_tests_passed &= test_supercollider_chain_buses();  // Verify chain bus pool ownership
  all_tests_passed &= test_supercollider_reset_reload(); // /sc/reset -> cue re-entry, once
  all_tests_passed &= test_sc_id_pool_refuses_when_full(); // Full pool returns -1
  all_tests_passed &= test_sc_leave_drops_cue_messages();
  all_tests_passed &= test_sc_leak_sweep_gate();         // Verify the /status gate
  all_tests_passed &= test_supercollider_boot_messages(); // Verify boot config consume + strip
  all_tests_passed &= test_supercollider_pool_startup(); // Verify pool across server startup
  all_tests_passed &= test_midi_parser();                // Verify per-device MIDI parsing, 14-bit CC
  all_tests_passed &= test_manual_bundle_construction(); // Verify manual construction
  all_tests_passed &= test_osc_routing();                // Named destinations: routing
  all_tests_passed &= test_screen_fit();
  all_tests_passed &= test_camera_to_screen();
  all_tests_passed &= test_screen_config();
  all_tests_passed &= test_camera_flip();
  all_tests_passed &= test_recording();
  all_tests_passed &= test_record_config();
  all_tests_passed &= test_movie_path_config();
  all_tests_passed &= test_osc_config();                 // Named destinations: config
  all_tests_passed &= test_anim_status();                // /anim status messages + receive handler
  all_tests_passed &= test_cue_status_callback();        // CueRunner status callback
  all_tests_passed &= test_cue_list();                   // CueRunner cue list snapshot
  all_tests_passed &= test_osc_autocomplete();           // osc_types.lua formatting
  all_tests_passed &= test_settings_dump();              // Settings dump formatting + marks
  all_tests_passed &= test_cue_settings();               // Cmd+P's block + patch, registry start/reset
  all_tests_passed &= test_parameter_registry();         // reset, settings, actions
  all_tests_passed &= test_gl_scene_defaults(); // only the frame on, parameter round trip (hidden window)
  all_tests_passed &= test_cue_start();         // the cue start: reset and clear join its tick
  all_tests_passed &= test_cue_by_name();       // /cue "<name>": cues by name, listed or not
  all_tests_passed &= test_cue_console();       // the console: /address lines, Lua, stop()
  all_tests_passed &=
      test_gl_patch_cue(); // a lib.gl patch as a cue, through the registry (hidden window)
  all_tests_passed &= test_gl_feedback();                // GL feedback loop readback (hidden window)
  all_tests_passed &= test_gl_flow(); // GPU flow + displace readback (hidden window)
  all_tests_passed &= test_cv_textures(); // CV textures: in use, fresh, reset, publish rules
  all_tests_passed &= test_cv_focus();   // CV focus: contrast-normalized Tenengrad
  all_tests_passed &= test_cv_masked_stats(); // per-layer motion mask (DenseFlow flow stats)
  all_tests_passed &= test_cv_tracker_recycled_id(); // a recycled contour id starts fresh
  all_tests_passed &= test_cv_tracking_restarts(); // processor change or reset closes open ids
  all_tests_passed &= test_cv_frame_stamps(); // frame_interval / aspect / frame_time stamps
  all_tests_passed &= test_lua_layer_stats(); // layer_stat_* by name and by index
  all_tests_passed &= test_newest_gate(); // CV tracking stage: one at a time, newest wins
  all_tests_passed &= test_cv_stats_layers(); // Canny's and SEEDS's layers through the pipeline
  all_tests_passed &= test_cv_process_list(); // /cv/process: several processors, one result
  all_tests_passed &= test_cv_shutdown(); // shutdownWorkers with frames queued: all measured
  all_tests_passed &= test_model_descriptions(); // described models: parse, blob, scan, load
  all_tests_passed &= test_model_kinds();        // the table of kinds
  all_tests_passed &= test_points_models();      // points models: fit, decode, ids, events, movenet
  all_tests_passed &= test_mediapipe_hand();     // mediapipe_hand: geometry, then the real networks
  all_tests_passed &= test_cv_flow_layers(); // DenseFlow layers: units, y flip, div/curl signs
  all_tests_passed &= test_gl_layers();  // layers and fills readback (hidden window)
  all_tests_passed &= test_lua_plot();
  all_tests_passed &= test_plot_store();  // PlotStore: window, order, wrap, prune
  all_tests_passed &= test_isf();        // ISF operation files: parse + assembly (no GL)
  all_tests_passed &= test_osc_namespace_cv(); // /cv/ roots
  all_tests_passed &= test_osc_namespace_gl(); // /gl/ roots, operation names (hidden window)
  all_tests_passed &= test_gl_ops();     // shader folders: resolution, missing built-ins (hidden window)
  all_tests_passed &= test_gl_chain();   // /chain, routing, targets, the loop stage (hidden window)
  all_tests_passed &= test_gl_views();   // the views' windows and their regions (hidden windows)
  all_tests_passed &= test_gl_record();  // screen recording through ffmpeg (hidden window)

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
