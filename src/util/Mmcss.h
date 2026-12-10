#pragma once

#include <windows.h>

namespace micmonitor {

// RAII registration with MMCSS ("Audio" task) for an audio worker thread.
// Construct on the thread that should be promoted. No-op if MMCSS refuses the
// registration; the engine then runs at normal scheduling priority.
class MmcssRegistration {
public:
    MmcssRegistration() noexcept;
    ~MmcssRegistration();

    MmcssRegistration(const MmcssRegistration&) = delete;
    MmcssRegistration& operator=(const MmcssRegistration&) = delete;

    bool IsActive() const noexcept { return handle_ != nullptr; }
    // priority: AVRT_PRIORITY_LOW/NORMAL/HIGH/CRITICAL (see avrt.h).
    bool SetPriority(int priority) noexcept;

private:
    HANDLE handle_ = nullptr;
    DWORD taskIndex_ = 0;
};

} // namespace micmonitor
