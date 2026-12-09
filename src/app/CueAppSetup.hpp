#pragma once

#include "utils/AppConfig.hpp"
#include "lua/CueRunner.hpp"
#include "io/MapOSC.hpp"
#include "app/AppStatus.hpp"
#include "sc/SuperColliderManager.hpp"
#include "io/UDPServer.hpp"

#include <functional>
#include <memory>
#include <string>

// The startup and OSC routing that lua_core and lua_cli have in common. Both apps are a
// UDPServer that owns a SuperColliderManager and a CueRunner; these functions take those
// three as arguments rather than owning them.
namespace cue_app
{

struct ProjectPaths
{
  std::string project_root;
  std::string config_path = "config.json";
};

// argv[1] is a project folder (its config.json is used) or a config file (its folder is the
// project root). With no argument: config.json in the working directory.
ProjectPaths projectPathsFromArgs(int argc, char *argv[]);

// Binds the receive socket and opens one send socket per `osc.destinations` entry. Does not start the receive loop; the app sets the receive callback and calls
// start() when it is ready to handle a bundle.
void openSockets(UDPServer &udp, const AppConfig &config);

// Needs the sockets open. Syncs the manager with scsynth, clears the voice group and registers
// for /notify. Must run before newCueRunner: the default cue's init() spawns synths into the
// voice group this clears.
void connectSuperCollider(SuperColliderManager &sc, UDPServer &udp, const AppConfig &config);

enum class KeyboardMap
{
  Load,
  Skip // an app with no window has no key events to map
};

// Creates the cue runner, loads its MIDI maps (and the keyboard map, if asked) and wires
// `sender` as where a cue's output goes on a MIDI, OSC or timer tick. No cue is started.
// The hot-reload watcher covers `projectRoot`, or the cue directory when it is empty.
std::unique_ptr<CueRunner> newCueRunner(SuperColliderManager &sc, const AppConfig &config,
                                        const std::string &projectRoot,
                                        std::function<void(MapOSC &)> sender,
                                        KeyboardMap keyboardMap);

// Starts the config's default cue, if it names one. Separate from newCueRunner so the app
// can store the runner first: a cue's init() output goes through `sender` straight away.
void startDefaultCue(CueRunner &runner, const AppConfig &config);

// The status object for `osc.status` (docs/app-status-protocol.md): each message goes to every
// named destination on that destination's own socket (UDPServer::sendBundleToDestination).
// It must be destroyed before `udp`. Call start() on it once
// the receive loop is running.
std::unique_ptr<AppStatus> newAppStatus(UDPServer &udp, const AppConfig &config,
                                          const std::string &projectDir);

// Hooks the runner's cue loads up to `status` and reports what is known at startup: the cue list
// and each MIDI device (open or not, with its map path from `config.midi_mappings`). Call it
// after newCueRunner and before startDefaultCue, so the first /anim/cue/current is sent.
// `status` must outlive `runner`.
void connectAppStatus(AppStatus &status, CueRunner &runner, const AppConfig &config);

// Sends a cue's output (docs/osc-routing-plan.md, osc_routing::routeCueOutput): "/<name>/x" for
// a configured destination goes there as "/x" with the bundle's timetag; "/sc/*" goes to the
// "scsynth" destination through SuperColliderManager::sendCueMessages; anything else is not sent,
// and is reported once per address unless `handledLocally` says the app itself consumed it (an
// engine parameter). There is no default destination.
void sendCueOutput(SuperColliderManager &sc, UDPServer &udp, MapOSC &bundle,
                   const std::function<bool(const std::string &)> &handledLocally = {});

// The counterpart of connectSuperCollider and newAppStatus, for a program's stop():
// SuperColliderManager::leave (no cue voice can be spawned after it frees the voice group,
// then /notify 0), then /anim/bye.
void disconnect(SuperColliderManager &sc, AppStatus &status);

} // namespace cue_app
