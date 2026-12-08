// in servers/lua_cli/LuaCliProcess.hpp
#pragma once

#include "lua/CueRunner.hpp"
#include "app/AppStatus.hpp"
#include "io/MapOSC.hpp"
#include "sc/SuperColliderManager.hpp"
#include "io/UDPServer.hpp"
#include <memory>
#include <mutex>
#include <string>

// Windowless cue runner: config -> OSC/SuperCollider -> CueRunner, with a stdin REPL.
// Shares its startup and OSC routing with lua_core through CueAppSetup.hpp; it has no
// cameras, GL or GUI.
class LuaCliProcess
{
public:
  ~LuaCliProcess();

  bool init(const std::string &projectRoot, const std::string &configPath);
  void repl();
  void stop();

  static void installSignalHandlers();
  static bool shutdownRequested();

  void receivedBundle(MapOSC &b);

private:
  UDPServer m_udp;

  void sendOSCBundle(MapOSC &bundle);
  bool handleCommand(const std::string &line);

  SuperColliderManager m_sc_manager;
  // Before the runner: the runner's status callback points at it, so it goes second.
  std::unique_ptr<cue_app::AppStatus> m_status;
  std::unique_ptr<CueRunner> m_show_runner;
  bool m_stopped = false;
};
