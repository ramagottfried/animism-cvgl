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
    BOOL,
    TRIGGER
};

struct Parameter {
    std::string address;
    std::string description;
    std::function<void(const OSCAtomVector&)> setter;
    
    // UI Metadata
    ParamType type = ParamType::FLOAT;
    std::function<float()> getter_float; // For FLOAT/BOOL
    std::function<int()> getter_int;     // For INT
    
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