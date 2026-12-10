// Win32 GUI entry point (V1.0).

#include "ui/MainWindow.h"

#include <commctrl.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE /*previous*/, PWSTR /*commandLine*/,
                    int showCommand)
{
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult)) {
        ::MessageBoxW(nullptr, L"COM 初始化失败，程序无法启动。", L"MicMonitor",
                      MB_OK | MB_ICONERROR);
        return 1;
    }

    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS;
    ::InitCommonControlsEx(&controls);

    micmonitor::ui::MainWindow window(instance);
    int result = 1;
    if (window.Create(showCommand)) {
        result = window.RunMessageLoop();
    } else {
        ::MessageBoxW(nullptr, L"创建主窗口失败。", L"MicMonitor",
                      MB_OK | MB_ICONERROR);
    }

    ::CoUninitialize();
    return result;
}
