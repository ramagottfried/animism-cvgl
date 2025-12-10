#pragma once

#include "MapOSC.hpp"
#include "json.hpp"
#include <string>
#include <unordered_map>
#include <vector>

class LuaWrapper; // Forward declaration

struct MidiControlConfig
{
  std::string type;   // "fader", "knob", "button"
  std::string name;   // "fader_1", "cue_next"
  std::string action; // Optional OSC action: "/cue +1"
};

struct MidiNoteConfig
{
  std::string name;   // "pad_1"
  std::string action; // Optional OSC action
};

class MidiParser
{
public:
  // Load mapping from JSON object (legacy)
  void loadConfig(const nlohmann::json &config);

  // Load mapping from Lua file
  // Uses provided LuaWrapper to load and parse the file
  void loadFromLua(LuaWrapper *lua, const std::string &path);

  // Parse raw MIDI bytes into a MapOSC bundle
  // Returns bundle with /midi/* addresses
  MapOSC parse(const std::vector<unsigned char> &bytes) const;

  // Get any action triggered by this MIDI message
  // Returns empty string if no action
  std::string getAction(const std::vector<unsigned char> &bytes) const;

private:
  // Channel -> CC -> Config
  std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> m_ccMap;

  // Channel -> Note -> Config
  std::unordered_map<int, std::unordered_map<int, MidiNoteConfig>> m_noteMap;
};
