// V0.1 front-end: enumerate WASAPI endpoints and print them.
//
// This is intentionally a throwaway console UI. The audio engine lives in
// micmonitor_core and has no knowledge of how it is presented.

#include "core/AudioDeviceEnumerator.h"
#include "core/DeviceUtils.h"
#include "util/HResult.h"
#include "util/Log.h"
#include "util/Text.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

using micmonitor::AudioDeviceEnumerator;
using micmonitor::BuildDeviceLabel;
using micmonitor::DescribeMixFormat;
using micmonitor::DeviceInfo;
namespace text = micmonitor::text;

class ComApartment {
public:
    ComApartment() : hr_(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment()
    {
        if (SUCCEEDED(hr_)) {
            ::CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

    HRESULT Result() const noexcept { return hr_; }
    bool Usable() const noexcept { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT hr_;
};

void PrintDevices(const std::vector<DeviceInfo>& devices, EDataFlow flow, const wchar_t* title)
{
    std::printf("\n=== %s ===\n", text::ToUtf8(title).c_str());

    int shown = 0;
    for (const DeviceInfo& device : devices) {
        if (device.flow != flow) {
            continue;
        }
        const std::string label = text::ToUtf8(BuildDeviceLabel(device));
        const std::string format = text::ToUtf8(DescribeMixFormat(device.mixFormat));
        std::printf("  [%d] %s", shown, label.c_str());
        if (!format.empty()) {
            std::printf("  -  %s", format.c_str());
        }
        std::printf("\n  id: %s\n", text::ToUtf8(device.id).c_str());
        ++shown;
    }
    if (shown == 0) {
        std::printf("  (无)\n");
    }
}

void PrintDefault(const AudioDeviceEnumerator& enumerator, EDataFlow flow, ERole role,
                  const char* title)
{
    const DeviceInfo* device = enumerator.DefaultDevice(flow, role);
    std::printf("%-24s %s\n", title,
                device != nullptr ? text::ToUtf8(BuildDeviceLabel(*device)).c_str() : "(无)");
}

} // namespace

int wmain(int /*argc*/, wchar_t** /*argv*/)
{
    ::SetConsoleOutputCP(CP_UTF8);
    micmonitor::log::SetMinLevel(micmonitor::log::Level::Info);

    ComApartment com;
    if (!com.Usable()) {
        micmonitor::log::Error("COM 初始化失败 (" + text::ToUtf8(text::DescribeHResult(com.Result())) + ")");
        return 1;
    }

    AudioDeviceEnumerator enumerator;
    const HRESULT hr = enumerator.Refresh();
    if (FAILED(hr)) {
        micmonitor::log::Error("设备枚举失败 (" + text::ToUtf8(text::DescribeHResult(hr)) + ")");
        micmonitor::log::Error(text::ToUtf8(enumerator.LastError()));
        return 1;
    }

    const std::vector<DeviceInfo>& devices = enumerator.Devices();
    micmonitor::log::Info("共发现 " + std::to_string(devices.size()) + " 个活动音频端点");

    PrintDevices(devices, eRender, L"输出设备 (Render)");
    PrintDevices(devices, eCapture, L"输入设备 (Capture)");

    std::printf("\n=== 默认设备 ===\n");
    PrintDefault(enumerator, eRender, eConsole, "输出 / 控制台:");
    PrintDefault(enumerator, eRender, eCommunications, "输出 / 通信:");
    PrintDefault(enumerator, eCapture, eConsole, "输入 / 控制台:");
    PrintDefault(enumerator, eCapture, eCommunications, "输入 / 通信:");

    std::printf("\n");
    return 0;
}
