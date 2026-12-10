#pragma once

#include "core/DeviceInfo.h"

#include <string>
#include <string_view>
#include <vector>

namespace micmonitor {

// Pure helpers over device snapshots (no COM, no I/O) so they are unit-testable.

const DeviceInfo* FindDeviceById(const std::vector<DeviceInfo>& devices,
                                 std::wstring_view id) noexcept;

// Human readable label, e.g.
//   "麦克风 (USB Audio) [默认] [通信默认]"
std::wstring BuildDeviceLabel(const DeviceInfo& device);

// Compact format description, e.g. "48000 Hz / 2ch / float32".
// Returns an empty string when the mix format is unknown.
std::wstring DescribeMixFormat(const DeviceMixFormat& format);

} // namespace micmonitor
