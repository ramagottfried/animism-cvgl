#include "LuaShowRunner.h"
#include "CVAnalysis_FFI.h"
#include "MapOSC_FFI.h"
#include <string>
#include <iostream>

void LuaShowRunner::CueFileWatcher::handleFileAction(
    efsw::WatchID watchid,
    const std::string& dir,
    const std::string& filename,
    efsw::Action action,
    std::string oldFilename
) {
    // We only care about files being modified.
    if (action != efsw::Actions::Modified) {
        return;
    }

    // Check if the modified file is a .lua file
    if (std::filesystem::path(filename).extension() != ".lua") {
        return;
    }

    // This function runs on the watcher's thread.
    // We just set the atomic flag to signal the main thread.
    std::cout << "Watcher detected modification: " << filename << std::endl;
    m_runner->m_cue_needs_reload = true;
}

// The constructor creates the wrapper and initializes the entire system.
LuaShowRunner::LuaShowRunner(
    const std::string& cueManagerScriptPath,
    const std::vector<std::string>& packagePaths,
    const std::string& cueDirectory,
    int defaultCueNumber) :
        m_luaWrapper(std::make_unique<LuaWrapper>()), // Create the owned LuaWrapper
        m_cue_directory(cueDirectory)
{
    m_pieceStartTime = sys_clock_t::now();
    m_cueStartTime = m_pieceStartTime;

    // Initialize the FFI bindings first.
    CVAnalysis_FFI::init(m_luaWrapper->ptr());
    MapOSC_FFI::init(m_luaWrapper->ptr());

    // Now, call our own private helper to set up the cue system.
    bool success = initializeCueSystem(cueManagerScriptPath, packagePaths, defaultCueNumber);
    if (!success) {
        std::cerr << "FATAL: LuaShowRunner failed to initialize its Lua environment." << std::endl;
    }

    if (!m_cue_directory.empty()) {
        std::cout << "Starting event-driven file watcher for directory: " << m_cue_directory << std::endl;

        // 1. Create the watcher and our listener.
        m_file_watcher = std::make_unique<efsw::FileWatcher>();
        m_cue_file_listener = std::make_unique<CueFileWatcher>(this);

        // 2. Add the directory to watch and get a watch ID.
        m_cue_watch_id = m_file_watcher->addWatch(m_cue_directory, m_cue_file_listener.get(), true /* recursive */);

        // 3. Start watching. This spawns its own thread.
        m_file_watcher->watch();
    } else {
        std::cerr << "Warning: Could not determine cue directory for file watcher." << std::endl;
    }
}

LuaShowRunner::~LuaShowRunner() {

    if (m_file_watcher && m_cue_watch_id > 0) {
        m_file_watcher->removeWatch(m_cue_watch_id);
    }
    // Use exchange to atomically get the value and reset the member to LUA_NOREF.
    unref(m_cueInitFunctionRef.exchange(LUA_NOREF));
    unref(m_cueUpdateFunctionRef.exchange(LUA_NOREF));
    // m_luaWrapper is a unique_ptr and will be destroyed automatically.
}

// --- Public API Methods ---

void LuaShowRunner::processOSC(const MapOSC& inputBundle) {
    if (inputBundle.addressExists("/cue")) {
        int newCueNumber = inputBundle.at("/cue").getInt();
        if (newCueNumber != m_currentCueNumber.load()) {
            std::cout << "Setting new Lua cue: " << newCueNumber << " (was " << m_currentCueNumber.load() << ")" << std::endl;
            m_currentCueNumber.store(newCueNumber);
            m_isNewCue.store(true);
            m_cueStartTime = sys_clock_t::now();
            m_stateCache.clear();

            // The call is now much simpler and more direct.
            loadCue(newCueNumber);
        }
    }
    m_stateCache.merge(inputBundle);
}

