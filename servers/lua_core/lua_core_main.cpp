
#include "app/BuildStamp.hpp"
#include "app/CueAppSetup.hpp"
#include "app/ShutdownSignal.hpp"
#include "LuaCoreProcess.hpp"
#include <iostream>

int main(int argc, char *argv[])
{
  std::cout << "[build] lua_core " << cvgl::buildStamp() << std::endl;

  // Before anything is constructed, so a Ctrl-C during a slow camera open is caught too: it
  // flips the flag, init finishes, and run() falls straight through to stop().
  cue_app::installShutdownSignals(cue_app::RestartCalls::Yes);

  LuaCoreProcess app;

  const cue_app::ProjectPaths paths = cue_app::projectPathsFromArgs(argc, argv);
  if (!app.init(paths.project_root, paths.config_path))
  {
    std::cerr << "Application failed to initialize. Exiting." << std::endl;
    return -1;
  }

  app.run();
  app.stop();
  return 0;
}
