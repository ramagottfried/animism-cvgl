#pragma once

#include "RtMidi.h"
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct MidiMessage
{
  std::vector<unsigned char> bytes;
  double timeStamp;
  std::string device; // config key the port was opened under (e.g. "EC4")
};

class MidiManager
{
public:
  MidiManager();
  ~MidiManager();

  // Prevent copying
  MidiManager(const MidiManager &) = delete;
  MidiManager &operator=(const MidiManager &) = delete;

  // List available ports (for discovery)
  static std::vector<std::string> listPorts();

  // What openPorts found for one requested device name.
  struct PortResult
  {
    std::string device; // the requested name (config key)
    bool open = false;  // false: not found, or found but failed to open
    std::string port;   // the system port name that matched; empty when none matched
  };

  // Open ports based on a list of names (substring match). One result per requested name,
  // in order.
  std::vector<PortResult> openPorts(const std::vector<std::string> &deviceNames);

  // Close all open ports
  void closePorts();

  // Get all new messages from all open ports
  // Thread-safe: returns a queue of messages received since last call
  std::deque<MidiMessage> getMessages();

  // Direct callback handler for low-latency processing
  using MidiHandler = std::function<void(const MidiMessage &)>;
  void setHandler(MidiHandler handler)
  {
    m_handler = handler;
  }

private:
  // Heap-stable per-port context handed to RtMidi as userData
  struct PortContext
  {
    MidiManager *manager;
    std::string device;
  };

  static void midiCallback(double deltatime, std::vector<unsigned char> *message, void *userData);

  // We now hold multiple RtMidiIn instances, one per open port
  std::vector<std::unique_ptr<RtMidiIn>> m_inputs;
  std::vector<std::unique_ptr<PortContext>> m_contexts;

  // Internal queue and mutex
  std::deque<MidiMessage> m_messageQueue;
  std::mutex m_mutex;

  // Direct callback handler (called from MIDI thread)
  MidiHandler m_handler;
};
