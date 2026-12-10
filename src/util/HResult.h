#pragma once

#include <windows.h>

#include <string>

namespace micmonitor::text {

// "0x80070005: 拒绝访问。" style description for diagnostics (control threads only).
std::wstring DescribeHResult(HRESULT hr);

} // namespace micmonitor::text
