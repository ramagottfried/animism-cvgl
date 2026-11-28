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

// How an image sits in the screen. Fit shows the whole picture inside its area (bars); Fill covers
// the area and crops.
enum class Fit
{
  Fit,
  Fill
};

// One image's placement in the screen. Unplaced (placed = false) has every other field identity or
// zero: the scissor is 0, the bounds and the maps are the identity.
struct Placement
{
  bool placed = false;
  // Camera NDC -> screen NDC.
  glm::mat4 transform{1.0f};
  // Screen texcoords -> image texcoords (top-left origin, Y down).
  glm::mat3 screen_to_image{1.0f};
  // The area in image texcoords, clamped to 0..1: (min.xy, max.xy). Under Fit it is 0..1; under
  // Fill it is where the area crops. A read outside it is no data.
  glm::vec4 bounds{0.0f, 0.0f, 1.0f, 1.0f};
  // The area in screen pixels, GL's bottom-left origin, intersected with the screen: (x, y, w, h).
  glm::ivec4 scissor{0};
  // Image 0-1 -> screen 0-1, both top-left origin, Y down: (scale.xy, offset.xy).
  glm::vec4 to_screen{1.0f, 1.0f, 0.0f, 0.0f};
};

// The placement of an image of `image` pixels in `area` of a screen of `screen` pixels. `area` is
// (x, y, w, h) in screen 0-1, top-left origin, Y down. Unplaced when a component of `image` or
// `screen` is not positive.
inline Placement place(glm::vec2 image, glm::vec2 screen, glm::vec4 area, Fit fit)
{
  Placement p;
  if (image.x <= 0.0f || image.y <= 0.0f || screen.x <= 0.0f || screen.y <= 0.0f)
    return p;
  p.placed = true;

  const glm::vec4 A(area.x * screen.x, area.y * screen.y, area.z * screen.x, area.w * screen.y);
  const float sx = A.z / image.x, sy = A.w / image.y;
  const float s = fit == Fit::Fit ? std::min(sx, sy) : std::max(sx, sy);
  const glm::vec4 R(A.x + (A.z - image.x * s) * 0.5f, A.y + (A.w - image.y * s) * 0.5f, image.x * s,
                    image.y * s);

  p.transform = glm::mat4(1.0f);
  p.transform[0][0] = R.z / screen.x;
  p.transform[1][1] = R.w / screen.y;
  p.transform[3][0] = (2.0f * R.x + R.z) / screen.x - 1.0f;
  p.transform[3][1] = 1.0f - (2.0f * R.y + R.w) / screen.y;

  // Screen texcoords -> the image's, through the inverse of transform's 2D affine part:
  // p = 2s - 1, q = L^-1 (p - t), u = ((q.x + 1) / 2, (1 - q.y) / 2).
  const glm::mat2 L(p.transform[0][0], p.transform[0][1], p.transform[1][0], p.transform[1][1]);
  const glm::vec2 t(p.transform[3][0], p.transform[3][1]);
  const glm::mat2 Li = glm::inverse(L);
  const glm::vec2 b = -(Li * t);
  const glm::mat3 S(2, 0, 0, 0, 2, 0, -1, -1, 1);
  const glm::mat3 Am(Li[0][0], Li[0][1], 0, Li[1][0], Li[1][1], 0, b.x, b.y, 1);
  const glm::mat3 U(0.5f, 0, 0, 0, -0.5f, 0, 0.5f, 0.5f, 1);
  p.screen_to_image = U * Am * S;

  p.bounds = glm::vec4((A.x - R.x) / R.z, (A.y - R.y) / R.w, (A.x + A.z - R.x) / R.z,
                       (A.y + A.w - R.y) / R.w);
  p.bounds = glm::clamp(p.bounds, glm::vec4(0.0f), glm::vec4(1.0f));

  const int x0 = std::clamp(int(std::lround(A.x)), 0, int(screen.x));
  const int x1 = std::clamp(int(std::lround(A.x + A.z)), 0, int(screen.x));
  const int y0 = std::clamp(int(std::lround(screen.y - A.y - A.w)), 0, int(screen.y));
  const int y1 = std::clamp(int(std::lround(screen.y - A.y)), 0, int(screen.y));
  p.scissor = glm::ivec4(x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0));

  p.to_screen = glm::vec4(R.z / screen.x, R.w / screen.y, R.x / screen.x, R.y / screen.y);
  return p;
}
