#include "midi/MidiManager.hpp"
#include <algorithm>
#include <iostream>

MidiManager::MidiManager()
{
}

MidiManager::~MidiManager()
{
  closePorts();
}

// Note: We use a temporary instance for listing to keep it static/clean
std::vector<std::string> MidiManager::listPorts()
{
  std::vector<std::string> portNames;
  RtMidiIn *midiIn = nullptr;
  try
  {
    midiIn = new RtMidiIn();
  }
  catch (RtMidiError &error)
  {
    error.printMessage();
    return portNames;
  }

  unsigned int nPorts = midiIn->getPortCount();

  for (unsigned int i = 0; i < nPorts; i++)
  {
    try
    {
      portNames.push_back(midiIn->getPortName(i));
    }
    catch (RtMidiError &error)
    {
      error.printMessage();
    }
  }
  delete midiIn;
  return portNames;
}

std::vector<MidiManager::PortResult>
MidiManager::openPorts(const std::vector<std::string> &deviceNames)
{
  std::vector<PortResult> results;

  // First, list all available ports to match against
  // We need a temporary object to query the system
  RtMidiIn probe;
  unsigned int nPorts = probe.getPortCount();

  for (const auto &name : deviceNames)
  {
    int portIndex = -1;
    std::string foundName;
    PortResult result;
    result.device = name;

    for (unsigned int i = 0; i < nPorts; i++)
    {
      try
      {
        std::string pname = probe.getPortName(i);
        if (pname.find(name) != std::string::npos)
        {
          portIndex = i;
          foundName = pname;
          break;
        }
      }
      catch (...)
      {
      }
    }

    result.port = foundName;
    if (portIndex >= 0)
    {
      try
      {
        auto midiIn = std::make_unique<RtMidiIn>();
        midiIn->openPort(portIndex);
        auto ctx = std::make_unique<PortContext>(PortContext{this, name});
        midiIn->setCallback(&MidiManager::midiCallback, ctx.get());
        midiIn->ignoreTypes(false, true, true); // Ignore timing/sensing
        m_inputs.push_back(std::move(midiIn));
        m_contexts.push_back(std::move(ctx));
        std::cout << "MidiManager: Opened port: " << foundName << std::endl;
        result.open = true;
      }
      catch (RtMidiError &error)
      {
        error.printMessage();
      }
    }
    else
    {
      std::cerr << "\033[1;31mMidiManager: Device not found: " << name << "\033[0m" << std::endl;
    }
    results.push_back(result);
  }
  return results;
}

void MidiManager::closePorts()
{
  for (auto &input : m_inputs)
  {
    if (input->isPortOpen())
    {
      input->cancelCallback();
      input->closePort();
    }
  }
  m_inputs.clear();
  m_contexts.clear();
}

std::deque<MidiMessage> MidiManager::getMessages()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  std::deque<MidiMessage> messages = std::move(m_messageQueue);
  m_messageQueue.clear();
  return messages;
}

void MidiManager::midiCallback(double timeStamp, std::vector<unsigned char> *message,
                               void *userData)
{
  auto *ctx = static_cast<PortContext *>(userData);
  MidiManager *manager = ctx ? ctx->manager : nullptr;
  if (!manager || !message || message->empty())
    return;

  MidiMessage msg;
  msg.bytes = *message;
  msg.timeStamp = timeStamp;
  msg.device = ctx->device;

  // Direct callback for low-latency processing
  if (manager->m_handler)
  {
    manager->m_handler(msg);
  }
  // Fallback to queue if no handler set
  else
  {
    std::lock_guard<std::mutex> lock(manager->m_mutex);
    manager->m_messageQueue.push_back(msg);
  }
}
