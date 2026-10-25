#pragma once

#include "MapOSC.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class LuaWrapper; // Forward declaration

struct MidiControlConfig
{
  std::string type;   // "fader", "knob", "button"
  std::string name;   // "fader_1", "cue_next"
  std::string action; // Optional OSC action: "/cue +1"
  int bits = 7;       // 7, or 14 (MSB on CC n, LSB on CC n+32; n must be 0..31)
};

struct MidiNoteConfig
{
  std::string name;   // "pad_1"
  std::string action; // Optional OSC action
};

class MidiParser
{
public:
  // Load mapping from Lua file
  // Uses provided LuaWrapper to load and parse the file
  void loadFromLua(LuaWrapper *lua, const std::string &path);

  struct Result
  {
    MapOSC event;       // /midi/* addresses
    std::string action; // Action triggered by this message ("" if none)
  };

  // Parse raw MIDI bytes. Stateful: the MSB of a 14-bit CC is held until its LSB arrives.
  // Returns nullopt when the message produces no event (an MSB awaiting its LSB).
  std::optional<Result> parse(const std::vector<unsigned char> &bytes);

private:
  // Channel -> CC -> Config
  std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> m_ccMap;

  // Channel -> Note -> Config
  std::unordered_map<int, std::unordered_map<int, MidiNoteConfig>> m_noteMap;

  // Last MSB per 14-bit control, keyed by channel * 128 + cc
  std::unordered_map<int, int> m_msb;

  // Validate bits = 14 pairings after loading
  void resolveBits();
};
