// in servers/lua_core/CueAppSetup.hpp
#pragma once

#include "AppConfig.hpp"
#include "CueRunner.h"
#include "MapOSC.hpp"
#include "StatusSender.hpp"
#include "SuperColliderManager.hpp"
#include "cvglUDPServer.hpp"

#include <functional>
#include <memory>
#include <string>

// The startup and OSC routing that lua_core and lua_cli have in common. Both apps are a
// cvglUDPServer that owns a SuperColliderManager and a CueRunner; these functions take those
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
void openSockets(cvglUDPServer &udp, const AppConfig &config);

// Needs the sockets open. Syncs the manager with scsynth, clears the voice group and registers
// for /notify. Must run before createCueRunner: the default cue's init() spawns synths into the
// voice group this clears.
void connectSuperCollider(SuperColliderManager &sc, cvglUDPServer &udp, const AppConfig &config);

enum class KeyboardMap
{
  Load,
  Skip // an app with no window has no key events to map
};

// Creates the cue runner, loads its MIDI maps (and the keyboard map, if asked) and wires
// `sender` as where a cue's output goes on a MIDI, OSC or timer tick. No cue is started.
// The hot-reload watcher covers `projectRoot`, or the cue directory when it is empty.
std::unique_ptr<CueRunner> createCueRunner(SuperColliderManager &sc, const AppConfig &config,
                                           const std::string &projectRoot,
                                           std::function<void(MapOSC &)> sender,
                                           KeyboardMap keyboardMap);

// Starts the config's default cue, if it names one. Separate from createCueRunner so the app
// can store the runner first: a cue's init() output goes through `sender` straight away.
void startDefaultCue(CueRunner &runner, const AppConfig &config);

// The status sender for `osc.status` (docs/app-status-protocol.md): each message goes to every
// named destination on that destination's own socket (cvglUDPServer::sendBundleToDestination).
// It must be destroyed before `udp`. Call start() on it once
// the receive loop is running.
std::unique_ptr<StatusSender> createStatusSender(cvglUDPServer &udp, const AppConfig &config,
                                                 const std::string &projectDir);

// Hooks the runner's cue loads up to `status` and reports what is known at startup: the cue list
// and each MIDI device (open or not, with its map path from `config.midi_mappings`). Call it
// after createCueRunner and before startDefaultCue, so the first /anim/cue/current is sent.
// `status` must outlive `runner`.
void wireStatus(StatusSender &status, CueRunner &runner, const AppConfig &config);

// Sends a cue's output (docs/osc-routing-plan.md, osc_routing::routeCueOutput): "/<name>/x" for
// a configured destination goes there as "/x" with the bundle's timetag; "/sc/*" goes to the
// "scsynth" destination through processSCMessages; anything else is not sent, and is reported
// once per address unless `handledLocally` says the app itself consumed it (an engine
// parameter). There is no default destination.
void sendCueOutput(SuperColliderManager &sc, cvglUDPServer &udp, MapOSC &bundle,
                   const std::function<bool(const std::string &)> &handledLocally = {});

} // namespace cue_app
