#pragma once

#include "osc/MapOSC.hpp"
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

  // Parse raw MIDI bytes. Stateful: the MSB of a 14-bit CC (or 14-bit NRPN/RPN data entry) is held
  // until its LSB arrives, and NRPN/RPN parameter selects (CC 99/98, 101/100) are tracked per
  // channel. Returns nullopt when the message produces no event (an MSB awaiting its LSB, a
  // parameter select).
  std::optional<Result> parse(const std::vector<unsigned char> &bytes);

private:
  // Channel -> CC -> Config
  std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> m_ccMap;

  // Channel -> Note -> Config
  std::unordered_map<int, std::unordered_map<int, MidiNoteConfig>> m_noteMap;

  // Channel -> NRPN / RPN parameter number (MSB << 7 | LSB) -> Config
  std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> m_nrpnMap;
  std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> m_rpnMap;

  // Per-channel NRPN/RPN selection. NRPN and RPN share data entry (CC 6 / 38), so the most
  // recently selected kind is the active one; 127/127 selects nothing.
  struct ParamState
  {
    enum class Kind
    {
      None,
      Nrpn,
      Rpn
    };
    Kind kind = Kind::None;
    int nrpnMsb = 0, nrpnLsb = 0;
    int rpnMsb = 0, rpnLsb = 0;
    int dataMsb = 0; // Data Entry MSB (CC 6) held for a 14-bit parameter
  };
  std::unordered_map<int, ParamState> m_param;

  // Last MSB per 14-bit control, keyed by channel * 128 + cc
  std::unordered_map<int, int> m_msb;

  // Validate bits = 14 pairings after loading
  void resolveBits();

  // Refuse the whole map if an nrpn/rpn entry shares a CC with a cc entry; returns true if refused
  bool checkParamConflicts();
};
