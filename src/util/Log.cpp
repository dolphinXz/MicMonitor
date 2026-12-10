#include "util/Log.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>

namespace micmonitor::log {
namespace {

std::atomic<Level> g_minLevel{Level::Info};
std::mutex g_writeMutex;

const char* LevelTag(Level level) noexcept
{
    switch (level) {
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO ";
    case Level::Warning: return "WARN ";
    case Level::Error: return "ERROR";
    }
    return "?????";
}

} // namespace

void SetMinLevel(Level level) noexcept
{
    g_minLevel.store(level, std::memory_order_relaxed);
}

void Write(Level level, std::string_view message) noexcept
{
    if (level < g_minLevel.load(std::memory_order_relaxed)) {
        return;
    }

    SYSTEMTIME now{};
    ::GetLocalTime(&now);

    const std::lock_guard<std::mutex> lock(g_writeMutex);
    std::array<char, 32> stamp{};
    std::snprintf(stamp.data(), stamp.size(), "%02u:%02u:%02u.%03u",
                  now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);

    std::fprintf(stdout, "[%s][%s] %.*s\n", stamp.data(), LevelTag(level),
                 static_cast<int>(message.size()), message.data());
    std::fflush(stdout);
}

} // namespace micmonitor::log
