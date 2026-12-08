#pragma once

// Forward declare lua_State to avoid including lua.hpp in the header
struct lua_State;

// Use a namespace to group the FFI initialization function.
namespace MapOSC_FFI
{
    // This is a free function within the namespace.
    void init(lua_State *L);
}
