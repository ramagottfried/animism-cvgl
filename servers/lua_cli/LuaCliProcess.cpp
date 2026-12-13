
#include "LuaCliProcess.hpp"

#include "utils/AppConfig.hpp"
#include "app/ConfigLoader.hpp"
#include "app/CueAppSetup.hpp"
#include "app/ShutdownSignal.hpp"
#include "io/KeyboardParser.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

LuaCliProcess::~LuaCliProcess()
{
  stop();
}

bool LuaCliProcess::init(const std::string &projectRoot, const std::string &configPath)
{
  AppConfig appConfig;
  if (!ConfigLoader::load(configPath, projectRoot, appConfig))
    return false;

  cue_app::openSockets(m_udp, appConfig);
  cue_app::connectSuperCollider(m_sc_manager, m_udp, appConfig);
  m_status = cue_app::newAppStatus(m_udp, appConfig, projectRoot);

  if (appConfig.clock_rate == 0)
  {
    std::cerr << "\033[1;33m[lua_cli] clock_rate is 0: no timer, so nothing ticks except "
                 "OSC/MIDI input\033[0m"
              << std::endl;
  }

  m_show_runner = cue_app::newCueRunner(
      m_sc_manager, appConfig, projectRoot, [this](MapOSC &bundle) { this->sendOSCBundle(bundle); },
      cue_app::KeyboardMap::Skip);
  cue_app::connectAppStatus(*m_status, *m_show_runner, appConfig);
  cue_app::startDefaultCue(*m_show_runner, appConfig);

  m_udp.setReceiveCallback([this](MapOSC &b) { receivedBundle(b); });
  m_udp.start();
  m_status->start();
  return true;
}

void LuaCliProcess::receivedBundle(MapOSC &b)
{
  m_sc_manager.processInputBundle(b);

  // scsynth's /n_go and /n_end chatter is not for cues.
  if (!m_sc_manager.stripSCInternalMessages(b))
    return;

  // /anim/* is for the app itself (docs/app-status-protocol.md), never for a cue.
  if (!cue_app::handleAnimMessages(b, *m_status))
    return;

  m_show_runner->oscToLua(b);
}

// lua_cli has no scene, CV or video, so cue output addressed to them is dropped without the
// "no destination" warning lua_core would give an unknown address.
static bool isEngineAddress(const std::string &addr)
{
  for (const char *prefix : {"/gl/", "/cv/", "/video/"})
    if (addr.rfind(prefix, 0) == 0)
      return true;
  return false;
}

void LuaCliProcess::sendOSCBundle(MapOSC &bundle)
{
  cue_app::sendCueOutput(m_sc_manager, m_udp, bundle, isEngineAddress);
}

static void goToCue(CueRunner &runner, int cue)
{
  MapOSC b;
  b.addMessage("/cue", cue);
  runner.oscToLua(b);
}

static void goToCueNamed(CueRunner &runner, const std::string &name)
{
  MapOSC b;
  b.addMessage("/cue", name);
  runner.oscToLua(b);
}

// "c <name>": the rest of the line is one token of name characters. "c = 5", `c "x"` and a bare
// "c" are Lua.
static bool isCueNameCommand(const std::string &line)
{
  if (line.size() < 3 || line[0] != 'c' || (line[1] != ' ' && line[1] != '\t'))
    return false;
  const auto start = line.find_first_not_of(" \t", 1);
  if (start == std::string::npos)
    return false;
  for (size_t i = start; i < line.size(); ++i)
  {
    const unsigned char ch = line[i];
    if (!std::isalnum(ch) && ch != '_' && ch != '.' && ch != '/' && ch != '-')
      return false;
  }
  return true;
}

