#include "midi/MidiParser.hpp"
#include "lua/LuaWrapper.hpp"
#include <iostream>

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

    // Check for "cc", "nrpn" and "rpn" sub-tables (same entry fields)
    struct ControlTable
    {
      const char *field;
      std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> *map;
    };
    for (const ControlTable &table :
         {ControlTable{"cc", &m_ccMap}, ControlTable{"nrpn", &m_nrpnMap},
          ControlTable{"rpn", &m_rpnMap}})
    {
      lua->getField(table.field);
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

            lua->getField("bits");
            if (lua->isNumber())
              ctrl.bits = lua->getInt();
            lua->pop(1);

            (*table.map)[channel][cc] = ctrl;
          }
          lua->pop(1); // Pop value, keep key
        }
      }
      lua->pop(1); // Pop sub-table
    }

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

  resolveBits();
  checkParamConflicts();

  std::cout << "MidiParser: Loaded Lua mapping from " << path << " - " << m_ccMap.size()
            << " channel(s), " << m_nrpnMap.size() << " with nrpn, " << m_rpnMap.size()
            << " with rpn" << std::endl;
}

bool MidiParser::checkParamConflicts()
{
  const char *red = "\033[1;31m";
  const char *off = "\033[0m";
  bool refused = false;
  auto check =
      [&](const char *kind,
          const std::unordered_map<int, std::unordered_map<int, MidiControlConfig>> &params,
          std::initializer_list<int> ccs)
  {
    for (const auto &[channel, entries] : params)
    {
      if (entries.empty())
        continue;
      auto chIt = m_ccMap.find(channel);
      if (chIt == m_ccMap.end())
        continue;
      for (int cc : ccs)
      {
        auto it = chIt->second.find(cc);
        if (it == chIt->second.end())
          continue;
        std::cerr << red << "MidiParser: channel " << channel << " declares " << kind
                  << " entries but also maps cc " << cc << " (" << it->second.name << "), which "
                  << kind << " uses; refusing the map" << off << std::endl;
        refused = true;
      }
    }
  };
  check("nrpn", m_nrpnMap, {6, 38, 98, 99});
  check("rpn", m_rpnMap, {6, 38, 100, 101});
  if (refused)
  {
    m_ccMap.clear();
    m_noteMap.clear();
    m_nrpnMap.clear();
    m_rpnMap.clear();
  }
  return refused;
}

void MidiParser::resolveBits()
{
  const char *red = "\033[1;31m";
  const char *off = "\033[0m";
  // NRPN / RPN: any parameter number may be 14-bit, so only the value of bits is checked
  for (auto *params : {&m_nrpnMap, &m_rpnMap})
  {
    const char *kind = params == &m_nrpnMap ? "nrpn" : "rpn";
    for (auto &[channel, entries] : *params)
      for (auto &[param, ctrl] : entries)
        if (ctrl.bits != 7 && ctrl.bits != 14)
        {
          std::cerr << red << "MidiParser: channel " << channel << " " << kind << " " << param
                    << " (" << ctrl.name << "): bits must be 7 or 14, got " << ctrl.bits
                    << "; using 7" << off << std::endl;
          ctrl.bits = 7;
        }
  }
  for (auto &[channel, ccs] : m_ccMap)
  {
    for (auto &[cc, ctrl] : ccs)
    {
      if (ctrl.bits == 7)
        continue;
      if (ctrl.bits != 14)
      {
        std::cerr << red << "MidiParser: channel " << channel << " cc " << cc << " (" << ctrl.name
                  << "): bits must be 7 or 14, got " << ctrl.bits << "; using 7" << off
                  << std::endl;
        ctrl.bits = 7;
      }
      else if (cc >= 32)
      {
        std::cerr << red << "MidiParser: channel " << channel << " cc " << cc << " (" << ctrl.name
                  << "): bits = 14 needs a CC below 32 (LSB is CC n+32); using 7" << off
                  << std::endl;
        ctrl.bits = 7;
      }
    }
    for (auto &[cc, ctrl] : ccs)
    {
      if (ctrl.bits == 14 && ccs.count(cc + 32))
      {
        std::cerr << red << "MidiParser: channel " << channel << " cc " << (cc + 32)
                  << " is the LSB of 14-bit cc " << cc << " (" << ctrl.name
                  << "); dropping its own entry" << off << std::endl;
      }
    }
    for (auto &[cc, ctrl] : std::unordered_map<int, MidiControlConfig>(ccs))
      if (ctrl.bits == 14)
        ccs.erase(cc + 32);
  }
}

