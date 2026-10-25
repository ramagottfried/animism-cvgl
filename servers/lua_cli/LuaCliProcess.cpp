// in servers/lua_cli/LuaCliProcess.cpp

#include "LuaCliProcess.hpp"

#include "AppConfig.hpp"
#include "ConfigLoader.hpp"
#include "KeyboardParser.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace
{
std::atomic<bool> s_shutdown_requested{false};

void handleShutdownSignal(int)
{
  s_shutdown_requested.store(true, std::memory_order_relaxed);
}
} // namespace

LuaCliProcess::~LuaCliProcess()
{
  stop();
}

void LuaCliProcess::installSignalHandlers()
{
  // No SA_RESTART: a blocked getline must return so the loop can see the flag.
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_handler = handleShutdownSignal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
}

bool LuaCliProcess::shutdownRequested()
{
  return s_shutdown_requested.load(std::memory_order_relaxed);
}

bool LuaCliProcess::init(const std::string &projectRoot, const std::string &configPath)
{
  AppConfig appConfig;
  if (!ConfigLoader::load(configPath, projectRoot, appConfig))
    return false;

  m_scsynth_port = appConfig.scsynth_port;

  cvglUDPServer::init(appConfig.osc_receive_port, appConfig.osc_send_port, appConfig.osc_send_ip);
  cvglUDPServer::openSCSendSocket(appConfig.scsynth_ip, appConfig.scsynth_port);

  // setSCAddress must come first: /notify is addressed to scsynth, not the general destination.
  m_sc_manager.setUDP(this);
  m_sc_manager.setSCAddress(appConfig.scsynth_ip, appConfig.scsynth_port);
  m_sc_manager.setVoiceGroup(appConfig.sc_voice_group);
  m_sc_manager.init();
  // Clears the voice group before the default cue's init() can spawn into it.
  m_sc_manager.reset();

  std::vector<std::string> devices;
  for (const auto &[dev, path] : appConfig.midi_mappings)
    devices.push_back(dev);

  if (appConfig.clock_rate == 0)
  {
    std::cerr << "\033[1;33m[lua_cli] clock_rate is 0: no timer, so nothing ticks except "
                 "OSC/MIDI input\033[0m"
              << std::endl;
  }

  m_show_runner = std::make_unique<LuaShowRunner>(
      &m_sc_manager, appConfig.package_paths, appConfig.cue_directory, appConfig.cue_order_file,
      0, // the cue starts below, once the sender is wired
      appConfig.clock_rate, devices);

  for (const auto &[dev, path] : appConfig.midi_mappings)
  {
    std::cout << "Loading MIDI mapping for " << dev << " from " << path << std::endl;
    m_show_runner->loadMidiMap(dev, path);
  }
  // No loadKeyboardMap: there is no window to deliver key events.

  m_show_runner->setOSCSender([this](MapOSC &bundle) { this->sendOSCBundle(bundle); });

  if (appConfig.default_cue > 0)
  {
    MapOSC startCue;
    startCue.addMessage("/cue", appConfig.default_cue);
    m_show_runner->oscToLua(startCue);
  }

  cvglUDPServer::start();
  return true;
}

void LuaCliProcess::receivedBundle(MapOSC &b)
{
  std::unique_lock<std::mutex> lock(m_osc_lock);

  m_sc_manager.processInputBundle(b);

  // scsynth's /n_go and /n_end chatter is not for cues.
  if (!m_sc_manager.stripSCInternalMessages(b))
    return;

  m_show_runner->oscToLua(b);
}

void LuaCliProcess::sendOSCBundle(MapOSC &bundle)
{
  if (bundle.getMap().empty())
    return;

  if (m_scsynth_port > 0)
  {
    std::vector<char> scsynth_buffer;
    // processSCMessages removes the /sc/ messages from the bundle.
    if (m_sc_manager.processSCMessages(bundle, scsynth_buffer) > 0)
      cvglUDPServer::sendRawBufferToSC(scsynth_buffer.data(), scsynth_buffer.size());

    MapOSC sclang_bundle;
    bool has_sclang_msgs = false;
    for (const auto &[addr, val] : bundle.getMap())
    {
      if (addr.rfind("/sclang/", 0) == 0)
      {
        has_sclang_msgs = true;
        sclang_bundle[addr.substr(sizeof("/sclang") - 1)] = val;
      }
    }
    if (has_sclang_msgs)
    {
      sclang_bundle.setTimetag(bundle.getTimetag());
      cvglUDPServer::sendBundle(sclang_bundle);
    }
  }
  else
  {
    cvglUDPServer::sendBundle(bundle);
  }
}

static void goToCue(LuaShowRunner &runner, int cue)
{
  MapOSC b;
  b.addMessage("/cue", cue);
  runner.oscToLua(b);
}

// ".a g space": each name is a press then a release, as the window would deliver them. Names
// are keyboard_map.lua's; an uppercase letter adds shift.
static void pressKeys(LuaShowRunner &runner, const std::string &names)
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

static void printHelp()
{
  std::cout
      << "lua_cli commands (docs/lua-cli.md):\n"
         "  <int>          go to cue\n"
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
    m_show_runner->evalLua(line);
  return true;
}

void LuaCliProcess::repl()
{
  printHelp();
  std::string line;
  while (!shutdownRequested())
  {
    std::cout << "cue " << m_show_runner->currentCue() << "> " << std::flush;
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

  m_sc_manager.freeVoiceGroup();
  // From the listener socket, so scsynth matches it against the registration.
  m_sc_manager.registerForNotifications(false);
  cvglUDPServer::close();
  m_show_runner.reset();
}
