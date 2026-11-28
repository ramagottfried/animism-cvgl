#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

// Where the screen sits in a window, and the maps between the two. Pure functions, no GL.

// The screen scaled uniformly to fit whole inside `area`, centred: (x, y, w, h) in `area`'s units.
// Centred, so the offset is the same from either edge and serves GL's bottom-left origin and a
// cursor's top-left one alike. A zero component in either gives (0, 0, 0, 0).
inline glm::vec4 fitRect(glm::vec2 screen, glm::vec2 area)
{
  if (screen.x <= 0.0f || screen.y <= 0.0f || area.x <= 0.0f || area.y <= 0.0f)
    return glm::vec4(0.0f);
  const float scale = std::min(area.x / screen.x, area.y / screen.y);
  const float w = screen.x * scale;
  const float h = screen.y * scale;
  return glm::vec4((area.x - w) * 0.5f, (area.y - h) * 0.5f, w, h);
}

// A cursor in window points (top-left origin, as GLFW gives it) -> the screen's 0-1, top-left
// origin, Y down, through fitRect(screen, window). Not clamped: in a bar the value passes 0 or 1.
// (0, 0) when the screen has no rect in the window.
inline glm::dvec2 cursorToScreen(glm::dvec2 cursor, glm::dvec2 window, glm::dvec2 screen)
{
  const glm::vec4 r = fitRect(glm::vec2(screen), glm::vec2(window));
  if (r.z <= 0.0f || r.w <= 0.0f)
    return glm::dvec2(0.0);
  return glm::dvec2((cursor.x - r.x) / r.z, (cursor.y - r.y) / r.w);
}

// Camera texcoords (top-left origin, Y down) -> window points, through `transform`'s 2D affine
// part as the scene's screen-to-camera map reads it, then the screen's rect in the window.
// p = (2c.x - 1, 1 - 2c.y), q = L p + t, s = ((q.x + 1) / 2, (1 - q.y) / 2), window = rect.xy +
// s * rect.zw.
inline glm::mat3 cameraToWindow(const glm::mat4 &transform, glm::vec2 screen, glm::vec2 window)
{
  const glm::mat2 L(transform[0][0], transform[0][1], transform[1][0], transform[1][1]);
  const glm::vec2 t(transform[3][0], transform[3][1]);
  const glm::vec4 r = fitRect(screen, window);
  const glm::mat3 P(2, 0, 0, 0, -2, 0, -1, 1, 1);
  const glm::mat3 A(L[0][0], L[0][1], 0, L[1][0], L[1][1], 0, t.x, t.y, 1);
  const glm::mat3 S(0.5f, 0, 0, 0, -0.5f, 0, 0.5f, 0.5f, 1);
  const glm::mat3 R(r.z, 0, 0, 0, r.w, 0, r.x, r.y, 1);
  return R * S * A * P;
}
