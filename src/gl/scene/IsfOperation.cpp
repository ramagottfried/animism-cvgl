#include "gl/scene/IsfOperation.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <cmath>
#include <set>
#include <sstream>

using json = nlohmann::json;

namespace
{
bool isSpace(char c)
{
  return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::string trim(const std::string &s)
{
  size_t a = 0, b = s.size();
  while (a < b && isSpace(s[a]))
    ++a;
  while (b > a && isSpace(s[b - 1]))
    --b;
  return s.substr(a, b - a);
}

// Position of the "/*" that opens the header, or npos.
size_t headerStart(const std::string &text)
{
  size_t i = 0;
  while (i < text.size() && isSpace(text[i]))
    ++i;
  if (text.compare(i, 2, "/*") != 0)
    return std::string::npos;
  size_t j = i + 2;
  while (j < text.size() && isSpace(text[j]))
    ++j;
  if (j >= text.size() || text[j] != '{')
    return std::string::npos;
  return i;
}

// ASCII only, whatever the locale: a GLSL identifier is [A-Za-z0-9_].
bool isAsciiLetter(char c)
{
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool isAsciiIdentChar(char c)
{
  return isAsciiLetter(c) || (c >= '0' && c <= '9') || c == '_';
}

bool startsWith(const std::string &s, const char *p)
{
  return s.rfind(p, 0) == 0;
}

bool validName(const std::string &n, std::string &why)
{
  if (n.empty() || !isAsciiLetter(n[0]))
  {
    why = "must start with a letter";
    return false;
  }
  for (char c : n)
    if (!isAsciiIdentChar(c))
    {
      why = "must match [A-Za-z][A-Za-z0-9_]*";
      return false;
    }
  if (startsWith(n, "gl_"))
  {
    why = "must not start with gl_";
    return false;
  }
  if (n.find("__") != std::string::npos)
  {
    why = "must not contain __";
    return false;
  }
  static const std::set<std::string> reserved = {
      "TIME", "TIMEDELTA", "FRAMEINDEX", "RENDERSIZE", "Texcoord", "unpremultiply", "LASTFRAME"};
  if (reserved.count(n) || startsWith(n, "IMG_") || startsWith(n, "isf_"))
  {
    why = "is a name the prelude defines";
    return false;
  }
  if (n == "clear")
  {
    why = "is the operation's own address";
    return false;
  }
  return true;
}

bool isNumArray(const json &v, size_t n)
{
  if (!v.is_array() || v.size() != n)
    return false;
  for (const auto &e : v)
    if (!e.is_number())
      return false;
  return true;
}

// Reads one value of `type` for key `key` into `out`; false when the shape is wrong.
bool readValue(const json &v, IsfType type, std::vector<double> &out)
{
  out.clear();
  switch (type)
  {
  case IsfType::Float:
    if (!v.is_number())
      return false;
    out.push_back(v.get<double>());
    return true;
  case IsfType::Bool:
    if (!v.is_boolean())
      return false;
    out.push_back(v.get<bool>() ? 1.0 : 0.0);
    return true;
  case IsfType::Long:
  {
    if (!v.is_number())
      return false;
    double d = v.get<double>();
    // A uniform int: whole, and within its range.
    if (d != std::floor(d) || d < -2147483648.0 || d > 2147483647.0)
      return false;
    out.push_back(d);
    return true;
  }
  case IsfType::Color:
  case IsfType::Point2D:
  {
    size_t n = type == IsfType::Color ? 4 : 2;
    if (!isNumArray(v, n))
      return false;
    for (const auto &e : v)
      out.push_back(e.get<double>());
    return true;
  }
  default:
    return false;
  }
}

const char *shapeOf(IsfType t)
{
  switch (t)
  {
  case IsfType::Float: return "a number";
  case IsfType::Bool: return "a boolean";
  case IsfType::Long: return "a whole number within a 32-bit int";
  case IsfType::Color: return "an array of 4 numbers";
  case IsfType::Point2D: return "an array of 2 numbers";
  default: return "a value";
  }
}

bool hasDefault(IsfType t) { return t != IsfType::Image; }
bool hasRange(IsfType t)
{
  return t == IsfType::Float || t == IsfType::Long || t == IsfType::Point2D;
}

bool parseInput(const json &e, size_t index, std::set<std::string> &seen, int &images,
                IsfInput &in, std::string &error)
{
  std::string where = "INPUTS[" + std::to_string(index) + "]";
  if (!e.is_object())
  {
    error = where + " is not an object";
    return false;
  }
  if (!e.contains("NAME") || !e["NAME"].is_string())
  {
    error = where + " needs a string NAME";
    return false;
  }
  in.name = e["NAME"].get<std::string>();
  where = "input '" + in.name + "'";
  std::string why;
  if (!validName(in.name, why))
  {
    error = where + ": NAME " + why;
    return false;
  }
  if (!seen.insert(in.name).second)
  {
    error = where + ": duplicate NAME";
    return false;
  }
  if (!e.contains("TYPE") || !e["TYPE"].is_string())
  {
    error = where + " needs a string TYPE";
    return false;
  }
  std::string type = e["TYPE"].get<std::string>();
  if (type == "float") in.type = IsfType::Float;
  else if (type == "bool") in.type = IsfType::Bool;
  else if (type == "long") in.type = IsfType::Long;
  else if (type == "color") in.type = IsfType::Color;
  else if (type == "point2D") in.type = IsfType::Point2D;
  else if (type == "image") in.type = IsfType::Image;
  else
  {
    error = where + ": unsupported TYPE '" + type + "'";
    return false;
  }
  if (in.type == IsfType::Image && ++images > 8)
  {
    error = where + ": more than 8 image inputs";
    return false;
  }
  for (auto it = e.begin(); it != e.end(); ++it)
  {
    const std::string &k = it.key();
    const json &v = it.value();
    if (k == "NAME" || k == "TYPE")
      continue;
    if (k == "LABEL")
    {
      if (!v.is_string())
      {
        error = where + ": LABEL must be a string";
        return false;
      }
      in.label = v.get<std::string>();
      continue;
    }
    bool isDef = k == "DEFAULT", isMin = k == "MIN", isMax = k == "MAX";
    if (!isDef && !isMin && !isMax)
    {
      error = where + ": unknown key " + k;
      return false;
    }
    if ((isDef && !hasDefault(in.type)) || ((isMin || isMax) && !hasRange(in.type)))
    {
      error = where + ": key " + k + " is not allowed on type " + type;
      return false;
    }
    std::vector<double> val;
    if (!readValue(v, in.type, val))
    {
      error = where + ": key " + k + " must be " + shapeOf(in.type);
      return false;
    }
    (isDef ? in.def : isMin ? in.min : in.max) = val;
  }
  return true;
}
} // namespace

bool hasIsfHeader(const std::string &text)
{
  return headerStart(text) != std::string::npos;
}

bool parseIsf(const std::string &text, IsfDesc &out, std::string &error)
{
  out = IsfDesc();
  size_t start = headerStart(text);
  if (start == std::string::npos)
  {
    error = "no ISF header";
    return false;
  }
  size_t end = text.find("*/", start + 2);
  if (end == std::string::npos)
  {
    error = "ISF header comment is never closed";
    return false;
  }
  json j;
  try
  {
    j = json::parse(trim(text.substr(start + 2, end - start - 2)));
  }
  catch (const std::exception &e)
  {
    error = std::string("ISF header is not valid JSON: ") + e.what();
    return false;
  }
  if (!j.is_object())
  {
    error = "ISF header is not a JSON object";
    return false;
  }
  for (auto it = j.begin(); it != j.end(); ++it)
  {
    const std::string &k = it.key();
    if (k == "DESCRIPTION")
    {
      if (!it.value().is_string())
      {
        error = "DESCRIPTION must be a string";
        return false;
      }
      out.description = it.value().get<std::string>();
    }
    else if (k == "INPUTS")
    {
      if (!it.value().is_array())
      {
        error = "INPUTS must be an array";
        return false;
      }
      std::set<std::string> seen;
      int images = 0;
      size_t idx = 0;
      for (const auto &e : it.value())
      {
        IsfInput in;
        if (!parseInput(e, idx++, seen, images, in, error))
          return false;
        out.inputs.push_back(std::move(in));
      }
    }
    else if (k == "PERSISTENT")
    {
      if (!it.value().is_boolean())
      {
        error = "PERSISTENT must be a boolean";
        return false;
      }
      out.persistent = it.value().get<bool>();
    }
    else if (k != "ISFVSN")
    {
      error = "unknown header key " + k;
      return false;
    }
  }

  // The first line from just after "*/" that is not blank and not a // comment is #version.
  int line = 1;
  for (size_t i = 0; i < end + 2; ++i)
    if (text[i] == '\n')
      ++line;
  size_t pos = end + 2;
  while (pos <= text.size())
  {
    size_t nl = text.find('\n', pos);
    std::string l = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    std::string t = trim(l);
    if (!t.empty() && !startsWith(t, "//"))
    {
      std::istringstream ss(t);
      std::string a, b, c, d;
      ss >> a >> b >> c >> d;
      if (a == "#version" && b == "330" && c == "core" && d.empty())
      {
        out.version_line = line;
        return true;
      }
      error = "expected '#version 330 core' as the first line after the header, found '" + t + "'";
      return false;
    }
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
    ++line;
  }
  error = "expected '#version 330 core' after the header, found none";
  return false;
}

std::string assembleSource(const IsfDesc &desc, const std::string &fileText,
                           const std::string &prelude, int lineAdjust)
{
  // Byte offset just past the #version line (its newline included).
  size_t pos = 0;
  for (int line = 1; line <= desc.version_line; ++line)
  {
    size_t nl = fileText.find('\n', pos);
    if (nl == std::string::npos)
    {
      pos = fileText.size();
      break;
    }
    pos = nl + 1;
  }
  std::string out = fileText.substr(0, pos);
  if (!out.empty() && out.back() != '\n')
    out += '\n';
  out += prelude;
  if (!prelude.empty() && prelude.back() != '\n')
    out += '\n';
  if (desc.persistent)
    out += "#define LASTFRAME 8\n";
  int unit = 0;
  for (const auto &in : desc.inputs)
  {
    switch (in.type)
    {
    case IsfType::Image: out += "#define " + in.name + " " + std::to_string(unit++) + "\n"; break;
    case IsfType::Float: out += "uniform float " + in.name + ";\n"; break;
    case IsfType::Bool: out += "uniform bool " + in.name + ";\n"; break;
    case IsfType::Long: out += "uniform int " + in.name + ";\n"; break;
    case IsfType::Color: out += "uniform vec4 " + in.name + ";\n"; break;
    case IsfType::Point2D: out += "uniform vec2 " + in.name + ";\n"; break;
    }
  }
  out += "#line " + std::to_string(desc.version_line + 1 + lineAdjust) + "\n";
  out += fileText.substr(pos);
  return out;
}
