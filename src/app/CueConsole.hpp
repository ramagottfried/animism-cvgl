#pragma once

#include "io/MapOSC.hpp"

#include <functional>
#include <optional>
#include <string>
#include <thread>

class CueRunner;

namespace cue_app
{
// The cue console both apps run: lines read from an fd on a thread of its own (the programs pass
// stdin, and only when it is a terminal), each one a command (docs/lua-cli.md), an
// "/address args" OSC message or Lua. It never quits the app.
class CueConsole
{
public:
  // `receive` takes a "/address args" line's bundle, as the program's OSC receive path would
  // (LuaCoreProcess::receivedBundle / LuaCliProcess::receivedBundle).
  CueConsole(CueRunner &runner, std::function<void(MapOSC &)> receive);
  ~CueConsole();

  CueConsole(const CueConsole &) = delete;
  CueConsole &operator=(const CueConsole &) = delete;

  // Reads lines from `fd` on a thread of its own and runs them. Prints one line,
  // "console: h for help", then the prompt.
  void start(int fd);
  // Wakes the thread and joins it. Idempotent; a no-op if start() never ran.
  void stop();

private:
  void readLoop(int fd);
  void handleCommand(const std::string &raw);
  void printPrompt();

  CueRunner &m_runner;
  std::function<void(MapOSC &)> m_receive;
  std::thread m_thread;
  int m_wake_pipe[2] = {-1, -1};
};

// "/address args": int32 for an integer token, float for a number, string otherwise ("..." keeps
// spaces). nullopt and `error` set for a malformed line (an unterminated quote, an integer out of
// int32 range).
std::optional<MapOSC> parseOscLine(const std::string &line, std::string *error);
} // namespace cue_app
