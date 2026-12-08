#pragma once

#include <glm/glm.hpp>
#include <lua.hpp>

#include "gl/Transform2D.hpp"

class Utility_FFI
{
public:
  static void init(lua_State *L);

  /**
   * Latest cursor position, normalized 0-1 over the screen (the rendered output, not the
   * window; past 0-1 over the bars), y measured from the top as GLFW reports it. Written from the GLFW cursor callback and read by
   * Lua's mouseX()/mouseY().
   *
   * Continuous mouse position is deliberately poll-only: the cursor callback can
   * fire faster than the frame rate, and driving a cue tick per movement would
   * spend a Lua call on data nothing may be reading. Storing two atomics costs
   * the same whether or not any cue polls them. Discrete clicks are a different
   * matter and do dispatch -- see CueRunner::mouseToLua.
   */
  static void setMousePosition(double x, double y);

  /**
   * The analysed camera's map to the screen for Lua's cameraToScreen(x, y): camera 0-1 -> screen
   * 0-1, both top-left origin. cameraToScreen takes its point as the analysis reports it (Y up) and
   * flips Y before applying this. Written by the render loop after each render; a cue tick may run
   * on another thread, so the transform is read and written under a mutex. The identity until
   * something is published.
   */
  static void setCameraToScreen(const Transform2D &to_screen);

private:
  static int lua_printc(lua_State *L);
  static int lua_mouseX(lua_State *L);
  static int lua_mouseY(lua_State *L);
  static int lua_cameraToScreen(lua_State *L);
  static int lua_ntom(lua_State *L);
  static int lua_plot(lua_State *L);
};
