#include "LuaManager.h"

// Helper function to push any object that has a C++ FFI bridge
template<typename T>
void push_object_to_lua(lua_State* L, const char* metatable_name, T& object)
{
    // Create a full userdata object to hold the pointer
    void* userdata = lua_newuserdata(L, sizeof(T*));
    *static_cast<T**>(userdata) = &object;

    // Attach the C++-defined metatable
    luaL_getmetatable(L, metatable_name);
    lua_setmetatable(L, -2);
}


LuaManager::LuaManager()
{
    lua_State* L = m_lua_wrapper.ptr();

    // Initialize the C++ FFI bridges that register our metatables
    m_cvgl_ffi.init(L);
    m_osc_ffi.init(L);
}

void LuaManager::loadScript(const std::string& script_path)
{
    m_lua_wrapper.loadFile(script_path);
}

void LuaManager::callFunction(const char* fnName)
{
    m_lua_wrapper.callFunction(fnName, 0, 0);
}

// This is now the single, unified function for calling scripts with our core objects.
void LuaManager::callFunctionWithDataAndBundle(const char* fnName, const AnalysisData& data, MapOSC& bundle)
{
    lua_State* L = m_lua_wrapper.ptr();

    lua_getglobal(L, fnName);

    // Use the helper to push both objects with their correct metatables
    push_object_to_lua(L, "cvgl.AnalysisData", data);
    push_object_to_lua(L, "cvgl.MapOSC", bundle);

    // Call the Lua function with 2 arguments
    if (lua_pcall(L, 2, 0, 0) != 0) {
        m_lua_wrapper.printError("Error calling function with data and bundle: ");
    }
}
