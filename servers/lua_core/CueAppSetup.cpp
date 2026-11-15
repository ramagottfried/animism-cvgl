// in servers/lua_core/CueAppSetup.cpp

#include "CueAppSetup.hpp"

#include <filesystem>
#include <iostream>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace cue_app
{

ProjectPaths projectPathsFromArgs(int argc, char *argv[])
{
  ProjectPaths paths;
  if (argc <= 1)
    return paths;

  fs::path p(argv[1]);
  if (fs::exists(p) && fs::is_directory(p))
  {
    paths.project_root = p.string();
    paths.config_path = (p / "config.json").string();
    std::cout << "Using project directory: " << paths.project_root << std::endl;
  }
  else
  {
    paths.config_path = p.string();
    if (p.has_parent_path())
      paths.project_root = p.parent_path().string();
    std::cout << "Using config file: " << paths.config_path << std::endl;
  }
  return paths;
}

void openSockets(cvglUDPServer &udp, const AppConfig &config)
{
  udp.init(config.osc_receive_port, config.osc_send_port, config.osc_send_ip);

  // scsynth carries the bulk of the traffic, so it gets its own persistent connected socket
  // rather than one built per message.
  udp.openSCSendSocket(config.scsynth_ip, config.scsynth_port);
}

void connectSuperCollider(SuperColliderManager &sc, cvglUDPServer &udp, const AppConfig &config)
{
  // setSCAddress must come first: /notify is addressed to scsynth, which is a different
  // process from the UDP server's general destination (sclang).
  sc.setUDP(&udp);
  sc.setSCAddress(config.scsynth_ip, config.scsynth_port);
  sc.setVoiceGroup(config.sc_voice_group);
  sc.init();

  // Clears the voice group and registers for /notify.
  sc.reset();
}

std::unique_ptr<CueRunner> createCueRunner(SuperColliderManager &sc, const AppConfig &config,
                                           std::function<void(MapOSC &)> sender,
                                           KeyboardMap keyboardMap)
{
  std::vector<std::string> devices;
  for (const auto &[dev, path] : config.midi_mappings)
    devices.push_back(dev);

  auto runner = std::make_unique<CueRunner>(
      &sc, config.package_paths, config.cue_directory, config.cue_order_file,
      0, // No start cue here: startDefaultCue does it, once the sender is wired.
      config.clock_rate, devices);

  for (const auto &[dev, path] : config.midi_mappings)
  {
    std::cout << "Loading MIDI mapping for " << dev << " from " << path << std::endl;
    runner->loadMidiMap(dev, path);
  }

  if (keyboardMap == KeyboardMap::Load && !config.keyboard_map_path.empty())
  {
    std::cout << "Loading keyboard mapping from " << config.keyboard_map_path << std::endl;
    runner->loadKeyboardMap(config.keyboard_map_path);
  }

  runner->setOSCSender(std::move(sender));
  return runner;
}

void startDefaultCue(CueRunner &runner, const AppConfig &config)
{
  if (config.default_cue <= 0)
    return;

  MapOSC startCue;
  startCue.addMessage("/cue", config.default_cue);
  runner.oscToLua(startCue);
}

// Called from several threads (frame, timer, MIDI), hence the lock.
static void warnUnroutedOnce(const std::string &addr)
{
  static std::mutex lock;
  static std::unordered_set<std::string> reported;
  {
    std::lock_guard<std::mutex> guard(lock);
    if (!reported.insert(addr).second)
      return;
  }
  std::cerr << "\033[1;33m[osc] " << addr
            << " has no destination: not /sc/, not /sclang/, not an engine parameter. Dropped "
               "(reported once per address).\033[0m"
            << std::endl;
}

void sendCueOutput(SuperColliderManager &sc, cvglUDPServer &udp, MapOSC &bundle, int scsynthPort,
                   const std::function<bool(const std::string &)> &handledLocally)
{
  if (bundle.getMap().empty())
    return;

  if (scsynthPort <= 0)
  {
    udp.sendBundle(bundle);
    return;
  }

  // processSCMessages removes the /sc/ messages from the bundle.
  std::vector<char> scsynth_buffer;
  if (sc.processSCMessages(bundle, scsynth_buffer) > 0)
    udp.sendRawBufferToSC(scsynth_buffer.data(), scsynth_buffer.size());

  const std::string prefix = "/sclang";
  MapOSC sclang_bundle;
  for (const auto &[addr, val] : bundle.getMap())
  {
    if (addr.rfind(prefix + "/", 0) == 0)
      sclang_bundle[addr.substr(prefix.size())] = val;
    else if (addr.rfind("/sc/", 0) != 0 && !(handledLocally && handledLocally(addr)))
      warnUnroutedOnce(addr);
  }

  if (!sclang_bundle.getMap().empty())
  {
    sclang_bundle.setTimetag(bundle.getTimetag());
    udp.sendBundle(sclang_bundle);
  }
}

} // namespace cue_app
