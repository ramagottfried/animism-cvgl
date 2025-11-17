
#pragma once

#include "LuaWrapper.h"
#include "CVAnalysis_FFI.h"
#include "MapOSC_FFI.h"
#include "cvglAnalysisData.hpp"
#include "MapOSC.hpp"

class LuaManager
{
public:
    LuaManager();

    void loadScript(const std::string& script_path);

    // The new, preferred method for calling a data processing function.
    void callFunctionWithDataAndBundle(const char* fnName, const AnalysisData& data, MapOSC& bundle);

    // This function is still useful for simple, argument-less calls.
    void callFunction(const char* fnName);

    // These are now less critical but can be kept for specific use cases.
    void callFunctionWithAnalysisData(const char* fnName, const AnalysisData& data);
    void callFunctionWithOSCBundle(const char* fnName, MapOSC& bundle);

    lua_State* getLuaState() { return m_lua_wrapper.ptr(); }

private:
    LuaWrapper   m_lua_wrapper;
    CVAnalysis_FFI     m_cvgl_ffi;
    MapOSC_FFI   m_osc_ffi;
};
