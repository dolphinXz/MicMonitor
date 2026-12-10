// Diagnostic probe: prints per-endpoint device periods, shared-mode engine
// periods and whether a low-latency shared or exclusive stream can be opened.
#define INITGUID

#include <windows.h>

#include <mmdeviceapi.h>
#include <Functiondiscoverykeys_devpkey.h>
#include <audioclient.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return {};
    }
    const int length = ::WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                             static_cast<int>(text.size()), nullptr, 0,
                                             nullptr, nullptr);
    std::string result(static_cast<size_t>(length), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                          result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring FriendlyName(IMMDevice* device)
{
    ComPtr<IPropertyStore> properties;
    std::wstring name;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
        PROPVARIANT value;
        ::PropVariantInit(&value);
        if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) &&
            value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
            name = value.pwszVal;
        }
        ::PropVariantClear(&value);
    }
    return name;
}

double MsFromRefTime(REFERENCE_TIME time)
{
    return static_cast<double>(time) / 10000.0;
}

double MsFromFrames(UINT32 frames, UINT32 rate)
{
    return rate > 0 ? static_cast<double>(frames) * 1000.0 / rate : 0.0;
}

void PrintResult(const char* label, HRESULT hr)
{
    std::printf("    %-34s hr=0x%08lX\n", label, static_cast<unsigned long>(hr));
}

// Tries to open an exclusive event-driven stream (without Start) for the given
// format, doubling the buffer duration until it fits (1..4 periods).
bool TryExclusiveFormat(IMMDevice* device, const WAVEFORMATEX* format,
                        REFERENCE_TIME minPeriod, REFERENCE_TIME defaultPeriod,
                        const char* label)
{
    {
        ComPtr<IAudioClient> probe;
        if (FAILED(device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(
                                        probe.ReleaseAndGetAddressOf())))) {
            return false;
        }
        WAVEFORMATEX* closest = nullptr;
        const HRESULT supported = probe->IsFormatSupported(
            AUDCLNT_SHAREMODE_EXCLUSIVE, format, &closest);
        const bool supportedOk = supported == S_OK || supported == S_FALSE;
        if (closest != nullptr) {
            ::CoTaskMemFree(closest);
        }
        if (!supportedOk) {
            std::printf("      %-12s unsupported: 0x%08lX\n", label,
                        static_cast<unsigned long>(supported));
            return false;
        }
    }

    // In exclusive mode hnsBufferDuration must equal hnsPeriodicity.
    REFERENCE_TIME candidates[4] = {
        minPeriod > 0 ? minPeriod : 30000,
        defaultPeriod > 0 ? defaultPeriod : 100000,
        (defaultPeriod > 0 ? defaultPeriod : 100000) * 2,
        0,
    };
    for (const REFERENCE_TIME duration : candidates) {
        if (duration <= 0) {
            continue;
        }

        ComPtr<IAudioClient> client;
        if (FAILED(device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(
                                        client.ReleaseAndGetAddressOf())))) {
            return false;
        }

        HRESULT hr = client->Initialize(
            AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
            duration, duration, format, nullptr);

        if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
            // Per WASAPI docs: query the aligned size and retry once.
            UINT32 alignedFrames = 0;
            client->GetBufferSize(&alignedFrames);
            if (alignedFrames > 0 && format->nSamplesPerSec > 0) {
                const REFERENCE_TIME aligned =
                    static_cast<REFERENCE_TIME>(
                        static_cast<uint64_t>(alignedFrames) * 10000000ull /
                        format->nSamplesPerSec);
                ComPtr<IAudioClient> retry;
                if (SUCCEEDED(device->Activate(
                        IID_IAudioClient, CLSCTX_ALL, nullptr,
                        reinterpret_cast<void**>(retry.ReleaseAndGetAddressOf())))) {
                    hr = retry->Initialize(
                        AUDCLNT_SHAREMODE_EXCLUSIVE,
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK, aligned, aligned,
                        format, nullptr);
                    if (SUCCEEDED(hr)) {
                        UINT32 frames = 0;
                        retry->GetBufferSize(&frames);
                        std::printf(
                            "    exclusive %-12s OK: buffer %u frames (%.2f ms, "
                            "aligned from %.2f ms)\n",
                            label, frames,
                            MsFromFrames(frames, format->nSamplesPerSec),
                            MsFromRefTime(duration));
                        return true;
                    }
                }
            }
        }

        if (SUCCEEDED(hr)) {
            UINT32 frames = 0;
            client->GetBufferSize(&frames);
            std::printf("    exclusive %-12s OK: buffer %u frames (%.2f ms)\n",
                        label, frames,
                        MsFromFrames(frames, format->nSamplesPerSec));
            return true;
        }
    }
    return false;
}

} // namespace

