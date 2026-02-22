#pragma once

#include "MapOSC.hpp" // For OSCAtomVector
#include <string>
#include <vector>
#include <functional>

/**
 * @struct Parameter
 * @brief Describes a single, OSC-controllable parameter, linking its
 * address, a description, and the function to set its value.
 */
enum class ParamType {
    FLOAT,
    INT,
    BOOLEAN,
    TRIGGER,
    STRING,
    COLOR,
    FLOAT_ARRAY
};

struct Parameter {
    std::string address;
    std::string description;
    std::function<void(const OSCAtomVector&)> setter;
    
    // UI Metadata
    ParamType type = ParamType::FLOAT;
    std::function<float()> getter_float; // For FLOAT/BOOL
    std::function<int()> getter_int;     // For INT
    std::function<std::string()> getter_string; // For STRING
    std::function<std::vector<float>()> getter_float_array; // For COLOR and FLOAT_ARRAY
    
    float min_val = 0.0f;
    float max_val = 1.0f;

    Parameter() = default;

    // Legacy/Numerics Constructor
    Parameter(std::string a, std::string d, std::function<void(const OSCAtomVector&)> s,
              ParamType t = ParamType::FLOAT,
              std::function<float()> gf = nullptr,
              std::function<int()> gi = nullptr,
              float min = 0.0f,
              float max = 1.0f)
        : address(a), description(d), setter(s), type(t), getter_float(gf), getter_int(gi), min_val(min), max_val(max) {}

    // String Constructor
    Parameter(std::string a, std::string d, std::function<void(const OSCAtomVector&)> s,
              ParamType t,
              std::function<float()> gf,
              std::function<std::string()> gs)
        : address(a), description(d), setter(s), type(t), getter_float(gf), getter_string(gs) {}
};

/**
 * @struct ShaderParameterDef
 * @brief Describes the blueprint of an OSC-controllable parameter for a shader, using factories instead of live getters.
 */
struct ShaderParameterDef {
    std::string address;
    std::string description;
    std::function<std::function<void(const OSCAtomVector&)>(void*)> setter_factory;

    // UI Metadata
    ParamType type = ParamType::FLOAT;
    std::function<std::function<float()>(void*)> getter_float_factory = nullptr;
    std::function<std::function<std::vector<float>()>(void*)> getter_float_array_factory = nullptr;

    float min_val = 0.0f;
    float max_val = 1.0f;
};

/**
 * @class IControllable
 * @brief An interface for classes that can provide a list of their controllable parameters.
 */
class IControllable {
public:
    virtual ~IControllable() = default;
    virtual std::vector<Parameter> getParameters() = 0;
};