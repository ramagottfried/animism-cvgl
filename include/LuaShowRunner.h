#pragma once

#include "LuaWrapper.h"
#include "MapOSC.hpp"
#include "cvglAnalysisData.hpp"
#include "DrawCommand.hpp"
#include <atomic>
#include <chrono>
#include <string>
#include <vector>
#include <memory>
#include <map>
#include <efsw/efsw.hpp>

class LuaShowRunner {
public:
    // The public API remains clean and simple.
    explicit LuaShowRunner(
        const std::string& cueManagerScriptPath,
        const std::vector<std::string>& packagePaths,
        const std::string& cueDirectory,
        int defaultCueNumber);
    ~LuaShowRunner();

    void processFrame(AnalysisData& data, MapOSC& osc_bundle, std::vector<DrawCommand>& draw_commands);

    void processOSC(const MapOSC& inputBundle);

    std::optional<std::vector<float>> getTableColor(const char* key, int tableIndex = -1) const;
    std::optional<std::vector<cv::Point2f>> getTablePoints(const char* key, int tableIndex = -1) const;

private:

    class CueFileWatcher : public efsw::FileWatchListener
    {
    public:
        // Explicitly bind this listener to its parent LuaShowRunner.
        explicit CueFileWatcher(LuaShowRunner* runner) : m_runner(runner) {}

        // This is the callback that efsw will execute on its own thread.
        void handleFileAction(
            efsw::WatchID watchid,
            const std::string& dir,
            const std::string& filename,
            efsw::Action action,
            std::string oldFilename
        ) override;

    private:
        LuaShowRunner* m_runner;
    };

    std::unique_ptr<efsw::FileWatcher> m_file_watcher;
    std::unique_ptr<CueFileWatcher> m_cue_file_listener;
    efsw::WatchID m_cue_watch_id;
    std::atomic<bool> m_cue_needs_reload = false;
    std::string m_cue_directory;

    // --- Private Helper Methods (Signatures updated for direct member access) ---
    bool initializeCueSystem(const std::string& cueManagerScriptPath, const std::vector<std::string>& packagePaths, int defaultCueNumber);
    void loadCue(int cueNumber);
    void callCueInit(int initFnRef, MapOSC& outputBundle, MapOSC& stateCache, double pieceTime);
    void callCueUpdate(int updateFnRef, AnalysisData& data, MapOSC& bundle, MapOSC& stateCache, MapOSC& drawCmdBundle, double cueTime, double pieceTime);
    void unref(int ref);
    template <typename T>
    void pushObjectToLua(T& obj, const char* metatableName);

    void parseDrawCommandsFromBundle(const MapOSC& bundle, std::vector<DrawCommand>& commands);


    using sys_clock_t = std::chrono::system_clock;
    using timepoint_t = std::chrono::time_point<sys_clock_t>;
    using duration_t = std::chrono::duration<double>;

    // The ShowRunner now OWNS the LuaWrapper directly.
    std::unique_ptr<LuaWrapper> m_luaWrapper;

    // State variables remain the same
    int m_cueManagerRef = LUA_NOREF;
    std::atomic<int> m_cueInitFunctionRef = LUA_NOREF;
    std::atomic<int> m_cueUpdateFunctionRef = LUA_NOREF;
    std::atomic<int> m_currentCueNumber = 0;
    std::atomic<bool> m_isNewCue = false;
    timepoint_t m_pieceStartTime;
    timepoint_t m_cueStartTime;
    MapOSC m_stateCache;
};
