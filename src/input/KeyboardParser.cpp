#include "input/KeyboardParser.hpp"
#include "lua/LuaWrapper.hpp"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <iostream>
#include <vector>

void KeyboardParser::loadFromLua(LuaWrapper *lua, const std::string &path)
{
  if (!lua || path.empty())
    return;

  m_keyMap.clear();

  if (lua->loadFile(path) != 0)
  {
    std::cerr << "\033[1;33mKeyboardParser: Failed to load " << path << "\033[0m" << std::endl;
    return;
  }

  // Stack: [keyboard_map_table]
  if (!lua->isTable())
  {
    std::cerr << "KeyboardParser: File did not return a table" << std::endl;
    lua->pop(1);
    return;
  }

  // Iterate over the mapping table
  lua->pushNil(); // Start iteration
  while (lua->next(-2))
  {
    // Key at -2, value at -1

    // Get key identifier (could be number or string)
    int glfwKey = -1;
    if (lua->isNumber(-2))
    {
      // Number key like 1, 2, 3
      int keyNum = lua->getInt(-2);
      if (keyNum >= 0 && keyNum <= 9)
      {
        glfwKey = GLFW_KEY_0 + keyNum;
      }
    }
    else if (lua->isString(-2))
    {
      std::string keyStr = lua->getString(-2);
      glfwKey = luaKeyToGlfw(keyStr);
    }

    if (glfwKey != -1 && lua->isTable(-1))
    {
      KeyAction action;

      lua->getField("action");
      if (lua->isString())
      {
        action.action = lua->getString();
      }
      lua->pop(1);

      lua->getField("value");
      if (lua->isNumber())
      {
        action.intValue = lua->getInt();
      }
      lua->pop(1);

      m_keyMap[glfwKey] = action;
    }

    lua->pop(1); // Pop value, keep key for next iteration
  }

  lua->pop(1); // Pop the mapping table

  std::cout << "KeyboardParser: Loaded " << m_keyMap.size() << " key mappings from " << path
            << std::endl;
}

std::optional<KeyAction> KeyboardParser::processKey(int glfwKey, int mods) const
{
  auto it = m_keyMap.find(glfwKey);
  if (it != m_keyMap.end())
  {
    return it->second;
  }
  return std::nullopt;
}

std::string KeyboardParser::describeMappings() const
{
  // Sorted by key code so the printed order is stable across runs -- the map is
  // unordered, and a list that reshuffles every boot is hard to read against.
  std::vector<int> keys;
  keys.reserve(m_keyMap.size());
  for (const auto &[glfwKey, action] : m_keyMap)
    keys.push_back(glfwKey);
  std::sort(keys.begin(), keys.end());

  std::string out;
  for (int glfwKey : keys)
  {
    const KeyAction &act = m_keyMap.at(glfwKey);
    if (!out.empty())
      out += ", ";

    std::string name = glfwKeyToName(glfwKey);
    out += name.empty() ? ("key" + std::to_string(glfwKey)) : name;
    out += "=";
    out += act.action.empty() ? "(no action)" : act.action;
    if (act.intValue.has_value())
      out += " " + std::to_string(act.intValue.value());
  }
  return out;
}

std::string KeyboardParser::glfwKeyToName(int glfwKey)
{
  switch (glfwKey)
  {
  case GLFW_KEY_SPACE:
    return "space";
  case GLFW_KEY_ENTER:
    return "enter";
  case GLFW_KEY_ESCAPE:
    return "escape";
  case GLFW_KEY_TAB:
    return "tab";
  case GLFW_KEY_BACKSPACE:
    return "backspace";
  case GLFW_KEY_LEFT:
    return "left";
  case GLFW_KEY_RIGHT:
    return "right";
  case GLFW_KEY_UP:
    return "up";
  case GLFW_KEY_DOWN:
    return "down";
  case GLFW_KEY_EQUAL:
    return "=";
  case GLFW_KEY_MINUS:
    return "-";
  case GLFW_KEY_LEFT_BRACKET:
    return "[";
  case GLFW_KEY_RIGHT_BRACKET:
    return "]";
  default:
    break;
  }

  if (glfwKey >= GLFW_KEY_A && glfwKey <= GLFW_KEY_Z)
    return std::string(1, static_cast<char>('a' + (glfwKey - GLFW_KEY_A)));
  if (glfwKey >= GLFW_KEY_0 && glfwKey <= GLFW_KEY_9)
    return std::string(1, static_cast<char>('0' + (glfwKey - GLFW_KEY_0)));

  return "";
}

int KeyboardParser::luaKeyToGlfw(const std::string &key)
{
  // Handle special keys
  if (key == "space")
    return GLFW_KEY_SPACE;
  if (key == "enter" || key == "return")
    return GLFW_KEY_ENTER;
  if (key == "escape" || key == "esc")
    return GLFW_KEY_ESCAPE;
  if (key == "tab")
    return GLFW_KEY_TAB;
  if (key == "backspace")
    return GLFW_KEY_BACKSPACE;
  if (key == "left")
    return GLFW_KEY_LEFT;
  if (key == "right")
    return GLFW_KEY_RIGHT;
  if (key == "up")
    return GLFW_KEY_UP;
  if (key == "down")
    return GLFW_KEY_DOWN;

  // Handle special characters
  if (key == "=" || key == "+")
    return GLFW_KEY_EQUAL;
  if (key == "-" || key == "_")
    return GLFW_KEY_MINUS;
  if (key == "[")
    return GLFW_KEY_LEFT_BRACKET;
  if (key == "]")
    return GLFW_KEY_RIGHT_BRACKET;

  // Single character keys (a-z, 0-9)
  if (key.length() == 1)
  {
    char c = key[0];
    if (c >= 'a' && c <= 'z')
    {
      return GLFW_KEY_A + (c - 'a');
    }
    if (c >= 'A' && c <= 'Z')
    {
      return GLFW_KEY_A + (c - 'A');
    }
    if (c >= '0' && c <= '9')
    {
      return GLFW_KEY_0 + (c - '0');
    }
  }

  return -1; // Unknown key
}