void LuaShowRunner::processFrame(AnalysisData& data, MapOSC& osc_bundle, std::vector<DrawCommand>& draw_commands)
{
    if (m_cue_needs_reload.exchange(false)) {
        std::cout << "File change detected. Reloading current cue: " << m_currentCueNumber.load() << std::endl;
        loadCue(m_currentCueNumber.load());
        m_cueStartTime = sys_clock_t::now(); // Reset cue timer on reload
    }

    timepoint_t now = sys_clock_t::now();
    duration_t pieceTime = now - m_pieceStartTime;
    duration_t cueTime = now - m_cueStartTime;

    if (m_isNewCue.exchange(false)) {
        callCueInit(m_cueInitFunctionRef.load(), osc_bundle, m_stateCache, pieceTime.count());
    }

    // 1. Call the update function. `osc_bundle` is modified in-place by Lua.
    // After this call, a Lua table (our draw commands) is left on the top of the Lua stack.
    callCueUpdate(m_cueUpdateFunctionRef.load(), data, osc_bundle, m_stateCache, cueTime.count(), pieceTime.count());

    // --- This is the crucial parsing loop ---
    // 2. We now have a Lua table at the top of the stack (index -1). We parse it into our C++ vector.
    if (m_luaWrapper->isTable(-1))
    {
        m_luaWrapper->pushNil(); // Start iteration
        while (m_luaWrapper->next(-2)) // -2 is the command table
        {
            // The value at -1 is a single command table (e.g., {command="set_color", ...})
            if (m_luaWrapper->isTable(-1))
            {
                DrawCommand cmd;

                // --- Only 'name' is mandatory. 'command' is now optional. ---
                cmd.name = m_luaWrapper->getTableString("name", -1).value_or("");

                if (!cmd.name.empty()) {
                    // Command is now just another optional property.
                    cmd.command = m_luaWrapper->getTableString("command", -1).value_or("");

                    // Parse all other potential properties
                    auto style_str = m_luaWrapper->getTableString("style", -1);
                    if (style_str) {
                        cmd.style = (*style_str == "line") ? DrawingStyle::LINE : DrawingStyle::FILLED;
                    }

                    cmd.color = getTableColor("color", -1);
                    cmd.points = getTablePoints("points", -1);
                    cmd.enabled = m_luaWrapper->getTableBool("enabled", -1);
                    cmd.order = m_luaWrapper->getTableInt("order", -1);
                    cmd.is_static = m_luaWrapper->getTableBool("is_static", -1);
                    cmd.width = m_luaWrapper->getTableDouble("width", -1); // Also update this to getTableDouble
                    cmd.resolution = m_luaWrapper->getTableInt("resolution", -1);

                    draw_commands.push_back(cmd);
                }
            }
            m_luaWrapper->pop(1); // Pop value, keep key for next iteration
        }
    }

    // 3. Pop the return value (the draw_commands table) from the stack to clean up.
    m_luaWrapper->pop(1);
}


// --- Private Helper Methods (Implementations moved from LuaManager.cpp) ---

bool LuaShowRunner::initializeCueSystem(const std::string& cueManagerScriptPath, const std::vector<std::string>& packagePaths, int defaultCueNumber)
{
    m_luaWrapper->getGlobal("package");
    m_luaWrapper->getField("path");
    std::string current_path = m_luaWrapper->getString();
    m_luaWrapper->pop(1);

    for(const auto& path : packagePaths) {
        current_path.append(";" + path);
    }

    m_luaWrapper->push(current_path);
    m_luaWrapper->setField("path");
    m_luaWrapper->pop(1);

    if (m_luaWrapper->loadFile(cueManagerScriptPath) != 0) {
        return false;
    }

    m_luaWrapper->getGlobal("CueManager");
    if (m_luaWrapper->isTable()) {
        m_cueManagerRef = m_luaWrapper->createRef();

        if (defaultCueNumber > 0) {
            std::cout << "Loading default startup cue from config: " << defaultCueNumber << std::endl;
            m_currentCueNumber.store(defaultCueNumber);
            m_isNewCue.store(true);
            m_cueStartTime = sys_clock_t::now();
            loadCue(defaultCueNumber);
        }

        return true;
    } else {
        m_luaWrapper->printError("Global 'CueManager' table not found");
        m_luaWrapper->pop(1);
        return false;
    }
}

void LuaShowRunner::unref(int ref) { // Now takes by value
    if (ref != LUA_NOREF) {
        m_luaWrapper->unref(ref);
    }
}

