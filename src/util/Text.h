#pragma once

#include <string>
#include <string_view>

namespace micmonitor::text {

// UTF-8 <-> UTF-16 helpers. Device names on Windows are UTF-16 (BSTR/LPWSTR),
// console/log output is UTF-8. These functions never throw; invalid input
// yields an empty string.

std::string ToUtf8(std::wstring_view text);
std::wstring ToWide(std::string_view text);

} // namespace micmonitor::text
