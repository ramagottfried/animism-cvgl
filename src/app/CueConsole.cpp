#include "app/CueConsole.hpp"

#include "io/KeyboardParser.hpp"
#include "lua/CueRunner.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/select.h>
#include <unistd.h>
#include <vector>

namespace cue_app
{
namespace
{
void goToCue(CueRunner &runner, int cue)
{
  MapOSC b;
  b.addMessage("/cue", cue);
  runner.oscToLua(b);
}

void goToCueNamed(CueRunner &runner, const std::string &name)
{
  MapOSC b;
  b.addMessage("/cue", name);
  runner.oscToLua(b);
}

// "c <name>": the rest of the line is one token of name characters. "c = 5", `c "x"` and a bare
// "c" are Lua.
bool isCueNameCommand(const std::string &line)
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
void pressKeys(CueRunner &runner, const std::string &names)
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
bool looksLikeKeyPress(CueRunner &runner, const std::string &line)
{
  if (line.empty() || std::isdigit(static_cast<unsigned char>(line[0])))
    return false;
  for (const char c : line)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
      return false;
  const int key = KeyboardParser::luaKeyToGlfw(line);
  return key >= 0 && !runner.isReservedKey(key) && runner.globalIsNil(line);
}

// "l": the cue list in the inspector's three groups; `*` marks the current row.
void printCueList(CueRunner &runner)
{
  const CueList list = runner.cueList();
  const bool inShared =
      std::find(list.shared.begin(), list.shared.end(), list.name) != list.shared.end();
  std::ostringstream out;
  if (list.number == 0 && !list.name.empty() && !inShared)
    out << "* 0  " << list.name << "\n";
  for (size_t i = 0; i < list.order.size(); ++i)
  {
    const int n = static_cast<int>(i) + 1;
    const bool current =
        list.number > 0 ? n == list.number : (!list.name.empty() && list.order[i] == list.name);
    out << (current ? "* " : "  ") << n << "  " << list.order[i] << "\n";
  }
  if (!list.shared.empty())
    out << "-- lua-lib/cues\n";
  for (const std::string &name : list.shared)
    out << (list.number == 0 && name == list.name ? "* " : "  ") << name << "\n";
  std::cout << out.str() << std::flush;
}

void printHelp()
{
  std::cout
      << "console commands (docs/lua-cli.md):\n"
         "  <int>          go to cue\n"
         "  c <name>       go to a cue by name, listed or not: c test-speakers, c dev/foo\n"
         "  n / p          next / previous cue\n"
         "  r              reload the current cue\n"
         "  l              list the cues: the order, then lua-lib/cues; * is the current one\n"
         "  .<key> ...     press keys for the cue: .a  .g space  .A (shift)\n"
         "  /address args  an OSC message, as if received: /gl/lumakey/tol 0.3\n"
         "  h              this help\n"
         "  Ctrl-D         close the console\n"
         "  Ctrl-C         quit\n"
         "  anything else  Lua, with `output` and `state` set: 1+2, sc_lib.spawn(output, {...})"
      << std::endl;
}

// An integer token: [+-]?[0-9]+. `out` is set when it fits int32; `overflow` when it does not.
bool parseIntToken(const std::string &tok, int32_t &out, bool &overflow)
{
  overflow = false;
  size_t i = (tok[0] == '+' || tok[0] == '-') ? 1 : 0;
  if (i >= tok.size())
    return false;
  for (size_t j = i; j < tok.size(); ++j)
    if (!std::isdigit(static_cast<unsigned char>(tok[j])))
      return false;
  errno = 0;
  const long long v = std::strtoll(tok.c_str(), nullptr, 10);
  if (errno == ERANGE || v > INT32_MAX || v < INT32_MIN)
  {
    overflow = true;
    return false;
  }
  out = static_cast<int32_t>(v);
  return true;
}

// A float token: starts with a digit, sign or '.', and strtof consumes all of it.
bool parseFloatToken(const std::string &tok, float &out)
{
  const unsigned char first = tok[0];
  if (!std::isdigit(first) && first != '+' && first != '-' && first != '.')
    return false;
  char *end = nullptr;
  out = std::strtof(tok.c_str(), &end);
  return end != tok.c_str() && *end == '\0';
}
} // namespace

std::optional<MapOSC> parseOscLine(const std::string &line, std::string *error)
{
  auto fail = [&](const std::string &msg) -> std::optional<MapOSC>
  {
    if (error)
      *error = msg;
    return std::nullopt;
  };

  struct Token
  {
    std::string text;
    bool quoted;
  };
  std::vector<Token> tokens;
  size_t i = 0;
  const size_t n = line.size();
  while (i < n)
  {
    if (std::isspace(static_cast<unsigned char>(line[i])))
    {
      ++i;
      continue;
    }
    Token tok{"", false};
    if (line[i] == '"')
    {
      tok.quoted = true;
      ++i;
      bool closed = false;
      while (i < n)
      {
        if (line[i] == '"')
        {
          closed = true;
          ++i;
          break;
        }
        tok.text += line[i++];
      }
      if (!closed)
        return fail("unterminated quote");
    }
    else
    {
      while (i < n && !std::isspace(static_cast<unsigned char>(line[i])))
        tok.text += line[i++];
    }
    tokens.push_back(std::move(tok));
  }

  if (tokens.empty() || tokens[0].quoted || tokens[0].text.empty() || tokens[0].text[0] != '/')
    return fail("an OSC line starts with /address");

  MapOSC bundle;
  bundle.addMessage(tokens[0].text.c_str());
  OSCAtomVector &msg = bundle[tokens[0].text];
  for (size_t t = 1; t < tokens.size(); ++t)
  {
    const Token &tok = tokens[t];
    if (tok.quoted || tok.text.empty())
    {
      msg.appendValue(tok.text);
      continue;
    }
    int32_t iv = 0;
    bool overflow = false;
    float fv = 0.f;
    if (parseIntToken(tok.text, iv, overflow))
      msg.appendValue(iv);
    else if (overflow)
      return fail("integer out of range: " + tok.text);
    else if (parseFloatToken(tok.text, fv))
      msg.appendValue(fv);
    else
      msg.appendValue(tok.text);
  }
  return bundle;
}

CueConsole::CueConsole(CueRunner &runner, std::function<void(MapOSC &)> receive)
    : m_runner(runner), m_receive(std::move(receive))
{
}

CueConsole::~CueConsole()
{
  stop();
}

void CueConsole::printPrompt()
{
  const int cue = m_runner.currentCue();
  const std::string name = m_runner.currentCueName();
  std::cout << "cue " << (cue > 0 || name.empty() ? std::to_string(cue) : name) << "> "
            << std::flush;
}

void CueConsole::start(int fd)
{
  if (m_thread.joinable())
    return;
  if (pipe(m_wake_pipe) != 0)
  {
    std::cerr << "console: pipe failed" << std::endl;
    m_wake_pipe[0] = m_wake_pipe[1] = -1;
    return;
  }
  std::cout << "console: h for help" << std::endl;
  printPrompt();
  m_thread = std::thread([this, fd] { readLoop(fd); });
}

void CueConsole::stop()
{
  if (!m_thread.joinable())
    return;
  const char byte = 0;
  ssize_t ignored = ::write(m_wake_pipe[1], &byte, 1);
  (void)ignored;
  m_thread.join();
  ::close(m_wake_pipe[0]);
  ::close(m_wake_pipe[1]);
  m_wake_pipe[0] = m_wake_pipe[1] = -1;
}

void CueConsole::readLoop(int fd)
{
  const int wake = m_wake_pipe[0];
  std::string pending;
  char buf[4096];
  for (;;)
  {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    FD_SET(wake, &set);
    const int ready = select(std::max(fd, wake) + 1, &set, nullptr, nullptr, nullptr);
    if (ready < 0)
    {
      if (errno == EINTR)
        continue;
      return;
    }
    if (FD_ISSET(wake, &set))
      return;
    if (!FD_ISSET(fd, &set))
      continue;

    const ssize_t got = ::read(fd, buf, sizeof(buf));
    if (got < 0)
    {
      if (errno == EINTR)
        continue;
      return;
    }
    if (got == 0)
    {
      std::cout << "\nconsole closed; Ctrl-C quits" << std::endl;
      return;
    }
    pending.append(buf, static_cast<size_t>(got));
    size_t nl;
    while ((nl = pending.find('\n')) != std::string::npos)
    {
      std::string line = pending.substr(0, nl);
      pending.erase(0, nl + 1);
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      handleCommand(line);
      printPrompt();
    }
  }
}

void CueConsole::handleCommand(const std::string &raw)
{
  std::string line = raw;
  const auto b = line.find_first_not_of(" \t\r");
  if (b == std::string::npos)
    return;
  line = line.substr(b, line.find_last_not_of(" \t\r") - b + 1);

  if (line == "h")
    printHelp();
  else if (line == "n")
    goToCue(m_runner, m_runner.currentCue() + 1);
  else if (line == "p")
    goToCue(m_runner, std::max(1, m_runner.currentCue() - 1));
  else if (line == "r")
    m_runner.reloadCue();
  else if (line == "l")
    printCueList(m_runner);
  else if (isCueNameCommand(line))
    goToCueNamed(m_runner, line.substr(line.find_first_not_of(" \t", 1)));
  else if (line[0] == '.')
    pressKeys(m_runner, line.substr(1));
  else if (line[0] == '/')
  {
    std::string error;
    std::optional<MapOSC> bundle = parseOscLine(line, &error);
    if (bundle)
      m_receive(*bundle);
    else
      std::cerr << "osc: " << error << std::endl;
  }
  else if (line.find_first_not_of("0123456789") == std::string::npos)
  {
    try
    {
      goToCue(m_runner, std::stoi(line));
    }
    catch (const std::out_of_range &)
    {
      std::cerr << "no such cue: " << line << std::endl;
    }
  }
  else
  {
    m_runner.evalLua(line);
    if (looksLikeKeyPress(m_runner, line))
      std::cerr << "(to press the key: ." << line << ")" << std::endl;
  }
}
} // namespace cue_app
