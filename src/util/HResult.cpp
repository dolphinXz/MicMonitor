#include "util/HResult.h"

#include <cstdio>
#include <iterator>

namespace micmonitor::text {

std::wstring DescribeHResult(HRESULT hr)
{
    wchar_t code[24]{};
    std::swprintf(code, std::size(code), L"0x%08lX", static_cast<unsigned long>(hr));

    wchar_t* systemText = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(hr), 0,
        reinterpret_cast<LPWSTR>(&systemText), 0, nullptr);

    std::wstring result(code);
    if (length != 0 && systemText != nullptr) {
        std::wstring message(systemText, length);
        while (!message.empty() &&
               (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ')) {
            message.pop_back();
        }
        if (!message.empty()) {
            result += L": ";
            result += message;
        }
    }
    if (systemText != nullptr) {
        ::LocalFree(systemText);
    }
    return result;
}

} // namespace micmonitor::text
