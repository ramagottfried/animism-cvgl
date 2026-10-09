#pragma once

#include <optional>
#include <string>
#include <unordered_map>

class LuaWrapper; // Forward declaration

struct KeyAction
{
  std::string action;              // "cue", "cue_next", "cue_prev", "reload_cue", etc.
  std::optional<int> intValue;     // For cue number
  std::optional<float> floatValue; // For other values
};

class KeyboardParser
{
public:
  // Load mapping from Lua file
  void loadFromLua(LuaWrapper *lua, const std::string &path);

  // Process a key press and return action if mapped
  // glfwKey is the GLFW key code
  std::optional<KeyAction> processKey(int glfwKey, int mods) const;

  // Check if any mappings are loaded
  bool hasMappings() const
  {
    return !m_keyMap.empty();
  }

  // A key named in the map is claimed for cue navigation and never reaches a
  // cue as an event -- it would otherwise fire at the cue it is busy replacing.
  bool isReserved(int glfwKey) const
  {
    return m_keyMap.count(glfwKey) > 0;
  }

  // "r=reload_cue, 1=cue 1, ..." -- printed once at load so a cue author can see
  // which keys are already spoken for rather than discovering it by silence.
  std::string describeMappings() const;

  // GLFW key code -> the same identifier keyboard_map.lua uses ("space", "r").
  // Empty for keys the mapping vocabulary has no name for.
  static std::string glfwKeyToName(int glfwKey);

  // keyboard_map.lua identifier ("space", "r", "A") -> GLFW key code, -1 if unknown.
  static int luaKeyToGlfw(const std::string &key);

private:
  // GLFW key code -> action config
  std::unordered_map<int, KeyAction> m_keyMap;
};
