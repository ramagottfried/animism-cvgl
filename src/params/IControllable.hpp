#pragma once

#include "io/MapOSC.hpp" // For OSCAtomVector
#include <functional>
#include <string>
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
