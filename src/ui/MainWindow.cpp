#include "ui/MainWindow.h"

#include "core/DeviceUtils.h"
#include "ui/resource.h"
#include "util/HResult.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cwchar>
#include <iterator>
#include <string>

namespace micmonitor::ui {
namespace {

constexpr wchar_t kClassName[] = L"MicMonitorMainWindow";
constexpr wchar_t kWindowTitle[] = L"MicMonitor - 麦克风返听";
constexpr UINT kTimerId = 1;
constexpr UINT kTrayCallback = WM_APP + 1;
constexpr UINT kTrayIconId = 1;
constexpr int kBaseWidth = 640;
constexpr int kBaseHeight = 344;

enum ControlId : int {
    IDC_INPUT_LABEL = 1001,
    IDC_INPUT_COMBO,
    IDC_OUTPUT_LABEL,
    IDC_OUTPUT_COMBO,
    IDC_REFRESH,
    IDC_VOLUME_LABEL,
    IDC_VOLUME,
    IDC_VOLUME_VALUE,
    IDC_PREFILL_LABEL,
    IDC_PREFILL_EDIT,
    IDC_PERIOD_LABEL,
    IDC_PERIOD_EDIT,
    IDC_EXCLUSIVE_CHECK,
    IDC_EXCLUSIVE_HINT,
    IDC_LEVEL_LABEL,
    IDC_LEVEL,
    IDC_STATUS,
    IDC_START,
    IDC_STOP,
    IDC_QUIT,
    IDC_HINT,
};

enum TrayCommand : int {
    IDM_SHOW = 2001,
    IDM_TRAY_START,
    IDM_TRAY_STOP,
    IDM_TRAY_EXIT,
};

BOOL CALLBACK ApplyFontToChild(HWND child, LPARAM font)
{
    SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), TRUE);
    return TRUE;
}

std::wstring FormatFixed(double value, int digits)
{
    wchar_t buffer[64]{};
    std::swprintf(buffer, std::size(buffer), digits == 1 ? L"%.1f" : L"%.0f", value);
    return buffer;
}

std::wstring FormatSigned(double value)
{
    wchar_t buffer[64]{};
    std::swprintf(buffer, std::size(buffer), L"%+.0f", value);
    return buffer;
}

} // namespace

MainWindow::MainWindow(HINSTANCE instance) : instance_(instance) {}

MainWindow::~MainWindow()
{
    if (font_ != nullptr) {
        ::DeleteObject(font_);
        font_ = nullptr;
    }
}

