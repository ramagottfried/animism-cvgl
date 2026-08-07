#include "Utility_FFI.h"
#include <iostream>
#include <string>
#include <unordered_map>

void Utility_FFI::init(lua_State *L)
{
  // Register the printc function globally
  lua_register(L, "printc", lua_printc);
}

int Utility_FFI::lua_printc(lua_State *L)
{
  // Check argument count
  int n = lua_gettop(L);
  if (n < 2)
  {
    return luaL_error(L, "printc requires at least two arguments: color and message(s)");
  }

  // First argument is the color
  std::string color = luaL_checkstring(L, 1);

  // ANSI color codes
  static const std::unordered_map<std::string, std::string> colors = {
      {"reset", "\033[0m"},
      {"black", "\033[30m"},
      {"red", "\033[1;31m"},
      {"green", "\033[1;32m"},
      {"yellow", "\033[1;33m"},
      {"blue", "\033[1;34m"},
      {"magenta", "\033[1;35m"},
      {"cyan", "\033[1;36m"},
      {"white", "\033[1;37m"},
      {"bold", "\033[1m"},
      {"dim", "\033[2m"},
      // Bright/Bold variants usually
      {"bright_red", "\033[1;31m"},
      {"bright_green", "\033[1;32m"},
      {"bright_yellow", "\033[1;33m"},
      {"bright_blue", "\033[1;34m"},
      {"bright_magenta", "\033[1;35m"},
      {"bright_cyan", "\033[1;36m"},
      {"bright_white", "\033[1;37m"}};

  std::string code = "\033[0m"; // Default to reset if not found (though print usually implies
                                // output, so maybe no prefix?)
  if (colors.count(color))
  {
    code = colors.at(color);
  }

  std::cout << code;

  // Print remaining arguments separated by tabs, mimicking Lua's print
  for (int i = 2; i <= n; i++)
  {
    if (lua_isstring(L, i))
    {
      std::cout << lua_tostring(L, i);
    }
    else if (lua_isboolean(L, i))
    {
      std::cout << (lua_toboolean(L, i) ? "true" : "false");
    }
    else if (lua_isnil(L, i))
    {
      std::cout << "nil";
    }
    else
    {
      // Fallback/pointers
      std::cout << lua_typename(L, lua_type(L, i));
    }

    if (i < n)
    {
      std::cout << "\t";
    }
  }

  // Reset color and newline
  std::cout << "\033[0m" << std::endl;

  return 0;
}
