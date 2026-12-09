
#include "app/BuildStamp.hpp"
#include "app/CueAppSetup.hpp"
#include "app/ShutdownSignal.hpp"
#include "LuaCliProcess.hpp"
#include <iostream>

int main(int argc, char *argv[])
{
  std::cout << "[build] lua_cli " << cvgl::buildStamp() << std::endl;

  cue_app::installShutdownSignals(cue_app::RestartCalls::No);

  LuaCliProcess app;

  const cue_app::ProjectPaths paths = cue_app::projectPathsFromArgs(argc, argv);
  if (!app.init(paths.project_root, paths.config_path))
  {
    std::cerr << "Application failed to initialize. Exiting." << std::endl;
    return -1;
  }

  app.repl();
  app.stop();
  return 0;
}
