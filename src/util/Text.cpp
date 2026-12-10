#include "util/Text.h"

#include <windows.h>

#include <climits>
#include <vector>

namespace micmonitor::text {

std::string ToUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    if (text.size() > static_cast<size_t>(INT_MAX)) {
        return {};
    }

    const int wideLength = static_cast<int>(text.size());
    const int byteLength = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), wideLength,
                                                 nullptr, 0, nullptr, nullptr);
    if (byteLength <= 0) {
        return {};
    }

    std::string result(static_cast<size_t>(byteLength), '\0');
    const int written = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), wideLength,
                                              result.data(), byteLength, nullptr, nullptr);
    if (written != byteLength) {
        return {};
    }
    return result;
}

std::wstring ToWide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    if (text.size() > static_cast<size_t>(INT_MAX)) {
        return {};
    }

    const int byteLength = static_cast<int>(text.size());
    const int wideLength = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), byteLength,
                                                 nullptr, 0);
    if (wideLength <= 0) {
        return {};
    }

    std::wstring result(static_cast<size_t>(wideLength), L'\0');
    const int written = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), byteLength,
                                              result.data(), wideLength);
    if (written != wideLength) {
        return {};
    }
    return result;
}

} // namespace micmonitor::text
