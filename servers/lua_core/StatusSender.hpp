// in servers/lua_core/StatusSender.hpp
#pragma once

#include "MapOSC.hpp"
#include "json.hpp"

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The app's /anim/* status messages (docs/app-status-protocol.md). Each event goes out as its own
// small bundle to every destination in `osc.status`, on that destination's socket via `sink`;
// it never touches the cue output routing. Remembers the last state of each kind so a snapshot
// (the reply to /anim/query) can repeat all of it. Every method is safe to call from any thread.
namespace cue_app
{

class StatusSender
{
public:
  // Sends one bundle to the named destination (the app passes cvglUDPServer's).
  using Sink = std::function<void(const std::string &destination, const MapOSC &bundle)>;

  // `destinations` empty = every method is a no-op.
  StatusSender(std::vector<std::string> destinations, Sink sink);
  ~StatusSender();

  StatusSender(const StatusSender &) = delete;
  StatusSender &operator=(const StatusSender &) = delete;

  bool enabled() const
  {
    return !m_destinations.empty();
  }

  // What /anim/hello says. Call before start().
  void setIdentity(int receivePort, const std::string &projectDir);

  // Sends hello now, then once a second on a thread. No-op when not enabled or already started.
  void start();
  // Stops the heartbeat and sends /anim/bye, once. Nothing is sent after it: a query or a cue load
  // still in flight while the process shuts down must not make a listener think the app is back.
  // Does nothing if start() was not called.
  void stop();

  // Sent only when the names differ from the last list sent. Call it after every cue load: the
  // cue order file is re-read on every load, and saving it reloads the current cue.
  void sendCueList(const std::vector<std::string> &names);
  void sendCueCurrent(int number, const std::string &name, bool loaded);
  // `port` is the system port name the device's substring matched, "" when none did.
  void sendMidi(const std::string &device, bool open, const std::string &port,
                const std::string &mapPath);
  void sendCamera(int id, const std::string &name, const std::string &type, bool found,
                  bool active, int width, int height);

  // hello, cue/list, cue/current, every midi device and camera seen so far (not bye), as one bundle
  // to every destination.
  void sendSnapshot();

  // The same bundle sendSnapshot() sends. Exposed for tests.
  MapOSC buildSnapshot() const;

private:
  struct Midi
  {
    bool open = false;
    std::string port, mapPath;
  };
  struct Camera
  {
    std::string name, type;
    bool found = false, active = false;
    int width = 0, height = 0;
  };
  struct Current
  {
    int number = 0;
    std::string name;
    bool loaded = false;
  };

  static void putHello(MapOSC &b, int port, const std::string &dir);
  static void putCueList(MapOSC &b, const std::vector<std::string> &names);
  static void putCueCurrent(MapOSC &b, const Current &c);
  static void putMidi(MapOSC &b, const std::string &device, const Midi &m);
  static void putCamera(MapOSC &b, int id, const Camera &c);

  void sendHello();
  void sendAll(const MapOSC &b);
  void sendAllLocked(const MapOSC &b); // m_sendMutex held
  void heartbeatLoop();

  std::vector<std::string> m_destinations;
  Sink m_sink;

  mutable std::mutex m_mutex; // the remembered state below
  int m_receivePort = 0;
  std::string m_projectDir;
  bool m_haveCueList = false;
  std::vector<std::string> m_cueNames;
  bool m_haveCurrent = false;
  Current m_current;
  std::map<std::string, Midi> m_midi;
  std::map<int, Camera> m_cameras;

  std::mutex m_threadMutex; // heartbeat thread lifetime
  std::condition_variable m_wake;
  std::thread m_thread;
  bool m_started = false;
  bool m_stopRequested = false;

  std::mutex m_sendMutex; // orders every send against stop()'s bye
  bool m_closed = false;  // set by stop(), after the bye
};

// Removes "/anim/query" from `b` and sends one snapshot to every status destination. Every other
// "/anim/*" (/anim/black, ...) stays: it is a parameter. Returns false when nothing is left in the
// bundle, like SuperColliderManager::stripSCInternalMessages: the caller then returns, so a status
// request never fires a cue tick. Call it after stripSCInternalMessages and before
// setMainParams/oscToLua.
bool handleAnimMessages(MapOSC &b, StatusSender &status);

// Name and type of each entry in the `cameras` config, with the name the GUI shows when the
// config gives none ("DeckLink 0", "OpenCV 0", a movie's file name).
struct CameraLabel
{
  std::string name, type;
};
std::vector<CameraLabel> cameraLabelsFromConfig(const nlohmann::json &cameras);

} // namespace cue_app
