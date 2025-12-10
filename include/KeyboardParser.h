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

private:
  // GLFW key code -> action config
  std::unordered_map<int, KeyAction> m_keyMap;

  // Convert Lua key identifier to GLFW key code
  static int luaKeyToGlfw(const std::string &key);
};
