#include "params/ParameterRegistry.hpp"

#include "params/ParameterHelpers.hpp"

#include <algorithm>
#include <type_traits>

namespace
{

OSCAtomVector toAtoms(const ParamValue &value)
{
  OSCAtomVector out;
  std::visit(
      [&out](const auto &v)
      {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, bool>)
          out.appendValue(v ? 1.0f : 0.0f);
        else
          out.appendValue(v);
      },
      value);
  return out;
}

// The rule param::Trigger uses: no arguments, or a first value above 0.
bool fires(const OSCAtomVector &v)
{
  return v.size() == 0 || v.getFloat() > 0.0f;
}

bool startsWith(const std::string &s, const std::string &prefix)
{
  return s.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

void ParameterRegistry::add(std::string name, std::vector<Parameter> params,
                            std::function<bool()> visible)
{
  const size_t section = m_sections.size();
  for (size_t i = 0; i < params.size(); ++i)
    m_by_address[params[i].address].push_back({section, i});
  m_sections.push_back({std::move(name), std::move(params), std::move(visible)});
}

void ParameterRegistry::addReset(std::string section, const std::string &prefix)
{
  add(std::move(section),
      {param::Trigger(prefix + "reset",
                      "Return every setting under " + prefix + " to its start value.", [] {})});
  m_reset_prefixes.push_back(prefix);
}

void ParameterRegistry::rememberStartValues()
{
  m_starts.clear();
  for (size_t s = 0; s < m_sections.size(); ++s)
  {
    for (size_t i = 0; i < m_sections[s].params.size(); ++i)
    {
      const Parameter &p = m_sections[s].params[i];
      if (p.get)
        m_starts.push_back({{s, i}, p.get()});
      else if (p.type == ParamType::FLOAT_ARRAY)
        m_starts.push_back({{s, i}, std::vector<float>{}});
    }
  }
}

const ParamValue *ParameterRegistry::startValue(const std::string &address) const
{
  for (const auto &start : m_starts)
    if (m_sections[start.where.section].params[start.where.param].address == address)
      return &start.value;
  return nullptr;
}

bool ParameterRegistry::isReset(const std::string &address) const
{
  for (const auto &prefix : m_reset_prefixes)
    if (startsWith(address, prefix))
      return true;
  return false;
}

void ParameterRegistry::apply(const MapOSC &bundle)
{
  const auto &map = bundle.getMap();

  // 1. Resets: what the bundle does not name goes back to its start value.
  for (const auto &prefix : m_reset_prefixes)
  {
    auto it = map.find(prefix + "reset");
    if (it == map.end() || !fires(it->second))
      continue;
    for (const auto &start : m_starts)
    {
      const Parameter &p = m_sections[start.where.section].params[start.where.param];
      if (!startsWith(p.address, prefix) || map.count(p.address))
        continue;
      // A getter-less list cannot be compared: always set.
      if (p.get && p.get() == start.value)
        continue;
      p.set(toAtoms(start.value));
    }
  }

  // 2. Settings.
  for (const auto &[address, value] : map)
  {
    auto it = m_by_address.find(address);
    if (it == m_by_address.end())
      continue;
    for (const auto &loc : it->second)
    {
      const Parameter &p = m_sections[loc.section].params[loc.param];
      if (p.type != ParamType::TRIGGER)
        p.set(value);
    }
  }

  // 3. Actions.
  for (const auto &[address, value] : map)
  {
    auto it = m_by_address.find(address);
    if (it == m_by_address.end())
      continue;
    for (const auto &loc : it->second)
    {
      const Parameter &p = m_sections[loc.section].params[loc.param];
      if (p.type == ParamType::TRIGGER)
        p.set(value);
    }
  }
}
