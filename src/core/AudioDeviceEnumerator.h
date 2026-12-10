#pragma once

#include "core/DeviceInfo.h"

#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace micmonitor {

// Thin, RAII wrapper around IMMDeviceEnumerator that produces plain
// DeviceInfo snapshots. All methods are control-thread only.
//
// Usage:
//   CoInitializeEx(nullptr, COINIT_MULTITHREADED);
//   AudioDeviceEnumerator enumerator;
//   if (SUCCEEDED(enumerator.Refresh())) { ... enumerator.Devices() ... }
class AudioDeviceEnumerator {
public:
    AudioDeviceEnumerator() = default;
    ~AudioDeviceEnumerator();

    AudioDeviceEnumerator(const AudioDeviceEnumerator&) = delete;
    AudioDeviceEnumerator& operator=(const AudioDeviceEnumerator&) = delete;
    AudioDeviceEnumerator(AudioDeviceEnumerator&&) = delete;
    AudioDeviceEnumerator& operator=(AudioDeviceEnumerator&&) = delete;

    // Enumerates all ACTIVE render and capture endpoints and resolves the
    // console/communications default devices. Repeated calls re-enumerate,
    // which is the intended reaction to device change notifications.
    //
    // On failure the previously enumerated snapshot is kept and the reason is
    // available through LastHResult()/LastError().
    HRESULT Refresh();

    const std::vector<DeviceInfo>& Devices() const noexcept { return devices_; }

    // nullptr when no default endpoint exists for this flow/role.
    const DeviceInfo* DefaultDevice(EDataFlow flow, ERole role) const noexcept;

    HRESULT LastHResult() const noexcept { return lastHResult_; }
    const std::wstring& LastError() const noexcept { return lastError_; }

private:
    HRESULT EnsureEnumerator();
    HRESULT EnumerateFlow(EDataFlow flow, std::vector<DeviceInfo>& out);
    HRESULT DescribeDevice(IMMDevice* device, EDataFlow flow, DeviceInfo& out);
    HRESULT TryGetDefaultId(EDataFlow flow, ERole role, std::wstring& id);
    void MarkDefaults(std::vector<DeviceInfo>& devices);
    HRESULT Fail(HRESULT hr, const wchar_t* context);

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator_;
    std::vector<DeviceInfo> devices_;
    HRESULT lastHResult_ = S_OK;
    std::wstring lastError_;
};

} // namespace micmonitor
