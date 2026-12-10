#pragma once

#include <optional>
#include <string>
#include <vector>

// A user operation's file: an ISF-style JSON header in a leading /* */ comment, then GLSL 330 core.
// No GL here; see docs/compositing-framework-plan.md, G4.

enum class IsfType
{
  Float,
  Bool,
  Long,
  Color,
  Point2D,
  Image
};

struct IsfInput
{
  std::string name;
  IsfType type;
  std::string label; // "" when absent
  // Present only when the header gives them. Sizes: 1 for float/bool/long (bool 0 or 1), 4 for
  // color, 2 for point2D.
  std::optional<std::vector<double>> def, min, max;
};

struct IsfDesc
{
  std::string description;      // "" when absent
  std::vector<IsfInput> inputs; // file order
  bool persistent = false;      // may read its own previous frame as LASTFRAME
  int version_line = 0;         // 1-based line number of the #version line in the file
};

// True when the text, after optional leading whitespace, starts "/*", optional whitespace, "{".
bool hasIsfHeader(const std::string &text);

// Parses the header and checks the #version line. On refusal returns false with `error` set to a
// one-line reason that names the offending key / input / type / value (the caller prints the file
// path).
bool parseIsf(const std::string &text, IsfDesc &out, std::string &error);

// The source to compile: the file text up to and including the #version line, the prelude,
// generated lines (LASTFRAME when persistent, a #define per image input, a uniform per other
// input), "#line <N + lineAdjust>" where N is the file's line number of the line after the
// #version line, then the rest of the file unchanged.
std::string assembleSource(const IsfDesc &desc, const std::string &fileText,
                           const std::string &prelude, int lineAdjust);
