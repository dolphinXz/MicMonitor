#pragma once

#include "audio/AudioEngine.h"
#include "core/AudioDeviceEnumerator.h"
#include "core/DeviceChangeMonitor.h"
#include "ui/AppSettings.h"

#include <windows.h>

#include <string>
#include <vector>

namespace micmonitor::ui {

// Native Win32 main window: device selection, start/stop, volume, level meter,
// status line and a system tray icon. Owns the audio engine on the UI thread.
class MainWindow {
public:
    explicit MainWindow(HINSTANCE instance);
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool Create(int showCommand);
    int RunMessageLoop();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                       LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool CreateControls();
    void RecreateFont();
    void ApplyFonts();
    void Layout();
    int Scale(int value) const;

    void RefreshDeviceLists();
    void RebuildCombo(HWND combo, EDataFlow flow, const std::wstring& preferredId);
    const DeviceInfo* SelectedDevice(HWND combo, EDataFlow flow) const;
    std::wstring SelectedDeviceId(HWND combo) const;

    void StartMonitoring();
    void StopMonitoring();
    void UpdateUiState();
    void UpdateFromEngine();
    void DrainDeviceEvents();
    void HandleEngineFailure();
    bool BuildConfig(EngineConfig& config);
    void SetStatus(const std::wstring& text);

    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void ShowFromTray();
    void HideToTray();

    void LoadSettings();
    void SaveSettings();
    void ApplySettingsToControls();

    std::wstring ReadControlText(HWND control) const;
    int ReadIntControl(HWND control, int fallback) const;
    bool ExclusiveChecked() const;

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    HFONT font_ = nullptr;
    HICON appIconLarge_ = nullptr;
    HICON appIconSmall_ = nullptr;

    AudioDeviceEnumerator deviceEnumerator_;
    std::vector<DeviceInfo> devices_;
    AudioEngine engine_;
    DeviceChangeMonitor deviceChanges_;
    AppSettings settings_;
    EngineConfig activeConfig_{};

    bool running_ = false;
    bool exiting_ = false;
    bool trayAdded_ = false;
    bool trayBalloonShown_ = false;
    int recoveryAttempts_ = 0;

    HWND inputLabel_ = nullptr;
    HWND outputLabel_ = nullptr;
    HWND inputCombo_ = nullptr;
    HWND outputCombo_ = nullptr;
    HWND refreshButton_ = nullptr;
    HWND volumeLabel_ = nullptr;
    HWND volumeSlider_ = nullptr;
    HWND volumeValueLabel_ = nullptr;
    HWND prefillLabel_ = nullptr;
    HWND prefillEdit_ = nullptr;
    HWND periodLabel_ = nullptr;
    HWND periodEdit_ = nullptr;
    HWND exclusiveCheck_ = nullptr;
    HWND exclusiveHint_ = nullptr;
    HWND levelLabel_ = nullptr;
    HWND levelBar_ = nullptr;
    HWND statusLabel_ = nullptr;
    HWND hintLabel_ = nullptr;
    HWND startButton_ = nullptr;
    HWND stopButton_ = nullptr;
    HWND quitButton_ = nullptr;
};

} // namespace micmonitor::ui
