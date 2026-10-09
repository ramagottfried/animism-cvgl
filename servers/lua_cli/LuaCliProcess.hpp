// in servers/lua_cli/LuaCliProcess.hpp
#pragma once

#include "LuaShowRunner.h"
#include "MapOSC.hpp"
#include "SuperColliderManager.hpp"
#include "cvglUDPServer.hpp"
#include <memory>
#include <mutex>
#include <string>

// Windowless cue runner: config -> OSC/SuperCollider -> LuaShowRunner, with a stdin REPL.
// Mirrors cvgl_lua_MainProcess::init minus cameras, GL and the GUI.
class LuaCliProcess : public cvglUDPServer
{
public:
  ~LuaCliProcess();

  bool init(const std::string &projectRoot, const std::string &configPath);
  void repl();
  void stop();

  static void installSignalHandlers();
  static bool shutdownRequested();

  void receivedBundle(MapOSC &b) override;

private:
  void sendOSCBundle(MapOSC &bundle);
  bool handleCommand(const std::string &line);

  SuperColliderManager m_sc_manager;
  std::unique_ptr<LuaShowRunner> m_show_runner;
  std::mutex m_osc_lock;
  int m_scsynth_port = 0;
  bool m_stopped = false;
};
