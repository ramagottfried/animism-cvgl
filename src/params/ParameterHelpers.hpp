#pragma once

#include "params/IControllable.hpp"
#include "utils/Conversions.hpp"
#include <atomic>
#include <glm/glm.hpp>

/**
 * @file ParameterHelpers.hpp
 * @brief The `param::` functions: one call per parameter, named for its type.
 *
 *   param::Float("/canny/min", "Set Canny min threshold.", m_min_thresh, 0, 255);
 *   param::Bool("/invert", "Invert input.", m_invert);
 *   param::Int("/video/source", "...", [this] { return id(); }, [this](int v) { use(v); }, 0, 4);
 *
 * Each type takes either a variable (plain or std::atomic) that it reads and writes directly,
 * or a get/set pair when setting has to do more than assign. The variable is captured by
 * reference and must outlive the parameter.
 */
namespace param
{

namespace detail
{
template <typename T> T load(const T &v)
{
  return v;
}
template <typename T> T load(const std::atomic<T> &v)
{
  return v.load();
}
} // namespace detail

// --- Float ---

inline Parameter Float(std::string address, std::string description, std::function<float()> get,
                       std::function<void(float)> set, float min = 0.0f, float max = 1.0f)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::FLOAT;
  p.set = [set = std::move(set)](const OSCAtomVector &v) { set(v.getFloat()); };
  p.get = [get = std::move(get)]() -> ParamValue { return get(); };
  p.min_val = min;
  p.max_val = max;
  return p;
}

// V is float, double, or a std::atomic of either.
template <typename V>
Parameter Float(std::string address, std::string description, V &var, float min = 0.0f,
                float max = 1.0f)
{
  return Float(
      std::move(address), std::move(description),
      [&var] { return static_cast<float>(detail::load(var)); }, [&var](float x) { var = x; }, min,
      max);
}

// --- Int ---

inline Parameter Int(std::string address, std::string description, std::function<int()> get,
                     std::function<void(int)> set, float min = 0.0f, float max = 1.0f)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::INT;
  p.set = [set = std::move(set)](const OSCAtomVector &v) { set(v.getInt()); };
  p.get = [get = std::move(get)]() -> ParamValue { return get(); };
  p.min_val = min;
  p.max_val = max;
  return p;
}

// V is an integer type or a std::atomic of one.
template <typename V>
Parameter Int(std::string address, std::string description, V &var, float min = 0.0f,
              float max = 1.0f)
{
  return Int(
      std::move(address), std::move(description),
      [&var] { return static_cast<int>(detail::load(var)); }, [&var](int x) { var = x; }, min, max);
}

// --- Bool (any OSC number above 0 is true) ---

inline Parameter Bool(std::string address, std::string description, std::function<bool()> get,
                      std::function<void(bool)> set)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::BOOLEAN;
  p.set = [set = std::move(set)](const OSCAtomVector &v) { set(v.getFloat() > 0.0f); };
  // An empty getter leaves p.get empty: write-only, not in the panel or the settings dump.
  if (get)
    p.get = [get = std::move(get)]() -> ParamValue { return get(); };
  return p;
}

// V is bool, std::atomic<bool>, or a float used as a 0/1 flag (a shader uniform).
template <typename V> Parameter Bool(std::string address, std::string description, V &var)
{
  return Bool(
      std::move(address), std::move(description), [&var] { return detail::load(var) > 0; },
      [&var](bool x) { var = x; });
}

// --- String ---

inline Parameter String(std::string address, std::string description,
                        std::function<std::string()> get,
                        std::function<void(const std::string &)> set)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::STRING;
  p.set = [set = std::move(set)](const OSCAtomVector &v) { set(v.get<std::string>()); };
  p.get = [get = std::move(get)]() -> ParamValue { return get(); };
  return p;
}

inline Parameter Choice(std::string address, std::string description,
                        std::vector<std::string> choices, std::function<std::string()> get,
                        std::function<void(const std::string &)> set)
{
  Parameter p = String(std::move(address), std::move(description), std::move(get), std::move(set));
  if (!choices.empty())
    p.choices = [choices = std::move(choices)]() { return choices; };
  return p;
}

inline Parameter Choice(std::string address, std::string description,
                        std::function<std::vector<std::string>()> choices,
                        std::function<std::string()> get,
                        std::function<void(const std::string &)> set)
{
  Parameter p = String(std::move(address), std::move(description), std::move(get), std::move(set));
  p.choices = std::move(choices);
  return p;
}

// --- Color (r g b a, or whatever cvgl::getRGBA accepts) ---

inline Parameter Color(std::string address, std::string description, glm::vec4 &var)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::COLOR;
  p.set = [&var](const OSCAtomVector &v)
  {
    auto rgba = cvgl::getRGBA(const_cast<OSCAtomVector &>(v));
    if (rgba.size() == 4)
    {
      var = glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]);
    }
  };
  p.get = [&var]() -> ParamValue { return std::vector<float>{var.r, var.g, var.b, var.a}; };
  return p;
}

// --- FloatArray: several floats in one message, shown as a 2/3/4-slider row ---

// The setter receives the raw message so it can accept more than one arity.
inline Parameter FloatArray(std::string address, std::string description,
                            std::function<std::vector<float>()> get, ParamSetter set,
                            float min = 0.0f, float max = 1.0f)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::FLOAT_ARRAY;
  p.set = std::move(set);
  p.get = [get = std::move(get)]() -> ParamValue { return get(); };
  p.min_val = min;
  p.max_val = max;
  return p;
}

// --- Trigger: an action. Fires on a message with no arguments or a number above 0, so a
// button's release (0) does nothing. ---

inline Parameter Trigger(std::string address, std::string description, std::function<void()> fire)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = ParamType::TRIGGER;
  p.set = [fire = std::move(fire)](const OSCAtomVector &v)
  {
    if (v.size() == 0 || v.getFloat() > 0.0f)
    {
      fire();
    }
  };
  return p;
}

// --- Raw: write-only, any arguments (a point list, say). Not shown in the GUI. ---

inline Parameter Raw(std::string address, std::string description, ParamSetter set,
                     ParamType type = ParamType::FLOAT)
{
  Parameter p;
  p.address = std::move(address);
  p.description = std::move(description);
  p.type = type;
  p.set = std::move(set);
  return p;
}

} // namespace param