// ".a g space": each name is a press then a release, as the window would deliver them. Names
// are keyboard_map.lua's; an uppercase letter adds shift.
static void pressKeys(CueRunner &runner, const std::string &names)
{
  std::istringstream in(names);
  std::string name;
  while (in >> name)
  {
    const int key = KeyboardParser::luaKeyToGlfw(name);
    if (key < 0)
    {
      std::cerr << "unknown key: " << name << std::endl;
      continue;
    }
    if (runner.isReservedKey(key))
    {
      std::cerr << "key reserved for cue nav: " << name << std::endl;
      continue;
    }
    const int mods = (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') ? GLFW_MOD_SHIFT : 0;
    runner.keyToLua(key, GLFW_PRESS, mods);
    runner.keyToLua(key, GLFW_RELEASE, mods);
  }
}

// A bare "g" is Lua -- an unset global, so it prints nil and nothing else -- when the
// user almost always meant ".g". True for one word that is a key name, not reserved for
// cue nav, and not a Lua global (a cue that sets a global `g` gets no hint).
static bool looksLikeKeyPress(CueRunner &runner, const std::string &line)
{
  if (line.empty() || std::isdigit(static_cast<unsigned char>(line[0])))
    return false;
  for (const char c : line)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
      return false;
  const int key = KeyboardParser::luaKeyToGlfw(line);
  return key >= 0 && !runner.isReservedKey(key) && runner.globalIsNil(line);
}

static void printHelp()
{
  std::cout
      << "lua_cli commands (docs/lua-cli.md):\n"
         "  <int>          go to cue\n"
         "  c <name>       go to a cue by name, listed or not: c test-speakers, c dev/foo\n"
         "  n / p          next / previous cue\n"
         "  r              reload the current cue\n"
         "  .<key> ...     press keys for the cue: .a  .g space  .A (shift)\n"
         "  h              this help\n"
         "  q, Ctrl-D      quit\n"
         "  anything else  Lua, with `output` and `state` set: 1+2, sc_lib.spawn(output, {...})"
      << std::endl;
}

// Returns false to quit.
bool LuaCliProcess::handleCommand(const std::string &raw)
{
  std::string line = raw;
  const auto b = line.find_first_not_of(" \t\r");
  if (b == std::string::npos)
    return true;
  line = line.substr(b, line.find_last_not_of(" \t\r") - b + 1);

  if (line == "q")
    return false;
  if (line == "h")
    printHelp();
  else if (line == "n")
    goToCue(*m_show_runner, m_show_runner->currentCue() + 1);
  else if (line == "p")
    goToCue(*m_show_runner, std::max(1, m_show_runner->currentCue() - 1));
  else if (line == "r")
    m_show_runner->reloadCue();
  else if (isCueNameCommand(line))
    goToCueNamed(*m_show_runner, line.substr(line.find_first_not_of(" \t", 1)));
  else if (line[0] == '.')
    pressKeys(*m_show_runner, line.substr(1));
  else if (line.find_first_not_of("0123456789") == std::string::npos)
  {
    try
    {
      goToCue(*m_show_runner, std::stoi(line));
    }
    catch (const std::out_of_range &)
    {
      std::cerr << "no such cue: " << line << std::endl;
    }
  }
  else
  {
    m_show_runner->evalLua(line);
    if (looksLikeKeyPress(*m_show_runner, line))
      std::cerr << "(to press the key: ." << line << ")" << std::endl;
  }
  return true;
}

void LuaCliProcess::repl()
{
  printHelp();
  std::string line;
  while (!cue_app::shutdownRequested())
  {
    const int cue = m_show_runner->currentCue();
    const std::string name = m_show_runner->currentCueName();
    std::cout << "cue " << (cue > 0 || name.empty() ? std::to_string(cue) : name) << "> "
              << std::flush;
    if (!std::getline(std::cin, line))
      break; // EOF, or a signal interrupted the read
    if (!handleCommand(line))
      break;
  }
  std::cout << std::endl;
}

void LuaCliProcess::stop()
{
  if (m_stopped || !m_show_runner)
    return;
  m_stopped = true;

  cue_app::disconnect(m_sc_manager, *m_status);
  m_udp.close();
  m_show_runner.reset();
}
