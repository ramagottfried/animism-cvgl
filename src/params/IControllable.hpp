#pragma once

#include "osc/MapOSC.hpp" // For OSCAtomVector
#include <functional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

/**
 * What kind of control a parameter is. Decides the GUI widget; several kinds share one value
 * type (COLOR and FLOAT_ARRAY are both a list of floats).
 */
enum class ParamType
{
  FLOAT,
  INT,
  BOOLEAN,
  TRIGGER,
  STRING,
  COLOR,
  FLOAT_ARRAY
};

using ParamValue = std::variant<float, int, bool, std::string, std::vector<float>>;
using ParamSetter = std::function<void(const OSCAtomVector &)>;
using ParamGetter = std::function<ParamValue()>;

/**
 * One OSC-controllable parameter: its address, how to set it from an OSC message, and how to
 * read it back for the GUI.
 *
 * Build these with the `param::` functions in ParameterHelpers.hpp rather than by hand; they
 * keep `type`, `get` and `set` consistent with each other.
 */
struct Parameter
{
  std::string address;
  std::string description;
  ParamType type = ParamType::FLOAT;
  ParamSetter set;
  ParamGetter get; // empty: write-only, not shown in the GUI
  float min_val = 0.0f;
  float max_val = 1.0f;
  // STRING only: the values the GUI offers as a dropdown, asked on each draw; empty (or returning
  // nothing) = a text field. Only a GUI list: the setter still decides what is valid.
  std::function<std::vector<std::string>()> choices;
  // Whether the parameter does anything right now; empty = always. Only the GUI reads it, and greys
  // the widget out while it is false: a message to the address still reaches the setter.
  std::function<bool()> available;
};

/**
 * @class IControllable
 * @brief An interface for classes that can provide a list of their controllable parameters.
 */
class IControllable
{
public:
  virtual ~IControllable() = default;
  virtual std::vector<Parameter> getParameters() = 0;
};

/**
 * Every parameter in the app, collected once at startup. OSC dispatch, the GUI and the printed
 * API listing all read this one list.
 *
 * Parameters are grouped into sections. Several sections may share a `name`: the GUI shows them
 * under one header, which is how the active CV processor's parameters appear beside the shared
 * CV ones. Several parameters may share an address: a message to it reaches all of them, hidden
 * sections included, which is how one `/thresh` sets every processor's threshold.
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

  void add(std::string name, std::vector<Parameter> params, std::function<bool()> visible = {})
  {
    for (const auto &p : params)
    {
      m_handlers[p.address].push_back(p.set);
    }
    m_sections.push_back({std::move(name), std::move(params), std::move(visible)});
  }

  const std::vector<Section> &sections() const
  {
    return m_sections;
  }

  // The setters registered for an address, or nullptr when nothing claims it.
  const std::vector<ParamSetter> *handlers(const std::string &address) const
  {
    auto it = m_handlers.find(address);
    return it == m_handlers.end() ? nullptr : &it->second;
  }

private:
  std::vector<Section> m_sections;
  std::unordered_map<std::string, std::vector<ParamSetter>> m_handlers;
};
