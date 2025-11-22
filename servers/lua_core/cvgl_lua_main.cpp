// in servers/lua_core/cvgl_lua_main.cpp

#include "cvgl_lua_MainProcess.hpp"
#include <iostream>

// This is the new, clean entry point.
// It respects the public API of cvgl_lua_MainProcess.
int main(int argc, char* argv[])
{
    cvgl_lua_MainProcess app;

    // Use "config.json" by default, but allow overriding from the command line.
    std::string config_path = "config.json";
    if (argc > 1) {
        config_path = argv[1];
    }

    // 1. Initialize the application from the config file.
    if (!app.init(config_path)) {
        std::cerr << "Application failed to initialize. Exiting." << std::endl;
        return -1;
    }

    // 2. Run the main loop.
    app.run();

    // 3. Clean up.
    app.close();

    return 0;
}
