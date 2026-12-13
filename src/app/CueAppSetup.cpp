#include "app/CueAppSetup.hpp"

#include "app/ConfigLoader.hpp"
#include "io/OscRouting.hpp"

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

void openSockets(UDPServer &udp, const AppConfig &config)
{
  udp.init(config.osc_receive_port);

  // One persistent connected socket per destination; scsynth carries the bulk of the traffic,
  // which is why none is built per message.
  for (const auto &[name, dest] : config.osc_destinations)
    udp.openDestination(name, dest.ip, dest.port);
}

void connectSuperCollider(SuperColliderManager &sc, UDPServer &udp, const AppConfig &config)
{
  // setSCAddress must come first: /notify is addressed to scsynth, a different process from
  // sclang, which /getBuffers goes to.
  sc.setUDP(&udp);
  auto scsynth = config.osc_destinations.find("scsynth");
  if (scsynth != config.osc_destinations.end())
    sc.setSCAddress(scsynth->second.ip, scsynth->second.port);
  sc.setVoiceGroup(config.sc_voice_group);
  sc.init();

  // Clears the voice group and registers for /notify.
  sc.reset();
}

std::unique_ptr<CueRunner> newCueRunner(SuperColliderManager &sc, const AppConfig &config,
                                        const std::string &projectRoot,
                                        std::function<void(MapOSC &)> sender,
                                        KeyboardMap keyboardMap)
{
  std::vector<std::string> devices;
  for (const auto &[dev, path] : config.midi_mappings)
    devices.push_back(dev);

  // The whole project is watched, not only the cue directory: a cue also reads .lua files that
  // live outside it (the SC boot's synth_controls.lua and sc_send_map.lua, score exports), and
  // rewriting one of those has to reload the cue. With no project root (a config named by bare
  // file name), the cue directory.
  const std::string &watchDirectory = projectRoot.empty() ? config.cue_directory : projectRoot;
  auto runner = std::make_unique<CueRunner>(
      &sc, config.package_paths, config.cue_directory,
      ConfigLoader::rebasePath("lua-lib/cues", projectRoot), watchDirectory,
      config.cue_order_file,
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

std::unique_ptr<AppStatus> newAppStatus(UDPServer &udp, const AppConfig &config,
                                          const std::string &projectDir)
{
  auto status = std::make_unique<AppStatus>(
      config.osc_status, [&udp](const std::string &destination, const MapOSC &bundle)
      { udp.sendBundleToDestination(destination, bundle); });
  status->setIdentity(config.osc_receive_port, projectDir);
  return status;
}

void connectAppStatus(AppStatus &status, CueRunner &runner, const AppConfig &config)
{
  runner.setStatusCallback(
      [&status, &runner](int number, const std::string &name, bool loaded)
      {
        status.sendCueCurrent(number, name, loaded);
        // Every load re-reads the cue order file (saving it reloads the current cue), so offer
        // the list each time; AppStatus only sends it when it changed. runner holds its Lua
        // lock here and cueNames() takes it again (recursive).
        status.sendCueList(runner.cueNames());
      });

  status.sendCueList(runner.cueNames());
  for (const auto &r : runner.midiResults())
  {
    auto path = config.midi_mappings.find(r.device);
    status.sendMidi(r.device, r.open, r.port,
                    path != config.midi_mappings.end() ? path->second : "");
  }
}

void startDefaultCue(CueRunner &runner, const AppConfig &config)
{
  MapOSC startCue;
  if (!config.default_cue_name.empty())
    startCue.addMessage("/cue", config.default_cue_name);
  else if (config.default_cue > 0)
    startCue.addMessage("/cue", config.default_cue);
  else
    return;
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
            << " has no destination: no configured /<destination>/ prefix, not /sc/ with a "
               "scsynth destination, not an engine parameter. Dropped (reported once per "
               "address).\033[0m"
            << std::endl;
}

void sendCueOutput(SuperColliderManager &sc, UDPServer &udp, MapOSC &bundle,
                   const std::function<bool(const std::string &)> &handledLocally)
{
  if (bundle.getMap().empty())
    return;

  auto routed = osc_routing::routeCueOutput(
      bundle, [&udp](const std::string &name) { return udp.hasDestination(name); }, handledLocally);

  for (const auto &addr : routed.unrouted)
    warnUnroutedOnce(addr);

  for (const auto &[name, b] : routed.perDestination)
    udp.sendBundleToDestination(name, b);

  if (udp.hasDestination("scsynth"))
    sc.sendCueMessages(bundle, [&udp](const std::vector<char> &b)
                       { udp.sendRawBufferToDestination("scsynth", b.data(), b.size()); });
}

void disconnect(SuperColliderManager &sc, AppStatus &status)
{
  sc.leave();
  status.stop();
}

} // namespace cue_app
