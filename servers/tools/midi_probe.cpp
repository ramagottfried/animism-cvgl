#include "RtMidi.h"
#include <iostream>
#include <string>
#include <vector>

int main() {
  RtMidiIn *midiin = 0;
  try {
    midiin = new RtMidiIn();
  } catch (RtMidiError &error) {
    error.printMessage();
    return 1;
  }

  unsigned int nPorts = midiin->getPortCount();
  std::cout << "--- Connected MIDI Input Devices ---" << std::endl;
  if (nPorts == 0) {
    std::cout << "No ports available!" << std::endl;
  } else {
    for (unsigned int i = 0; i < nPorts; i++) {
      try {
        std::string portName = midiin->getPortName(i);
        std::cout << "[" << i << "] " << portName << std::endl;
      } catch (RtMidiError &error) {
        error.printMessage();
      }
    }
  }
  std::cout << "------------------------------------" << std::endl;

  delete midiin;
  return 0;
}
