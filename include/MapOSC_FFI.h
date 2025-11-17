#pragma once

#include "lua.hpp"

class MapOSC_FFI
{
public:
    // The only public method needed is init, which registers the metatable.
    void init(lua_State *L);
};
