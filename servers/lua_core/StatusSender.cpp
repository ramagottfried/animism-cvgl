// in servers/lua_core/StatusSender.cpp

#include "StatusSender.hpp"

#include <chrono>
#include <utility>

namespace cue_app
{

StatusSender::StatusSender(std::vector<std::string> destinations, Sink sink)
    : m_destinations(std::move(destinations)), m_sink(std::move(sink))
{
}

StatusSender::~StatusSender()
{
  stop();
}

void StatusSender::setIdentity(int receivePort, const std::string &projectDir)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_receivePort = receivePort;
  m_projectDir = projectDir;
}

void StatusSender::sendAll(const MapOSC &b)
{
  std::lock_guard<std::mutex> lock(m_sendMutex);
  sendAllLocked(b);
}

void StatusSender::sendAllLocked(const MapOSC &b)
{
  if (!m_sink || m_closed)
    return;
  for (const auto &name : m_destinations)
    m_sink(name, b);
}

// --- message building: one address per device/camera, nothing depends on order ---

void StatusSender::putHello(MapOSC &b, int port, const std::string &dir)
{
  b.addMessage("/anim/hello", port, dir);
}

void StatusSender::putCueList(MapOSC &b, const std::vector<std::string> &names)
{
  b.addMessage("/anim/cue/list");
  for (const auto &n : names)
    b["/anim/cue/list"].appendValue(n);
}

void StatusSender::putCueCurrent(MapOSC &b, const Current &c)
{
  b.addMessage("/anim/cue/current", c.number, c.name, c.loaded ? 1 : 0);
}

void StatusSender::putMidi(MapOSC &b, const std::string &device, const Midi &m)
{
  b.addMessage("/anim/midi/" + device, m.open ? 1 : 0, m.port, m.mapPath);
}

void StatusSender::putCamera(MapOSC &b, int id, const Camera &c)
{
  b.addMessage("/anim/camera/" + std::to_string(id), c.name, c.type, c.found ? 1 : 0,
               c.active ? 1 : 0, c.width, c.height);
}

// --- events ---

void StatusSender::sendCueList(const std::vector<std::string> &names)
{
  if (!enabled())
    return;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_haveCueList && m_cueNames == names)
      return;
    m_cueNames = names;
    m_haveCueList = true;
  }
  MapOSC b;
  putCueList(b, names);
  sendAll(b);
}

void StatusSender::sendCueCurrent(int number, const std::string &name, bool loaded)
{
  if (!enabled())
    return;
  Current c{number, name, loaded};
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_current = c;
    m_haveCurrent = true;
  }
  MapOSC b;
  putCueCurrent(b, c);
  sendAll(b);
}

void StatusSender::sendMidi(const std::string &device, bool open, const std::string &port,
                            const std::string &mapPath)
{
  if (!enabled())
    return;
  Midi m{open, port, mapPath};
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_midi[device] = m;
  }
  MapOSC b;
  putMidi(b, device, m);
  sendAll(b);
}

void StatusSender::sendCamera(int id, const std::string &name, const std::string &type,
                              bool found, bool active, int width, int height)
{
  if (!enabled())
    return;
  Camera c{name, type, found, active, width, height};
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cameras[id] = c;
  }
  MapOSC b;
  putCamera(b, id, c);
  sendAll(b);
}

MapOSC StatusSender::buildSnapshot() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  MapOSC b;
  putHello(b, m_receivePort, m_projectDir);
  if (m_haveCueList)
    putCueList(b, m_cueNames);
  if (m_haveCurrent)
    putCueCurrent(b, m_current);
  for (const auto &[device, m] : m_midi)
    putMidi(b, device, m);
  for (const auto &[id, c] : m_cameras)
    putCamera(b, id, c);
  return b;
}

void StatusSender::sendSnapshot()
{
  if (!enabled())
    return;
  sendAll(buildSnapshot());
}

// --- heartbeat ---

void StatusSender::start()
{
  if (!enabled())
    return;
  std::lock_guard<std::mutex> lock(m_threadMutex);
  if (m_started)
    return;
  m_started = true;
  m_stopRequested = false;
  sendHello(); // at startup, whatever the thread gets to
  m_thread = std::thread([this] { heartbeatLoop(); });
}

void StatusSender::heartbeatLoop()
{
  std::unique_lock<std::mutex> lock(m_threadMutex);
  while (!m_stopRequested)
  {
    m_wake.wait_for(lock, std::chrono::seconds(1), [this] { return m_stopRequested; });
    if (!m_stopRequested)
      sendHello();
  }
}

void StatusSender::sendHello()
{
  MapOSC b;
  {
    std::lock_guard<std::mutex> state(m_mutex);
    putHello(b, m_receivePort, m_projectDir);
  }
  sendAll(b);
}

void StatusSender::stop()
{
  {
    std::lock_guard<std::mutex> lock(m_threadMutex);
    if (!m_started)
      return;
    m_started = false;
    m_stopRequested = true;
  }
  m_wake.notify_all();
  if (m_thread.joinable())
    m_thread.join();

  // The bye and the close under one lock, so no other send can land after the bye.
  MapOSC b;
  b.addMessage("/anim/bye");
  std::lock_guard<std::mutex> lock(m_sendMutex);
  sendAllLocked(b);
  m_closed = true;
}

// --- shared receive handler and config ---

bool handleAnimMessages(MapOSC &b, StatusSender &status)
{
  std::vector<std::string> anim;
  for (const auto &[addr, val] : b.getMap())
    if (addr.rfind("/anim/", 0) == 0)
      anim.push_back(addr);

  bool query = false;
  for (const auto &addr : anim)
  {
    if (addr == "/anim/query")
      query = true;
    b.removeMessage(addr);
  }

  if (query)
    status.sendSnapshot();
  return !b.getMap().empty();
}

std::vector<CameraLabel> cameraLabelsFromConfig(const nlohmann::json &cameras)
{
  std::vector<CameraLabel> out;
  for (const auto &el : cameras)
  {
    CameraLabel l;
    l.type = el.value("type", "");
    l.name = el.value("name", "");
    if (l.name.empty())
    {
      const int hw = el.value("id", 0);
      if (l.type == "decklink")
        l.name = "DeckLink " + std::to_string(hw);
      else if (l.type == "cv")
        l.name = "OpenCV " + std::to_string(hw);
      else if (l.type == "movie")
      {
        const std::string p = el.value("path", "");
        const size_t sep = p.find_last_of("/\\");
        l.name = (sep != std::string::npos) ? p.substr(sep + 1) : p;
      }
      else
        l.name = l.type;
    }
    out.push_back(l);
  }
  return out;
}

} // namespace cue_app
