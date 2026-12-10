#include "util/Mmcss.h"

#include <avrt.h>

namespace micmonitor {

MmcssRegistration::MmcssRegistration() noexcept
{
    handle_ = ::AvSetMmThreadCharacteristicsW(L"Audio", &taskIndex_);
}

MmcssRegistration::~MmcssRegistration()
{
    if (handle_ != nullptr) {
        ::AvRevertMmThreadCharacteristics(handle_);
        handle_ = nullptr;
    }
}

bool MmcssRegistration::SetPriority(int priority) noexcept
{
    if (handle_ == nullptr) {
        return false;
    }
    return ::AvSetMmThreadPriority(handle_, static_cast<AVRT_PRIORITY>(priority)) != FALSE;
}

} // namespace micmonitor
