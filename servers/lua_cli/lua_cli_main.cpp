// in servers/lua_cli/lua_cli_main.cpp

#include "LuaCliProcess.hpp"
#include "BuildStamp.hpp"
#include <filesystem>
#include <iostream>
namespace fs = std::filesystem;

int main(int argc, char *argv[])
{
  std::cout << "[build] lua_cli " << cvgl::buildStamp() << std::endl;

  LuaCliProcess::installSignalHandlers();

  LuaCliProcess app;

  std::string project_root = "";
  std::string config_path = "config.json";

  if (argc > 1)
  {
    fs::path p(argv[1]);
    if (fs::exists(p) && fs::is_directory(p))
    {
      project_root = p.string();
      config_path = (p / "config.json").string();
      std::cout << "Using project directory: " << project_root << std::endl;
    }
    else
    {
      config_path = p.string();
      if (p.has_parent_path())
        project_root = p.parent_path().string();
      std::cout << "Using config file: " << config_path << std::endl;
    }
  }

  if (!app.init(project_root, config_path))
  {
    std::cerr << "Application failed to initialize. Exiting." << std::endl;
    return -1;
  }

  app.repl();
  app.stop();
  return 0;
}
