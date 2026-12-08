// in servers/lua_core/OscTypes.hpp
#pragma once

#include "params/IControllable.hpp"

#include <string>

// The project's osc_types.lua (docs/osc-completion-plan.md): every registered OSC address as a
// LuaLS alias, so a cue editor completes `output:add("/`. Pure function, called from the main
// thread once the registry is complete.
namespace cue_app
{

// Every parameter in every section (visible or not, write-only and triggers included), an address
// shared by several sections once, sorted by address. Each line carries the type word, the range
// for float/int, and the description with newlines folded to spaces.
std::string formatOscTypes(const ParameterRegistry &registry);

} // namespace cue_app
