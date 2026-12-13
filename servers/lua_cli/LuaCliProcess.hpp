#pragma once

#include "app/AppStatus.hpp"
#include "app/CueConsole.hpp"
#include "io/MapOSC.hpp"
#include "io/UDPServer.hpp"
#include "lua/CueRunner.hpp"
#include "sc/SuperColliderManager.hpp"
#include <memory>
#include <mutex>
#include <string>

// Windowless cue runner: config -> OSC/SuperCollider -> CueRunner, with the cue console on stdin
// when it is a terminal.
// Shares its startup and OSC routing with lua_core through CueAppSetup.hpp; it has no
// cameras, GL or GUI.
class LuaCliProcess
{
public:
  ~LuaCliProcess();

  bool init(const std::string &projectRoot, const std::string &configPath);
  // Waits for Ctrl-C / SIGTERM; the console (if any) runs on its own thread.
  void run();
  void stop();

  void receivedBundle(MapOSC &b);

private:
  UDPServer m_udp;

  void sendOSCBundle(MapOSC &bundle);

  SuperColliderManager m_sc_manager;
  // Before the runner: the runner's status callback points at it, so it goes second.
  std::unique_ptr<cue_app::AppStatus> m_status;
  std::unique_ptr<CueRunner> m_show_runner;
  // After the runner it reads: on destruction it goes first.
  std::unique_ptr<cue_app::CueConsole> m_console;
  bool m_stopped = false;
};
