#pragma once

#include "params/ParameterRegistry.hpp"

#include <map>
#include <string>
#include <vector>

// The project's osc_types.lua (docs/osc-completion-plan.md): every registered OSC address as a
// LuaLS alias, so a cue editor completes `output:add("/`. Pure function, called from the main
// thread once the registry is complete.
namespace cue_app
{

// Every parameter in every section (visible or not, write-only and triggers included), an address
// shared by several sections once, sorted by address. Each line carries the type word, the range
// for float/int, and the description with newlines folded to spaces.
std::string formatOscAutocomplete(const ParameterRegistry &registry);

// The `info` table of lib.gl's types_code (docs/gl-patch-completion-plan.md) as Lua constructor
// text: for each of `addresses` the registry holds, its type word, range, description, start value
// (left out when it had no getter) and, for a string with a dropdown, its choices; then the image
// source names and the user operations' descriptions.
std::string formatGlTypesInfo(const ParameterRegistry &registry,
                              const std::vector<std::string> &addresses,
                              const std::vector<std::string> &sources,
                              const std::map<std::string, std::string> &descriptions);

} // namespace cue_app
