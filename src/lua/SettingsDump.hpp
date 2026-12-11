#pragma once

#include "params/ParameterRegistry.hpp"

#include <functional>
#include <optional>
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

// Address -> value.
using SettingValues = std::unordered_map<std::string, ParamValue>;

// What the panel shows, in the panel's order (sections by name in first-appearance order,
// addresses sorted within each): visible sections only; parameters with no getter and triggers are
// left out; an address shared by several sections appears once, at the first visible one.
std::vector<SettingEntry> captureSettings(const ParameterRegistry &registry);

SettingValues valuesOf(const std::vector<SettingEntry> &entries);

// One value as a Lua literal: shortest round-trip float, int, true/false, a quoted string,
// `{ a, b }` for a colour or array.
std::string formatSettingValue(const ParamValue &value);

// The `output:set({ ... })` text, a `-- <section>` line wherever the section changes. An
// entry whose value differs from `baseline` gets a trailing `-- was <old value>`; with a null
// baseline nothing is marked.
std::string formatSettingsBlock(const std::vector<SettingEntry> &entries,
                                const SettingValues *baseline);

// A Lua table constructor, `{ ["<address>"] = <value>, ... }`, addresses sorted.
std::string formatLuaTable(const SettingValues &values);

// A lib.gl patch for the /gl/ settings (lib.gl's patch_code): its code, and the changed addresses
// it does not set.
struct PatchCode
{
  std::string text;
  std::vector<std::string> left;
};

// Writes the patch for the /gl/ settings `now`, given their start values and (null: none) the
// values the changes are marked against. nullopt: it could not be asked.
using PatchWriter = std::function<std::optional<PatchCode>(
    const SettingValues &now, const SettingValues &start, const SettingValues *was)>;

// What a cue has to send: an `output:set` block of the settings no cue start resets and of those
// it does reset (/gl/, /cv/) the ones that differ from their start value or from `baseline`,
// minus the /gl/ ones the patch sets; then the patch. Either part is left out when empty.
std::string formatCueSettings(const ParameterRegistry &registry, const SettingValues *baseline,
                              const PatchWriter &writePatch);

} // namespace cue_app
