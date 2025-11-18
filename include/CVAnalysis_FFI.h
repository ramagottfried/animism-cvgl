#pragma once

// Forward declare lua_State to avoid including lua.hpp in the header
struct lua_State;

// Use a namespace to group the FFI initialization function.
namespace CVAnalysis_FFI
{
    void init(lua_State *L);
};