#pragma once

#include <lua.hpp>

class Utility_FFI
{
public:
  static void init(lua_State *L);

private:
  static int lua_printc(lua_State *L);
};