bool MainWindow::Create(int showCommand)
{
    LoadSettings();

    appIconLarge_ = static_cast<HICON>(::LoadImageW(
        instance_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0,
        LR_DEFAULTSIZE | LR_SHARED));
    appIconSmall_ = static_cast<HICON>(::LoadImageW(
        instance_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, LR_SHARED));

    dpi_ = ::GetDpiForSystem();
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = &MainWindow::WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = ::GetSysColorBrush(COLOR_BTNFACE);
    windowClass.lpszClassName = kClassName;
    windowClass.hIcon = appIconLarge_ != nullptr ? appIconLarge_ : nullptr;
    windowClass.hIconSm = appIconSmall_ != nullptr ? appIconSmall_ : nullptr;
    if (::RegisterClassExW(&windowClass) == 0 &&
        ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    DWORD style = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME;
    RECT rect{0, 0, Scale(kBaseWidth), Scale(kBaseHeight)};
    ::AdjustWindowRectEx(&rect, style, FALSE, 0);

    // Provisional size only; WM_CREATE re-sizes and centers the window once the
    // real window DPI is known (GetDpiForSystem can disagree with it).
    hwnd_ = ::CreateWindowExW(0, kClassName, kWindowTitle, style, CW_USEDEFAULT,
                              CW_USEDEFAULT, rect.right - rect.left,
                              rect.bottom - rect.top, nullptr, nullptr, instance_,
                              this);
    if (hwnd_ == nullptr) {
        return false;
    }

    ::ShowWindow(hwnd_, showCommand == SW_SHOWMINIMIZED ? SW_SHOWMINIMIZED : SW_SHOWNORMAL);
    ::UpdateWindow(hwnd_);
    return true;
}

int MainWindow::RunMessageLoop()
{
    MSG message{};
    while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (::IsDialogMessageW(hwnd_, &message)) {
            continue;
        }
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

LRESULT CALLBACK MainWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                        LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<MainWindow*>(create->lpCreateParams);
        if (self != nullptr) {
            self->hwnd_ = hwnd;
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return TRUE;
    }

    auto* self = reinterpret_cast<MainWindow*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self != nullptr) {
        return self->HandleMessage(message, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE: {
        dpi_ = ::GetDpiForWindow(hwnd_);
        if (dpi_ == 0) {
            dpi_ = 96;
        }

        // Size the window so the base layout fits the actual window DPI, then
        // center it on the work area.
        const DWORD style = static_cast<DWORD>(::GetWindowLongW(hwnd_, GWL_STYLE));
        const DWORD exStyle =
            static_cast<DWORD>(::GetWindowLongW(hwnd_, GWL_EXSTYLE));
        RECT desired{0, 0, Scale(kBaseWidth), Scale(kBaseHeight)};
        ::AdjustWindowRectExForDpi(&desired, style, FALSE, exStyle, dpi_);
        RECT workArea{};
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        const int windowWidth = desired.right - desired.left;
        const int windowHeight = desired.bottom - desired.top;
        const int windowX =
            workArea.left + ((workArea.right - workArea.left) - windowWidth) / 2;
        const int windowY =
            workArea.top + ((workArea.bottom - workArea.top) - windowHeight) / 2;
        ::SetWindowPos(hwnd_, nullptr, windowX, windowY, windowWidth, windowHeight,
                       SWP_NOZORDER | SWP_NOACTIVATE);

        ::SetWindowTextW(hwnd_, kWindowTitle);
        ::SendMessageW(hwnd_, WM_SETICON, ICON_BIG,
                       reinterpret_cast<LPARAM>(appIconLarge_));
        ::SendMessageW(hwnd_, WM_SETICON, ICON_SMALL,
                       reinterpret_cast<LPARAM>(appIconSmall_));

        RecreateFont();
        if (!CreateControls()) {
            return -1;
        }
        ApplySettingsToControls();
        RefreshDeviceLists();
        UpdateUiState();
        AddTrayIcon();

        std::wstring monitorError;
        if (!deviceChanges_.Start(monitorError)) {
            SetStatus(L"设备变化监听不可用: " + monitorError);
        } else {
            SetStatus(L"已停止");
        }

        ::SetTimer(hwnd_, kTimerId, 100, nullptr);
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wParam);
        RecreateFont();
        ApplyFonts();
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        ::SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                       suggested->right - suggested->left,
                       suggested->bottom - suggested->top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        return 0;
    }
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            HideToTray();
        }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerId) {
            UpdateFromEngine();
            DrainDeviceEvents();
        }
        return 0;
    case WM_COMMAND: {
        switch (LOWORD(wParam)) {
        case IDC_START:
        case IDM_TRAY_START:
            StartMonitoring();
            break;
        case IDC_STOP:
        case IDM_TRAY_STOP:
            StopMonitoring();
            break;
        case IDC_REFRESH:
            if (!running_) {
                RefreshDeviceLists();
            }
            break;
        case IDC_EXCLUSIVE_CHECK:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (ExclusiveChecked()) {
                    // Exclusive buffering is ~3 ms; a large shared-mode prefill
                    // would defeat the purpose. 15 ms was the lowest prefill
                    // with zero underruns in 60 s tests.
                    const int prefill =
                        ReadIntControl(prefillEdit_, settings_.prefillMs);
                    if (prefill > 15) {
                        SetWindowTextW(prefillEdit_, L"15");
                    }
                }
                UpdateUiState();
            }
            break;
        case IDC_QUIT:
        case IDM_TRAY_EXIT:
            exiting_ = true;
            ::DestroyWindow(hwnd_);
            break;
        case IDM_SHOW:
            ShowFromTray();
            break;
        default:
            break;
        }
        return 0;
    }
    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == volumeSlider_) {
            const int position =
                static_cast<int>(::SendMessageW(volumeSlider_, TBM_GETPOS, 0, 0));
            SetWindowTextW(volumeValueLabel_,
                           (std::to_wstring(position) + L"%").c_str());
            settings_.volumePercent = position;
            if (running_) {
                engine_.SetVolume(static_cast<float>(position) / 100.0f);
            }
        }
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        ::SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(::GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CLOSE:
        if (exiting_ || !trayAdded_) {
            exiting_ = true;
            ::DestroyWindow(hwnd_);
        } else {
            HideToTray();
        }
        return 0;
    case WM_DESTROY:
        ::KillTimer(hwnd_, kTimerId);
        deviceChanges_.Stop();
        engine_.Stop();
        SaveSettings();
        RemoveTrayIcon();
        if (font_ != nullptr) {
            ::DeleteObject(font_);
            font_ = nullptr;
        }
        ::PostQuitMessage(0);
        return 0;
    case kTrayCallback:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONDBLCLK:
            ShowFromTray();
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowTrayMenu();
            break;
        default:
            break;
        }
        return 0;
    default:
        return ::DefWindowProcW(hwnd_, message, wParam, lParam);
    }
}

