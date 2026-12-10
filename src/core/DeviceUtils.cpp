#include "core/DeviceUtils.h"

namespace micmonitor {

const DeviceInfo* FindDeviceById(const std::vector<DeviceInfo>& devices,
                                 std::wstring_view id) noexcept
{
    if (id.empty()) {
        return nullptr;
    }
    for (const DeviceInfo& device : devices) {
        if (device.id == id) {
            return &device;
        }
    }
    return nullptr;
}

std::wstring BuildDeviceLabel(const DeviceInfo& device)
{
    std::wstring label = device.friendlyName.empty() ? L"(未命名设备)" : device.friendlyName;

    // Many endpoints already embed the adapter name in the friendly name, e.g.
    // "扬声器 (Realtek(R) Audio)"; avoid printing it twice.
    if (!device.adapterName.empty() &&
        device.friendlyName.find(device.adapterName) == std::wstring::npos) {
        label += L" (";
        label += device.adapterName;
        label += L")";
    }
    if (device.isDefaultConsole) {
        label += L" [默认]";
    }
    if (device.isDefaultCommunications) {
        label += L" [通信默认]";
    }
    return label;
}

std::wstring DescribeMixFormat(const DeviceMixFormat& format)
{
    if (format.sampleRate <= 0 || format.channelCount <= 0) {
        return {};
    }

    // Built via concatenation instead of swprintf: %s in wide format strings is
    // interpreted differently by MSVC and UCRT/MinGW and is not portable here.
    std::wstring description = std::to_wstring(format.sampleRate);
    description += L" Hz / ";
    description += std::to_wstring(format.channelCount);
    description += L"ch / ";
    description += format.isFloat ? L"float" : L"pcm";
    description += std::to_wstring(format.bitsPerSample);
    return description;
}

} // namespace micmonitor
