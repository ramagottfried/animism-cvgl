#pragma once

#include "io/MapOSC.hpp"
#include "params/IControllable.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * Every parameter in the app, collected once at startup. OSC dispatch, the GUI and the printed
 * API listing all read this one list.
 *
 * Parameters are grouped into sections. Several sections may share a `name`: the GUI shows them
 * under one header, which is how the running CV processors' parameters appear beside the shared
 * CV ones. Several parameters may share an address: a message to it reaches all of them, hidden
 * sections included.
 */
class ParameterRegistry
{
public:
  struct Section
  {
    std::string name;
    std::vector<Parameter> params;
    std::function<bool()> visible; // empty: always shown
  };

  void add(std::string name, std::vector<Parameter> params, std::function<bool()> visible = {});

  const std::vector<Section> &sections() const
  {
    return m_sections;
  }

  // Whether some parameter claims the address.
  bool has(const std::string &address) const
  {
    return m_by_address.count(address) != 0;
  }

  // Adds `<prefix>reset` (a trigger) to a section of that name, e.g. prefix "/gl/". Its own
  // function does nothing: apply() restores the prefix's settings, because it needs the bundle.
  void addReset(std::string section, const std::string &prefix);

  // Stores every parameter's value as it is now: the start values a reset returns to. Call once,
  // after everything is registered.
  void rememberStartValues();

  // The value the address had when rememberStartValues ran (the first parameter registered for
  // it); null if it had none.
  const ParamValue *startValue(const std::string &address) const;

  // True if an addReset prefix covers the address: a cue's start returns it to its start value.
  bool isReset(const std::string &address) const;

  // Applies a bundle: first the resets it carries, then its settings, then its actions (the
  // triggers), so an action sees the settings sent with it.
  void apply(const MapOSC &bundle);

private:
  struct Location
  {
    size_t section;
    size_t param;
  };
  struct Start
  {
    Location where;
    ParamValue value;
  };

  std::vector<Section> m_sections;
  std::unordered_map<std::string, std::vector<Location>> m_by_address;
  std::vector<std::string> m_reset_prefixes;
  std::vector<Start> m_starts;
};
