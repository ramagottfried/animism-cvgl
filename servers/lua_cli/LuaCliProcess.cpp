
#include "LuaCliProcess.hpp"

#include "app/ConfigLoader.hpp"
#include "app/CueAppSetup.hpp"
#include "app/CueConsole.hpp"
#include "app/ShutdownSignal.hpp"
#include "utils/AppConfig.hpp"

#include <chrono>
#include <iostream>
#include <thread>
#include <unistd.h>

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

  if (isatty(STDIN_FILENO))
  {
    m_console = std::make_unique<cue_app::CueConsole>(*m_show_runner,
                                                      [this](MapOSC &b) { receivedBundle(b); });
    m_console->start(STDIN_FILENO);
  }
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

void LuaCliProcess::run()
{
  while (!cue_app::shutdownRequested())
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  std::cout << std::endl;
}

void LuaCliProcess::stop()
{
  if (m_stopped || !m_show_runner)
    return;
  m_stopped = true;

  // First: a console command must not spawn a voice after the app's voices are freed.
  if (m_console)
    m_console->stop();
  cue_app::disconnect(m_sc_manager, *m_status);
  m_udp.close();
  m_console.reset();
  m_show_runner.reset();
}