int wmain()
{
    ::SetConsoleOutputCP(CP_UTF8);
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com)) {
        std::printf("COM init failed\n");
        return 1;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = ::CoCreateInstance(
        CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator,
        reinterpret_cast<void**>(enumerator.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        std::printf("CoCreateInstance failed: 0x%08lX\n",
                    static_cast<unsigned long>(hr));
        return 1;
    }

    for (const EDataFlow flow : {eRender, eCapture}) {
        std::printf("\n===== %s =====\n", flow == eRender ? "RENDER" : "CAPTURE");

        ComPtr<IMMDeviceCollection> collection;
        hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
        if (FAILED(hr)) {
            std::printf("EnumAudioEndpoints failed\n");
            continue;
        }

        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            if (FAILED(collection->Item(i, &device))) {
                continue;
            }

            std::printf("\n[%u] %s\n", i,
                        ToUtf8(FriendlyName(device.Get())).c_str());

            ComPtr<IAudioClient> client;
            if (FAILED(device->Activate(
                    IID_IAudioClient, CLSCTX_ALL, nullptr,
                    reinterpret_cast<void**>(client.ReleaseAndGetAddressOf())))) {
                std::printf("    Activate(IAudioClient) failed\n");
                continue;
            }

            ComPtr<IAudioClient3> client3;
            device->Activate(IID_IAudioClient3, CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(
                                 client3.ReleaseAndGetAddressOf()));

            WAVEFORMATEX* mix = nullptr;
            if (FAILED(client->GetMixFormat(&mix)) || mix == nullptr) {
                std::printf("    GetMixFormat failed\n");
                continue;
            }

            REFERENCE_TIME defaultPeriod = 0;
            REFERENCE_TIME minPeriod = 0;
            client->GetDevicePeriod(&defaultPeriod, &minPeriod);
            std::printf("    mix: %u Hz / %u ch / %u bit / tag=0x%04X\n",
                        mix->nSamplesPerSec, mix->nChannels, mix->wBitsPerSample,
                        mix->wFormatTag);
            std::printf("    device period: default %.2f ms, min %.2f ms\n",
                        MsFromRefTime(defaultPeriod), MsFromRefTime(minPeriod));

            if (client3 != nullptr) {
                UINT32 spDefault = 0, spFundamental = 0, spMin = 0, spMax = 0;
                hr = client3->GetSharedModeEnginePeriod(
                    mix, &spDefault, &spFundamental, &spMin, &spMax);
                if (SUCCEEDED(hr)) {
                    std::printf(
                        "    shared engine period: default %.2f ms, fundamental "
                        "%.2f ms, min %.2f ms, max %.2f ms\n",
                        MsFromFrames(spDefault, mix->nSamplesPerSec),
                        MsFromFrames(spFundamental, mix->nSamplesPerSec),
                        MsFromFrames(spMin, mix->nSamplesPerSec),
                        MsFromFrames(spMax, mix->nSamplesPerSec));

                    hr = client3->InitializeSharedAudioStream(
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK, spMin, mix, nullptr);
                    if (SUCCEEDED(hr)) {
                        UINT32 bufferFrames = 0;
                        client3->GetBufferSize(&bufferFrames);
                        std::printf("    shared low-latency init OK: buffer %u "
                                    "frames (%.2f ms)\n",
                                    bufferFrames,
                                    MsFromFrames(bufferFrames, mix->nSamplesPerSec));
                    } else {
                        PrintResult("shared min-period init", hr);
                    }
                } else {
                    PrintResult("GetSharedModeEnginePeriod", hr);
                }
            }

            // Exclusive mode feasibility (does not Start the stream). Release
            // the shared clients first so exclusive initialization is possible.
            client3.Reset();
            client.Reset();

            std::printf("    --- exclusive mode ---\n");
            bool anyExclusive = TryExclusiveFormat(device.Get(), mix, minPeriod,
                                                   defaultPeriod, "mix");

            struct Candidate {
                const char* label;
                int rate;
                int bits;
                WORD tag;
            };
            const Candidate candidates[] = {
                {"48k/16bit", 48000, 16, WAVE_FORMAT_PCM},
                {"48k/24bit", 48000, 24, WAVE_FORMAT_PCM},
                {"48k/32bit", 48000, 32, WAVE_FORMAT_PCM},
                {"48k/float32", 48000, 32, WAVE_FORMAT_IEEE_FLOAT},
                {"44.1k/16bit", 44100, 16, WAVE_FORMAT_PCM},
                {"44.1k/24bit", 44100, 24, WAVE_FORMAT_PCM},
            };
            for (const Candidate& candidate : candidates) {
                WAVEFORMATEX format{};
                format.wFormatTag = candidate.tag;
                format.nChannels = mix->nChannels;
                format.nSamplesPerSec = static_cast<DWORD>(candidate.rate);
                format.wBitsPerSample = static_cast<WORD>(candidate.bits);
                format.nBlockAlign =
                    static_cast<WORD>(mix->nChannels * candidate.bits / 8);
                format.nAvgBytesPerSec =
                    format.nSamplesPerSec * format.nBlockAlign;
                format.cbSize = 0;
                anyExclusive |= TryExclusiveFormat(device.Get(), &format, minPeriod,
                                                   defaultPeriod, candidate.label);
            }
            if (!anyExclusive) {
                std::printf("    no exclusive format accepted\n");
            }

            ::CoTaskMemFree(mix);
        }
    }

    ::CoUninitialize();
    return 0;
}
