#pragma once

#include <string>

namespace micmonitor::ui {

struct AppSettings {
    std::wstring inputDeviceId;
    std::wstring outputDeviceId;
    int volumePercent = 80;
    int prefillMs = 40;
    int periodMs = 0;
    bool exclusive = false;
};

// INI-backed persistence in %LOCALAPPDATA%\MicMonitor\settings.ini.
class SettingsStore {
public:
    static std::wstring FilePath();

    static AppSettings Load();
    static void Save(const AppSettings& settings);
};

} // namespace micmonitor::ui