std::optional<MidiParser::Result> MidiParser::parse(const std::vector<unsigned char> &bytes)
{
  Result out;
  MapOSC &result = out.event;

  if (bytes.size() < 3)
  {
    return out;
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

    auto chIt = m_ccMap.find(channel);
    const MidiControlConfig *ctrl = nullptr;

    // NRPN / RPN parameter select: tracked per channel, no event. A cc map entry on the select
    // CC keeps it a plain CC (a device using CC 99 as a fader).
    if (cc >= 98 && cc <= 101 && (chIt == m_ccMap.end() || !chIt->second.count(cc)))
    {
      ParamState &st = m_param[channel];
      if (cc == 99)
        st.nrpnMsb = value;
      else if (cc == 98)
        st.nrpnLsb = value;
      else if (cc == 101)
        st.rpnMsb = value;
      else
        st.rpnLsb = value;
      st.kind = cc >= 100 ? ParamState::Kind::Rpn : ParamState::Kind::Nrpn;
      st.dataMsb = 0;
      return std::nullopt;
    }

    // Data entry with an active (non-null) selection becomes an nrpn / rpn event
    auto stIt = m_param.find(channel);
    if ((cc == 6 || cc == 38) && stIt != m_param.end() &&
        stIt->second.kind != ParamState::Kind::None)
    {
      ParamState &st = stIt->second;
      bool isNrpn = st.kind == ParamState::Kind::Nrpn;
      int msb = isNrpn ? st.nrpnMsb : st.rpnMsb;
      int lsb = isNrpn ? st.nrpnLsb : st.rpnLsb;
      if (!(msb == 127 && lsb == 127)) // 127/127 is the null selection
      {
        int param = (msb << 7) | lsb;
        const auto &params = isNrpn ? m_nrpnMap : m_rpnMap;
        const MidiControlConfig *pctrl = nullptr;
        auto pchIt = params.find(channel);
        if (pchIt != params.end())
        {
          auto pIt = pchIt->second.find(param);
          if (pIt != pchIt->second.end())
            pctrl = &pIt->second;
        }
        bool wide = pctrl && pctrl->bits == 14;
        if (cc == 6 && wide)
        {
          st.dataMsb = value; // hold until the LSB, as for a 14-bit CC
          return std::nullopt;
        }
        if (cc == 38 && !wide)
          return std::nullopt; // 7-bit parameters are complete on CC 6
        if (wide)
        {
          value = (st.dataMsb << 7) | data2;
          normalized = value / 16383.0f;
        }

        result.addMessage("/midi/type", std::string(isNrpn ? "nrpn" : "rpn"));
        result.addMessage("/midi/channel", channel);
        result.addMessage(isNrpn ? "/midi/nrpn" : "/midi/rpn", param);
        result.addMessage("/midi/value", value);
        result.addMessage("/midi/normalized", normalized);
        if (pctrl)
        {
          if (!pctrl->name.empty())
            result.addMessage("/midi/name", pctrl->name);
          if (!pctrl->type.empty())
            result.addMessage("/midi/control_type", pctrl->type);
          if (pctrl->type == "button" && value > 0)
            out.action = pctrl->action;
        }
        return out;
      }
    }

    if (chIt != m_ccMap.end())
    {
      // MSB of a 14-bit control: hold it, emit nothing
      auto msbIt = chIt->second.find(cc);
      if (msbIt != chIt->second.end() && msbIt->second.bits == 14)
      {
        m_msb[channel * 128 + cc] = value;
        return std::nullopt;
      }
      // LSB of a 14-bit control: complete the pair, reported as CC n
      if (cc >= 32 && cc < 64)
      {
        auto pairIt = chIt->second.find(cc - 32);
        if (pairIt != chIt->second.end() && pairIt->second.bits == 14)
        {
          cc -= 32;
          auto held = m_msb.find(channel * 128 + cc);
          int msb = held != m_msb.end() ? held->second : 0;
          value = (msb << 7) | data2;
          normalized = value / 16383.0f;
          ctrl = &pairIt->second;
        }
      }
      if (!ctrl && msbIt != chIt->second.end())
        ctrl = &msbIt->second;
    }

    result.addMessage("/midi/type", std::string("cc"));
    result.addMessage("/midi/channel", channel);
    result.addMessage("/midi/cc", cc);
    result.addMessage("/midi/value", value);
    result.addMessage("/midi/normalized", normalized);

    if (ctrl)
    {
      if (!ctrl->name.empty())
        result.addMessage("/midi/name", ctrl->name);
      if (!ctrl->type.empty())
        result.addMessage("/midi/control_type", ctrl->type);
      // Buttons act on press only; faders/knobs have no action yet
      if (ctrl->type == "button" && value > 0)
        out.action = ctrl->action;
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

    auto chIt = m_noteMap.find(channel);
    if (chIt != m_noteMap.end())
    {
      auto noteIt = chIt->second.find(note);
      if (noteIt != chIt->second.end())
      {
        const auto &cfg = noteIt->second;
        if (!cfg.name.empty())
          result.addMessage("/midi/name", cfg.name);
        if (on)
          out.action = cfg.action;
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

  return out;
}
