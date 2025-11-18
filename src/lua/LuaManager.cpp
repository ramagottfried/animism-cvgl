#include "LuaManager.h"
#include "CVAnalysis_FFI.h"
#include "MapOSC_FFI.h"

LuaManager::LuaManager() {
    // The manager's only job at construction is to initialize the FFIs.
    CVAnalysis_FFI::init(m_lua_wrapper.ptr());
    MapOSC_FFI::init(m_lua_wrapper.ptr());
}

// The pushObjectToLua template function has been moved to the header.

bool LuaManager::initializeCueSystem(const std::string& cueManagerScriptPath, const std::vector<std::string>& packagePaths) {
    m_lua_wrapper.getGlobal("package");
    m_lua_wrapper.getField("path");
    std::string current_path = m_lua_wrapper.getString();
    m_lua_wrapper.pop(1);

    // Append all paths provided by the application.
    for(const auto& path : packagePaths) {
        current_path.append(";" + path);
    }

    m_lua_wrapper.push(current_path);
    m_lua_wrapper.setField("path");
    m_lua_wrapper.pop(1); // Pop the 'package' table

    if (m_lua_wrapper.loadFile(cueManagerScriptPath) != 0) {
        // loadFile prints its own errors via the wrapper
        return false;
    }

    m_lua_wrapper.getGlobal("CueManager");
    if (m_lua_wrapper.isTable()) {
        m_cueManagerRef = m_lua_wrapper.createRef();
        return true;
    } else {
        m_lua_wrapper.printError("Global 'CueManager' table not found after loading script.");
        m_lua_wrapper.pop(1);
        return false;
    }
}

void LuaManager::unref(int& ref) {
    if (ref != LUA_NOREF) {
        m_lua_wrapper.unref(ref);
        ref = LUA_NOREF;
    }
}

void LuaManager::loadCue(int cueNumber, int& initFnRef, int& updateFnRef) {
    if (m_cueManagerRef == LUA_NOREF) return;

    unref(initFnRef);
    unref(updateFnRef);

    m_lua_wrapper.getRef(m_cueManagerRef);
    m_lua_wrapper.getField("load_cue");

    // 1. Push the 'self' argument. The CueManager table is at index -2.
    m_lua_wrapper.pushValue(-2);           // Stack: [..., CueManager, load_cue_func, CueManager]

    // 2. Push the regular argument.
    m_lua_wrapper.push(cueNumber);         // Stack: [..., CueManager, load_cue_func, CueManager, cueNumber]

    if (!m_lua_wrapper.pcall(2, 1)) {
        m_lua_wrapper.pop(1); // Pop CueManager table
        return;
    }

    if (m_lua_wrapper.isTable()) {
        m_lua_wrapper.getField("init");
        if (m_lua_wrapper.isFunction()) initFnRef = m_lua_wrapper.createRef();
        else m_lua_wrapper.pop(1);

        m_lua_wrapper.getField("update");
        if (m_lua_wrapper.isFunction()) updateFnRef = m_lua_wrapper.createRef();
        else m_lua_wrapper.pop(1);
    }
    m_lua_wrapper.pop(2); // Pop module table and CueManager table
}

void LuaManager::callCueInit(int initFnRef, MapOSC& outputBundle, MapOSC& stateCache, double pieceTime) {
    if (initFnRef == LUA_NOREF) return;

    m_lua_wrapper.getRef(initFnRef);
    pushObjectToLua(outputBundle, "cvgl.MapOSC");
    pushObjectToLua(stateCache, "cvgl.MapOSC");
    m_lua_wrapper.push(pieceTime);

    m_lua_wrapper.pcall(3, 0);
}

void LuaManager::callCueUpdate(int updateFnRef, AnalysisData& data, MapOSC& bundle, MapOSC& stateCache, double cueTime, double pieceTime) {
    if (updateFnRef == LUA_NOREF) return;

    m_lua_wrapper.getRef(updateFnRef);
    pushObjectToLua(data, "cvgl.AnalysisData");
    pushObjectToLua(bundle, "cvgl.MapOSC");
    pushObjectToLua(stateCache, "cvgl.MapOSC");
    m_lua_wrapper.push(cueTime);
    m_lua_wrapper.push(pieceTime);

    m_lua_wrapper.pcall(5, 0);
}

void LuaManager::printError(const std::string& functionName) {
    m_lua_wrapper.printError(functionName.c_str());
}
