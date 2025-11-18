#include "LuaShowRunner.h"
#include <string>
#include <iostream>

// The constructor is now trivial. It just stores the manager.
LuaShowRunner::LuaShowRunner(LuaManager* luaManager) : m_luaManager(luaManager) {
    m_pieceStartTime = sys_clock_t::now();
    m_cueStartTime = m_pieceStartTime;
}

LuaShowRunner::~LuaShowRunner() {
    // The manager is now responsible for releasing references
    if (m_luaManager) {
        // Load atomic values into local variables that can be passed by reference.
        int initRef = m_cueInitFunctionRef.load();
        int updateRef = m_cueUpdateFunctionRef.load();

        // The manager's unref will modify these local variables.
        m_luaManager->unref(initRef);
        m_luaManager->unref(updateRef);
    }
}

void LuaShowRunner::processOSC(const MapOSC& inputBundle) {
    if (inputBundle.addressExists("/cue")) {
        int newCueNumber = inputBundle.at("/cue").getInt();
        if (newCueNumber != m_currentCueNumber.load()) { // Use .load() for reads
            std::cout << "Setting new Lua cue: " << newCueNumber << " (was " << m_currentCueNumber.load() << ")" << std::endl;

            // Use .store() for writes
            m_currentCueNumber.store(newCueNumber);
            m_isNewCue.store(true);
            m_cueStartTime = sys_clock_t::now();
            m_stateCache.clear();

            // Load the current atomic values into local variables.
            int initRef = m_cueInitFunctionRef.load();
            int updateRef = m_cueUpdateFunctionRef.load();

            // DELEGATE to the manager. It will use the current values to unref the old
            // functions and then populate these same local variables with the new refs.
            m_luaManager->loadCue(m_currentCueNumber.load(), initRef, updateRef);

            // Atomically store the new reference values from our modified local variables
            // back into the class members.
            m_cueInitFunctionRef.store(initRef);
            m_cueUpdateFunctionRef.store(updateRef);
        }
    }
    m_stateCache.merge(inputBundle);
}

void LuaShowRunner::processFrame(AnalysisData& analysisData, MapOSC& outputBundle) {
    timepoint_t now = sys_clock_t::now();
    duration_t pieceTime = now - m_pieceStartTime;
    duration_t cueTime = now - m_cueStartTime;

    if (m_isNewCue.load()) { // Use .load() for clarity
        // DELEGATE the init call, now passing the state cache
        // Note: Passing atomics by value is fine, as it implicitly calls .load()
        m_luaManager->callCueInit(m_cueInitFunctionRef, outputBundle, m_stateCache, pieceTime.count());
    }
    m_isNewCue.store(false); // Use .store() for write

    // DELEGATE the update call, now passing the state cache
    m_luaManager->callCueUpdate(m_cueUpdateFunctionRef, analysisData, outputBundle, m_stateCache, cueTime.count(), pieceTime.count());
}
