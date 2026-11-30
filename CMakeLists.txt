#
# World-Class Refactoring: Modernized CMakeLists.txt
#
# This version is now 100% correct based on the provided 'ls -R' output.
# It correctly builds the shared 'libcvgl' from 'src/' and then explicitly
# builds each application from its respective directory in 'servers/'.
#

cmake_minimum_required(VERSION 3.19)
project(cvgl)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# --- Default Build Configuration ---
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    message(STATUS "Setting build type to Release as none was specified.")
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# --- Performance Optimization ---
if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-march=native)
    message(STATUS "Enabled native CPU optimizations (-march=native)")
endif()

# --- Build Options ---
option(WITH_BLACKMAGIC "Enable Blackmagic DeckLink SDK support" ON)
option(WITH_CUDA "Enable CUDA support" OFF)

if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
    set(WITH_CUDA FALSE) # CUDA is not supported on modern macOS
endif()

# --- Define Core Directories ---
set(INCLUDE_DIR "${PROJECT_SOURCE_DIR}/include")
set(SOURCE_DIR "${PROJECT_SOURCE_DIR}/src")

# --- GLAD (pre-generated OpenGL 4.1 Core loader) ---
# Files are in extern/glad-files (generated once, committed to repo)
set(GLAD_DIR "${PROJECT_SOURCE_DIR}/extern/glad-files")
add_library(glad STATIC "${GLAD_DIR}/src/glad.c")
target_include_directories(glad PUBLIC "${GLAD_DIR}/include")

# --- Find Core Dependencies ---
find_package(glfw3 3.3 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(OpenCV REQUIRED)
find_package(Eigen3 REQUIRED)

add_subdirectory(extern/efsw)

message(STATUS "OpenCV version: ${OpenCV_VERSION}")
message(STATUS "Eigen3 version: ${Eigen3_VERSION}")

if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
    find_library(FoundationLib CoreFoundation REQUIRED)
endif()


# --- Build Core Static Library (libcvgl) ---
# This correctly grabs only the shared code from the 'src/' directory.
# (Note: GLOB_RECURSE doesn't always catch new files without re-running cmake) 
file(GLOB_RECURSE CORE_SOURCES 
    "src/*.cpp"
    "src/ui/*.cpp" # Ensure UI sources are picked up (glob recursive usually handles this, but being explicit doesn't hurt if src structure changes)
)
# GLAD is now included via target_link_libraries below
# Note: Utility_FFI.cpp is included via glob

# We still exclude the DeckLink source by default; it's added back conditionally.
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*cvglDeckLinkCamera\\.cpp$")

# --- RtMidi Dependency ---
include(FetchContent)
FetchContent_Declare(
    rtmidi
    GIT_REPOSITORY https://github.com/thestk/rtmidi.git
    GIT_TAG        6.0.0
)
# RtMidi options (disable build of test/interactive to save time)
set(RTMIDI_BUILD_TESTING OFF CACHE BOOL "" FORCE)
# Also set global BUILD_TESTING to OFF just to be sure it doesn't inherit true
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(rtmidi)

# --- ImGui Dependency ---
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        docking
)
FetchContent_MakeAvailable(imgui)

# --- ImPlot Dependency (plots window; built into the imgui library below) ---
FetchContent_Declare(
    implot
    GIT_REPOSITORY https://github.com/epezent/implot.git
    GIT_TAG        master
)
FetchContent_MakeAvailable(implot)

