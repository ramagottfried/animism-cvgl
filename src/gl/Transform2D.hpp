#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

#include <glm/glm.hpp>

// Where a picture sits and how it is turned: the maps between a camera's picture, the screen and a
// window. Pure functions, no GL.

// How an image is turned: x reverses x (a left-right mirror), y reverses y (upside down), xy both
// (a half turn). One notation for a camera's flip and a view's.
enum class Flip
{
  None,
  X,
  Y,
  XY
};

// "none", "x", "y" or "xy", case-sensitive; anything else is nullopt.
inline std::optional<Flip> flipFromName(std::string_view name)
{
  if (name == "none")
    return Flip::None;
  if (name == "x")
    return Flip::X;
  if (name == "y")
    return Flip::Y;
  if (name == "xy")
    return Flip::XY;
  return std::nullopt;
}

// The inverse of flipFromName.
inline const char *flipName(Flip f)
{
  switch (f)
  {
  case Flip::X:
    return "x";
  case Flip::Y:
    return "y";
  case Flip::XY:
    return "xy";
  case Flip::None:
    break;
  }
  return "none";
}

inline bool flipsX(Flip f)
{
  return f == Flip::X || f == Flip::XY;
}
inline bool flipsY(Flip f)
{
  return f == Flip::Y || f == Flip::XY;
}

// An axis-aligned map from one 2D space to another, Y down in both: q = p * scale + offset.
// A flip is a negative scale.
struct Transform2D
{
  glm::vec2 scale{1.0f};
  glm::vec2 offset{0.0f};

  glm::vec2 apply(glm::vec2 p) const
  {
    return p * scale + offset;
  }

  // This map, then `next`.
  Transform2D then(Transform2D next) const
  {
    return {scale * next.scale, offset * next.scale + next.offset};
  }

  // `scale` must be non-zero.
  Transform2D inverse() const
  {
    return {1.0f / scale, -offset / scale};
  }

  // The same map as a 2D affine matrix.
  glm::mat3 matrix() const
  {
    return glm::mat3(scale.x, 0, 0, 0, scale.y, 0, offset.x, offset.y, 1);
  }

  // The same map between the two spaces' NDC (Y up): a vertex shader's transform_matrix.
  glm::mat4 ndcMatrix() const
  {
    glm::mat4 m(1.0f);
    m[0][0] = scale.x;
    m[1][1] = scale.y;
    m[3][0] = scale.x + 2.0f * offset.x - 1.0f;
    m[3][1] = 1.0f - scale.y - 2.0f * offset.y;
    return m;
  }

  // Destination GL texcoords (bottom-left origin) -> source 0-1 (top-left origin): what a shader
  // reading the source applies.
  glm::mat3 sampleMatrix() const
  {
    return glm::mat3(1.0f / scale.x, 0, 0, 0, -1.0f / scale.y, 0, -offset.x / scale.x,
                     (1.0f - offset.y) / scale.y, 1);
  }
};

// The flip as a map of 0-1 onto itself: a flipped axis runs from 1 to 0.
inline Transform2D flipMap(Flip f)
{
  return {glm::vec2(flipsX(f) ? -1.0f : 1.0f, flipsY(f) ? -1.0f : 1.0f),
          glm::vec2(flipsX(f) ? 1.0f : 0.0f, flipsY(f) ? 1.0f : 0.0f)};
}

// How a picture sits in an area. Fit shows the whole picture inside its area (bars); Fill covers
// the area and crops.
enum class Fit
{
  Fit,
  Fill
};

// The whole `picture` scaled uniformly into the rect `area` (x, y, w, h), centred, Fit or Fill:
// (x, y, w, h) in `area`'s units. A non-positive size in either gives (0, 0, 0, 0).
inline glm::vec4 fitRect(glm::vec2 picture, glm::vec4 area, Fit fit)
{
  if (picture.x <= 0.0f || picture.y <= 0.0f || area.z <= 0.0f || area.w <= 0.0f)
    return glm::vec4(0.0f);
  const float sx = area.z / picture.x, sy = area.w / picture.y;
  const float s = fit == Fit::Fit ? std::min(sx, sy) : std::max(sx, sy);
  const float w = picture.x * s;
  const float h = picture.y * s;
  return glm::vec4(area.x + (area.z - w) * 0.5f, area.y + (area.w - h) * 0.5f, w, h);
}

