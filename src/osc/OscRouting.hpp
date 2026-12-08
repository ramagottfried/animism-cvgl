#pragma once

#include "osc/MapOSC.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Routing of a cue's output bundle onto named destinations (docs/osc-routing-plan.md). Pure:
// no sockets, so it is testable on its own.
namespace osc_routing
{

struct Result
{
  // One bundle per destination, message addresses with the "/<name>" prefix stripped and the
  // source bundle's timetag. Never contains "scsynth".
  std::map<std::string, MapOSC> perDestination;

  // Addresses nothing will send: no prefix, an unknown prefix, or /sc/* with no scsynth
  // destination. Engine parameters (`handledLocally`) are not listed. Sorted.
  std::vector<std::string> unrouted;
};

// Moves every "/<name>/x" message, <name> a configured destination other than "scsynth", out of
// `bundle` and into the result as "/x". "/sc/*" stays in `bundle` for processSCMessages when
// scsynth is configured, and is unrouted when it is not. Everything else stays in `bundle`.
// `hasDestination(name)` says whether a name is configured.
inline Result routeCueOutput(MapOSC &bundle,
                             const std::function<bool(const std::string &)> &hasDestination,
                             const std::function<bool(const std::string &)> &handledLocally = {})
{
  Result r;
  const bool scsynth = hasDestination("scsynth");
  std::vector<std::string> moved;

  for (const auto &[addr, val] : bundle.getMap())
  {
    if (addr.size() > 1 && addr[0] == '/')
    {
      const size_t slash = addr.find('/', 1);
      if (slash != std::string::npos && slash + 1 < addr.size())
      {
        const std::string name = addr.substr(1, slash - 1);
        if (name == "sc")
        {
          if (!scsynth)
            r.unrouted.push_back(addr);
          continue;
        }
        if (name != "scsynth" && hasDestination(name))
        {
          // A map, not a vector: MapOSC has a copy constructor only, so a vector reallocation
          // would copy the bundles.
          auto [it, fresh] = r.perDestination.try_emplace(name);
          if (fresh)
            it->second.setTimetag(bundle.getTimetag());
          it->second[addr.substr(slash)] = val;
          moved.push_back(addr);
          continue;
        }
      }
    }
    if (!(handledLocally && handledLocally(addr)))
      r.unrouted.push_back(addr);
  }

  for (const auto &addr : moved)
    bundle.removeMessage(addr);
  std::sort(r.unrouted.begin(), r.unrouted.end());
  return r;
}

} // namespace osc_routing