add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
    "${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
    "${implot_SOURCE_DIR}/implot.cpp"
    "${implot_SOURCE_DIR}/implot_items.cpp"
)
target_include_directories(imgui PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends" "${implot_SOURCE_DIR}")
target_link_libraries(imgui PUBLIC glfw OpenGL::GL)


add_library(libcvgl STATIC ${CORE_SOURCES})

# --- Link Core Dependencies to libcvgl ---
target_include_directories(libcvgl PUBLIC
        ${INCLUDE_DIR}
        ${OpenCV_INCLUDE_DIRS}
        ${Eigen3_INCLUDE_DIRS}
)

target_link_libraries(libcvgl PUBLIC
        glad
        glfw
        OpenGL::GL
        ${OpenCV_LIBS}
        Eigen3::Eigen
        dl pthread # Common Unix libs
        efsw
        rtmidi
        imgui
)
# --- Find LuaJIT (via Homebrew / pkg-config) ---
find_package(PkgConfig REQUIRED)
pkg_check_modules(LUAJIT REQUIRED luajit)

# Informational messages for debugging the build configuration
message(STATUS "Found LuaJIT version: ${LUAJIT_VERSION}")
message(STATUS "LuaJIT includes: ${LUAJIT_INCLUDE_DIRS}")
message(STATUS "LuaJIT library dirs: ${LUAJIT_LIBRARY_DIRS}")
message(STATUS "LuaJIT libraries: ${LUAJIT_LIBRARIES}")

# Add the include directory to your core library
target_include_directories(libcvgl PUBLIC
        ${LUAJIT_INCLUDE_DIRS}
)

# --- FIX ---
# Explicitly add the directory containing the library files to the linker search path.
# This is the crucial step that resolves the "library not found" error.
target_link_directories(libcvgl PUBLIC
        ${LUAJIT_LIBRARY_DIRS}
)

# Link your core library against LuaJIT
target_link_libraries(libcvgl PUBLIC
        ${LUAJIT_LIBRARIES}
)


if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
    target_link_libraries(libcvgl PRIVATE ${FoundationLib} objc) # objc: the window's own fullscreen
    # cvglViews: the display link that paces the loop, and the display under a window.
    target_link_libraries(libcvgl PRIVATE "-framework CoreVideo" "-framework CoreGraphics")
endif()

# --- Handle Conditional Blackmagic SDK Dependency ---
if(WITH_BLACKMAGIC)
    message(STATUS "Blackmagic support enabled")
    target_compile_definitions(libcvgl PUBLIC WITH_BLACKMAGIC)
    # This path might need adjustment based on where you cloned the SDK
    set(DECKLINK_SDK_ROOT "${PROJECT_SOURCE_DIR}/../Blackmagic DeckLink SDK 12.4")

    if(CMAKE_SYSTEM_NAME MATCHES "Linux")
        set(DECKLINK_PLATFORM_INCLUDE "${DECKLINK_SDK_ROOT}/Examples/Linux")
        set(DECKLINK_SDK_INCLUDE_DIR "${DECKLINK_SDK_ROOT}/Linux/include")
    elseif(CMAKE_SYSTEM_NAME MATCHES "Darwin")
        set(DECKLINK_PLATFORM_INCLUDE "${DECKLINK_SDK_ROOT}/Examples/Mac")
        set(DECKLINK_SDK_INCLUDE_DIR "${DECKLINK_SDK_ROOT}/Mac/include")
    endif()

    target_sources(libcvgl PRIVATE
            "src/camera/cvglDeckLinkCamera.cpp"
            "${DECKLINK_SDK_INCLUDE_DIR}/DeckLinkAPIDispatch.cpp"
            "${DECKLINK_PLATFORM_INCLUDE}/platform.cpp"
    )
    target_include_directories(libcvgl PUBLIC
            ${DECKLINK_SDK_INCLUDE_DIR}
            ${DECKLINK_PLATFORM_INCLUDE}
    )
else()
    message(STATUS "Blackmagic support disabled")
endif()


# --- Build Executables ---
# We now define each executable explicitly to ensure correctness, as their
# source file names and structures are unique.

option(BUILD_LEGACY_APPS "Build legacy applications (cvgl, zhdk, basic)" OFF)

if(BUILD_LEGACY_APPS)
    # --- Build 'cvgl' (The Animism App) ---
    set(APP_DIR "servers/animism")
    file(GLOB CUE_FILES "${APP_DIR}/cues/*.cpp")
    add_executable(cvgl
            "${APP_DIR}/cvgl_main.cpp"
            "${APP_DIR}/cvglMainProcess.cpp"
            ${CUE_FILES}
    )
    target_include_directories(cvgl PRIVATE "${APP_DIR}" "${APP_DIR}/cues")
    target_link_libraries(cvgl PRIVATE libcvgl)
    add_custom_command(TARGET cvgl POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/engine/" "$<TARGET_FILE_DIR:cvgl>/shaders/"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/backup/" "$<TARGET_FILE_DIR:cvgl>/shaders/"
            COMMENT "Copying shaders for cvgl"
    )

    # --- Build 'zhdk' ---
    set(APP_DIR "servers/zhdk")
    file(GLOB CUE_FILES "${APP_DIR}/cues/*.cpp")
    add_executable(zhdk
            "${APP_DIR}/zhdk_main.cpp"
            "${APP_DIR}/zhdkMainProcess.cpp"
            ${CUE_FILES}
    )
    target_include_directories(zhdk PRIVATE "${APP_DIR}" "${APP_DIR}/cues")
    target_link_libraries(zhdk PRIVATE libcvgl)
    add_custom_command(TARGET zhdk POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/engine/" "$<TARGET_FILE_DIR:zhdk>/shaders/"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/backup/" "$<TARGET_FILE_DIR:zhdk>/shaders/"
            COMMENT "Copying shaders for zhdk"
    )

    # --- Build 'basic_app' ---
    set(APP_DIR "servers/basic")
    add_executable(basic_app
            "${APP_DIR}/cvgl-basic_main.cpp"
            "${APP_DIR}/cvgl_MainProcess.cpp"
    )
    target_include_directories(basic_app PRIVATE "${APP_DIR}")
    target_link_libraries(basic_app PRIVATE libcvgl)
    add_custom_command(TARGET basic_app POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/engine/" "$<TARGET_FILE_DIR:basic_app>/shaders/"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_SOURCE_DIR}/shader-lib/backup/" "$<TARGET_FILE_DIR:basic_app>/shaders/"
            COMMENT "Copying shaders for basic_app"
    )
endif()


# --- Build stamp ---
# Regenerated on every build, so lua_core and lua_cli relink each time and the line they print
# at boot always describes the build that just ran. Only those two compile it.
set(BUILD_STAMP_CPP "${CMAKE_BINARY_DIR}/generated/BuildStamp.cpp")
add_custom_target(build_stamp
        COMMAND ${CMAKE_COMMAND}
                -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
                -DOUTPUT=${BUILD_STAMP_CPP}
                -P ${PROJECT_SOURCE_DIR}/scripts/write_build_stamp.cmake
        BYPRODUCTS ${BUILD_STAMP_CPP}
        COMMENT "Stamping build"
)

# --- Build 'lua_core' (The New Lua-driven Server) ---
set(APP_DIR "servers/lua_core")
add_executable(lua_core
        ${BUILD_STAMP_CPP}
        "${APP_DIR}/cvgl_lua_main.cpp"
        "${APP_DIR}/cvgl_lua_MainProcess.cpp"
        "${APP_DIR}/ConfigLoader.cpp"
        "${APP_DIR}/CueAppSetup.cpp"
        "${APP_DIR}/StatusSender.cpp"
        "${APP_DIR}/SettingsDump.cpp"
        "${APP_DIR}/OscTypes.cpp"
        "${APP_DIR}/CameraFactory.cpp"
)
target_include_directories(lua_core PRIVATE "${APP_DIR}")
target_link_libraries(lua_core PRIVATE libcvgl)
add_dependencies(lua_core build_stamp)

# --- Asset Copying for lua_core ---
# This ensures all necessary files are in the build directory at runtime.





# 3. (NEW) Copy the JSON configuration file (Always Update)
add_custom_target(update_config_json ALL
        COMMAND ${CMAKE_COMMAND} -E copy
        "${PROJECT_SOURCE_DIR}/${APP_DIR}/config.json"
        "$<TARGET_FILE_DIR:lua_core>/config.json"
        COMMENT "Updating config.json for lua_core"
)
add_dependencies(lua_core update_config_json)

# --- Build 'lua_cli' (windowless cue runner with a stdin REPL) ---
# See docs/lua-cli-plan.md. ConfigLoader and CueAppSetup live in servers/lua_core, not libcvgl.
add_executable(lua_cli
        ${BUILD_STAMP_CPP}
        "servers/lua_cli/lua_cli_main.cpp"
        "servers/lua_cli/LuaCliProcess.cpp"
        "servers/lua_core/ConfigLoader.cpp"
        "servers/lua_core/CueAppSetup.cpp"
        "servers/lua_core/StatusSender.cpp"
)
target_include_directories(lua_cli PRIVATE "servers/lua_cli" "servers/lua_core")
target_link_libraries(lua_cli PRIVATE libcvgl)
add_dependencies(lua_cli build_stamp)

# --- Build Test Suite ---
# This creates a separate executable for running tests on our library components.
add_executable(cvgl_tests
        "servers/tests/test_main.cpp"
        "servers/lua_core/ConfigLoader.cpp"
        "servers/lua_core/StatusSender.cpp"
        "servers/lua_core/SettingsDump.cpp"
        "servers/lua_core/OscTypes.cpp"
)
target_include_directories(cvgl_tests PRIVATE "servers/lua_core")

# --- Build MIDI Discovery Tool ---
add_executable(midi_probe
        "servers/tools/midi_probe.cpp"
)
target_link_libraries(midi_probe PRIVATE rtmidi)

# --- Build Camera Discovery Tool ---
add_executable(camera_probe
        "servers/tools/camera_probe.mm"
)
target_include_directories(camera_probe PUBLIC 
    ${OpenCV_INCLUDE_DIRS}
)
target_link_libraries(camera_probe PRIVATE 
    ${OpenCV_LIBS}
    "-framework Foundation"
    "-framework AVFoundation"
    "-framework CoreMedia"
    "-framework CoreVideo"
)

# The test suite needs to link against our core library to access its components.
target_link_libraries(cvgl_tests PRIVATE libcvgl)

# --- Asset Copying for Tests (The Correct Way) ---
# These commands are tied to the 'cvgl_tests' target and run as a POST_BUILD
# step. This guarantees that every time the executable is built, it gets the
# latest versions of the Lua scripts it depends on.
add_custom_command(TARGET cvgl_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/lua-lib"      # Source directory
        "$<TARGET_FILE_DIR:cvgl_tests>/lua-lib"      # Destination directory
        COMMENT "Copying Lua library for cvgl_tests"
)

add_custom_command(TARGET cvgl_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/shader-lib"
        "$<TARGET_FILE_DIR:cvgl_tests>/shader-lib"
        COMMENT "Copying shader-lib for cvgl_tests"
)

# 2. Copy the entire directory of test scripts.
add_custom_command(TARGET cvgl_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/servers/tests/lua"      # Source directory
        "$<TARGET_FILE_DIR:cvgl_tests>/servers/tests/lua" # Destination directory
        COMMENT "Copying Lua test scripts for cvgl_tests"
)

# 3. Copy test fixtures
add_custom_command(TARGET cvgl_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/servers/tests/fixtures"
        "$<TARGET_FILE_DIR:cvgl_tests>/fixtures"
        COMMENT "Copying test fixtures for cvgl_tests"
)

# 4. Copy test configuration
add_custom_command(TARGET cvgl_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
        "${PROJECT_SOURCE_DIR}/servers/tests/test_config.json"
        "$<TARGET_FILE_DIR:cvgl_tests>/test_config.json"
        COMMENT "Copying test config for cvgl_tests"
)
