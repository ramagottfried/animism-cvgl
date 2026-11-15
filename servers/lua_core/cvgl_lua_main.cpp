// in servers/lua_core/cvgl_lua_main.cpp

#include "cvgl_lua_MainProcess.hpp"
#include "BuildStamp.hpp"
#include <filesystem>
#include <iostream>
namespace fs = std::filesystem;

// This is the new, clean entry point.
// It respects the public API of cvgl_lua_MainProcess.
int main(int argc, char *argv[]) {
  // Before anything is constructed, so a Ctrl-C during a slow camera open is
  // caught too -- it flips the flag, init finishes, and run() falls straight
  // through to stop().
  std::cout << "[build] lua_core " << cvgl::buildStamp() << std::endl;

  cvgl_lua_MainProcess::installSignalHandlers();

  cvgl_lua_MainProcess app;

  // Default configuration
  std::string project_root = "";
  std::string config_path = "config.json";

  if (argc > 1) {
    fs::path p(argv[1]);
    if (fs::exists(p) && fs::is_directory(p)) {
      // Check if user passed the project directory
      project_root = p.string();
      config_path = (p / "config.json").string();
      std::cout << "Using project directory: " << project_root << std::endl;
    } else {
      // Backward compatibility: assume it's directly the config file
      config_path = p.string();
      if (p.has_parent_path()) {
        project_root = p.parent_path().string();
      }
      std::cout << "Using config file: " << config_path << std::endl;
    }
  }

  // 1. Initialize the application from the config file.
  if (!app.init(project_root, config_path)) {
    std::cerr << "Application failed to initialize. Exiting." << std::endl;
    return -1;
  }

  // 2. Run the main loop.
  app.run();

  // 3. Clean up.
  app.stop();

  return 0;
}