int MainWindow::Scale(int value) const
{
    return ::MulDiv(value, static_cast<int>(dpi_), 96);
}

void MainWindow::RecreateFont()
{
    if (font_ != nullptr) {
        ::DeleteObject(font_);
        font_ = nullptr;
    }

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (!::SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
        return;
    }
    LOGFONTW font = metrics.lfMessageFont;
    font.lfHeight = ::MulDiv(font.lfHeight, static_cast<int>(dpi_), 96);
    font_ = ::CreateFontIndirectW(&font);
}

void MainWindow::ApplyFonts()
{
    if (hwnd_ != nullptr && font_ != nullptr) {
        ::EnumChildWindows(hwnd_, &ApplyFontToChild, reinterpret_cast<LPARAM>(font_));
    }
}

bool MainWindow::CreateControls()
{
    const auto create = [this](const wchar_t* className, const wchar_t* text,
                               DWORD style, int id) -> HWND {
        return ::CreateWindowExW(
            0, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    };

    inputLabel_ = create(L"STATIC", L"输入设备:", SS_LEFT | SS_NOPREFIX, IDC_INPUT_LABEL);
    inputCombo_ = create(L"COMBOBOX", L"",
                         CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_INPUT_COMBO);
    outputLabel_ = create(L"STATIC", L"输出设备:", SS_LEFT | SS_NOPREFIX, IDC_OUTPUT_LABEL);
    outputCombo_ = create(L"COMBOBOX", L"",
                          CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_OUTPUT_COMBO);
    refreshButton_ = create(L"BUTTON", L"刷新", BS_PUSHBUTTON | WS_TABSTOP, IDC_REFRESH);

    volumeLabel_ = create(L"STATIC", L"音量:", SS_LEFT | SS_NOPREFIX, IDC_VOLUME_LABEL);
    volumeSlider_ = create(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP,
                           IDC_VOLUME);
    volumeValueLabel_ = create(L"STATIC", L"80%", SS_LEFT | SS_NOPREFIX, IDC_VOLUME_VALUE);

    prefillLabel_ = create(L"STATIC", L"预填(ms):", SS_LEFT | SS_NOPREFIX,
                           IDC_PREFILL_LABEL);
    prefillEdit_ = create(L"EDIT", L"40",
                          ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_PREFILL_EDIT);
    periodLabel_ = create(L"STATIC", L"周期(ms):", SS_LEFT | SS_NOPREFIX,
                          IDC_PERIOD_LABEL);
    periodEdit_ = create(L"EDIT", L"0",
                         ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_PERIOD_EDIT);

    exclusiveCheck_ = create(L"BUTTON", L"独占输出（最低延迟）",
                             BS_AUTOCHECKBOX | WS_TABSTOP, IDC_EXCLUSIVE_CHECK);
    exclusiveHint_ = create(L"STATIC", L"开启后其他应用将无法用该耳机发声（采集仍共享）",
                            SS_LEFT | SS_NOPREFIX, IDC_EXCLUSIVE_HINT);

    levelLabel_ = create(L"STATIC", L"输入电平:", SS_LEFT | SS_NOPREFIX, IDC_LEVEL_LABEL);
    levelBar_ = create(PROGRESS_CLASSW, L"", PBS_SMOOTH, IDC_LEVEL);
    statusLabel_ = create(L"STATIC", L"已停止", SS_LEFT | SS_NOPREFIX, IDC_STATUS);
    hintLabel_ = create(L"STATIC",
                        L"关闭窗口将最小化到系统托盘。请佩戴耳机，避免扬声器啸叫。",
                        SS_LEFT | SS_NOPREFIX, IDC_HINT);

    startButton_ = create(L"BUTTON", L"开始返听",
                          BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_START);
    stopButton_ = create(L"BUTTON", L"停止返听", BS_PUSHBUTTON | WS_TABSTOP, IDC_STOP);
    quitButton_ = create(L"BUTTON", L"退出", BS_PUSHBUTTON | WS_TABSTOP, IDC_QUIT);

    if (inputLabel_ == nullptr || inputCombo_ == nullptr || outputCombo_ == nullptr ||
        refreshButton_ == nullptr || volumeSlider_ == nullptr ||
        volumeValueLabel_ == nullptr || prefillEdit_ == nullptr ||
        periodEdit_ == nullptr || exclusiveCheck_ == nullptr ||
        levelBar_ == nullptr || statusLabel_ == nullptr ||
        startButton_ == nullptr || stopButton_ == nullptr || quitButton_ == nullptr) {
        return false;
    }

    ::SendMessageW(volumeSlider_, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    ::SendMessageW(volumeSlider_, TBM_SETTICFREQ, 10, 0);
    ::SendMessageW(levelBar_, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    ::SendMessageW(levelBar_, PBM_SETPOS, 0, 0);

    ApplyFonts();
    Layout();
    return true;
}

void MainWindow::Layout()
{
    if (hwnd_ == nullptr) {
        return;
    }

    const int margin = Scale(16);
    const int labelWidth = Scale(76);
    const int rowHeight = Scale(24);
    const int comboWidth = Scale(424);
    const int refreshWidth = Scale(88);
    const int buttonWidth = Scale(120);
    const int buttonHeight = Scale(32);

    // Row 1: input device.
    const int row1 = Scale(16);
    ::MoveWindow(inputLabel_, margin, row1 + Scale(4), labelWidth, rowHeight, TRUE);
    ::MoveWindow(inputCombo_, margin + labelWidth + Scale(4), row1, comboWidth,
                 Scale(200), TRUE);
    ::MoveWindow(refreshButton_, margin + labelWidth + comboWidth + Scale(12), row1,
                 refreshWidth, rowHeight, TRUE);

    // Row 2: output device.
    const int row2 = Scale(56);
    ::MoveWindow(outputLabel_, margin, row2 + Scale(4), labelWidth, rowHeight, TRUE);
    ::MoveWindow(outputCombo_, margin + labelWidth + Scale(4), row2, comboWidth,
                 Scale(200), TRUE);

    // Row 3: volume, prefill and period.
    const int row3 = Scale(96);
    ::MoveWindow(volumeLabel_, margin, row3 + Scale(6), Scale(44), rowHeight, TRUE);
    ::MoveWindow(volumeSlider_, margin + Scale(48), row3, Scale(180), Scale(28), TRUE);
    ::MoveWindow(volumeValueLabel_, margin + Scale(232), row3 + Scale(4), Scale(48),
                 rowHeight, TRUE);
    ::MoveWindow(prefillLabel_, Scale(300), row3 + Scale(6), Scale(68), rowHeight, TRUE);
    ::MoveWindow(prefillEdit_, Scale(370), row3, Scale(56), Scale(24), TRUE);
    ::MoveWindow(periodLabel_, Scale(436), row3 + Scale(6), Scale(68), rowHeight, TRUE);
    ::MoveWindow(periodEdit_, Scale(506), row3, Scale(56), Scale(24), TRUE);

    // Row 4: exclusive-mode opt-in.
    const int row4 = Scale(132);
    ::MoveWindow(exclusiveCheck_, margin, row4, Scale(190), Scale(24), TRUE);
    ::MoveWindow(exclusiveHint_, Scale(212), row4 + Scale(2), Scale(404),
                 Scale(20), TRUE);

    // Row 5: input level meter.
    const int row5 = Scale(168);
    ::MoveWindow(levelLabel_, margin, row5 + Scale(2), labelWidth, rowHeight, TRUE);
    ::MoveWindow(levelBar_, margin + labelWidth + Scale(4), row5,
                 Scale(520), Scale(22), TRUE);

    // Row 6: status.
    const int row6 = Scale(204);
    ::MoveWindow(statusLabel_, margin, row6, Scale(600), Scale(52), TRUE);

    // Row 7: buttons.
    const int row7 = Scale(268);
    ::MoveWindow(startButton_, Scale(96), row7, buttonWidth, buttonHeight, TRUE);
    ::MoveWindow(stopButton_, Scale(228), row7, buttonWidth, buttonHeight, TRUE);
    ::MoveWindow(quitButton_, Scale(528), row7, Scale(88), buttonHeight, TRUE);

    // Row 8: hint.
    ::MoveWindow(hintLabel_, margin, Scale(312), Scale(600), Scale(20), TRUE);
}

void MainWindow::LoadSettings()
{
    settings_ = SettingsStore::Load();
}

void MainWindow::SaveSettings()
{
    if (inputCombo_ == nullptr || outputCombo_ == nullptr ||
        volumeSlider_ == nullptr) {
        return;
    }

    const std::wstring inputId = SelectedDeviceId(inputCombo_);
    const std::wstring outputId = SelectedDeviceId(outputCombo_);
    if (!inputId.empty()) {
        settings_.inputDeviceId = inputId;
    }
    if (!outputId.empty()) {
        settings_.outputDeviceId = outputId;
    }

    const int volume =
        static_cast<int>(::SendMessageW(volumeSlider_, TBM_GETPOS, 0, 0));
    settings_.volumePercent = std::clamp(volume, 0, 100);
    settings_.prefillMs =
        std::clamp(ReadIntControl(prefillEdit_, settings_.prefillMs), 5, 1000);
    settings_.periodMs =
        std::clamp(ReadIntControl(periodEdit_, settings_.periodMs), 0, 1000);
    settings_.exclusive = ExclusiveChecked();

    SettingsStore::Save(settings_);
}

void MainWindow::ApplySettingsToControls()
{
    if (volumeSlider_ == nullptr) {
        return;
    }
    ::SendMessageW(volumeSlider_, TBM_SETPOS, TRUE, settings_.volumePercent);
    SetWindowTextW(volumeValueLabel_,
                   (std::to_wstring(settings_.volumePercent) + L"%").c_str());
    SetWindowTextW(prefillEdit_, std::to_wstring(settings_.prefillMs).c_str());
    SetWindowTextW(periodEdit_, std::to_wstring(settings_.periodMs).c_str());
    if (exclusiveCheck_ != nullptr) {
        ::SendMessageW(exclusiveCheck_, BM_SETCHECK,
                       settings_.exclusive ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

bool MainWindow::ExclusiveChecked() const
{
    return exclusiveCheck_ != nullptr &&
           ::SendMessageW(exclusiveCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void MainWindow::RefreshDeviceLists()
{
    if (inputCombo_ == nullptr || outputCombo_ == nullptr) {
        return;
    }

    std::wstring preferredInput = SelectedDeviceId(inputCombo_);
    std::wstring preferredOutput = SelectedDeviceId(outputCombo_);
    if (preferredInput.empty()) {
        preferredInput = settings_.inputDeviceId;
    }
    if (preferredOutput.empty()) {
        preferredOutput = settings_.outputDeviceId;
    }

    const HRESULT hr = deviceEnumerator_.Refresh();
    if (FAILED(hr)) {
        SetStatus(L"设备枚举失败");
        return;
    }
    devices_ = deviceEnumerator_.Devices();

    RebuildCombo(inputCombo_, eCapture, preferredInput);
    RebuildCombo(outputCombo_, eRender, preferredOutput);
}

void MainWindow::RebuildCombo(HWND combo, EDataFlow flow,
                              const std::wstring& preferredId)
{
    ::SendMessageW(combo, CB_RESETCONTENT, 0, 0);

    int itemCount = 0;
    int selectIndex = -1;
    int defaultIndex = -1;

    for (size_t i = 0; i < devices_.size(); ++i) {
        const DeviceInfo& device = devices_[i];
        if (device.flow != flow) {
            continue;
        }

        const std::wstring label = BuildDeviceLabel(device);
        const LRESULT index = ::SendMessageW(
            combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (index == CB_ERR) {
            continue;
        }
        ::SendMessageW(combo, CB_SETITEMDATA, index, static_cast<LPARAM>(i));

        if (!preferredId.empty() && device.id == preferredId) {
            selectIndex = static_cast<int>(index);
        }
        if (defaultIndex < 0 &&
            (device.isDefaultConsole || device.isDefaultCommunications)) {
            defaultIndex = static_cast<int>(index);
        }
        ++itemCount;
    }

    if (selectIndex < 0) {
        selectIndex = defaultIndex >= 0 ? defaultIndex : (itemCount > 0 ? 0 : -1);
    }
    ::SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(selectIndex), 0);
}

const DeviceInfo* MainWindow::SelectedDevice(HWND combo, EDataFlow flow) const
{
    if (combo == nullptr) {
        return nullptr;
    }
    const int selection =
        static_cast<int>(::SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (selection == CB_ERR) {
        return nullptr;
    }
    const LRESULT itemData =
        ::SendMessageW(combo, CB_GETITEMDATA, selection, 0);
    if (itemData == CB_ERR || itemData < 0) {
        return nullptr;
    }
    const size_t index = static_cast<size_t>(itemData);
    if (index >= devices_.size()) {
        return nullptr;
    }
    const DeviceInfo& device = devices_[index];
    return device.flow == flow ? &device : nullptr;
}

std::wstring MainWindow::SelectedDeviceId(HWND combo) const
{
    if (combo == nullptr) {
        return {};
    }
    const int selection =
        static_cast<int>(::SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (selection == CB_ERR) {
        return {};
    }
    const LRESULT itemData =
        ::SendMessageW(combo, CB_GETITEMDATA, selection, 0);
    if (itemData == CB_ERR || itemData < 0) {
        return {};
    }
    const size_t index = static_cast<size_t>(itemData);
    if (index >= devices_.size()) {
        return {};
    }
    return devices_[index].id;
}

bool MainWindow::BuildConfig(EngineConfig& config)
{
    const DeviceInfo* capture = SelectedDevice(inputCombo_, eCapture);
    const DeviceInfo* render = SelectedDevice(outputCombo_, eRender);
    if (capture == nullptr || render == nullptr) {
        ::MessageBoxW(hwnd_, L"请选择输入和输出设备。", L"MicMonitor",
                      MB_OK | MB_ICONWARNING);
        return false;
    }

    const int prefill = std::clamp(
        ReadIntControl(prefillEdit_, settings_.prefillMs), 5, 1000);
    const int period = std::clamp(
        ReadIntControl(periodEdit_, settings_.periodMs), 0, 1000);
    const int volume =
        static_cast<int>(::SendMessageW(volumeSlider_, TBM_GETPOS, 0, 0));

    settings_.inputDeviceId = capture->id;
    settings_.outputDeviceId = render->id;
    settings_.volumePercent = std::clamp(volume, 0, 100);
    settings_.prefillMs = prefill;
    settings_.periodMs = period;

    config = EngineConfig{};
    config.inputDeviceId = capture->id;
    config.outputDeviceId = render->id;
    config.volume = static_cast<float>(std::clamp(volume, 0, 100)) / 100.0f;
    config.prefillMs = prefill;
    config.preferredPeriodMs = period;
    config.useLowLatency = true;
    // Exclusive output only: Realtek's exclusive capture path overlaps packets
    // on this driver, while exclusive rendering is reliable.
    settings_.exclusive = ExclusiveChecked();
    config.exclusiveCapture = false;
    config.exclusiveRender = settings_.exclusive;
    return true;
}

void MainWindow::StartMonitoring()
{
    if (running_) {
        return;
    }

    EngineConfig config;
    if (!BuildConfig(config)) {
        return;
    }

    ::SetCursor(::LoadCursorW(nullptr, IDC_WAIT));
    std::wstring error;
    const bool started = engine_.Start(config, error);
    ::SetCursor(::LoadCursorW(nullptr, IDC_ARROW));

    if (!started) {
        ::MessageBoxW(hwnd_, error.c_str(), L"启动返听失败", MB_OK | MB_ICONERROR);
        SetStatus(L"启动返听失败");
        return;
    }

    activeConfig_ = config;
    running_ = true;
    recoveryAttempts_ = 0;
    SaveSettings();
    UpdateUiState();
    SetStatus(L"返听已开启");
}

void MainWindow::StopMonitoring()
{
    if (!running_) {
        return;
    }
    engine_.Stop();
    running_ = false;
    UpdateUiState();
    ::SendMessageW(levelBar_, PBM_SETPOS, 0, 0);
    SetStatus(L"返听已停止");
}

void MainWindow::UpdateUiState()
{
    ::EnableWindow(startButton_, !running_);
    ::EnableWindow(stopButton_, running_);
    ::EnableWindow(inputCombo_, !running_);
    ::EnableWindow(outputCombo_, !running_);
    ::EnableWindow(refreshButton_, !running_);
    ::EnableWindow(prefillEdit_, !running_);
    ::EnableWindow(periodEdit_, !running_ && !ExclusiveChecked());
    ::EnableWindow(exclusiveCheck_, !running_);
    ::EnableWindow(volumeSlider_, TRUE);
}

void MainWindow::UpdateFromEngine()
{
    if (!running_) {
        ::SendMessageW(levelBar_, PBM_SETPOS, 0, 0);
        return;
    }

    const EngineStats stats = engine_.GetStats();
    if (stats.fatalHResult != 0) {
        HandleEngineFailure();
        return;
    }

    const float peak = stats.peakLevel;
    const float decibels = peak > 1e-7f ? 20.0f * std::log10(peak) : -100.0f;
    const int position = std::clamp(
        static_cast<int>(std::lround((decibels + 60.0f) / 60.0f * 100.0f)), 0, 100);
    ::SendMessageW(levelBar_, PBM_SETPOS, static_cast<WPARAM>(position), 0);
    const WPARAM state = position >= 95 ? PBST_ERROR
                                         : (position >= 80 ? PBST_PAUSED : PBST_NORMAL);
    ::SendMessageW(levelBar_, PBM_SETSTATE, state, 0);

    const double ringMs = stats.renderSampleRate > 0
                              ? static_cast<double>(stats.ringFrames) * 1000.0 /
                                    stats.renderSampleRate
                              : 0.0;

    std::wstring status = L"运行中  |  缓冲 ";
    status += FormatFixed(ringMs, 1);
    status += L" ms  |  欠载 ";
    status += std::to_wstring(stats.underrunFrames);
    status += L"  |  时钟 ";
    status += FormatSigned(stats.driftCorrectionPpm);
    status += L" ppm  |  ";
    status += (stats.captureExclusive || stats.renderExclusive)
                  ? L"独占"
                  : (stats.renderUsingAudioClient3 ? L"IAudioClient3"
                                                   : L"IAudioClient");
    if (stats.renderPeriodFrames > 0 && stats.renderSampleRate > 0) {
        status += L" 周期 ";
        status += FormatFixed(static_cast<double>(stats.renderPeriodFrames) * 1000.0 /
                                  stats.renderSampleRate,
                              1);
        status += L" ms";
    }
    SetStatus(status);
}

void MainWindow::DrainDeviceEvents()
{
    bool listChanged = false;
    bool selectionLost = false;

    for (const DeviceChangeEvent& event : deviceChanges_.ConsumeEvents()) {
        switch (event.kind) {
        case DeviceChangeEvent::Kind::Added:
        case DeviceChangeEvent::Kind::Removed:
        case DeviceChangeEvent::Kind::StateChanged:
            listChanged = true;
            if (running_ &&
                (event.deviceId == activeConfig_.inputDeviceId ||
                 event.deviceId == activeConfig_.outputDeviceId)) {
                if (event.kind == DeviceChangeEvent::Kind::Removed ||
                    (event.kind == DeviceChangeEvent::Kind::StateChanged &&
                     (event.newState & DEVICE_STATE_ACTIVE) == 0)) {
                    selectionLost = true;
                }
            }
            break;
        case DeviceChangeEvent::Kind::DefaultChanged:
            listChanged = true;
            break;
        }
    }

    if (listChanged) {
        RefreshDeviceLists();
    }
    if (selectionLost && running_) {
        StopMonitoring();
        SetStatus(L"所选设备已断开，返听已停止");
        ::MessageBoxW(hwnd_, L"所选音频设备已断开或停用，返听已停止。", L"MicMonitor",
                      MB_OK | MB_ICONWARNING);
    }
}

void MainWindow::HandleEngineFailure()
{
    const EngineStats stats = engine_.GetStats();
    const HRESULT failure = static_cast<HRESULT>(stats.fatalHResult);
    engine_.Stop();
    running_ = false;

    deviceEnumerator_.Refresh();
    const bool devicesPresent =
        FindDeviceById(deviceEnumerator_.Devices(), activeConfig_.inputDeviceId) !=
            nullptr &&
        FindDeviceById(deviceEnumerator_.Devices(), activeConfig_.outputDeviceId) !=
            nullptr;

    if (devicesPresent && recoveryAttempts_ < 1) {
        ++recoveryAttempts_;
        std::wstring error;
        if (engine_.Start(activeConfig_, error)) {
            running_ = true;
            UpdateUiState();
            SetStatus(L"音频流异常，已自动恢复");
            return;
        }
    }

    UpdateUiState();
    ::SendMessageW(levelBar_, PBM_SETPOS, 0, 0);
    SetStatus(L"音频流异常，返听已停止");

    std::wstring message = L"音频流发生异常，返听已停止。\n\n";
    message += text::DescribeHResult(failure);
    ::MessageBoxW(hwnd_, message.c_str(), L"MicMonitor", MB_OK | MB_ICONERROR);

    RefreshDeviceLists();
}

void MainWindow::SetStatus(const std::wstring& text)
{
    if (statusLabel_ != nullptr) {
        SetWindowTextW(statusLabel_, text.c_str());
    }
}

void MainWindow::AddTrayIcon()
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_;
    data.uID = kTrayIconId;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = kTrayCallback;
    data.hIcon = appIconSmall_ != nullptr ? appIconSmall_
                                          : ::LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(data.szTip, L"MicMonitor 麦克风返听",
              static_cast<int>(std::size(data.szTip)));
    trayAdded_ = ::Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
}

void MainWindow::RemoveTrayIcon()
{
    if (!trayAdded_) {
        return;
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_;
    data.uID = kTrayIconId;
    ::Shell_NotifyIconW(NIM_DELETE, &data);
    trayAdded_ = false;
}

void MainWindow::ShowTrayMenu()
{
    HMENU menu = ::CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    ::AppendMenuW(menu, MF_STRING, IDM_SHOW, L"显示主窗口");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING | (running_ ? MF_GRAYED : 0), IDM_TRAY_START,
                  L"开始返听");
    ::AppendMenuW(menu, MF_STRING | (running_ ? 0 : MF_GRAYED), IDM_TRAY_STOP,
                  L"停止返听");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"退出");

    POINT cursor{};
    ::GetCursorPos(&cursor);
    ::SetForegroundWindow(hwnd_);
    ::TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, hwnd_, nullptr);
    ::DestroyMenu(menu);
    ::PostMessageW(hwnd_, WM_NULL, 0, 0);
}

void MainWindow::ShowFromTray()
{
    ::ShowWindow(hwnd_, SW_SHOW);
    ::ShowWindow(hwnd_, SW_RESTORE);
    ::SetForegroundWindow(hwnd_);
}

void MainWindow::HideToTray()
{
    ::ShowWindow(hwnd_, SW_HIDE);

    if (trayAdded_ && !trayBalloonShown_) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = hwnd_;
        data.uID = kTrayIconId;
        data.uFlags = NIF_INFO;
        lstrcpynW(data.szInfoTitle, L"MicMonitor",
                  static_cast<int>(std::size(data.szInfoTitle)));
        lstrcpynW(data.szInfo, L"仍在后台运行，双击托盘图标恢复窗口。",
                  static_cast<int>(std::size(data.szInfo)));
        data.dwInfoFlags = NIIF_INFO;
        ::Shell_NotifyIconW(NIM_MODIFY, &data);
        trayBalloonShown_ = true;
    }
}

std::wstring MainWindow::ReadControlText(HWND control) const
{
    if (control == nullptr) {
        return {};
    }
    const int length = ::GetWindowTextLengthW(control);
    if (length <= 0) {
        return {};
    }
    std::wstring text(static_cast<size_t>(length), L'\0');
    ::GetWindowTextW(control, text.data(), length + 1);
    return text;
}

int MainWindow::ReadIntControl(HWND control, int fallback) const
{
    const std::wstring text = ReadControlText(control);
    if (text.empty()) {
        return fallback;
    }
    wchar_t* end = nullptr;
    const long value = std::wcstol(text.c_str(), &end, 10);
    if (end == text.c_str()) {
        return fallback;
    }
    return static_cast<int>(value);
}

} // namespace micmonitor::ui
