#include "MidiParser.h"
#include "LuaWrapper.h"
#include <iostream>

void MidiParser::loadConfig(const nlohmann::json &config)
{
  if (!config.contains("midi_map"))
  {
    return;
  }

  const auto &midiMap = config["midi_map"];

  for (auto &[channelStr, channelConfig] : midiMap.items())
  {
    int channel = std::stoi(channelStr);

    // Load CC mappings
    if (channelConfig.contains("cc"))
    {
      for (auto &[ccStr, ccConfig] : channelConfig["cc"].items())
      {
        int cc = std::stoi(ccStr);
        MidiControlConfig ctrl;
        ctrl.type = ccConfig.value("type", "");
        ctrl.name = ccConfig.value("name", "");
        ctrl.action = ccConfig.value("action", "");
        m_ccMap[channel][cc] = ctrl;
      }
    }

    // Load Note mappings
    if (channelConfig.contains("note"))
    {
      for (auto &[noteStr, noteConfig] : channelConfig["note"].items())
      {
        int note = std::stoi(noteStr);
        MidiNoteConfig cfg;
        cfg.name = noteConfig.value("name", "");
        cfg.action = noteConfig.value("action", "");
        m_noteMap[channel][note] = cfg;
      }
    }
  }

  std::cout << "MidiParser: Loaded " << m_ccMap.size() << " channel(s) of CC mappings, "
            << m_noteMap.size() << " channel(s) of note mappings" << std::endl;
}

void MidiParser::loadFromLua(LuaWrapper *lua, const std::string &path)
{
  if (lua->loadFile(path) != 0)
  {
    std::cerr << "MidiParser: Failed to load Lua file: " << path << std::endl;
    return;
  }

  if (!lua->isTable())
  {
    std::cerr << "MidiParser: Lua file must return a table: " << path << std::endl;
    lua->pop(1);
    return;
  }

  // Iterate channel table (keys are channel numbers)
  lua->pushNil();
  while (lua->next(-2))
  {
    // Key at -2 is channel number, value at -1 is channel config table
    if (!lua->isNumber(-2) || !lua->isTable(-1))
    {
      lua->pop(1);
      continue;
    }
    int channel = lua->getInt(-2);

    // Check for "cc" sub-table
    lua->getField("cc");
    if (lua->isTable())
    {
      lua->pushNil();
      while (lua->next(-2))
      {
        if (lua->isNumber(-2) && lua->isTable(-1))
        {
          int cc = lua->getInt(-2);
          MidiControlConfig ctrl;

          lua->getField("type");
          if (lua->isString())
            ctrl.type = lua->getString();
          lua->pop(1);

          lua->getField("name");
          if (lua->isString())
            ctrl.name = lua->getString();
          lua->pop(1);

          lua->getField("action");
          if (lua->isString())
            ctrl.action = lua->getString();
          lua->pop(1);

          m_ccMap[channel][cc] = ctrl;
        }
        lua->pop(1); // Pop value, keep key
      }
    }
    lua->pop(1); // Pop "cc" table

    // Check for "note" sub-table
    lua->getField("note");
    if (lua->isTable())
    {
      lua->pushNil();
      while (lua->next(-2))
      {
        if (lua->isNumber(-2) && lua->isTable(-1))
        {
          int note = lua->getInt(-2);
          MidiNoteConfig cfg;

          lua->getField("name");
          if (lua->isString())
            cfg.name = lua->getString();
          lua->pop(1);

          lua->getField("action");
          if (lua->isString())
            cfg.action = lua->getString();
          lua->pop(1);

          m_noteMap[channel][note] = cfg;
        }
        lua->pop(1); // Pop value, keep key
      }
    }
    lua->pop(1); // Pop "note" table

    lua->pop(1); // Pop channel config, keep key
  }
  lua->pop(1); // Pop the returned table

  std::cout << "MidiParser: Loaded Lua mapping from " << path << " - " << m_ccMap.size()
            << " channel(s)" << std::endl;
}

