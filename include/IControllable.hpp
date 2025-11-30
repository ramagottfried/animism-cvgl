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
struct Parameter {
    std::string address;
    std::string description;
    std::function<void(const OSCAtomVector&)> setter;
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