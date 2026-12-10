cmake_minimum_required(VERSION 3.20)

project(MicMonitor
    VERSION 1.1.0
    DESCRIPTION "Ultra low latency microphone monitoring for Windows"
    LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "MicMonitor is a Windows-only project.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Keep the build self-describing regardless of the generator.
get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Resource compiler: prefer windres from the same toolchain as the compiler.
if(MINGW AND NOT CMAKE_RC_COMPILER)
    get_filename_component(_mingw_tools_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    if(EXISTS "${_mingw_tools_dir}/windres.exe")
        set(CMAKE_RC_COMPILER "${_mingw_tools_dir}/windres.exe")
    endif()
endif()
enable_language(RC)

# ---------------------------------------------------------------------------
# Core library: audio engine building blocks, no UI dependencies.
# ---------------------------------------------------------------------------
add_library(micmonitor_core STATIC
    src/audio/AudioEngine.cpp
    src/audio/AudioFormat.cpp
    src/audio/DriftController.cpp
    src/audio/FormatConverter.cpp
    src/audio/RingBuffer.cpp
    src/audio/SampleConversion.cpp
    src/audio/WaveFormatUtil.cpp
    src/core/AudioDeviceEnumerator.cpp
    src/core/DeviceChangeMonitor.cpp
    src/core/DeviceUtils.cpp
    src/util/HResult.cpp
    src/util/Log.cpp
    src/util/Mmcss.cpp
    src/util/Text.cpp
)

target_include_directories(micmonitor_core PUBLIC src)

target_compile_definitions(micmonitor_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00   # IAudioClient3 requires Windows 10 SDK declarations
)

# ole32: COM runtime, uuid: standard IID/GUID symbols, avrt: MMCSS.
target_link_libraries(micmonitor_core PUBLIC ole32 uuid avrt)

if(MSVC)
    target_compile_options(micmonitor_core PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(micmonitor_core PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Diagnostic console front-end.
# The audio engine/UI split is enforced by keeping micmonitor_core free of
# any console/UI code.
# ---------------------------------------------------------------------------
add_executable(micmonitor_cli src/main.cpp)
target_link_libraries(micmonitor_cli PRIVATE micmonitor_core)

if(MINGW)
    target_link_options(micmonitor_cli PRIVATE -municode -static)
endif()

# Developer probe: prints device/shared/exclusive period limits per endpoint.
add_executable(wasapi_probe tools/wasapi_probe.cpp)
target_link_libraries(wasapi_probe PRIVATE ole32 uuid)

if(MINGW)
    target_link_options(wasapi_probe PRIVATE -municode -static)
endif()

# ---------------------------------------------------------------------------
# Win32 GUI (V1.0)
# ---------------------------------------------------------------------------
configure_file(src/ui/MicMonitor.rc.in
               ${CMAKE_CURRENT_BINARY_DIR}/MicMonitor.rc @ONLY)

add_executable(MicMonitor WIN32
    src/ui/main_win32.cpp
    src/ui/MainWindow.cpp
    src/ui/AppSettings.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/MicMonitor.rc
)

target_link_libraries(MicMonitor PRIVATE
    micmonitor_core
    comctl32
    shell32
    gdi32
    user32
)

if(MSVC)
    target_compile_options(MicMonitor PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(MicMonitor PRIVATE -Wall -Wextra)
endif()

if(MINGW)
    target_link_options(MicMonitor PRIVATE -municode -static)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Packaging (portable ZIP). A setup.exe requires Inno Setup; the script is in
# installer/micmonitor.iss and is not built by CMake.
# ---------------------------------------------------------------------------
install(TARGETS MicMonitor micmonitor_cli RUNTIME DESTINATION .)
install(FILES README.md DESTINATION .)
install(DIRECTORY docs DESTINATION .)

set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_NAME "MicMonitor")
set(CPACK_PACKAGE_VENDOR "MicMonitor")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "MicMonitor-${PROJECT_VERSION}-win64")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
