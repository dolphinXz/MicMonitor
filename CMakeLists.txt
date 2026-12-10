cmake_minimum_required(VERSION 3.20)

project(MicMonitor
    VERSION 0.4.0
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
# V0.1 console front-end: device enumeration.
# The audio engine/UI split is enforced by keeping micmonitor_core free of
# any console/UI code; src/main.cpp is the throwaway first front-end.
# ---------------------------------------------------------------------------
add_executable(micmonitor src/main.cpp)
target_link_libraries(micmonitor PRIVATE micmonitor_core)

if(MINGW)
    target_link_options(micmonitor PRIVATE -municode)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
