#pragma once

#include <optional>
#include <string_view>

// How an image is turned: x reverses x (a left-right mirror), y reverses y (upside down), xy both
// (a half turn). One notation for a camera's flip and a view's. Pure, no GL.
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
