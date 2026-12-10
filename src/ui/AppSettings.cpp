#include "ui/AppSettings.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <array>

namespace micmonitor::ui {
namespace {

constexpr wchar_t kSection[] = L"audio";
constexpr size_t kDeviceIdBufferChars = 512;

std::wstring ReadString(const wchar_t* key, const wchar_t* filePath)
{
    std::array<wchar_t, kDeviceIdBufferChars> buffer{};
    const DWORD length = ::GetPrivateProfileStringW(
        kSection, key, L"", buffer.data(), static_cast<DWORD>(buffer.size()), filePath);
    if (length == 0) {
        return {};
    }
    return std::wstring(buffer.data(), length);
}

int ReadInt(const wchar_t* key, int fallback, const wchar_t* filePath)
{
    return static_cast<int>(::GetPrivateProfileIntW(kSection, key, fallback, filePath));
}

void WriteValue(const wchar_t* key, const std::wstring& value, const wchar_t* filePath)
{
    ::WritePrivateProfileStringW(kSection, key, value.c_str(), filePath);
}

} // namespace

std::wstring SettingsStore::FilePath()
{
    wchar_t localAppData[MAX_PATH]{};
    if (FAILED(::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                  nullptr, SHGFP_TYPE_CURRENT, localAppData))) {
        return {};
    }

    std::wstring directory = localAppData;
    directory += L"\\MicMonitor";
    ::CreateDirectoryW(directory.c_str(), nullptr); // ERROR_ALREADY_EXISTS is fine

    return directory + L"\\settings.ini";
}

AppSettings SettingsStore::Load()
{
    AppSettings settings;
    const std::wstring path = FilePath();
    if (path.empty()) {
        return settings;
    }

    settings.inputDeviceId = ReadString(L"inputDeviceId", path.c_str());
    settings.outputDeviceId = ReadString(L"outputDeviceId", path.c_str());
    settings.volumePercent =
        std::clamp(ReadInt(L"volumePercent", settings.volumePercent, path.c_str()), 0, 100);
    settings.prefillMs =
        std::clamp(ReadInt(L"prefillMs", settings.prefillMs, path.c_str()), 5, 1000);
    settings.periodMs =
        std::clamp(ReadInt(L"periodMs", settings.periodMs, path.c_str()), 0, 1000);
    settings.exclusive = ReadInt(L"exclusive", 0, path.c_str()) != 0;
    return settings;
}

void SettingsStore::Save(const AppSettings& settings)
{
    const std::wstring path = FilePath();
    if (path.empty()) {
        return;
    }

    WriteValue(L"inputDeviceId", settings.inputDeviceId, path.c_str());
    WriteValue(L"outputDeviceId", settings.outputDeviceId, path.c_str());
    WriteValue(L"volumePercent", std::to_wstring(settings.volumePercent), path.c_str());
    WriteValue(L"prefillMs", std::to_wstring(settings.prefillMs), path.c_str());
    WriteValue(L"periodMs", std::to_wstring(settings.periodMs), path.c_str());
    WriteValue(L"exclusive", settings.exclusive ? L"1" : L"0", path.c_str());
}

} // namespace micmonitor::ui
