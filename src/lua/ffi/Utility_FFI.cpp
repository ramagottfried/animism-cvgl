#include "Utility_FFI.h"
#include "PlotStore.hpp"
#include "cvglHelperFunctions.hpp"
#include <cmath>
#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <unordered_map>

namespace
{
// Written by the GLFW cursor callback (main thread), read by whichever thread is
// driving a cue tick. Two atomics, no lock, no Lua call on the write side.
std::atomic<double> g_mouse_x{0.0};
std::atomic<double> g_mouse_y{0.0};

// The analysed camera's camera 0-1 -> screen 0-1 map: scale.xy, offset.xy.
std::mutex g_camera_to_screen_lock;
glm::vec4 g_camera_to_screen{1.0f, 1.0f, 0.0f, 0.0f};
} // namespace

void Utility_FFI::setCameraToScreen(const glm::vec4 &to_screen)
{
  std::lock_guard<std::mutex> lock(g_camera_to_screen_lock);
  g_camera_to_screen = to_screen;
}

void Utility_FFI::setMousePosition(double x, double y)
{
  g_mouse_x.store(x, std::memory_order_relaxed);
  g_mouse_y.store(y, std::memory_order_relaxed);
}

void Utility_FFI::init(lua_State *L)
{
  // Register the printc function globally
  lua_register(L, "printc", lua_printc);

  // Cursor position, polled rather than pushed -- see Utility_FFI.h.
  lua_register(L, "mouseX", lua_mouseX);
  lua_register(L, "mouseY", lua_mouseY);
  lua_register(L, "cameraToScreen", lua_cameraToScreen);

  // Note name -> fractional MIDI number (cvgl::ntom, cvglHelperFunctions.hpp).
  lua_register(L, "ntom", lua_ntom);

  // plot(name, value [, id]) -> the Analysis window's plots, from any thread.
  lua_register(L, "plot", lua_plot);
}

int Utility_FFI::lua_plot(lua_State *L)
{
  const char *name = luaL_checkstring(L, 1);
  const double value = luaL_checknumber(L, 2);
  PlotStore::Kind kind = PlotStore::Kind::Scalar;
  int order = 0;
  if (!lua_isnoneornil(L, 3))
  {
    kind = PlotStore::Kind::ObjectID;
    order = static_cast<int>(luaL_checkinteger(L, 3));
  }
  if (!std::isfinite(value))
    return 0;
  PlotStore::global().push(name, kind, order, static_cast<float>(value));
  return 0;
}

int Utility_FFI::lua_mouseX(lua_State *L)
{
  lua_pushnumber(L, g_mouse_x.load(std::memory_order_relaxed));
  return 1;
}

int Utility_FFI::lua_mouseY(lua_State *L)
{
  lua_pushnumber(L, g_mouse_y.load(std::memory_order_relaxed));
  return 1;
}

int Utility_FFI::lua_cameraToScreen(lua_State *L)
{
  glm::vec4 m;
  {
    std::lock_guard<std::mutex> lock(g_camera_to_screen_lock);
    m = g_camera_to_screen;
  }
  // The point is as the analysis reports it, Y up (centroid_y is 1 - y / height); the placement
  // maps camera 0-1 with Y down.
  const double x = luaL_checknumber(L, 1);
  const double y = 1.0 - luaL_checknumber(L, 2);
  lua_pushnumber(L, x * m.x + m.z);
  lua_pushnumber(L, y * m.y + m.w);
  return 2;
}

int Utility_FFI::lua_ntom(lua_State *L)
{
  // note name -> fractional MIDI number, e.g. ntom("F#:4-21") ~= 65.79
  // (name, ':', octave, then an optional +/-cents suffix). Thin wrapper
  // over cvgl::ntom (cvglHelperFunctions.hpp) so Lua cues and any tool
  // exporting note-name strings (e.g. svg-parse-to-data's notation
  // pipeline) share one conversion, not two independently-maintained
  // ports of the same algorithm.
  const char *note = luaL_checkstring(L, 1);
  lua_pushnumber(L, cvgl::ntom(std::string(note)));
  return 1;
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
