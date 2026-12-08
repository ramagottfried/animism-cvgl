// in servers/lua_core/SettingsDump.hpp
#pragma once

#include "params/IControllable.hpp"

#include <string>
#include <unordered_map>
#include <vector>

// The current settings as a Lua block to paste into a cue's init (docs/settings-dump-plan.md).
// Pure functions: the app calls them from the main thread, where the parameter getters are safe.
namespace cue_app
{

struct SettingEntry
{
  std::string section;
  std::string address;
  ParamType type = ParamType::FLOAT;
  ParamValue value;
};

// Address -> value, as it stood when a cue's init settings had been applied.
using SettingsBaseline = std::unordered_map<std::string, ParamValue>;

// What the panel shows, in the panel's order (sections by name in first-appearance order,
// addresses sorted within each): visible sections only; parameters with no getter and triggers are
// left out; an address shared by several sections appears once, at the first visible one.
std::vector<SettingEntry> captureSettings(const ParameterRegistry &registry);

SettingsBaseline baselineOf(const std::vector<SettingEntry> &entries);

// One value as a Lua literal: shortest round-trip float, int, true/false, a quoted string,
// `{ a, b }` for a colour or array.
std::string formatSettingValue(const ParamValue &value);

// The `outputBundle:set({ ... })` text, a `-- <section>` line wherever the section changes. An
// entry whose value differs from `baseline` gets a trailing `-- was <old value>`; with a null
// baseline nothing is marked.
std::string formatSettingsBlock(const std::vector<SettingEntry> &entries,
                                const SettingsBaseline *baseline);

} // namespace cue_app