// The pixels of `region` in a screen of `screen` pixels, GL's bottom-left origin. `region` is (x,
// y, w, h) in screen 0-1, top-left origin, Y down. Each edge is rounded on its own, so two regions
// that meet at the same value meet at the same pixel.
inline glm::ivec4 regionPixels(glm::vec4 region, glm::ivec2 screen)
{
  const double W = screen.x, H = screen.y;
  const int x0 = int(std::lround(double(region.x) * W));
  const int x1 = int(std::lround((double(region.x) + double(region.z)) * W));
  const int y0 = int(std::lround((1.0 - double(region.y) - double(region.w)) * H));
  const int y1 = int(std::lround((1.0 - double(region.y)) * H));
  return glm::ivec4(x0, y0, x1 - x0, y1 - y0);
}

// Camera 0-1 -> screen 0-1 for a picture of `image` pixels in `area` (x, y, w, h, screen 0-1,
// top-left origin, Y down) of a screen of `screen` pixels. Nullopt when a size is not positive:
// the image's, the screen's or the area's.
inline std::optional<Transform2D> cameraToScreen(glm::vec2 image, glm::vec2 screen, glm::vec4 area,
                                                 Fit fit)
{
  if (image.x <= 0.0f || image.y <= 0.0f || screen.x <= 0.0f || screen.y <= 0.0f ||
      area.z <= 0.0f || area.w <= 0.0f)
    return std::nullopt;
  const glm::vec4 A(area.x * screen.x, area.y * screen.y, area.z * screen.x, area.w * screen.y);
  const glm::vec4 R = fitRect(image, A, fit);
  return Transform2D{glm::vec2(R.z, R.w) / screen, glm::vec2(R.x, R.y) / screen};
}

// Screen 0-1 -> window units (the units `window` is given in): the region's pixels fitted whole
// and centred in the window, the flip inside the region (a flipped view shows its region turned).
// Nullopt when the region has no rect in the window.
inline std::optional<Transform2D> screenToWindow(glm::vec4 region, glm::ivec2 screen,
                                                 glm::vec2 window, Flip flip)
{
  const glm::ivec4 p = regionPixels(region, screen);
  const glm::vec4 r = fitRect(glm::vec2(float(p.z), float(p.w)), glm::vec4(0, 0, window), Fit::Fit);
  if (r.z <= 0.0f || r.w <= 0.0f)
    return std::nullopt;
  const glm::vec2 pz(float(p.z), float(p.w));
  // Screen 0-1 -> region-local 0-1.
  const Transform2D local{glm::vec2(screen) / pz,
                          -glm::vec2(float(p.x), float(screen.y - p.y - p.w)) / pz};
  // Region-local 0-1 -> the window.
  const Transform2D place{glm::vec2(r.z, r.w), glm::vec2(r.x, r.y)};
  return local.then(flipMap(flip)).then(place);
}

// The part of the source that `area` (x, y, w, h in screen 0-1) shows, in source 0-1, clamped:
// (min.xy, max.xy). Under Fit it is 0..1; under Fill it is where the area crops. A read outside
// it is no data.
inline glm::vec4 visibleBounds(const Transform2D &toScreen, glm::vec4 area)
{
  const Transform2D inv = toScreen.inverse();
  const glm::vec2 a = inv.apply(glm::vec2(area.x, area.y));
  const glm::vec2 b = inv.apply(glm::vec2(area.x + area.z, area.y + area.w));
  return glm::clamp(glm::vec4(glm::min(a, b), glm::max(a, b)), glm::vec4(0.0f), glm::vec4(1.0f));
}
