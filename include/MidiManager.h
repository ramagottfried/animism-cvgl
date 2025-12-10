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

  // Open ports based on a list of names (substring match)
  // Returns true if at least one port was opened
  bool openPorts(const std::vector<std::string> &deviceNames);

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
  static void midiCallback(double deltatime, std::vector<unsigned char> *message, void *userData);

  // We now hold multiple RtMidiIn instances, one per open port
  std::vector<std::unique_ptr<RtMidiIn>> m_inputs;

  // Internal queue and mutex
  std::deque<MidiMessage> m_messageQueue;
  std::mutex m_mutex;

  // Direct callback handler (called from MIDI thread)
  MidiHandler m_handler;
};
