// A corrected version of what your LuaManager.h should look like

#pragma once

#include "LuaWrapper.h"
#include "cvglAnalysisData.hpp"
#include "MapOSC.hpp"
#include <string>
#include <iostream>
#include <vector>

// Forward-declare the FFI namespaces.
namespace CVAnalysis_FFI { void init(lua_State* L); }
namespace MapOSC_FFI { void init(lua_State* L); }

class LuaManager
{
public:
    LuaManager();

    // --- High-Level API for Show Control ---
    bool initializeCueSystem(const std::string& cueManagerScriptPath, const std::vector<std::string>& packagePaths);
    void loadCue(int cueNumber, int& initFnRef, int& updateFnRef);
    void callCueInit(int initFnRef, MapOSC& outputBundle, MapOSC& stateCache, double pieceTime);
    void callCueUpdate(int updateFnRef, AnalysisData& data, MapOSC& bundle, MapOSC& stateCache, double cueTime, double pieceTime);
    void unref(int& ref);

    // --- Core Utilities ---
    // Template definitions must be in the header file.
    template <typename T>
    void pushObjectToLua(T& obj, const char* metatableName) {
        void* userdata = m_lua_wrapper.newUserdata(sizeof(T*));
        *static_cast<T**>(userdata) = &obj;
        m_lua_wrapper.getMetatable(metatableName); // Pushes metatable to stack top
        m_lua_wrapper.setMetatableOnUserdata();    // Sets it on userdata at -2 and pops it
    }

    void printError(const std::string& functionName);
    LuaWrapper& getWrapper() { return m_lua_wrapper; }

private:
    LuaWrapper m_lua_wrapper;
    int m_cueManagerRef = LUA_NOREF;
};
