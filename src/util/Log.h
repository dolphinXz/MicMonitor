#pragma once

#include <string_view>

namespace micmonitor::log {

// Thread-safe diagnostic logger for control/UI threads.
//
// IMPORTANT: never call this from the real-time audio threads. Audio threads
// must not perform file I/O, locks or synchronous logging (see AGENT.md #7).
// Audio threads will only publish telemetry into lock-free structures that a
// non-real-time thread drains and logs.

enum class Level {
    Debug = 0,
    Info,
    Warning,
    Error,
};

void SetMinLevel(Level level) noexcept;

void Write(Level level, std::string_view message) noexcept;

inline void Debug(std::string_view message) { Write(Level::Debug, message); }
inline void Info(std::string_view message) { Write(Level::Info, message); }
inline void Warning(std::string_view message) { Write(Level::Warning, message); }
inline void Error(std::string_view message) { Write(Level::Error, message); }

} // namespace micmonitor::log
