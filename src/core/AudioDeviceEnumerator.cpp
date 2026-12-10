// MinGW's libuuid.a does not export the MMDevice/IAudioClient GUIDs and PKEYs.
// Defining INITGUID in this single translation unit instantiates them locally,
// which works for both MinGW and MSVC (do not define it anywhere else).
#define INITGUID

#include "core/AudioDeviceEnumerator.h"

#include "util/HResult.h"
#include "util/Text.h"

#include <Functiondiscoverykeys_devpkey.h>
#include <audioclient.h>
#include <mmreg.h>

#include <iterator>

namespace micmonitor {
namespace {

std::wstring ReadStringProperty(IPropertyStore* store, REFPROPERTYKEY key)
{
    if (store == nullptr) {
        return {};
    }

    PROPVARIANT value;
    ::PropVariantInit(&value);

    std::wstring result;
    if (SUCCEEDED(store->GetValue(key, &value))) {
        if (value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
            result = value.pwszVal;
        } else if (value.vt == VT_BSTR && value.bstrVal != nullptr) {
            result = value.bstrVal;
        }
    }

    ::PropVariantClear(&value);
    return result;
}

void ReadMixFormat(IMMDevice* device, DeviceMixFormat& format)
{
    Microsoft::WRL::ComPtr<IAudioClient> client;
    const HRESULT hr = device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(hr) || client == nullptr) {
        return;
    }

    WAVEFORMATEX* mix = nullptr;
    if (FAILED(client->GetMixFormat(&mix)) || mix == nullptr) {
        return;
    }

    format.sampleRate = static_cast<int>(mix->nSamplesPerSec);
    format.channelCount = static_cast<int>(mix->nChannels);
    format.bitsPerSample = static_cast<int>(mix->wBitsPerSample);

    if (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        format.isFloat = true;
    } else if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
               mix->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto* extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix);
        format.isFloat = extended->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT;
    }

    ::CoTaskMemFree(mix);
}

} // namespace

AudioDeviceEnumerator::~AudioDeviceEnumerator() = default;

HRESULT AudioDeviceEnumerator::Refresh()
{
    HRESULT hr = EnsureEnumerator();
    if (FAILED(hr)) {
        return Fail(hr, L"创建音频设备枚举器失败");
    }

    std::vector<DeviceInfo> next;
    next.reserve(16);

    for (const EDataFlow flow : {eRender, eCapture}) {
        hr = EnumerateFlow(flow, next);
        if (FAILED(hr)) {
            return Fail(hr, flow == eRender ? L"枚举输出设备失败" : L"枚举输入设备失败");
        }
    }

    MarkDefaults(next);

    devices_ = std::move(next);
    lastHResult_ = S_OK;
    lastError_.clear();
    return S_OK;
}

HRESULT AudioDeviceEnumerator::EnsureEnumerator()
{
    if (enumerator_ != nullptr) {
        return S_OK;
    }
    return ::CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                              IID_IMMDeviceEnumerator,
                              reinterpret_cast<void**>(enumerator_.ReleaseAndGetAddressOf()));
}

HRESULT AudioDeviceEnumerator::EnumerateFlow(EDataFlow flow, std::vector<DeviceInfo>& out)
{
    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    HRESULT hr = enumerator_->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr) || collection == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }

    UINT count = 0;
    hr = collection->GetCount(&count);
    if (FAILED(hr)) {
        return hr;
    }

    for (UINT index = 0; index < count; ++index) {
        Microsoft::WRL::ComPtr<IMMDevice> device;
        hr = collection->Item(index, &device);
        if (FAILED(hr) || device == nullptr) {
            return FAILED(hr) ? hr : E_POINTER;
        }

        DeviceInfo info;
        hr = DescribeDevice(device.Get(), flow, info);
        if (FAILED(hr)) {
            return hr;
        }
        out.push_back(std::move(info));
    }
    return S_OK;
}

HRESULT AudioDeviceEnumerator::DescribeDevice(IMMDevice* device, EDataFlow flow,
                                              DeviceInfo& out)
{
    out = DeviceInfo{};
    out.flow = flow;

    LPWSTR rawId = nullptr;
    HRESULT hr = device->GetId(&rawId);
    if (FAILED(hr) || rawId == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }
    out.id = rawId;
    ::CoTaskMemFree(rawId);

    Microsoft::WRL::ComPtr<IPropertyStore> properties;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) && properties != nullptr) {
        out.friendlyName = ReadStringProperty(properties.Get(), PKEY_Device_FriendlyName);
        out.adapterName = ReadStringProperty(properties.Get(), PKEY_DeviceInterface_FriendlyName);
    }

    // Best effort: a failing GetMixFormat does not invalidate the endpoint.
    ReadMixFormat(device, out.mixFormat);
    return S_OK;
}

HRESULT AudioDeviceEnumerator::TryGetDefaultId(EDataFlow flow, ERole role, std::wstring& id)
{
    id.clear();

    Microsoft::WRL::ComPtr<IMMDevice> endpoint;
    HRESULT hr = enumerator_->GetDefaultAudioEndpoint(flow, role, &endpoint);
    if (FAILED(hr)) {
        return hr; // e.g. no default communications microphone -> E_NOTFOUND
    }

    LPWSTR rawId = nullptr;
    hr = endpoint->GetId(&rawId);
    if (FAILED(hr) || rawId == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }
    id = rawId;
    ::CoTaskMemFree(rawId);
    return S_OK;
}

void AudioDeviceEnumerator::MarkDefaults(std::vector<DeviceInfo>& devices)
{
    struct DefaultEntry {
        EDataFlow flow;
        ERole role;
        bool DeviceInfo::*flag;
    };
    const DefaultEntry entries[] = {
        {eRender, eConsole, &DeviceInfo::isDefaultConsole},
        {eRender, eCommunications, &DeviceInfo::isDefaultCommunications},
        {eCapture, eConsole, &DeviceInfo::isDefaultConsole},
        {eCapture, eCommunications, &DeviceInfo::isDefaultCommunications},
    };

    for (const DefaultEntry& entry : entries) {
        std::wstring defaultId;
        if (FAILED(TryGetDefaultId(entry.flow, entry.role, defaultId))) {
            continue;
        }
        for (DeviceInfo& device : devices) {
            if (device.flow == entry.flow && device.id == defaultId) {
                device.*entry.flag = true;
            }
        }
    }
}

const DeviceInfo* AudioDeviceEnumerator::DefaultDevice(EDataFlow flow, ERole role) const noexcept
{
    for (const DeviceInfo& device : devices_) {
        if (device.flow != flow) {
            continue;
        }
        const bool isDefault =
            (role == eCommunications) ? device.isDefaultCommunications : device.isDefaultConsole;
        if (isDefault) {
            return &device;
        }
    }
    return nullptr;
}

HRESULT AudioDeviceEnumerator::Fail(HRESULT hr, const wchar_t* context)
{
    lastHResult_ = hr;
    lastError_ = context;
    lastError_ += L" (";
    lastError_ += text::DescribeHResult(hr);
    lastError_ += L")";
    return hr;
}

} // namespace micmonitor
