// LuaShowRunner.h

#pragma once

#include "lua.hpp"
#include "cvglAnalysisData.hpp"
#include "MapOSC.hpp"
#include "LuaManager.h"
#include <chrono>
#include <atomic>

class LuaShowRunner {
public:
    explicit LuaShowRunner(LuaManager* luaManager);
    ~LuaShowRunner();

    void processFrame(AnalysisData& analysisData, MapOSC& outputBundle);
    void processOSC(const MapOSC& inputBundle);

private:
    using sys_clock_t = std::chrono::system_clock;
    using timepoint_t = std::chrono::time_point<sys_clock_t>;
    using duration_t = std::chrono::duration<double>;

    LuaManager* m_luaManager;

    // This is only accessed from the OSC thread after construction, so it's safe.
    int m_cueManagerRef = LUA_NOREF;

    // --- These variables are shared between threads and must be atomic ---
    std::atomic<int> m_cueInitFunctionRef = LUA_NOREF;
    std::atomic<int> m_cueUpdateFunctionRef = LUA_NOREF;
    std::atomic<int> m_currentCueNumber = 0;
    std::atomic<bool> m_isNewCue = false;

    // --- These are only accessed from the main `processFrame` thread, so they are safe ---
    timepoint_t m_pieceStartTime;
    timepoint_t m_cueStartTime;

    // The persistent state cache, mirroring the C++ cvglCues system
    MapOSC m_stateCache;
};
