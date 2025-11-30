#pragma once

#include "MapOSC.hpp"
#include <string>
#include <functional>

struct ParameterDef {
    std::string address;
    std::string description;
    std::function<std::function<void(const OSCAtomVector&)>(void*)> setter_factory;
};