MapOSC MidiParser::parse(const std::vector<unsigned char> &bytes) const
{
  MapOSC result;

  if (bytes.size() < 3)
  {
    return result;
  }

  unsigned char status = bytes[0];
  unsigned char data1 = bytes[1];
  unsigned char data2 = bytes[2];

  // Store raw bytes
  std::vector<int> rawBytes;
  for (auto b : bytes)
    rawBytes.push_back(static_cast<int>(b));
  result.addMessage("/midi/raw", rawBytes);

  // CC message: 0xB0-0xBF
  if (status >= 0xB0 && status <= 0xBF)
  {
    int channel = (status - 0xB0) + 1;
    int cc = data1;
    int value = data2;
    float normalized = value / 127.0f;

    result.addMessage("/midi/type", std::string("cc"));
    result.addMessage("/midi/channel", channel);
    result.addMessage("/midi/cc", cc);
    result.addMessage("/midi/value", value);
    result.addMessage("/midi/normalized", normalized);

    // Check for mapping
    auto chIt = m_ccMap.find(channel);
    if (chIt != m_ccMap.end())
    {
      auto ccIt = chIt->second.find(cc);
      if (ccIt != chIt->second.end())
      {
        const auto &ctrl = ccIt->second;
        if (!ctrl.name.empty())
          result.addMessage("/midi/name", ctrl.name);
        if (!ctrl.type.empty())
          result.addMessage("/midi/control_type", ctrl.type);
      }
    }
  }
  // Note On: 0x90-0x9F
  else if (status >= 0x90 && status <= 0x9F)
  {
    int channel = (status - 0x90) + 1;
    int note = data1;
    int velocity = data2;
    float normalized = velocity / 127.0f;
    bool on = velocity > 0;

    result.addMessage("/midi/type", std::string("note"));
    result.addMessage("/midi/channel", channel);
    result.addMessage("/midi/note", note);
    result.addMessage("/midi/velocity", velocity);
    result.addMessage("/midi/normalized", normalized);
    result.addMessage("/midi/on", on ? 1 : 0);

    // Check for mapping
    auto chIt = m_noteMap.find(channel);
    if (chIt != m_noteMap.end())
    {
      auto noteIt = chIt->second.find(note);
      if (noteIt != chIt->second.end())
      {
        const auto &cfg = noteIt->second;
        if (!cfg.name.empty())
          result.addMessage("/midi/name", cfg.name);
      }
    }
  }
  // Note Off: 0x80-0x8F
  else if (status >= 0x80 && status <= 0x8F)
  {
    int channel = (status - 0x80) + 1;
    int note = data1;

    result.addMessage("/midi/type", std::string("note"));
    result.addMessage("/midi/channel", channel);
    result.addMessage("/midi/note", note);
    result.addMessage("/midi/velocity", 0);
    result.addMessage("/midi/normalized", 0.0f);
    result.addMessage("/midi/on", 0);

    // Check for mapping
    auto chIt = m_noteMap.find(channel);
    if (chIt != m_noteMap.end())
    {
      auto noteIt = chIt->second.find(note);
      if (noteIt != chIt->second.end())
      {
        const auto &cfg = noteIt->second;
        if (!cfg.name.empty())
          result.addMessage("/midi/name", cfg.name);
      }
    }
  }

  return result;
}

std::string MidiParser::getAction(const std::vector<unsigned char> &bytes) const
{
  if (bytes.size() < 3)
  {
    return "";
  }

  unsigned char status = bytes[0];
  unsigned char data1 = bytes[1];
  unsigned char data2 = bytes[2];

  // CC message
  if (status >= 0xB0 && status <= 0xBF)
  {
    int channel = (status - 0xB0) + 1;
    int cc = data1;
    int value = data2;

    auto chIt = m_ccMap.find(channel);
    if (chIt != m_ccMap.end())
    {
      auto ccIt = chIt->second.find(cc);
      if (ccIt != chIt->second.end())
      {
        const auto &ctrl = ccIt->second;
        // For buttons, only trigger on press (value > 0)
        if (ctrl.type == "button" && value > 0 && !ctrl.action.empty())
        {
          return ctrl.action;
        }
        // For faders/knobs, could trigger action with value substitution
        // Not implemented yet
      }
    }
  }
  // Note On
  else if (status >= 0x90 && status <= 0x9F)
  {
    int channel = (status - 0x90) + 1;
    int note = data1;
    int velocity = data2;

    if (velocity > 0)
    {
      auto chIt = m_noteMap.find(channel);
      if (chIt != m_noteMap.end())
      {
        auto noteIt = chIt->second.find(note);
        if (noteIt != chIt->second.end())
        {
          const auto &cfg = noteIt->second;
          if (!cfg.action.empty())
          {
            return cfg.action;
          }
        }
      }
    }
  }

  return "";
}
