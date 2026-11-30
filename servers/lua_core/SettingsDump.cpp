// in servers/lua_core/SettingsDump.cpp
#include "SettingsDump.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace cue_app
{

namespace
{

std::string formatFloat(float v)
{
  // Not valid number literals in Lua.
  if (std::isnan(v))
    return "0/0";
  if (std::isinf(v))
    return v > 0 ? "math.huge" : "-math.huge";

  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof(buf), v);
  return std::string(buf, res.ptr);
}

std::string formatString(const std::string &s)
{
  std::string out = "\"";
  for (unsigned char c : s)
  {
    switch (c)
    {
    case '\\':
      out += "\\\\";
      break;
    case '"':
      out += "\\\"";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20 || c == 0x7f)
      {
        // Decimal escape, zero-padded to three digits so a following digit cannot join it.
        char esc[8];
        std::snprintf(esc, sizeof(esc), "\\%03d", (int)c);
        out += esc;
      }
      else
        out += (char)c;
    }
  }
  out += '"';
  return out;
}

} // namespace

std::vector<SettingEntry> captureSettings(const ParameterRegistry &registry)
{
  std::vector<SettingEntry> entries;
  std::unordered_set<std::string> seen;

  for (const auto &section : registry.sections())
  {
    if (section.visible && !section.visible())
      continue;

    for (const auto &p : section.params)
    {
      if (!p.get || p.type == ParamType::TRIGGER)
        continue;
      if (!seen.insert(p.address).second)
        continue;
      entries.push_back({section.name, p.address, p.type, p.get()});
    }
  }

  // The panel's order (cvglGUI::drawParameterSections): one header per section name, in
  // first-appearance order, addresses sorted within it.
  std::vector<std::string> header_order;
  for (const auto &section : registry.sections())
    if (std::find(header_order.begin(), header_order.end(), section.name) == header_order.end())
      header_order.push_back(section.name);
  auto rank = [&](const std::string &name)
  { return std::find(header_order.begin(), header_order.end(), name) - header_order.begin(); };
  std::stable_sort(entries.begin(), entries.end(),
                   [&](const SettingEntry &a, const SettingEntry &b)
                   {
                     const auto ra = rank(a.section), rb = rank(b.section);
                     return ra != rb ? ra < rb : a.address < b.address;
                   });
  return entries;
}

SettingsBaseline baselineOf(const std::vector<SettingEntry> &entries)
{
  SettingsBaseline baseline;
  for (const auto &e : entries)
    baseline[e.address] = e.value;
  return baseline;
}

std::string formatSettingValue(const ParamValue &value)
{
  struct Visitor
  {
    std::string operator()(float v) const
    {
      return formatFloat(v);
    }
    std::string operator()(int v) const
    {
      return std::to_string(v);
    }
    std::string operator()(bool v) const
    {
      return v ? "true" : "false";
    }
    std::string operator()(const std::string &v) const
    {
      return formatString(v);
    }
    std::string operator()(const std::vector<float> &v) const
    {
      std::string out = "{ ";
      for (size_t i = 0; i < v.size(); ++i)
      {
        if (i)
          out += ", ";
        out += formatFloat(v[i]);
      }
      out += v.empty() ? "}" : " }";
      return out;
    }
  };
  return std::visit(Visitor{}, value);
}

std::string formatSettingsBlock(const std::vector<SettingEntry> &entries,
                                const SettingsBaseline *baseline)
{
  std::string out = "outputBundle:set({\n";
  const std::string *lastSection = nullptr;

  for (const auto &e : entries)
  {
    if (!lastSection || *lastSection != e.section)
      out += "    -- " + e.section + "\n";
    lastSection = &e.section;

    out += "    [" + formatString(e.address) + "] = " + formatSettingValue(e.value) + ",";

    if (baseline)
    {
      auto it = baseline->find(e.address);
      if (it != baseline->end() && !(it->second == e.value))
        out += " -- was " + formatSettingValue(it->second);
    }
    out += "\n";
  }
  out += "})\n";
  return out;
}

} // namespace cue_app