void LuaShowRunner::loadCue(int cueNumber) { // Now operates directly on members
    if (m_cueManagerRef == LUA_NOREF) return;

    // Atomically swap the current refs with LUA_NOREF and get the old values to unref them.
    unref(m_cueInitFunctionRef.exchange(LUA_NOREF));
    unref(m_cueUpdateFunctionRef.exchange(LUA_NOREF));

    m_luaWrapper->getRef(m_cueManagerRef);
    m_luaWrapper->getField("load_cue");
    m_luaWrapper->pushValue(-2);
    m_luaWrapper->push(cueNumber);

    if (!m_luaWrapper->pcall(2, 1)) {
        m_luaWrapper->pop(1);
        return;
    }

    int newInitRef = LUA_NOREF;
    int newUpdateRef = LUA_NOREF;

    if (m_luaWrapper->isTable()) {
        m_luaWrapper->getField("init");
        if (m_luaWrapper->isFunction()) newInitRef = m_luaWrapper->createRef();
        else m_luaWrapper->pop(1);

        m_luaWrapper->getField("update");
        if (m_luaWrapper->isFunction()) newUpdateRef = m_luaWrapper->createRef();
        else m_luaWrapper->pop(1);
    }
    m_luaWrapper->pop(2);

    // Atomically store the newly created refs for the other thread to see.
    m_cueInitFunctionRef.store(newInitRef);
    m_cueUpdateFunctionRef.store(newUpdateRef);
}

template <typename T>
void LuaShowRunner::pushObjectToLua(T& obj, const char* metatableName) {
    void* userdata = m_luaWrapper->newUserdata(sizeof(T*));
    *static_cast<T**>(userdata) = &obj;
    m_luaWrapper->getMetatable(metatableName);
    m_luaWrapper->setMetatableOnUserdata();
}

void LuaShowRunner::callCueInit(int initFnRef, MapOSC& outputBundle, MapOSC& stateCache, double pieceTime) {
    if (initFnRef == LUA_NOREF) return;
    m_luaWrapper->getRef(initFnRef);
    pushObjectToLua(outputBundle, "cvgl.MapOSC");
    pushObjectToLua(stateCache, "cvgl.MapOSC");
    m_luaWrapper->push(pieceTime);
    m_luaWrapper->pcall(3, 0);
}

void LuaShowRunner::callCueUpdate(int updateFnRef, AnalysisData& data, MapOSC& bundle, MapOSC& stateCache, double cueTime, double pieceTime) {
    if (updateFnRef == LUA_NOREF) return;
    m_luaWrapper->getRef(updateFnRef);
    pushObjectToLua(data, "cvgl.AnalysisData");
    pushObjectToLua(bundle, "cvgl.MapOSC");
    pushObjectToLua(stateCache, "cvgl.MapOSC");
    m_luaWrapper->push(cueTime);
    m_luaWrapper->push(pieceTime);
    m_luaWrapper->pcall(5, 1);
}


std::optional<std::vector<float>> LuaShowRunner::getTableColor(const char* key, int tableIndex) const {
    m_luaWrapper->getField(key, tableIndex);
    if (!m_luaWrapper->isTable()) {
        m_luaWrapper->pop(1);
        return std::nullopt;
    }

    std::vector<float> color_vec;
    m_luaWrapper->pushNil(); // first key
    while (m_luaWrapper->next(-2)) { // table is at -2
        if (m_luaWrapper->isNumber(-1)) {
            color_vec.push_back(m_luaWrapper->getDouble(-1));
        }
        m_luaWrapper->pop(1);
    }
    m_luaWrapper->pop(1); // pop the color table
    return color_vec;
}

std::optional<std::vector<cv::Point2f>> LuaShowRunner::getTablePoints(const char* key, int tableIndex) const {
    m_luaWrapper->getField(key, tableIndex);
    if (!m_luaWrapper->isTable()) {
        m_luaWrapper->pop(1);
        return std::nullopt;
    }

    std::vector<cv::Point2f> points_vec;
    m_luaWrapper->pushNil();
    while (m_luaWrapper->next(-2)) {
        if (m_luaWrapper->isTable(-1)) {
            // Now we can use our own new methods recursively!
            auto x = m_luaWrapper->getTableDouble("x", -1);
            auto y = m_luaWrapper->getTableDouble("y", -1);
            if (x && y) {
                points_vec.emplace_back(static_cast<float>(*x), static_cast<float>(*y));
            }
        }
        m_luaWrapper->pop(1);
    }
    m_luaWrapper->pop(1);
    return points_vec;
}
